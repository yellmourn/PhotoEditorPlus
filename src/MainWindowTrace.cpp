// Layer > Image Trace, and File > Export > Save as SVG.
#include "MainWindow.h"

#include "Actions.h"
#include "CanvasView.h"
#include "Document.h"
#include "ExportFiles.h"
#include "ImageAssets.h"
#include "ImageTrace.h"
#include "Layer.h"
#include "VectorPath.h"
#include "dialogs/ImageTraceDialog.h"
#include "tools/PathTools.h"

#include <QApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QStatusBar>

namespace {

// What gets traced: the layer as it looks, only its selected part when there is a selection. `at` = where it sits.
QImage pictureOf(Document* d, Layer* l, QPoint* at)
{
    const QRect page(QPoint(0, 0), d->size());
    const bool plain = !l->isGroup && !l->isSpecial() && !l->text && !l->shape && !l->smart && !l->style && l->mask.isNull() && !l->vmask &&
                       !l->liveMask && !l->clipped;
    QImage img;
    if (plain && page.contains(l->bounds())) {
        img = l->image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        *at = l->offset;
    } else {
        // (An adjustment has nothing of its own to trace: then everything that shows.)
        img = (l->isAdjustment() ? d->composite8() : ExportFiles::renderAlone(d, l, true)).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        *at = QPoint(0, 0);
        const QRect r = ExportFiles::visibleRect(img);
        if (!r.isEmpty() && r != img.rect()) {
            img = img.copy(r);
            *at = r.topLeft();
        }
    }
    if (img.isNull() || !d->hasSelection())
        return img;
    const QRect r = d->selectionBounds() & QRect(*at, img.size());
    if (r.isEmpty())
        return {};
    img = img.copy(r.translated(-*at));
    *at = r.topLeft();
    const QImage& sel = d->selection();
    for (int y = 0; y < img.height(); ++y) {
        QRgb* p = reinterpret_cast<QRgb*>(img.scanLine(y));
        const uchar* m = sel.constScanLine(y + r.top()) + r.left();
        for (int x = 0; x < img.width(); ++x) {
            const int k = m[x];
            if (k < 255)
                p[x] = qRgba(qRed(p[x]) * k / 255, qGreen(p[x]) * k / 255, qBlue(p[x]) * k / 255, qAlpha(p[x]) * k / 255);
        }
    }
    return img;
}

} // namespace

void MainWindow::imageTrace()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    Layer* l = d->activeLayer();
    if (!l || l == d->root()) {
        statusBar()->showMessage("Select the layer to trace first.", 4000);
        return;
    }
    QPoint at;
    const QImage pic = pictureOf(d, l, &at);
    if (pic.isNull() || ExportFiles::visibleRect(pic).isEmpty()) {
        statusBar()->showMessage(d->hasSelection() ? "There is nothing of this layer inside the selection." : "This layer is empty, so there is nothing to trace.", 5000);
        return;
    }
    ImageTrace::Result r;
    int output;
    bool hide;
    QJsonObject rec;
    if (ActionManager::get().takePlayback(&rec)) {
        output = std::clamp(rec.value("output").toInt(), 0, 2);
        hide = rec.value("hide").toBool(true);
        r = ImageTrace::trace(pic, ImageTrace::Options::fromJson(rec.value("options").toObject()));
        if (r.isEmpty()) {
            statusBar()->showMessage("Image Trace found nothing with these settings.", 5000);
            return;
        }
    } else {
        ImageTraceDialog dlg(pic, QDir(ExportFiles::docDir(d)).filePath(ExportFiles::docBase(d) + ".svg"), this);
        if (dlg.exec() != QDialog::Accepted)
            return;
        r = dlg.result();
        output = dlg.output();
        hide = dlg.hideOriginal();
        ActionManager::get().setPendingParams({{"options", dlg.options().toJson()}, {"output", output}, {"hide", hide}});
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    placeTrace(d, l, r, at, output, hide);
    QApplication::restoreOverrideCursor();
}

void MainWindow::placeTrace(Document* d, Layer* l, const ImageTrace::Result& r, const QPoint& at, int output, bool hide)
{
    if (output == ImageTraceDialog::OnePath) {
        VectorPath all;
        for (const ImageTrace::Shape& s : r.shapes)
            all.subs.insert(all.subs.end(), s.path.subs.begin(), s.path.subs.end());
        all.translate(at);
        PathList pl = PathEdit::paths(d);
        pl.paths.push_back({"Image Trace", all});
        pl.selected = int(pl.paths.size()) - 1;
        PathEdit::setPaths(d, pl);
        d->commit("Image Trace");
        statusBar()->showMessage("The outlines are now a path in the Paths panel.", 5000);
        return;
    }
    LayerPtr group = Layer::createGroup(d->nextLayerName("Image Trace"));
    group->blend = BlendMode::PassThrough;
    const bool each = output == ImageTraceDialog::LayerPerPiece && r.pieces <= ImageTraceDialog::kMostLayers;
    auto add = [&](const ImageTrace::Shape& s, const QString& name) {
        ShapeData data = r.data(s);
        data.path.translate(at);
        LayerPtr layer = Layer::createPixelLayer(name, QImage());
        Shapes::render(layer.get(), data, d->size());
        group->addChild(layer);
    };
    for (const ImageTrace::Shape& s : r.shapes) {
        QString name = s.color.name().toUpper();
        if (s.stroke > 0)
            name = QString("Lines %1 px").arg(s.stroke);
        else if (r.palette.size() == 1)
            name = "Shapes";
        if (!each) {
            add(s, name);
            continue;
        }
        const std::vector<ImageTrace::Shape> parts = ImageTrace::separate(s);
        for (size_t i = 0; i < parts.size(); ++i)
            add(parts[i], parts.size() == 1 ? name : QString("%1 (%2)").arg(name).arg(i + 1));
    }
    // One shape needs no group around it.
    LayerPtr made = group;
    if (group->children.size() == 1) {
        made = group->children.front();
        made->name = group->name;
        made->parent = nullptr;
        group->children.clear();
    }
    // (Nothing goes into a locked group: then above that one.)
    const Layer* traced = l;
    for (Layer* p = l->parent; p && p != d->root(); p = p->parent)
        if (p->isLocked(Layer::LockAll))
            l = p;
    const bool canHide = traced == l && (l->isBackground || !l->isLocked(Layer::LockAll));
    Layer* parent = l->parent;
    // Above the traced layer and what is clipped to it.
    int index = l->indexInParent() + 1;
    while (index < int(parent->children.size()) && parent->children[size_t(index)]->clipped)
        ++index;
    parent->addChild(made, index);
    if (hide && canHide)
        l->visible = false;
    d->setActiveLayer(made.get());
    d->setMaskEditing(false);
    d->commit("Image Trace");
    statusBar()->showMessage(each || output == ImageTraceDialog::LayerPerColor
                                 ? "Done. The shapes stay sharp at any size: change their colors in Properties, their outlines with the Direct Selection Tool."
                                 : "Done, with one layer for each color: there were too many shapes for a layer each.", 9000);
}

void MainWindow::saveAsSvg()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    QString path = QFileDialog::getSaveFileName(this, "Save as SVG", QDir(ExportFiles::docDir(d)).filePath(ExportFiles::docBase(d) + ".svg"), "SVG (*.svg)");
    if (path.isEmpty())
        return;
    if (!path.endsWith(".svg", Qt::CaseInsensitive))
        path += ".svg";
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const QByteArray data = ImageAssets::svg(d, d->root(), true);
    QApplication::restoreOverrideCursor();
    QFile f(path);
    if (data.isEmpty() || !f.open(QIODevice::WriteOnly) || f.write(data) != data.size()) {
        QMessageBox::warning(this, "Save as SVG", data.isEmpty() ? QString("There is nothing to save: every layer is empty or hidden.")
                                                                  : "The file could not be saved.\n\n" + f.errorString());
        return;
    }
    statusBar()->showMessage("Saved " + QFileInfo(path).fileName() + ". Shapes and type stay sharp at any size, everything else is saved as pixels.", 7000);
}
