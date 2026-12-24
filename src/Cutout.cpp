#include "Cutout.h"

#include "Document.h"
#include "HighBit.h"
#include "Layer.h"
#include "Matting.h"

namespace Cutout {

QStringList outputNames()
{
    return {"Selection", "Layer Mask", "New Layer", "New Layer with Layer Mask", "New Document", "New Document with Layer Mask"};
}

// The mask over the layer's own pixels (same size as its image).
static QImage maskOver(const QImage& mask, const Layer& l)
{
    QImage m(l.image.size(), QImage::Format_Grayscale8);
    m.fill(0);
    const QRect r = QRect(l.offset, l.image.size()) & mask.rect();
    for (int y = r.top(); y <= r.bottom(); ++y)
        std::copy_n(mask.constScanLine(y) + r.left(), r.width(), m.scanLine(y - l.offset.y()) + r.left() - l.offset.x());
    return m;
}

void applyMask(Document* d, Layer* l, const QImage& mask)
{
    const QImage m = maskOver(mask, *l);
    if (HighBit::has(*l)) {
        QImage deep = HighBit::mergedHi(*l);
        const bool fl = HighBit::isFloatImage(deep);
        for (int y = 0; y < deep.height(); ++y) {
            const uchar* a = m.constScanLine(y);
            if (fl) {
                float* p = reinterpret_cast<float*>(deep.scanLine(y));
                for (int x = 0; x < deep.width() * 4; ++x)
                    p[x] *= a[x / 4] / 255.f;
            } else {
                quint16* p = reinterpret_cast<quint16*>(deep.scanLine(y));
                for (int x = 0; x < deep.width() * 4; ++x)
                    p[x] = quint16((quint32(p[x]) * a[x / 4] + 127) / 255);
            }
        }
        HighBit::setHi(l, deep, HighBit::depth(d));
        return;
    }
    QImage img = l->image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < img.height(); ++y) {
        QRgb* px = reinterpret_cast<QRgb*>(img.scanLine(y));
        const uchar* a = m.constScanLine(y);
        for (int x = 0; x < img.width(); ++x) {
            const QRgb p = px[x];
            const int k = a[x];
            if (k != 255)
                px[x] = qRgba((qRed(p) * k + 127) / 255, (qGreen(p) * k + 127) / 255, (qBlue(p) * k + 127) / 255, (qAlpha(p) * k + 127) / 255);
        }
    }
    l->image = img;
}

static void setMask(Layer* l, const QImage& mask)
{
    l->mask = LayerMask();
    l->mask.image = mask;
    l->mask.offset = QPoint();
    l->mask.defaultColor = 0;
    l->mask.enabled = true;
    l->isBackground = false;
}

Document* deliver(Document* doc, const QImage& mask, Output out, double decon, const QString& step)
{
    Layer* layer = doc->activeLayer();
    if (out == ToSelection || !layer || (out == ToLayerMask && layer->isGroup && layer->isArtboard())) {
        doc->setSelection(mask, step);
        return nullptr;
    }
    if (out == ToLayerMask) {
        setMask(layer, mask);
        doc->deselect();
        doc->refresh();
        doc->commit(step);
        return nullptr;
    }
    const bool withMask = out == ToNewLayerWithMask || out == ToNewDocumentWithMask;
    // A cut-out needs pixels: anything else (type, groups, adjustments) uses the picture as it looks now.
    auto cutFrom = [&](Document* d) {
        Layer* src = d->activeLayer();
        LayerPtr copy;
        if (src && !src->isGroup && !src->isSpecial() && !src->image.isNull()) {
            copy = src->clone();
            copy->name = src->name + " copy";
        } else {
            copy = Layer::createPixelLayer(d->nextLayerName(), d->composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied));
        }
        copy->isBackground = false;
        copy->locks = 0;
        copy->visible = true;
        copy->clipped = false;
        copy->mask = LayerMask();
        if (decon > 0) {
            // New colours only where the edge is soft, so the rest keeps every bit it has.
            const QImage clean = Matting::decontaminate(copy->image, maskOver(mask, *copy), decon);
            if (!clean.isNull()) {
                copy->image = clean;
                copy->text.reset();
                copy->shape.reset();
                copy->smart.reset();
            }
        }
        if (withMask) {
            setMask(copy.get(), mask);
        } else {
            applyMask(d, copy.get(), mask);
            copy->text.reset();
            copy->shape.reset();
            copy->smart.reset();
        }
        return copy;
    };
    if (out == ToNewLayer || out == ToNewLayerWithMask) {
        const LayerPtr copy = cutFrom(doc);
        doc->insertLayer(copy);
        // Hide what it was cut from, so the cut-out shows.
        if (Layer* parent = copy->parent) {
            const int i = copy->indexInParent();
            if (i > 0)
                parent->children[size_t(i - 1)]->visible = false;
        }
        doc->deselect();
        doc->refresh();
        doc->commit(step);
        return nullptr;
    }
    QString name = doc->displayName();
    if (const int dot = name.lastIndexOf('.'); dot > 0 && !doc->isUntitled())
        name.truncate(dot);
    Document* fresh = Document::fromState(doc->currentState(), name + " cut-out", nullptr);
    fresh->meta() = doc->meta();
    fresh->adoptPages(nullptr, fresh->livePage()); // (only this page)
    const LayerPtr copy = cutFrom(fresh);
    Layer* root = fresh->root();
    root->children.clear();
    root->addChild(copy);
    fresh->setActiveLayer(copy.get());
    fresh->deselect();
    fresh->refresh();
    fresh->commit(step);
    fresh->setModified(true);
    return fresh;
}

} // namespace Cutout
