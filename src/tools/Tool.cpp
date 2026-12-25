#include "tools/Tool.h"

#include "CanvasView.h"
#include "Channels.h"
#include "Document.h"
#include "Layer.h"
#include "PixelArt.h"
#include "model/MaterialLayers.h"

#include <QMessageBox>
#include <QPainter>

#include <algorithm>
#include <cmath>

Document* Tool::doc() const { return m_view->document(); }
void Tool::updateView() const { m_view->viewport()->update(); }
void Tool::status(const QString& message) const { emit m_view->statusMessage(message); }

namespace ToolUtil {

Layer* paintableLayer(CanvasView* view, Document* doc)
{
    Layer* l = doc ? doc->activeLayer() : nullptr;
    if (!l) {
        emit view->statusMessage("Select a layer first.");
        return nullptr;
    }
    if (doc->refusesEdit(l))
        return nullptr;
    if (MaterialLayers::rootOf(l)) { // materials are painted by their mask; colors go on a layer above
        l = MaterialLayers::paintLayer(doc);
        return l;
    }
    if (l->isGroup) {
        emit view->statusMessage("This tool can't be used on a group. Select a pixel layer inside it.");
        return nullptr;
    }
    if (l->isSpecial() && !doc->maskEditing()) {
        emit view->statusMessage("Adjustment and fill layers have no pixels. Paint on their mask instead.");
        return nullptr;
    }
    if (l->isLocked(Layer::LockPixels)) {
        emit view->statusMessage(QString("The pixels of \"%1\" are locked. Unlock them with the lock buttons in the Layers panel.")
                                     .arg(l->name));
        return nullptr;
    }
    if (l->smart) {
        emit view->statusMessage("This is a smart object. Rasterize it (Layer › Rasterize › Smart Object) to paint on it, "
                                 "or paint on its mask.");
        return nullptr;
    }
    if (!l->visible) {
        emit view->statusMessage("The selected layer is hidden. Show it first to edit it.");
        return nullptr;
    }
    if (l->cloneOf) {
        const auto answer = QMessageBox::question(view, "Unlink Clone",
            "This is a clone layer: it shows another layer's pixels. To paint on it, it must be unlinked and become a "
            "normal layer that no longer follows the original.\n\nUnlink the clone?", QMessageBox::Ok | QMessageBox::Cancel,
            QMessageBox::Ok);
        if (answer == QMessageBox::Ok) {
            l->cloneOf = 0;
            doc->commit("Unlink Clone");
            emit view->statusMessage("The clone is now a normal pixel layer.");
        }
        return nullptr;
    }
    if (l->shape) {
        const auto answer = QMessageBox::question(view, "Rasterize Shape",
            "This shape layer must be rasterized before you can paint on it. It will no longer be an editable shape.\n\n"
            "Rasterize the shape?", QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Ok);
        if (answer == QMessageBox::Ok) {
            l->shape.reset();
            doc->commit("Rasterize Shape");
            emit view->statusMessage("The shape layer is now a normal pixel layer.");
        }
        return nullptr;
    }
    if (l->timeStand) {
        emit doc->notice("Keyframes move this layer at this moment. Paint on it where it is in its own place, for example at its first keyframe.");
        return nullptr;
    }
    if (l->recipe && l->recipe->value("kind").toString() != "tiles") {
        const auto answer = QMessageBox::question(view, "Turn into Pixels",
            "This layer was made with its own window and can be changed there (double-click it in the Layers panel). "
            "Painting on it turns it into a normal layer.\n\nTurn it into pixels?", QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Ok);
        if (answer == QMessageBox::Ok) {
            l->recipe.reset();
            doc->commit("Turn into Pixels");
            emit view->statusMessage("The layer is now a normal pixel layer.");
        }
        return nullptr;
    }
    if (l->text) {
        const auto answer = QMessageBox::question(view, "Rasterize Type",
            "This type layer must be rasterized before you can paint on it. Its text will no longer be editable.\n\n"
            "Rasterize the type layer?", QMessageBox::Ok | QMessageBox::Cancel, QMessageBox::Ok);
        if (answer == QMessageBox::Ok) {
            l->text.reset();
            doc->commit("Rasterize Type");
            emit view->statusMessage("The type layer is now a normal pixel layer.");
        }
        return nullptr;
    }
    return l;
}

Layer* maskTarget(Document* doc)
{
    if (!doc || !doc->maskEditing() || doc->quickMask())
        return nullptr;
    return doc->activeLayer();
}

QImage maskToGray(Layer* layer, const QSize& docSize)
{
    layer->mask.ensureCovers(QRect(QPoint(0, 0), docSize));
    QImage img(docSize, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < img.height(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            const int v = layer->mask.valueAt(x, y);
            o[x] = qRgb(v, v, v);
        }
    }
    return img;
}

void grayToMask(Layer* layer, const QImage& gray, const QRect& rect)
{
    const QRect r = rect & gray.rect();
    LayerMask& m = layer->mask;
    m.ensureCovers(r);
    for (int y = r.top(); y <= r.bottom(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(gray.constScanLine(y));
        uchar* o = m.image.scanLine(y - m.offset.y());
        for (int x = r.left(); x <= r.right(); ++x)
            o[x - m.offset.x()] = uchar(qRed(s[x]));
    }
}

LayerPtr greyTarget(Document* doc)
{
    const int alpha = doc ? doc->editingAlpha() : -1;
    if (alpha >= 0) {
        const auto& all = Channels::list(doc).list;
        if (alpha >= int(all.size()) || all[size_t(alpha)].image.isNull())
            return nullptr;
        return Layer::createPixelLayer(all[size_t(alpha)].name, all[size_t(alpha)].image.convertToFormat(QImage::Format_ARGB32_Premultiplied));
    }
    Layer* l = maskTarget(doc);
    return l && !l->mask.isNull() ? Layer::createPixelLayer("Mask", maskToGray(l, doc->size())) : nullptr;
}

void setGreyTarget(Document* doc, const QImage& gray)
{
    const int alpha = doc->editingAlpha();
    if (alpha < 0) {
        if (Layer* l = maskTarget(doc))
            grayToMask(l, gray, gray.rect());
        return;
    }
    ChannelList list = Channels::list(doc);
    if (alpha >= int(list.list.size()))
        return;
    QImage img(gray.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < img.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(gray.constScanLine(y));
        uchar* o = img.scanLine(y);
        for (int x = 0; x < img.width(); ++x)
            o[x] = uchar(qRed(s[x]));
    }
    list.list[size_t(alpha)].image = img;
    Channels::setList(doc, list);
}

void ensureCoversCanvas(Layer* layer, const QSize& canvas)
{
    const QRect docRect(QPoint(0, 0), canvas);
    if (PixelArt::isMap(layer)) // its size is a number of tiles
        return;
    if (layer->bounds().contains(docRect) && !layer->image.isNull())
        return;
    const QRect target = layer->image.isNull() ? docRect : layer->bounds().united(docRect);
    QImage img(target.size(), QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    if (!layer->image.isNull()) {
        QPainter p(&img);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.drawImage(layer->offset - target.topLeft(), layer->image);
    }
    layer->image = img;
    layer->offset = target.topLeft();
}

QImage combineSelection(const QImage& existing, const QImage& shape, SelectionMode mode)
{
    if (mode == SelectionMode::New || existing.isNull()) {
        if (mode == SelectionMode::Subtract || mode == SelectionMode::Intersect)
            return mode == SelectionMode::Intersect ? QImage() : existing;
        return shape;
    }
    QImage out = existing.copy();
    for (int y = 0; y < out.height(); ++y) {
        uchar* o = out.scanLine(y);
        const uchar* s = shape.constScanLine(y);
        for (int x = 0; x < out.width(); ++x) {
            switch (mode) {
            case SelectionMode::Add: o[x] = std::max(o[x], s[x]); break;
            case SelectionMode::Subtract: o[x] = uchar(o[x] * (255 - s[x]) / 255); break;
            case SelectionMode::Intersect: o[x] = uchar(o[x] * s[x] / 255); break;
            default: break;
            }
        }
    }
    return out;
}

static void boxBlurH(const QImage& src, QImage& dst, int r)
{
    const int w = src.width();
    std::vector<int> acc(size_t(w) + 1);
    for (int y = 0; y < src.height(); ++y) {
        const uchar* s = src.constScanLine(y);
        uchar* d = dst.scanLine(y);
        acc[0] = 0;
        for (int x = 0; x < w; ++x)
            acc[size_t(x) + 1] = acc[size_t(x)] + s[x];
        for (int x = 0; x < w; ++x) {
            const int a = std::max(0, x - r), b = std::min(w - 1, x + r);
            // Pixels outside the image count as unselected.
            d[x] = uchar((acc[size_t(b) + 1] - acc[size_t(a)]) / (2 * r + 1));
        }
    }
}

QImage featherMask(const QImage& mask, int radius)
{
    if (radius <= 0 || mask.isNull())
        return mask;
    // Three box blurs approximate a Gaussian blur.
    const int r = std::max(1, int(std::round(radius / 1.7)));
    QImage a = mask.copy(), b(mask.size(), QImage::Format_Grayscale8);
    for (int pass = 0; pass < 3; ++pass) {
        boxBlurH(a, b, r);
        QTransform t;
        QImage bt = b.transformed(t.rotate(90));
        QImage ct(bt.size(), QImage::Format_Grayscale8);
        boxBlurH(bt, ct, r);
        a = ct.transformed(QTransform().rotate(-90));
    }
    return a;
}

SelectionMode modeFromModifiers(Qt::KeyboardModifiers mods, SelectionMode fallback)
{
    const bool shift = mods & Qt::ShiftModifier, alt = mods & Qt::AltModifier;
    if (shift && alt) return SelectionMode::Intersect;
    if (shift) return SelectionMode::Add;
    if (alt) return SelectionMode::Subtract;
    return fallback;
}

} // namespace ToolUtil
