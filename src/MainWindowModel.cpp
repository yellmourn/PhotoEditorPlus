// Painting on 3D models: opening them, the 3D view of a document, and writing the result for other programs.
#include "MainWindow.h"

#include "CanvasView.h"
#include "CrashLog.h"
#include "Actions.h"
#include "DocArea.h"
#include "Document.h"
#include "ExportFiles.h"
#include "Layer.h"
#include "OptionsBar.h"
#include "ToolBox.h"
#include "dialogs/Background.h"
#include "dialogs/ModelDialogs.h"
#include "model/ModelConvert.h"
#include "model/ModelExport.h"
#include "model/ModelGeometry.h"
#include "model/ModelImport.h"
#include "model/ModelUnwrap.h"
#include "model/MaterialLayers.h"
#include "model/ModelView.h"
#include "model/Stencils.h"
#include "model/SurfaceLines.h"
#include "panels/MaterialsPanel.h"

#include <QApplication>
#include <QClipboard>
#include <QFileDialog>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QProgressDialog>
#include <QSettings>
#include <QStatusBar>
#include <QTemporaryDir>

namespace {

struct Wait {
    Wait() { QApplication::setOverrideCursor(Qt::WaitCursor); }
    ~Wait() { QApplication::restoreOverrideCursor(); }
};

} // namespace

// ------------------------------------------------------------------ opening

bool MainWindow::openModel(const QString& path)
{
    const bool ask = m_quietOpen == 0 && m_unattended == 0 && !ActionManager::get().playing();
    const QString fileName = QFileInfo(path).fileName();
    m_openProblem.clear();
    auto refuse = [&](const QString& why) {
        m_openProblem = why;
        if (m_unattended == 0)
            QMessageBox::warning(this, "Open", QString("Could not open \"%1\".\n\n%2").arg(fileName, why));
        return false;
    };
    QString error;
    bool stopped = false;
    std::shared_ptr<Model3d> model = Background::readModel(this, path, &error, &stopped);
    if (stopped)
        return true;

    // Blender and 3ds Max files that we can't read (completely): the program itself can, when it is here.
    auto withProgram = [&](const QString& which) {
        QTemporaryDir dir;
        if (!dir.isValid())
            return refuse("The folder for temporary files can't be written to.");
        QProgressDialog box(ModelConvert::programName(which) + " is reading the model…", "Cancel", 0, 0, this);
        box.setWindowModality(Qt::WindowModal);
        box.setMinimumDuration(0);
        box.show();
        QString why;
        const QString made = ModelConvert::convert(path, which, dir.path(), &why, [&] {
            QCoreApplication::processEvents();
            return !box.wasCanceled();
        });
        box.close();
        if (made.isEmpty())
            return why.isEmpty() ? false : refuse(why);
        QString problem;
        const std::shared_ptr<Model3d> better = ModelImport::read(made, &problem);
        if (!better)
            return refuse(problem);
        better->name = QFileInfo(path).completeBaseName();
        better->sourcePath = path;
        ModelImport::findPictures(*better, QFileInfo(path).absolutePath());
        // (what lies in the temporary folder must not be needed later)
        for (Model3d::Material& m : better->materials)
            for (Model3d::Picture& p : m.maps)
                if (p.found && p.data.isEmpty() && QFileInfo(p.path).absoluteFilePath().startsWith(QFileInfo(dir.path()).absoluteFilePath())) {
                    QFile f(p.path);
                    if (f.open(QIODevice::ReadOnly))
                        p.data = f.readAll();
                }
        model = better;
        return true;
    };
    if (!model) {
        for (const char* which : {"blender", "3dsmax"})
            if (ask && ModelConvert::canConvert(path, which) && !ModelConvert::program(which).isEmpty()) {
                const QString name = ModelConvert::programName(which);
                if (QMessageBox::question(this, "Open", QString("\"%1\" could not be read directly.\n\n%2\n\n%3 is on this computer. Let it read the file?").arg(fileName, error, name)) != QMessageBox::Yes)
                    return false;
                if (!withProgram(which))
                    return false;
                break;
            }
        if (!model)
            return refuse(error);
    }

    ModelOpenDialog::Choice choice = ModelOpenDialog::defaults(*model);
    while (ask) {
        const QString which = ModelConvert::canConvert(path, model->needsProgram) && !ModelConvert::program(model->needsProgram).isEmpty() ? model->needsProgram : QString();
        ModelOpenDialog dlg(model, fileName, which, this);
        if (dlg.exec() != QDialog::Accepted)
            return true;
        if (dlg.wantsProgram()) {
            withProgram(which); // (when that fails, what we could read is still there)
            continue;
        }
        choice = dlg.choice();
        break;
    }

    ModelOpenDialog::turnModel(*model, choice.turn);
    if (choice.tiles)
        model->splitTiles();
    QSet<int> fresh;
    if (choice.layout == ModelOpenDialog::All)
        for (int i = 0; i < model->materials.size(); ++i)
            fresh << i;
    else if (choice.layout == ModelOpenDialog::Missing)
        fresh = ModelUnwrap::needed(*model);
    if (!fresh.isEmpty()) {
        auto ok = std::make_shared<bool>(false);
        const int size = choice.options.size;
        if (!Background::run(this, "Making the texture layout…", [model, fresh, size, ok](const std::shared_ptr<Background::Progress>& p) {
                *ok = ModelUnwrap::unwrap(*model, fresh, size, [p](int v) {
                    p->value = v;
                    return !p->stop;
                });
            }))
            return true;
        if (!*ok)
            return refuse("No texture layout could be made for this model.");
        // Pictures made for the old layout don't fit the new one.
        for (int m : std::as_const(fresh))
            model->materials[m].maps = {};
    }
    Document* doc = nullptr;
    {
        const Wait wait;
        doc = ModelDoc::create(model, choice.options);
    }
    if (!doc)
        return refuse("There is not enough memory for the textures of this model.");
    addDocument(doc, false);
    addRecentFile(path);
    if (ask && !ModelPaint::canPaint(m_toolBox->currentTool()))
        m_toolBox->selectTool(ToolId::Brush);
    if (ask && !model->pixelated && !QSettings().value("model/materialsShown").toBool()) { // (the first time)
        QSettings().setValue("model/materialsShown", true);
        showPanel(libraryDock("Materials"));
    }
    if (ask)
        statusBar()->showMessage("Paint on the model or on its texture. The middle or right mouse button turns the model, the wheel zooms.", 12000);
    return true;
}

// ------------------------------------------------------------------ menu and view

void MainWindow::createModelMenu(QMenu* file)
{
    m_modelMenu = file->addMenu("3D Mo&del");
    m_modelMenu->setToolTipsVisible(true);
    m_modelMenu->addAction("Open 3D Model…", this, [this] { modelCommand("open"); });
    m_modelMenu->addSeparator();
    QList<QAction*> needs;
    auto add = [&](const QString& text, const QString& what, const QString& tip) {
        QAction* a = m_modelMenu->addAction(text, this, [this, what] { modelCommand(what); });
        a->setToolTip(tip);
        m_docActions << a;
        needs << a;
        return a;
    };
    add("Place Picture on Model…", "place", "Puts a logo, a label or a photo on the model, as a layer of its own");
    add("Paste on Model", "paste", "The same with the picture that was copied");
    add("Text on Model…", "text", "Lettering that bends around the model");
    QMenu* lines = m_modelMenu->addMenu("Line on Model");
    lines->setToolTipsVisible(true);
    for (const SurfaceLines::Style& s : SurfaceLines::styles()) {
        QAction* a = lines->addAction(s.name, this, [this, id = s.id] { modelCommand("line:" + id); });
        m_docActions << a;
        needs << a;
    }
    QMenu* stencils = m_modelMenu->addMenu("Paint through Stencil");
    for (const auto& [id, name] : Stencils::all()) {
        QAction* a = stencils->addAction(QIcon(QPixmap::fromImage(Stencils::make(id, 64))), name, this, [this, id = id] { modelCommand("stencil:" + id); });
        m_docActions << a;
        needs << a;
    }
    stencils->addSeparator();
    needs << stencils->addAction("From Picture…", this, [this] { modelCommand("stencilPicture"); });
    m_docActions << needs.last();
    add("Materials", "materials", "The panel with materials: color, roughness, metal and bumps in one");
    add("Picture of the Model", "picture", "The model as it is seen now, as a new document");
    m_modelMenu->addSeparator();
    add("Detail from a Finer Model…", "detail", "Moves wrinkles, screws and other fine shapes of a detailed model onto this one, as a normal map");
    add("Replace Model…", "replace", "Takes another version of the model and carries the paint over");
    add("New Texture Layout…", "layout", "Lays the model out anew, without places that share their paint, and carries the paint over");
    m_modelMenu->addSeparator();
    add("Export Textures…", "textures", "Every painted picture as a file: color, roughness, metal, bump, glow");
    add("Export Painted Model…", "export", "The model with its textures, for Blender, 3ds Max, games and others");
    add("Save Textures over the Originals…", "writeBack", "Replaces the picture files the model came with");
    m_modelMenu->addSeparator();
    add("Paper Model…", "paper", "Unfolds the model into parts to print, cut out and glue together");
    QAction* print = m_modelMenu->addAction("Photo to 3D Print (Lithophane)…", this, [this] { makerCommand("lithophane"); });
    print->setToolTip("A thin panel for a 3D printer that shows your photo when light shines through it");
    m_docActions << print; // (needs a picture, not a model)
    // The same behind the button of the 3D view
    m_modelAddMenu = new QMenu(this);
    for (QAction* a : m_modelMenu->actions())
        if (a->menu() || a->text().startsWith("Place Picture") || a->text().startsWith("Paste") || a->text().startsWith("Text on"))
            m_modelAddMenu->addAction(a);
    connect(m_modelAddMenu, &QMenu::aboutToShow, this, [needs] {
        for (QAction* a : needs)
            a->setEnabled(true);
    });
    connect(m_modelMenu, &QMenu::aboutToShow, this, [this, needs] {
        const bool there = currentView() && currentView()->document()->model();
        for (QAction* a : needs)
            a->setEnabled(there);
    });
}

void MainWindow::connectMaterialsPanel()
{
    connect(m_materialsPanel, &MaterialsPanel::taken, this, [this](const QJsonObject& material) {
        ModelView* side = ModelView::of(currentView());
        if (!side)
            return;
        // The bucket covers areas with a material, and similar colors with a color.
        ModelStage* stage = side->stage();
        if (!material.isEmpty() && stage->fill() == ModelPaint::Fill::Similar)
            side->setFill(ModelPaint::Fill::Smooth);
        else if (material.isEmpty() && stage->fill() == ModelPaint::Fill::Smooth)
            side->setFill(ModelPaint::Fill::Similar);
        const ToolId tool = m_toolBox->currentTool();
        if (!material.isEmpty() && tool != ToolId::Brush && tool != ToolId::Pencil && tool != ToolId::Eraser && tool != ToolId::MyPaint && tool != ToolId::PaintBucket)
            m_toolBox->selectTool(ToolId::Brush);
    });
    connect(m_materialsPanel, &MaterialsPanel::editLine, this, [this] {
        if (CanvasView* v = currentView())
            editMaterialLayer(MaterialLayers::active(v->document()));
    });
}

// Double-click on the picture of a material layer
bool MainWindow::editMaterialLayer(Layer* l)
{
    CanvasView* v = currentView();
    ModelView* side = ModelView::of(v);
    const Layer* root = MaterialLayers::rootOf(l);
    if (!side || !root)
        return false;
    const QJsonObject material = MaterialLayers::material(root);
    if (SurfaceLines::isLine(material)) {
        if (side->mode() == ModelView::TextureOnly)
            side->setMode(ModelView::Both);
        side->stage()->startLine(SurfaceLines::lineOf(v->document()->model(), material), root);
        v->setFocus();
        return true;
    }
    showPanel(libraryDock("Materials"));
    m_materialsPanel->showSettings();
    return true;
}

void MainWindow::attachModel(CanvasView* view)
{
    auto make = [this, view] {
        if (!view->document()->model() || ModelView::of(view))
            return;
        auto* side = new ModelView(view, &m_settings);
        side->setMoreMenu(m_modelMenu);
        side->setAddMenu(m_modelAddMenu);
        side->stage()->paint().runWork = [this](const MaterialLayers::WorkPtr& w) {
            auto ok = std::make_shared<bool>(false);
            return Background::run(this, "Working out the material…", [w, ok](const std::shared_ptr<Background::Progress>& p) {
                *ok = MaterialLayers::run(*w, [p](int v) {
                    p->value = v;
                    return !p->stop;
                });
            }) && *ok;
        };
        connect(side->stage(), &ModelStage::decalChanged, this, [this, stage = side->stage()] {
            if (!stage->line() && !stage->decal() && !stage->adjustingStencil())
                statusBar()->clearMessage(); // (what to do was said there)
        });
        connect(side->stage(), &ModelStage::materialTaken, m_materialsPanel, &MaterialsPanel::take);
    };
    make();
    connect(view->document(), &Document::modelChanged, view, make);
}

void MainWindow::modelCommand(const QString& what)
{
    if (what == "open") {
        QSettings s;
        const QString path = QFileDialog::getOpenFileName(this, "Open 3D Model", s.value("model/dir", s.value("lastDir")).toString(), ModelImport::fileFilter());
        if (path.isEmpty())
            return;
        s.setValue("model/dir", QFileInfo(path).absolutePath());
        openFile(path);
        return;
    }
    CanvasView* v = currentView();
    ModelView* side = ModelView::of(v);
    if (!v || !side || !v->document()->model()) {
        statusBar()->showMessage("This is for documents with a 3D model: 3D > Open 3D Model.", 6000);
        return;
    }
    v->finishTool();
    Document* d = v->document();
    const ModelPtr model = d->model();
    const int materials = int(model->materials.size());

    if (what == "paper") {
        paperModel();
        return;
    }
    if (what == "place" || what == "paste") {
        QImage img;
        QString name = "Picture";
        if (what == "paste") {
            img = QApplication::clipboard()->image();
            if (img.isNull()) {
                statusBar()->showMessage("There is no copied picture.", 5000);
                return;
            }
        } else {
            QSettings s;
            const QString path = QFileDialog::getOpenFileName(this, "Place Picture on Model", s.value("lastDir").toString(), openFilter(), nullptr, QFileDialog::HideNameFilterDetails);
            if (path.isEmpty())
                return;
            QString why;
            const std::unique_ptr<Document> pic(Document::load(path, &why));
            if (!pic) {
                QMessageBox::warning(this, "Place Picture on Model", QString("Could not open \"%1\".\n\n%2").arg(QFileInfo(path).fileName(), why));
                return;
            }
            img = pic->composite8();
            name = QFileInfo(path).completeBaseName();
        }
        if (side->mode() == ModelView::TextureOnly)
            side->setMode(ModelView::Both);
        side->stage()->startDecal(img, name);
        v->setFocus();
        statusBar()->showMessage("Drag the picture into place, its corners for the size and the round handle to turn it. Enter puts it on the model.", 12000);
        return;
    }
    if (model->pixelated && (what == "text" || what == "materials" || what.startsWith("line:") || what.startsWith("stencil"))) {
        statusBar()->showMessage("This is not for Minecraft models.", 6000);
        return;
    }
    if (what == "materials") {
        showPanel(libraryDock("Materials"));
        return;
    }
    if (what == "text" || what.startsWith("line:") || what.startsWith("stencil")) {
        QImage img;
        QString name;
        if (what == "text") {
            ModelTextDialog dlg(m_settings.foreground, this);
            if (dlg.exec() != QDialog::Accepted)
                return;
            img = dlg.picture();
            name = dlg.text().simplified().left(40);
        } else if (what == "stencilPicture") {
            QSettings s;
            const QString path = QFileDialog::getOpenFileName(this, "Paint through Stencil", s.value("lastDir").toString(), openFilter(), nullptr, QFileDialog::HideNameFilterDetails);
            if (path.isEmpty())
                return;
            QString why;
            const std::unique_ptr<Document> pic(Document::load(path, &why));
            if (!pic) {
                QMessageBox::warning(this, "Paint through Stencil", QString("Could not open \"%1\".\n\n%2").arg(QFileInfo(path).fileName(), why));
                return;
            }
            img = Stencils::fromPicture(pic->composite8());
        }
        if (side->mode() == ModelView::TextureOnly)
            side->setMode(ModelView::Both);
        ModelStage* stage = side->stage();
        if (what == "text") {
            stage->startDecal(img, name);
            statusBar()->showMessage("Drag the text into place, its corners for the size and the round handle to turn it. Enter puts it on the model.", 12000);
        } else if (what.startsWith("line:")) {
            SurfaceLines::Line line;
            line.style = what.mid(5);
            for (const SurfaceLines::Style& s : SurfaceLines::styles())
                if (s.id == line.style) {
                    line.width = s.width;
                    if (s.colored)
                        line.color = m_settings.foreground;
                }
            stage->startLine(line);
            statusBar()->showMessage("Click on the model from place to place, or draw the line in one go. Click the first point to close it. Enter finishes, Backspace takes the last point back.", 15000);
        } else {
            stage->startStencil(what == "stencilPicture" ? img : Stencils::make(what.mid(8), 768), what != "stencilPicture");
            statusBar()->showMessage("Move and size the stencil, press Enter, then paint: only the light parts let the paint through.", 12000);
        }
        v->setFocus();
        return;
    }
    if (what == "picture") {
        const Wait wait;
        const QSize view = side->stage()->size();
        const double k = 2000.0 / std::max(1, std::max(view.width(), view.height()));
        auto* made = new Document(side->stage()->picture((QSizeF(view) * k).toSize()), this);
        made->setUntitledName(ExportFiles::docBase(d) + " view");
        addDocument(made, true);
        return;
    }

    if (what == "replace" || what == "layout" || what == "detail") {
        if (model->pixelated) {
            statusBar()->showMessage("This is not for Minecraft models.", 6000);
            return;
        }
        if (what == "layout") {
            ModelLayoutDialog dlg(*model, ModelDoc::current(d).material, this);
            if (dlg.exec() == QDialog::Accepted)
                newModelLayout(dlg.materials());
            return;
        }
        const QString path = QFileDialog::getOpenFileName(this, what == "replace" ? "Replace Model" : "Detail from a Finer Model", QSettings().value("model/dir").toString(), ModelImport::fileFilter());
        if (path.isEmpty())
            return;
        if (what == "replace")
            replaceModel(path);
        else
            addModelDetail(path);
        return;
    }

    // Everything that was painted or came along.
    auto collect = [&](bool onlyPages) {
        ModelExport::Pictures out(materials);
        for (int m = 0; m < materials; ++m)
            for (int map = 0; map < Model3d::MapCount; ++map)
                if (!onlyPages || ModelDoc::pageOf(d, m, map)) {
                    out[m][size_t(map)] = ModelDoc::texture(d, m, map);
                    // Mixed pictures of the model file: the writer expects one map in each.
                    const Model3d::Picture& came = model->materials[m].maps[size_t(map)];
                    QImage& img = out[m][size_t(map)];
                    if (!img.isNull() && !ModelDoc::pageOf(d, m, map) && Model3d::isGreyMap(map) && (came.channel >= 0 || came.inverted)) {
                        img = img.convertToFormat(QImage::Format_ARGB32);
                        for (int y = 0; y < img.height(); ++y) {
                            QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                            for (int x = 0; x < img.width(); ++x) {
                                const int c[4] = {qRed(o[x]), qGreen(o[x]), qBlue(o[x]), qAlpha(o[x])};
                                const int g = came.channel >= 0 ? c[std::min(3, came.channel)] : qGray(o[x]);
                                o[x] = qRgb(came.inverted ? 255 - g : g, came.inverted ? 255 - g : g, came.inverted ? 255 - g : g);
                            }
                        }
                    }
                }
        return out;
    };
    const QString folder = QSettings().value("model/exportDir", model->sourcePath.isEmpty() ? ExportFiles::docDir(d) : QFileInfo(model->sourcePath).absolutePath()).toString();

    if (what == "textures") {
        int pages = 0;
        bool bump = false, packable = false;
        for (int m = 0; m < materials; ++m)
            for (int map = 0; map < Model3d::MapCount; ++map)
                if (ModelDoc::pageOf(d, m, map)) {
                    ++pages;
                    bump |= map == Model3d::Bump;
                    packable |= map == Model3d::Roughness || map == Model3d::Metal;
                }
        ModelTexturesDialog dlg(folder, pages, bump, packable, this);
        if (dlg.exec() != QDialog::Accepted)
            return;
        const QDir dir(dlg.folder());
        if (!dir.exists() && !QDir().mkpath(dir.path())) {
            QMessageBox::warning(this, "Export Textures", "This folder can't be used:\n" + QDir::toNativeSeparators(dir.path()));
            return;
        }
        QSettings().setValue("model/exportDir", dir.absolutePath());
        QList<QPair<QString, QImage>> files;
        if (!dlg.program().isEmpty()) { // all a game engine wants, put together its way
            struct Work {
                ModelExport::Pictures pictures;
                QVector<QPair<QString, QImage>> files;
            };
            auto work = std::make_shared<Work>();
            {
                const Wait wait;
                work->pictures = collect(false);
            }
            const QString program = dlg.program();
            const bool shade = dlg.shade();
            if (!Background::run(this, "Putting the textures together…", [work, model, program, shade](const std::shared_ptr<Background::Progress>& p) {
                    const int count = int(model->materials.size());
                    for (int m = 0; m < count && !p->stop; ++m) {
                        QSize size(1024, 1024);
                        for (const QImage& i : work->pictures[m])
                            if (i.width() > size.width())
                                size = i.size();
                        QImage dark;
                        if (shade && model->materials[m].hasUv)
                            dark = ModelGeometry::of(model)->maps(m, size, [&](int v) {
                                p->value = (m * 100 + v) / count;
                                return !p->stop;
                            }).shade;
                        if (!p->stop)
                            work->files += ModelExport::filesFor(program, *model, m, work->pictures[m], dark);
                    }
                }))
                return;
            for (const auto& f : std::as_const(work->files))
                files.append({f.first + '.' + dlg.format(), f.second});
        } else {
            const Wait wait;
            const ModelExport::Pictures pics = collect(true);
            for (int m = 0; m < materials; ++m) {
                const auto& p = pics[m];
                for (int map = 0; map < Model3d::MapCount; ++map)
                    if (!p[size_t(map)].isNull() && !(map == Model3d::Normal && dlg.normals() && !p[Model3d::Bump].isNull()))
                        files.append({ModelExport::pictureName(*model, m, map, dlg.format()), p[size_t(map)]});
                if (dlg.normals() && !p[Model3d::Bump].isNull())
                    files.append({ModelExport::pictureName(*model, m, Model3d::Normal, dlg.format()), ModelExport::normalOf(p)});
                if (dlg.packed() && (!p[Model3d::Roughness].isNull() || !p[Model3d::Metal].isNull())) {
                    const QImage rough = p[Model3d::Roughness], metal = p[Model3d::Metal];
                    QImage both(rough.isNull() ? metal.size() : rough.size(), QImage::Format_RGB32);
                    const QImage r = rough.isNull() ? QImage() : rough.convertToFormat(QImage::Format_RGB32);
                    const QImage k = metal.isNull() ? QImage() : metal.convertToFormat(QImage::Format_RGB32).scaled(both.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                    const int plainRough = int(std::lround(model->materials[m].roughness * 255)), plainMetal = int(std::lround(model->materials[m].metal * 255));
                    for (int y = 0; y < both.height(); ++y) {
                        QRgb* o = reinterpret_cast<QRgb*>(both.scanLine(y));
                        for (int x = 0; x < both.width(); ++x)
                            o[x] = qRgb(255, r.isNull() ? plainRough : qGray(r.pixel(x, y)), k.isNull() ? plainMetal : qGray(k.pixel(x, y)));
                    }
                    files.append({ModelExport::pictureName(*model, m, Model3d::Roughness, dlg.format()).replace("_Roughness", "_RoughnessMetal"), both});
                }
            }
        }
        QStringList there;
        for (const auto& f : files)
            if (dir.exists(f.first))
                there << f.first;
        if (!there.isEmpty() && QMessageBox::question(this, "Export Textures", QString("Replace %1 in this folder?\n\n%2").arg(there.size() == 1 ? "this file" : QString("these %1 files").arg(there.size()),
                                                                                                                      QStringList(there.mid(0, 12)).join('\n') + (there.size() > 12 ? "\n…" : ""))) != QMessageBox::Yes)
            return;
        const Wait wait;
        for (auto& [name, img] : files) {
            if (dlg.shrink() > 1)
                img = img.scaled(std::max(1, img.width() / dlg.shrink()), std::max(1, img.height() / dlg.shrink()), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            QString why;
            if (!ExportFiles::writeImage(img, dir.filePath(name), 95, 72, &why)) {
                QApplication::setOverrideCursor(Qt::ArrowCursor);
                QMessageBox::warning(this, "Export Textures", QString("\"%1\" could not be written.\n\n%2").arg(name, why));
                QApplication::restoreOverrideCursor();
                return;
            }
        }
        statusBar()->showMessage(QString("Saved %1 to %2").arg(files.size() == 1 ? files.first().first : QString("%1 textures").arg(files.size()), QDir::toNativeSeparators(dir.absolutePath())), 8000);
        return;
    }
    if (what == "export") {
        const QString glb = "One file with everything (*.glb)", obj = "Wavefront OBJ with its textures (*.obj)";
        QString filter = QSettings().value("model/exportObj", false).toBool() ? obj : glb;
        QString path = QFileDialog::getSaveFileName(this, "Export Painted Model", QDir(folder).filePath(ExportFiles::safeName(ExportFiles::docBase(d)) + (filter == obj ? "-painted.obj" : "-painted.glb")),
                                                    glb + ";;" + obj, &filter);
        if (path.isEmpty())
            return;
        bool asObj = QFileInfo(path).suffix().toLower() == "obj";
        if (!asObj && QFileInfo(path).suffix().toLower() != "glb") {
            asObj = filter == obj;
            path += asObj ? ".obj" : ".glb";
        }
        if (QFileInfo(path).absoluteFilePath() == QFileInfo(model->sourcePath).absoluteFilePath() &&
            QMessageBox::question(this, "Export Painted Model", "This replaces the model you opened. Things that can't be painted, such as animation, are lost. Replace it?") != QMessageBox::Yes)
            return;
        QSettings().setValue("model/exportObj", asObj);
        QSettings().setValue("model/exportDir", QFileInfo(path).absolutePath());
        QString why;
        bool ok;
        {
            const Wait wait;
            const ModelExport::Pictures pics = collect(false);
            ok = asObj ? ModelExport::writeObj(*model, pics, path, &why) : ModelExport::writeGlb(*model, pics, path, &why);
        }
        if (!ok)
            QMessageBox::warning(this, "Export Painted Model", why);
        else
            statusBar()->showMessage("Saved " + QDir::toNativeSeparators(path), 8000);
        return;
    }
    if (what == "writeBack") {
        QList<std::pair<QString, ModelDoc::Place>> files;
        QStringList names;
        for (int m = 0; m < materials; ++m)
            for (int map = 0; map < Model3d::MapCount; ++map) {
                const Model3d::Picture& p = model->materials[m].maps[size_t(map)];
                if (!ModelDoc::pageOf(d, m, map) || !p.found || !p.data.isEmpty() || p.channel >= 0 || p.inverted)
                    continue;
                bool twice = false;
                for (const auto& f : files)
                    twice |= f.first == p.path;
                if (twice)
                    continue;
                files.append({p.path, {m, map}});
                names << QFileInfo(p.path).fileName();
            }
        if (files.isEmpty()) {
            QMessageBox::information(this, "Save Textures over the Originals", "No picture file belongs to what you painted. Use Export Textures or Export Painted Model instead.");
            return;
        }
        if (QMessageBox::question(this, "Save Textures over the Originals", QString("This replaces %1:\n\n%2\n\nThe model then shows your paint in every program that uses these files.")
                                      .arg(files.size() == 1 ? "this file" : QString("these %1 files").arg(files.size()), names.mid(0, 15).join('\n') + (names.size() > 15 ? "\n…" : ""))) != QMessageBox::Yes)
            return;
        const Wait wait;
        QStringList failed;
        int done = 0;
        for (const auto& [path, place] : files) {
            QString why;
            if (!keepEarlierVersion(path)) // the picture as it was stays in File > Version History
                break;
            if (!ExportFiles::writeImage(ModelDoc::texture(d, place.material, place.map), path, 95, 72, &why))
                failed << QFileInfo(path).fileName();
            else
                ++done;
        }
        QApplication::setOverrideCursor(Qt::ArrowCursor);
        if (!failed.isEmpty())
            QMessageBox::warning(this, "Save Textures over the Originals", "These files could not be written:\n\n" + failed.join('\n'));
        else if (done > 0)
            statusBar()->showMessage(QString("Replaced %1.").arg(files.size() == 1 ? names.first() : QString("%1 files").arg(done)), 8000);
        QApplication::restoreOverrideCursor();
    }
}
