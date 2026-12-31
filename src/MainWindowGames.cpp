// Textures, sprite sheets, palettes and tile maps: the commands behind the menus and the Pixel Art panel.
#include "MainWindow.h"

#include "Animation.h"
#include "CanvasView.h"
#include "DocArea.h"
#include "Document.h"
#include "ExportFiles.h"
#include "Layer.h"
#include "PixelArt.h"
#include "SpriteAnim.h"
#include "SpriteSheet.h"
#include "TextureSet.h"
#include "ToolBox.h"
#include "dialogs/GameDialogs.h"
#include "panels/PixelArtPanel.h"
#include "tools/TileTool.h"
#include "SafeFile.h"

#include <QApplication>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QMessageBox>
#include <QSaveFile>
#include <QSpinBox>
#include <QStatusBar>

#include <cmath>

namespace {
struct Wait {
    Wait() { QApplication::setOverrideCursor(Qt::WaitCursor); }
    ~Wait() { QApplication::restoreOverrideCursor(); }
};
} // namespace

void MainWindow::textureSet()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    if (d->width() < 16 || d->height() < 16) {
        statusBar()->showMessage("The picture is too small for a texture.", 6000);
        return;
    }
    // A selection says which part of the photo is the surface.
    const QImage all = d->composite8();
    TextureSetDialog dlg(d->hasSelection() && d->selectionBounds().width() >= 16 && d->selectionBounds().height() >= 16 ? all.copy(d->selectionBounds()) : all, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    if (dlg.wantsFiles()) {
        const QString path = QFileDialog::getSaveFileName(this, "Save Texture Set", QDir(ExportFiles::docDir(d)).filePath(ExportFiles::docBase(d) + ".png"),
                                                          "PNG, one file for each map (*.png)");
        if (path.isEmpty())
            return;
        const Wait wait;
        const QFileInfo info(path);
        int n = 0;
        for (const TextureSet::File& f : TextureSet::files(dlg.result(), dlg.program())) {
            const QString file = info.dir().filePath(info.completeBaseName() + f.suffix + ".png");
            if (!SafeFile::save(f.image, file)) {
                QMessageBox::warning(this, "Texture Set", QFileInfo(file).fileName() + " could not be written.");
                return;
            }
            ++n;
        }
        statusBar()->showMessage(QString("Saved %1 files, named %2_…png").arg(n).arg(info.completeBaseName()), 8000);
        return;
    }
    const Wait wait;
    const TextureSet::Maps m = dlg.result();
    auto* made = new Document(m.color, this);
    made->root()->children[0]->isBackground = false;
    made->root()->children[0]->name = "Color";
    const std::pair<const char*, QImage> maps[] = {{"Ambient Occlusion", m.shade}, {"Metal", m.metal}, {"Roughness", m.rough}, {"Height", m.height}, {"Normal", m.normal}};
    for (const auto& [name, img] : maps) {
        LayerPtr l = Layer::createPixelLayer(name, img.convertToFormat(QImage::Format_ARGB32_Premultiplied));
        l->visible = false;
        made->root()->addChild(l);
    }
    made->setUntitledName(QString("Texture-%1").arg(++m_untitledCounter));
    made->setActiveLayer(made->root()->children[0].get());
    made->refresh();
    made->resetHistory("Texture Set");
    addDocument(made, true);
}

void MainWindow::spriteSheet()
{
    std::vector<SpritePackDialog::Source> sources;
    CanvasView* v = currentView();
    if (v) {
        v->finishTool();
        Document* d = v->document();
        const Wait wait;
        if (const auto frames = Sprites::forSheet(d); !frames.empty())
            sources.push_back({"All animations", frames});
        if (Anim::count(d) > 1) {
            std::vector<SpriteSheet::Sprite> frames;
            int n = 0;
            for (const QImage& img : Anim::renderAll(d))
                frames.push_back({QString("%1_%2").arg(ExportFiles::docBase(d)).arg(++n, 2, 10, QChar('0')), img});
            sources.push_back({"Animation frames", frames});
        }
        std::vector<SpriteSheet::Sprite> layers;
        for (const auto& c : d->root()->children) // bottom to top, like an animation
            if (c->visible && (c->isGroup || !c->isSpecial()))
                layers.push_back({c->name, ExportFiles::renderAlone(d, c.get(), false)});
        sources.push_back({"Layers of this picture", layers});
    }
    SpritePackDialog dlg(sources, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const SpriteSheet::Sheet sheet = dlg.result();
    if (sheet.image.isNull()) {
        QMessageBox::information(this, "Sprite Sheet", "There were no pictures to put on a sheet.");
        return;
    }
    if (!dlg.wantsFile()) {
        auto* made = new Document(sheet.image, this);
        made->setUntitledName(QString("Sprites-%1").arg(++m_untitledCounter));
        addDocument(made, true);
        return;
    }
    const QString base = v ? ExportFiles::docBase(v->document()) + "-sheet.png" : QString("sprites.png");
    QString path = QFileDialog::getSaveFileName(this, "Save Sprite Sheet", v ? QDir(ExportFiles::docDir(v->document())).filePath(base) : base, "PNG (*.png)");
    if (path.isEmpty())
        return;
    if (!path.endsWith(".png", Qt::CaseInsensitive))
        path += ".png";
    bool ok = SafeFile::save(sheet.image, path);
    const QFileInfo info(path);
    QString more;
    if (ok && !dlg.listFormat().isEmpty()) {
        QSaveFile f(info.dir().filePath(info.completeBaseName() + "." + dlg.listFormat()));
        ok = f.open(QIODevice::WriteOnly) && f.write(SpriteSheet::list(sheet, dlg.listFormat(), info.fileName())) > 0 && f.commit();
        more = " and " + QFileInfo(f.fileName()).fileName();
    }
    if (ok)
        statusBar()->showMessage("Saved " + info.fileName() + more, 7000);
    else
        QMessageBox::warning(this, "Sprite Sheet", "The file could not be saved.");
}

void MainWindow::splitSpriteSheet()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    SpriteSplitDialog dlg(d->composite8(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const std::vector<QImage> pictures = dlg.result();
    if (pictures.empty())
        return;
    if (dlg.goal() == SpriteSplitDialog::Files) {
        const QString path = QFileDialog::getSaveFileName(this, "Save Pictures", QDir(ExportFiles::docDir(d)).filePath(ExportFiles::docBase(d) + ".png"), "PNG, numbered (*.png)");
        if (path.isEmpty())
            return;
        const QFileInfo info(path);
        int n = 0;
        for (const QImage& img : pictures)
            if (!SafeFile::save(img, info.dir().filePath(QString("%1_%2.png").arg(info.completeBaseName()).arg(++n, 2, 10, QChar('0'))))) {
                QMessageBox::warning(this, "Split Sprite Sheet", "The files could not be saved in this folder.");
                return;
            }
        statusBar()->showMessage(QString("Saved %1 files").arg(n), 6000);
        return;
    }
    if (dlg.goal() == SpriteSplitDialog::Sprites) {
        Document* made = Sprites::make(dlg.animations(), int(std::lround(1.0 / dlg.frameTime())));
        if (!made)
            return;
        made->setParent(this);
        made->setUntitledName(QString("Sprites-%1").arg(++m_untitledCounter));
        made->resetHistory("Split Sprite Sheet");
        addDocument(made, true);
        showPanel(libraryDock("Sprite Animation"));
        return;
    }
    QSize size;
    for (const QImage& img : pictures)
        size = size.expandedTo(img.size());
    auto* made = new Document(size, this);
    int n = 0;
    for (const QImage& img : pictures) { // standing on the ground, in the middle
        LayerPtr l = Layer::createPixelLayer(QString("Picture %1").arg(++n), img, QPoint((size.width() - img.width()) / 2, size.height() - img.height()));
        made->root()->addChild(l);
    }
    made->setActiveLayer(made->root()->children.back().get());
    made->setUntitledName(QString("Sprites-%1").arg(++m_untitledCounter));
    made->refresh();
    if (dlg.goal() == SpriteSplitDialog::Frames) {
        Anim::framesFromLayers(made);
        std::vector<int> frames;
        for (int i = 0; i < Anim::count(made); ++i)
            frames.push_back(i);
        Anim::setDelay(made, frames, dlg.frameTime());
        Anim::setLoops(made, 0);
        Anim::select(made, 0);
    }
    made->resetHistory("Split Sprite Sheet");
    addDocument(made, true);
    if (dlg.goal() == SpriteSplitDialog::Frames)
        showPanel(m_timelineDock);
}

void MainWindow::pixelCommand(const QString& what)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    if (what.startsWith("turn:")) { // the options of the Tile Map tool
        TileTool::turn(&m_settings, what.back().toLatin1());
        v->viewport()->update();
        return;
    }
    v->finishTool();
    Document* d = v->document();
    PixelArt::Data a = PixelArt::of(d);
    const QString name = what.section(':', 0, 0);
    const int number = what.section(':', 1).toInt();
    auto done = [&](const QString& step) {
        PixelArt::set(d, a);
        d->commit(step);
    };
    if (name == "palette" && number >= 0 && number < int(PixelArt::palettes().size())) {
        a.palette = PixelArt::palettes()[size_t(number)].colors;
        done("Palette");
    } else if (name == "paletteFrom") {
        a.palette = PixelArt::colorsOf(d->composite8(), number);
        done("Palette from Picture");
    } else if (name == "paletteLoad") {
        const QString f = QFileDialog::getOpenFileName(this, "Load Palette", {}, "Palettes and pictures (*.gpl *.pal *.hex *.txt *.aco *.act *.png *.gif *.bmp);;All files (*)");
        QString why;
        std::vector<QRgb> colors;
        if (f.isEmpty())
            return;
        if (!PixelArt::readPalette(f, &colors, &why)) {
            QMessageBox::information(this, "Load Palette", why);
            return;
        }
        a.palette = colors;
        done("Load Palette");
    } else if (name == "paletteSave") {
        QString f = QFileDialog::getSaveFileName(this, "Save Palette", ExportFiles::docBase(d) + ".gpl", "Palette (*.gpl)");
        if (f.isEmpty())
            return;
        if (!f.endsWith(".gpl", Qt::CaseInsensitive))
            f += ".gpl";
        if (!PixelArt::writePalette(f, a.palette))
            QMessageBox::warning(this, "Save Palette", "The file could not be saved.");
    } else if (name == "paletteAdd") {
        const QRgb c = m_settings.foreground.rgb();
        if (std::find(a.palette.begin(), a.palette.end(), c) != a.palette.end()) {
            statusBar()->showMessage("This color is in the palette already.", 4000);
            return;
        }
        a.palette.push_back(c);
        done("Add Palette Color");
    } else if (name == "paletteRemove" && number >= 0 && number < int(a.palette.size())) {
        a.palette.erase(a.palette.begin() + number);
        a.lock = a.lock && !a.palette.empty();
        done("Remove Palette Color");
    } else if (name == "paletteClear") {
        a.palette.clear();
        a.lock = false;
        done("Empty Palette");
    } else if (name == "lock") {
        a.lock = !a.lock;
        done(a.lock ? "Lock Colors" : "Unlock Colors");
        statusBar()->showMessage(a.lock ? "Everything you paint takes the colors of the palette now." : "Every color can be used again.", 6000);
    } else if (name == "hard") {
        a.hard = !a.hard;
        done("Hard Edges");
    } else if (name == "snap") {
        if (a.palette.empty()) {
            statusBar()->showMessage("Choose a palette first.", 5000);
            return;
        }
        Layer* l = ToolUtil::paintableLayer(v, d);
        if (!l)
            return;
        QImage img = l->image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (!PixelArt::snap(img, img.rect(), a.palette, a.hard)) {
            statusBar()->showMessage("This layer has only colors of the palette already.", 5000);
            return;
        }
        l->image = img;
        l->hi = QImage();
        d->commit("Apply Palette");
    } else if (name == "together") {
        a.together = !a.together;
        done(a.together ? "Change All Copies" : "Change One Place");
    } else if (name == "tileSize") {
        QDialog dlg(this);
        dlg.setWindowTitle("Tile Size");
        auto* form = new QFormLayout(&dlg);
        auto* w = new QSpinBox(&dlg);
        auto* h = new QSpinBox(&dlg);
        for (QSpinBox* s : {w, h}) {
            s->setRange(4, 512);
            s->setSuffix(" px");
        }
        w->setValue(a.tile.width());
        h->setValue(a.tile.height());
        form->addRow("Width", w);
        form->addRow("Height", h);
        if (!a.tiles.empty()) {
            auto* note = new QLabel("The tiles of this picture start over. Tile layers become ordinary layers and keep their looks.", &dlg);
            note->setWordWrap(true);
            form->addRow(note);
        }
        auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        form->addRow(box);
        if (dlg.exec() == QDialog::Accepted)
            setTileSize(QSize(w->value(), h->value()));
    } else if (name == "tileMap") {
        d->insertLayer(PixelArt::newMap(d, "Tile Map"));
        d->commit("New Tile Map");
        m_toolBox->selectTool(ToolId::TileMap);
        if (a.tiles.empty())
            statusBar()->showMessage("There are no tiles yet. Paint on the new layer with the Pencil: every square you paint in becomes one.", 9000);
    } else if (name == "tileCut") {
        Layer* l = d->activeLayer();
        if (!l || l->isGroup || l->isSpecial() || l->image.isNull() || PixelArt::isMap(l)) {
            statusBar()->showMessage(PixelArt::isMap(l) ? "This layer is made of tiles already." : "Choose a layer with a picture first.", 5000);
            return;
        }
        if (d->refusesEdit(l))
            return;
        // As the whole canvas, so that the squares start in its corner.
        const QSize canvas((d->width() + a.tile.width() - 1) / a.tile.width() * a.tile.width(), (d->height() + a.tile.height() - 1) / a.tile.height() * a.tile.height());
        const QImage img = l->image.copy(QRect(-l->offset, canvas)).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        const size_t before = a.tiles.size();
        const PixelArt::Map m = PixelArt::cut(img, a, true);
        if (a.tiles.size() > 4096) {
            QMessageBox::information(this, "Tiles from Layer", QString("This would make %1 different tiles, which is too many to work with.\n\n"
                "Tiles are for pictures made of repeating squares. Choose the tile size the picture was made with, or bring it to fewer colors first.").arg(a.tiles.size()));
            return;
        }
        l->image = img;
        l->offset = {};
        l->hi = QImage();
        l->isBackground = false;
        l->text.reset();
        l->shape.reset();
        l->smart.reset();
        PixelArt::setMap(l, m);
        done("Tiles from Layer");
        statusBar()->showMessage(QString("%1 squares became %2 different tiles.").arg(m.cells.size()).arg(a.tiles.size() - before), 7000);
    } else if (name == "tileClean") {
        std::vector<quint32> used(a.tiles.size() + 1, 0);
        std::vector<Layer*> maps;
        std::function<void(Layer*)> walk = [&](Layer* g) {
            for (const auto& c : g->children) {
                if (PixelArt::isMap(c.get())) {
                    maps.push_back(c.get());
                    for (quint32 cell : PixelArt::mapOf(c.get()).cells)
                        if ((cell & PixelArt::Index) < used.size())
                            used[cell & PixelArt::Index] = 1;
                }
                walk(c.get());
            }
        };
        walk(d->root());
        std::vector<QImage> kept;
        for (size_t i = 1; i < used.size(); ++i)
            if (used[i]) {
                kept.push_back(a.tiles[i - 1]);
                used[i] = quint32(kept.size());
            }
        const size_t gone = a.tiles.size() - kept.size();
        if (gone == 0) {
            statusBar()->showMessage("Every tile is used somewhere.", 4000);
            return;
        }
        a.tiles = kept;
        used[0] = 0;
        for (Layer* l : maps) {
            PixelArt::Map m = PixelArt::mapOf(l);
            for (quint32& cell : m.cells)
                cell = (cell & PixelArt::Index) < used.size() && used[cell & PixelArt::Index] ? (cell & ~quint32(PixelArt::Index)) | used[cell & PixelArt::Index] : 0;
            PixelArt::setMap(l, m);
        }
        m_settings.tiles = {1};
        m_settings.tilesWide = 1;
        done("Remove Unused Tiles");
        statusBar()->showMessage(QString("%1 tiles removed").arg(gone), 5000);
    } else if (name == "tileCopy") {
        const quint32 i = m_settings.tiles.empty() ? 0 : m_settings.tiles[0] & PixelArt::Index;
        if (i == 0 || i > a.tiles.size())
            return;
        a.tiles.push_back(a.tiles[i - 1].copy());
        m_settings.tiles = {quint32(a.tiles.size())};
        m_settings.tilesWide = 1;
        done("Copy Tile");
    } else if (name == "tileExport") {
        QString kind;
        QString path = QFileDialog::getSaveFileName(this, "Export Tile Map", QDir(ExportFiles::docDir(d)).filePath(ExportFiles::docBase(d) + ".tmx"),
                                                    "Tiled map (*.tmx);;Tiled JSON (*.json);;Numbers (*.csv)", &kind);
        if (path.isEmpty())
            return;
        if (QFileInfo(path).suffix().isEmpty())
            path += kind.contains("json") ? ".json" : kind.contains("csv") ? ".csv" : ".tmx";
        QString why;
        const QStringList files = PixelArt::exportMap(d, path, &why);
        if (files.isEmpty()) {
            QMessageBox::information(this, "Export Tile Map", why);
            return;
        }
        QStringList names;
        for (const QString& f : files)
            names << QFileInfo(f).fileName();
        statusBar()->showMessage("Saved " + names.join(", "), 8000);
    }
    m_pixelPanel->refresh();
}

void MainWindow::setTileSize(const QSize& size)
{
    Document* d = currentView()->document();
    PixelArt::Data a = PixelArt::of(d);
    if (a.tile == size)
        return;
    a.tile = size;
    a.tiles.clear();
    std::function<void(Layer*)> walk = [&](Layer* g) {
        for (const auto& c : g->children) {
            if (PixelArt::isMap(c.get()))
                c->recipe.reset();
            walk(c.get());
        }
    };
    walk(d->root());
    m_settings.tiles = {1};
    m_settings.tilesWide = 1;
    PixelArt::set(d, a);
    d->commit("Tile Size");
}
