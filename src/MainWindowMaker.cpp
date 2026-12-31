// Photo helpers, print and share, textures and pixel art, and the drawing tools that came with them: the commands behind
// their menu entries. The windows live in dialogs/, the work itself in modules of their own (see CLAUDE.md, "Makers").
#include "MainWindow.h"
#include "ToolBox.h"

#include "CanvasView.h"
#include "Compositor.h"
#include "ContentAware.h"
#include "DocArea.h"
#include "Document.h"
#include "ExportFiles.h"
#include "Channels.h"
#include "ColorProfiles.h"
#include "Layer.h"
#include "Lessons.h"
#include "Pages.h"
#include "PhotoInfo.h"
#include "PhotoRepair.h"
#include "Portrait.h"
#include "Watermark.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "ai/AiEdit.h"
#include "ai/AiMake.h"
#include "dialogs/CraftDialog.h"
#include "dialogs/GrabDialogs.h"
#include "dialogs/HidePrivateDialog.h"
#include "dialogs/GroupShotDialog.h"
#include "dialogs/LithophaneDialog.h"
#include "dialogs/PhoneHdrDialog.h"
#include "dialogs/PaperModelDialog.h"
#include "model/ModelDoc.h"
#include "dialogs/MockupDialog.h"
#include "dialogs/PhotoHelpers.h"
#include "dialogs/PhotoSortDialog.h"
#include "dialogs/ShareDialogs.h"
#include "dialogs/StickerDialog.h"

#include <QApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QSettings>
#include <QMessageBox>
#include <QPainter>
#include <QStatusBar>

namespace {

// A new layer above everything else, as one history step. A selection becomes its mask.
Layer* putOnTop(Document* d, const QImage& img, QPoint at, const QString& name, const QString& step, bool selection = true)
{
    LayerPtr l = Layer::createPixelLayer(name, img, at);
    if (selection && d->hasSelection()) {
        l->mask.image = d->selection().convertToFormat(QImage::Format_Grayscale8);
        l->mask.defaultColor = 0;
    }
    d->root()->addChild(l);
    d->setActiveLayer(l.get());
    d->setMaskEditing(false);
    d->commit(step);
    return l.get();
}

} // namespace

void MainWindow::makerCommand(const QString& what)
{
    if (what == "sort") {
        sortShoot();
        return;
    }
    if (what == "collage") {
        collage();
        return;
    }
    if (what == "stickers") {
        stickers();
        return;
    }
    if (what == "printLayout") {
        printLayout();
        return;
    }
    if (what == "screenshot" || what == "webcam" || what == "scanner") {
        grabPicture(what);
        return;
    }
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();

    if (what == "qr") {
        makeQr(nullptr);
    } else if (what == "craft") {
        craftPattern();
    } else if (what == "mockup") {
        const Layer* l = d->activeLayer();
        const bool several = d->root()->children.size() > 1 && l && l != d->root() && !l->isSpecial();
        MockupDialog dlg(d->composite8(), several ? ExportFiles::trimmed(ExportFiles::renderAlone(d, l, true)) : QImage(), this);
        if (dlg.exec() != QDialog::Accepted)
            return;
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const Mockup::Result r = dlg.result();
        auto* made = new Document(r.object, this);
        made->root()->addChild(Layer::createPixelLayer("Design", r.design));
        made->setUntitledName(QString("%1-%2").arg(dlg.kindName()).arg(++m_untitledCounter));
        made->refresh();
        addDocument(made, true);
        QApplication::restoreOverrideCursor();
    } else if (what == "lithophane") {
        LithophaneDialog dlg(d->composite8(), ExportFiles::docDir(d), ExportFiles::safeName(ExportFiles::docBase(d)), this);
        if (dlg.exec() == QDialog::Accepted)
            statusBar()->showMessage(QString("Saved %1. Open it in the program of your 3D printer.").arg(QDir::toNativeSeparators(dlg.savedTo())), 10000);
    } else if (what == "phoneHdr") {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const UltraHdr::Photo photo = UltraHdr::of(*d);
        QApplication::restoreOverrideCursor();
        PhoneHdrDialog dlg(photo, d->root()->psdKeep ? d->root()->psdKeep->resources : std::vector<PsdKeep::Resource>(), d->dpi(), ExportFiles::docDir(d),
                           ExportFiles::safeName(ExportFiles::docBase(d)), this);
        if (dlg.exec() == QDialog::Accepted)
            statusBar()->showMessage(QString("Saved %1. It glows on phones and screens with HDR.").arg(QDir::toNativeSeparators(dlg.savedTo())), 10000);
    } else if (what == "portrait") {
        const QImage pic = d->composite8();
        std::vector<Portrait::Marks> faces;
        if (AiClient::hasTask(AiCatalog::kFaces)) {
            QString why;
            const auto found = AiMake::findFaces(pic, AiMake::withProgress(this, "Looking for faces"), &why, true);
            if (why == "Cancelled.")
                return;
            for (const AiMake::Face& f : found)
                faces.push_back(f.mesh.empty() ? Portrait::fromPoints(f.points) : Portrait::fromMesh(f.mesh, f.points));
            if (found.isEmpty())
                statusBar()->showMessage("No face was found by itself. Mark one by hand.", 8000);
        }
        PortraitDialog dlg(pic, faces, this);
        if (dlg.exec() != QDialog::Accepted)
            return;
        QApplication::setOverrideCursor(Qt::WaitCursor);
        QRect r;
        const QImage img = dlg.result(&r);
        QApplication::restoreOverrideCursor();
        if (img.isNull())
            statusBar()->showMessage("Nothing had to be changed.", 5000);
        else
            putOnTop(d, img, r.topLeft(), "Portrait Touch-Up", "Portrait Touch-Up");
    } else if (what == "hide") {
        HidePrivateDialog dlg(d->composite8(), this);
        if (dlg.exec() != QDialog::Accepted) {
            if (dlg.wantsWords())
                wantsAiPack(AiCatalog::kRead, "Hide Private Things", "Words in photos");
            return;
        }
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const Privacy::Cover c = dlg.result();
        QApplication::restoreOverrideCursor();
        if (c.image.isNull())
            return;
        // Cameras put small copies of the photo into its notes: those would still show everything.
        if (const auto& keep = d->root()->psdKeep) {
            auto now = std::make_shared<PsdKeep>(*keep);
            now->resources = PhotoInfo::withoutPreviews(keep->resources);
            d->root()->psdKeep = now;
        }
        putOnTop(d, c.image, c.rect.topLeft(), "Hidden", "Hide Private Things", false);
        statusBar()->showMessage("Share a JPEG or PNG of it: in a PSD file, the photo below the layer can still be seen.", 10000);
    } else if (what == "fog") {
        const Layer* l = d->activeLayer();
        FogDialog dlg(d->composite8(), [&](const QString& source, QWidget* parent, QString* why) { return lensDepth(d, l, source, parent, why); },
                      AiClient::hasTask(AiCatalog::kDepth), this);
        if (dlg.exec() != QDialog::Accepted)
            return;
        QApplication::setOverrideCursor(Qt::WaitCursor);
        const QImage img = dlg.result();
        QApplication::restoreOverrideCursor();
        putOnTop(d, img, {}, "Fog", "Fog with Depth");
    } else if (what == "repair") {
        repairPhoto();
    }
}

void MainWindow::repairPhoto()
{
    Document* d = currentView()->document();
    const QImage pic = d->composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    RepairDialog dlg(pic, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QString why;
    const QImage img = repaired(pic, dlg.damage(), dlg.unfade(), &why);
    if (img.isNull()) {
        if (!why.isEmpty() && why != "Cancelled.")
            QMessageBox::information(this, "Repair Old Photo", why);
        return;
    }
    putOnTop(d, img, {}, "Repaired", "Repair Old Photo");
}

// The picture with its damage filled; without changed colors only the filled places have pixels.
QImage MainWindow::repaired(const QImage& pic, const QImage& damage, int unfade, QString* why)
{
    QImage wide, img = pic;
    if (!damage.isNull()) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        img = PhotoRepair::fillNarrow(pic, damage, PhotoRepair::narrowReach(pic.size()), &wide);
        QApplication::restoreOverrideCursor();
        bool any = false;
        for (int y = 0; y < wide.height() && !any; ++y)
            any = std::any_of(wide.constScanLine(y), wide.constScanLine(y) + wide.width(), [](uchar v) { return v > 0; });
        if (any) {
            const AiEdit::Patch p = AiEdit::removalPatch(img, wide, this, why);
            if (p.image.isNull())
                return {};
            QPainter painter(&img);
            painter.drawImage(p.rect, p.image);
        }
    }
    if (unfade > 0)
        return PhotoRepair::unfade(img, unfade, damage);
    QImage out(img.size(), QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    bool any = false;
    for (int y = 0; y < img.height(); ++y) {
        const QRgb *a = reinterpret_cast<const QRgb*>(pic.constScanLine(y)), *b = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < img.width(); ++x)
            if (a[x] != b[x]) {
                o[x] = b[x];
                any = true;
            }
    }
    if (!any)
        *why = "No damage is marked. Raise Sensitivity, or paint over the damage.";
    return any ? out : QImage();
}

void MainWindow::sortShoot(const QStringList& files)
{
    PhotoSortDialog dlg(this);
    if (!files.isEmpty())
        dlg.setPhotos(files);
    if (dlg.exec() == QDialog::Accepted && dlg.wantsOpen())
        openFiles(dlg.chosen(1));
}

namespace {

// The faces of a group photo. In a large group they are small: then the photo is looked at in four parts too.
std::vector<GroupShot::Face> groupFaces(const QImage& photo, AiMake::Quiet& quiet, QString* why)
{
    QList<AiMake::Face> all;
    auto look = [&](const QRect& part) {
        const double k = std::min(1.0, 3000.0 / std::max(part.width(), part.height()));
        const QImage img = k < 1 ? photo.copy(part).scaled(part.size() * k, Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : photo.copy(part);
        const double back = double(part.width()) / img.width();
        for (AiMake::Face f : AiMake::findFaces(img, quiet.runner(), why, true)) {
            auto place = [&](const QPointF& p) { return p * back + QPointF(part.topLeft()); };
            f.box = QRectF(place(f.box.topLeft()), f.box.size() * back);
            for (QPointF& p : f.points)
                p = place(p);
            for (QPointF& p : f.mesh)
                p = place(p);
            // Cut through by the edge of the part: another part has all of it.
            if (part != photo.rect() && !QRectF(part).adjusted(3, 3, -3, -3).contains(f.box))
                continue;
            if (std::none_of(all.begin(), all.end(), [&](const AiMake::Face& o) { return o.box.contains(f.box.center()) || f.box.contains(o.box.center()); }))
                all << f;
        }
    };
    look(photo.rect());
    double large = 0;
    for (const AiMake::Face& f : all)
        large = std::max(large, f.box.height());
    if (large < std::max(photo.width(), photo.height()) * 0.06) {
        const int w = photo.width() * 3 / 5, h = photo.height() * 3 / 5;
        for (const QPoint& at : {QPoint(0, 0), QPoint(photo.width() - w, 0), QPoint(0, photo.height() - h), QPoint(photo.width() - w, photo.height() - h)})
            look(QRect(at, QSize(w, h)));
    }
    std::vector<GroupShot::Face> faces;
    for (const AiMake::Face& f : all)
        if (f.box.height() > large * 0.3) // (people far behind the group don't count)
            faces.push_back(GroupShot::faceOf(f.box, f.points, f.mesh));
    return faces;
}

} // namespace

void MainWindow::groupPhoto(QStringList files)
{
    if (files.isEmpty()) {
        QSettings st;
        files = QFileDialog::getOpenFileNames(this, "Best Faces: choose several shots of the same people", st.value("lastDir").toString(),
                                              "Images (*.jpg *.jpeg *.png *.heic *.avif *.webp *.tif *.tiff *.psd *.psb *.bmp *.jxl "
                                              "*.cr2 *.cr3 *.nef *.arw *.dng *.orf *.rw2 *.raf *.pef);;All files (*)");
        if (files.isEmpty())
            return;
        st.setValue("lastDir", QFileInfo(files.first()).absolutePath());
    }
    if (files.size() < 2) {
        QMessageBox::information(this, "Best Faces for Group Photo", "Choose two or more photos of the same people: hold Ctrl and click them one after the other.");
        return;
    }
    // The photos keep their color profile when all have the same one.
    struct Notes {
        QByteArray icc;
        std::shared_ptr<const PsdKeep> keep; // camera notes and author
        double dpi = 72;
    };
    QHash<QString, Notes> notes;
    QByteArray icc;
    const auto load = [&](const QString& path, QString* why) {
        GroupShotDialog::Photo p{path, QFileInfo(path).completeBaseName(), {}};
        const std::unique_ptr<Document> d(Document::load(path, why, nullptr));
        if (!d)
            return p;
        p.image = d->composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        Notes n{Channels::setup(d.get()).icc, d->root()->psdKeep, d->dpi()};
        if (notes.isEmpty())
            icc = n.icc;
        else if (n.icc != icc)
            if (const auto t = ColorProfiles::transform(n.icc, icc, ColorProfiles::RelativeColorimetric, true))
                ColorProfiles::convertImage(p.image, *t);
        notes.insert(path, n);
        return p;
    };
    const bool ai = AiClient::hasTask(AiCatalog::kFaces);
    AiMake::Quiet quiet;
    const auto find = [&](const GroupShotDialog::Photo& p, QString* why) {
        std::vector<GroupShot::Face> drawn = Lessons::practiceFaces(p.path);
        return !drawn.empty() ? drawn : ai ? groupFaces(p.image, quiet, why) : std::vector<GroupShot::Face>();
    };
    GroupShotDialog dlg(load, find, this);
    if (!dlg.addPhotos(files) || dlg.exec() != QDialog::Accepted)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const GroupShotDialog::Photo& main = dlg.photos()[size_t(dlg.mainPhoto())];
    // (a photo without see-through parts becomes a Background)
    bool opaque = true;
    for (int y = 0; y < main.image.height() && opaque; ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(main.image.constScanLine(y));
        opaque = std::all_of(row, row + main.image.width(), [](QRgb c) { return qAlpha(c) == 255; });
    }
    auto* d = new Document(opaque ? main.image.convertToFormat(QImage::Format_RGB32) : main.image, this);
    ColorSetup colors = Channels::setup(d);
    colors.icc = icc;
    Channels::setSetup(d, colors);
    d->root()->psdKeep = notes.value(main.path).keep;
    d->setDpi(notes.value(main.path).dpi);
    for (const GroupShotDialog::Part& p : dlg.parts()) {
        LayerPtr l = Layer::createPixelLayer(p.name, p.swap.image, p.swap.at);
        l->mask.image = p.swap.mask;
        l->mask.offset = p.swap.at;
        l->mask.defaultColor = 0;
        d->root()->addChild(l);
        d->setActiveLayer(l.get());
    }
    d->setUntitledName(QString("Group Photo-%1").arg(++m_untitledCounter));
    d->refresh();
    addDocument(d, true);
    d->commit("Best Faces");
    QApplication::restoreOverrideCursor();
}

// A layer that one of our windows made: new, or `old` with new contents where it is now.
Layer* MainWindow::placeRecipe(Layer* old, const QImage& img, QPoint at, const QJsonObject& recipe, const QString& name, const QString& step)
{
    Document* d = currentView()->document();
    Layer* l = old;
    if (old) {
        l->image = img;
        l->offset = at;
        l->hi = QImage();
    } else {
        l = d->insertLayer(Layer::createPixelLayer(name, img, at));
    }
    l->recipe = std::make_shared<const QJsonObject>(recipe);
    d->setMaskEditing(false);
    d->commit(step);
    return l;
}

bool MainWindow::editRecipe(Layer* l)
{
    CanvasView* v = currentView();
    if (!v || !l || !l->recipe || v->document()->refusesEdit(l))
        return false;
    v->finishTool();
    const QString kind = l->recipe->value("kind").toString();
    if (kind == "qr")
        makeQr(l);
    else if (kind == "pose")
        poseFigure(l);
    else if (kind == "mesh")
        m_toolBox->selectTool(ToolId::GradientMesh);
    else if (kind == "sprite")
        spriteCommand("panel");
    else if (kind == "balloon")
        m_toolBox->selectTool(ToolId::Balloon);
    else
        return kind.startsWith("material3d") && editMaterialLayer(l);
    return true;
}

// ------------------------------------------------------------------ print and share

bool MainWindow::watermarkDialog()
{
    CanvasView* v = currentView();
    WatermarkDialog dlg(v ? v->document()->composite8() : QImage(), v != nullptr, this);
    if (dlg.exec() != QDialog::Accepted)
        return false;
    QJsonObject s = dlg.values();
    if (dlg.wantsLayer() && v) {
        // Only this picture: exports stay as they were.
        v->finishTool();
        s["auto"] = Watermark::onExports();
        Watermark::setSettings(s);
        Document* d = v->document();
        const QImage all = Watermark::alone(d->size(), s);
        const QRect r = ExportFiles::visibleRect(all);
        if (!r.isEmpty())
            putOnTop(d, all.copy(r), r.topLeft(), "Watermark", "Watermark", false);
        return true;
    }
    Watermark::setSettings(s);
    statusBar()->showMessage(Watermark::onExports() ? "Every exported picture gets this watermark now." : "The watermark is saved. Export As has a box to switch it on.", 7000);
    return true;
}

void MainWindow::makeQr(Layer* old)
{
    QrDialog dlg(old ? *old->recipe : QJsonObject(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    Document* d = currentView()->document();
    int px = std::max(120, std::min(d->width(), d->height()) / 3);
    QPoint at((d->width() - px) / 2, (d->height() - px) / 2);
    if (old) {
        px = std::max(8, std::min(old->image.width(), old->image.height()));
        at = old->offset;
    }
    const QImage img = dlg.picture(px);
    if (img.isNull())
        return;
    QJsonObject recipe = dlg.values();
    const int content = recipe.value("kind").toInt();
    recipe["qrKind"] = content;
    recipe["kind"] = "qr";
    placeRecipe(old, img, at, recipe, "QR Code", "QR Code");
}

void MainWindow::collage()
{
    CollageDialog dlg(this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    Document* d = Document::createBlank(dlg.pixels().width(), dlg.pixels().height(), QColor(dlg.text("paper")), 300, QString("Collage-%1").arg(++m_untitledCounter), this);
    for (const CollageDialog::Piece& p : dlg.pieces()) {
        LayerPtr l = Layer::createPixelLayer(p.name, p.image, p.at.toPoint());
        if (!p.mask.isNull()) {
            l->mask.image = p.mask;
            l->mask.offset = p.maskAt;
            l->mask.defaultColor = 0;
        }
        d->root()->addChild(l);
    }
    d->setActiveLayer(d->root()->children.back().get());
    d->refresh();
    d->resetHistory("Collage");
    addDocument(d, true);
    QApplication::restoreOverrideCursor();
}

// A layer with this picture, without the empty space around it; null = there is nothing in it.
static LayerPtr trimmedLayer(const QString& name, const QImage& img)
{
    const QRect r = ExportFiles::visibleRect(img);
    return r.isEmpty() ? nullptr : Layer::createPixelLayer(name, img.copy(r), r.topLeft());
}

// Paint by number, coloring page or cross-stitch chart: a new document, its pages made of layers.
void MainWindow::craftPattern()
{
    Document* from = currentView()->document();
    QImage pic = from->composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (from->hasSelection()) {
        const QImage sel = from->selection().convertToFormat(QImage::Format_Grayscale8);
        for (int y = 0; y < std::min(pic.height(), sel.height()); ++y) {
            QRgb* l = reinterpret_cast<QRgb*>(pic.scanLine(y));
            const uchar* m = sel.constScanLine(y);
            for (int x = 0; x < std::min(pic.width(), sel.width()); ++x)
                l[x] = m[x] == 255 ? l[x] : m[x] == 0 ? 0 : qRgba(qRed(l[x]) * m[x] / 255, qGreen(l[x]) * m[x] / 255, qBlue(l[x]) * m[x] / 255, qAlpha(l[x]) * m[x] / 255);
        }
    }
    const QRect shown = ExportFiles::visibleRect(pic);
    if (shown.isEmpty()) {
        statusBar()->showMessage("There is nothing in this picture to make a pattern from.", 5000);
        return;
    }
    CraftDialog dlg(pic.copy(shown), ExportFiles::docBase(from), ExportFiles::docDir(from), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    if (const Craft::PatternPtr p = dlg.pattern())
        placePattern(*p, dlg.kindName());
    QApplication::restoreOverrideCursor();
    if (dlg.wantsPrint())
        printDocument(false);
}

void MainWindow::placePattern(const Craft::Pattern& p, const QString& name)
{
    placePages(p.paper, p.pages, name, [&p](int page, double dpi) {
        std::vector<LayerPtr> out;
        for (const Craft::Pattern::Layer& part : p.layers(page))
            if (LayerPtr l = trimmedLayer(part.name, p.render(page, dpi, part.part))) {
                l->visible = part.visible;
                out.push_back(l);
            }
        return out;
    });
}

// Pages to print, as a new document. `layers`: what lies on a page above the white paper, bottom to top.
void MainWindow::placePages(const QSizeF& paper, int pages, const QString& name, const std::function<std::vector<LayerPtr>(int page, double dpi)>& layers)
{
    const double dpi = pages > 8 ? 200 : 300;
    std::vector<std::unique_ptr<Document>> docs;
    for (int i = 0; i < pages; ++i) {
        const QSize px(int(std::lround(paper.width() * dpi / 25.4)), int(std::lround(paper.height() * dpi / 25.4)));
        std::unique_ptr<Document> d(Document::createBlank(px.width(), px.height(), Qt::white, dpi, QString("%1-%2").arg(name).arg(m_untitledCounter + 1)));
        for (const LayerPtr& l : layers(i, dpi))
            d->root()->addChild(l);
        d->setActiveLayer(d->root()->children.back().get());
        d->refresh();
        d->resetHistory(name);
        docs.push_back(std::move(d));
    }
    ++m_untitledCounter;
    Document* first = docs.front().release();
    first->setParent(this);
    if (docs.size() > 1) {
        std::vector<Document*> more;
        for (size_t i = 1; i < docs.size(); ++i)
            more.push_back(docs[i].get());
        Pages::insert(first, 1, more, name);
        first->showPage(Pages::idAt(first, 0));
        first->resetHistory(name);
    }
    first->setModified(true);
    addDocument(first, true);
    if (pages > 1)
        statusBar()->showMessage(QString("%1 pages. Window > Pages shows them all.").arg(pages), 8000);
}

// 3D > Paper Model: the model of the document in front, with its paint.
void MainWindow::paperModel()
{
    Document* from = currentView()->document();
    const ModelPtr model = from->model();
    PaperModel::SourcePtr source;
    {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        std::vector<QImage> colors;
        for (int i = 0; i < model->materials.size(); ++i)
            colors.push_back(ModelDoc::texture(from, i, Model3d::Color));
        source = std::make_shared<PaperModel::Source>(model, colors);
        QApplication::restoreOverrideCursor();
    }
    PaperModelDialog dlg(source, ExportFiles::safeName(ExportFiles::docBase(from)), ExportFiles::docDir(from), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const PaperModel::PlanPtr p = dlg.plan();
    if (!p)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    placePages(p->paper, p->pages, "Paper Model", [&p](int page, double dpi) {
        std::vector<LayerPtr> out;
        for (const auto& [part, name] : std::vector<std::pair<int, QString>>{{PaperModel::Plan::Colors, "Paint"}, {PaperModel::Plan::Folds, "Fold Lines"},
                                                                             {PaperModel::Plan::Lines, p->isGuide(page) ? "How It Goes Together" : "Cut Lines"}, {PaperModel::Plan::Marks, "Numbers"}})
            if (LayerPtr l = trimmedLayer(name, p->render(page, dpi, part)))
                out.push_back(l);
        return out;
    });
    QApplication::restoreOverrideCursor();
    if (dlg.wantsPrint())
        printDocument(false);
}

void MainWindow::stickers()
{
    CanvasView* v = currentView();
    if (v)
        v->finishTool();
    Document* open = v ? v->document() : nullptr;
    StickerDialog::Layers layers;
    if (open && open->root()->children.size() > 1)
        layers = [open] {
            std::vector<StickerDialog::Picture> out;
            const size_t n = open->root()->children.size();
            for (size_t i = 0; i < n; ++i) {
                const Layer* l = open->root()->children[i].get();
                if (!l->visible || l->isBackground || l->isSpecial() || l->clipped)
                    continue;
                // This layer alone, with what is clipped to it.
                const LayerPtr tree = open->root()->shallowClone();
                bool mine = false;
                for (size_t k = 0; k < n; ++k) {
                    Layer* c = tree->children[k].get();
                    mine = k == i || (mine && c->clipped);
                    c->visible = c->visible && mine;
                }
                const QImage img = Compositor::render(*tree, open->size()).convertToFormat(QImage::Format_ARGB32_Premultiplied);
                bool gaps = false; // something see-through in it? What fills the whole picture is a background
                for (int y = 0; y < img.height() && !gaps; y += 2)
                    for (int x = 0; x < img.width() && !gaps; x += 2)
                        gaps = qAlpha(img.pixel(x, y)) < 128;
                if (gaps && !ExportFiles::visibleRect(img).isEmpty())
                    out.push_back({l->name, img});
            }
            return out;
        };
    StickerDialog::Subject subject;
    if (AiClient::hasTask(AiCatalog::kSubject))
        subject = [](const QImage& img, QWidget* parent, QString* why) { return AiEdit::subjectMask(img, parent, why); };
    StickerDialog dlg(layers, subject, this);
    if (open)
        dlg.addPicture(open->composite8(), open->displayName());
    if (dlg.exec() != QDialog::Accepted)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    ++m_untitledCounter;
    int n = 0;
    for (const StickerDialog::SheetOut& s : dlg.sheets()) {
        const QString name = QString("Stickers-%1%2").arg(m_untitledCounter).arg(dlg.sheetCount() > 1 ? QString(", sheet %1").arg(++n) : QString());
        Document* d = Document::createBlank(s.size.width(), s.size.height(), Qt::white, StickerDialog::kDpi, name, this);
        d->root()->children.front()->name = "Paper";
        if (s.stickers.size() <= 40)
            for (const StickerDialog::Placed& p : s.stickers)
                d->root()->addChild(Layer::createPixelLayer(p.name, p.image, p.at));
        else // a layer for each would be more than anyone wants to scroll through
            d->root()->addChild(Layer::createPixelLayer("Stickers", s.flat()));
        ShapeData lines;
        lines.fillEnabled = false;
        lines.stroke.enabled = true;
        lines.stroke.color = dlg.printsLines() ? QColor(150, 150, 150) : QColor(230, 0, 126);
        lines.stroke.width = 2;
        for (const VectorPath& p : s.lines)
            lines.path.subs.insert(lines.path.subs.end(), p.subs.begin(), p.subs.end());
        for (SubPath& sub : lines.path.subs)
            sub.op = 0;
        auto l = Layer::createPixelLayer("Cut Lines", QImage());
        Shapes::render(l.get(), lines, s.size);
        l->visible = dlg.printsLines(); // a machine cuts them, nobody wants them in print
        d->root()->addChild(l);
        d->setActiveLayer(d->root()->children[1].get());
        d->refresh();
        d->resetHistory("Sticker Maker");
        addDocument(d, true);
    }
    QApplication::restoreOverrideCursor();
}

void MainWindow::printLayout()
{
    PrintLayoutDialog dlg([this](const QImage& img) -> QRectF {
        if (!AiClient::hasTask(AiCatalog::kFaces))
            return {};
        QString why;
        AiMake::Quiet quiet;
        const auto faces = AiMake::findFaces(img, quiet.runner(), &why, true);
        QRectF best;
        for (const AiMake::Face& f : faces) {
            const Portrait::Marks m = f.mesh.empty() ? Portrait::fromPoints(f.points) : Portrait::fromMesh(f.mesh, f.points);
            QRectF r = m.oval.boundingRect();
            r.setTop(r.top() - r.height() * 0.22); // the hair
            if (r.width() > best.width())
                best = r;
        }
        return best.isEmpty() ? QRectF() : QRectF(best.x() / img.width(), best.y() / img.height(), best.width() / img.width(), best.height() / img.height());
    }, this);
    if (CanvasView* v = currentView())
        dlg.addPicture(v->document()->composite8(), v->document()->displayName());
    if (dlg.exec() != QDialog::Accepted)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    int n = 0;
    ++m_untitledCounter;
    CanvasView* first = nullptr;
    for (const QImage& s : dlg.sheets()) {
        auto* d = new Document(s, this);
        d->setDpi(dlg.dpi());
        d->setUntitledName(QString("Prints-%1%2").arg(m_untitledCounter).arg(dlg.sheetCount() > 1 ? QString(", sheet %1").arg(++n) : QString()));
        addDocument(d, true);
        if (!first)
            first = currentView();
    }
    QApplication::restoreOverrideCursor();
    if (dlg.wantsPrint() && first) {
        m_tabs->setCurrentWidget(first);
        printDocument(false);
    }
}

void MainWindow::grabPicture(const QString& from)
{
    QImage img;
    bool layer = false;
    QString name;
    if (from == "screenshot") {
        ScreenshotDialog dlg(this);
        if (dlg.exec() != QDialog::Accepted)
            return;
        img = dlg.take(this);
        layer = dlg.asLayer();
        name = "Screenshot";
    } else if (from == "webcam") {
        WebcamDialog dlg(currentView() != nullptr, this);
        if (dlg.exec() != QDialog::Accepted)
            return;
        img = dlg.photo();
        layer = dlg.asLayer();
        name = "Webcam Photo";
    } else {
#ifdef Q_OS_WIN
        QString why;
        img = Grab::scan(this, &why);
        if (img.isNull() && !why.isEmpty())
            QMessageBox::information(this, "Scanner", why);
#else
        QMessageBox::information(this, "Scanner", "Scanners work on Windows only.");
#endif
        name = "Scan";
    }
    if (img.isNull())
        return;
    CanvasView* v = currentView();
    if (layer && v) {
        v->finishTool();
        Document* d = v->document();
        d->insertLayer(Layer::createPixelLayer(name, img, QPoint((d->width() - img.width()) / 2, (d->height() - img.height()) / 2)));
        d->commit(name);
        return;
    }
    auto* d = new Document(img, this);
    if (from == "scanner" && img.dotsPerMeterX() > 1000)
        d->setDpi(img.dotsPerMeterX() * 0.0254);
    d->setUntitledName(QString("%1-%2").arg(name).arg(++m_untitledCounter));
    addDocument(d, true);
}
