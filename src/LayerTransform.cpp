#include "LayerTransform.h"

#include "Document.h"
#include "HighBit.h"
#include "SmartObject.h"
#include "TextEngine.h"
#include "VectorPath.h"
#include "tools/TextTool.h"

#include <QPainter>
#include <algorithm>
#include <cmath>
#include <functional>

namespace LayerTransform {

namespace {

// Keeps memory sane when a corner is dragged far away.
QRect limitFor(const QSize& canvas)
{
    return QRect(QPoint(0, 0), canvas).adjusted(-canvas.width() * 2, -canvas.height() * 2, canvas.width() * 2, canvas.height() * 2);
}

bool wholeMove(const QTransform& t, QPoint* by)
{
    if (t.type() > QTransform::TxTranslate)
        return false;
    const QPoint p(qRound(t.dx()), qRound(t.dy()));
    if (std::abs(t.dx() - p.x()) > 1e-6 || std::abs(t.dy() - p.y()) > 1e-6)
        return false;
    *by = p;
    return true;
}

QImage draw(const QImage& src, const QPoint& at, const QTransform& t, const QRect& out, QImage::Format format, bool quick,
            const QColor& background = Qt::transparent)
{
    QImage img(out.size(), format);
    if (img.isNull())
        return img;
    img.fill(background);
    QPainter p(&img);
    p.setRenderHint(QPainter::SmoothPixmapTransform, !quick);
    p.setRenderHint(QPainter::Antialiasing, !quick);
    p.setTransform(QTransform::fromTranslate(at.x(), at.y()) * t * QTransform::fromTranslate(-out.x(), -out.y()));
    p.drawImage(0, 0, src);
    return img;
}

QRect mappedRect(const QRect& r, const QTransform& t, const QSize& canvas)
{
    return t.mapRect(QRectF(r)).toAlignedRect().adjusted(-1, -1, 1, 1).intersected(limitFor(canvas));
}

void applyPixels(Document* doc, Layer* l, const QTransform& t, bool quick)
{
    if (l->isGroup || l->image.isNull())
        return;
    QPoint by;
    if (wholeMove(t, &by)) {
        l->offset += by;
        l->hiOffset += by;
        return;
    }
    // Only the part that holds something is worth redrawing.
    const QRect content = contentRect(l);
    if (content.isEmpty())
        return;
    const QRect out = mappedRect(content, t, doc->size());
    if (out.isEmpty()) {
        l->image = QImage(1, 1, QImage::Format_ARGB32_Premultiplied);
        l->image.fill(Qt::transparent);
        l->offset = t.map(QPointF(content.topLeft())).toPoint();
        l->hi = QImage();
        return;
    }
    const int bits = HighBit::depth(doc);
    if (!quick && bits > 8 && HighBit::has(*l)) {
        const QImage deep = HighBit::mergedHi(*l).copy(content.translated(-l->offset));
        const QImage img = draw(deep, content.topLeft(), t, out, HighBit::formatFor(HighBit::isFloatImage(deep) ? 32 : 16), false);
        if (!img.isNull()) {
            l->offset = out.topLeft();
            HighBit::setHi(l, img, bits);
            return;
        }
    }
    l->image = draw(l->image.copy(content.translated(-l->offset)), content.topLeft(), t, out, QImage::Format_ARGB32_Premultiplied, quick);
    l->offset = out.topLeft();
    l->hi = QImage();
}
} // namespace

std::vector<Layer*> collect(const std::vector<Layer*>& tops)
{
    std::vector<Layer*> out;
    std::function<void(Layer*)> add = [&](Layer* l) {
        if (std::find(out.begin(), out.end(), l) != out.end())
            return;
        out.push_back(l);
        for (const auto& c : l->children)
            add(c.get());
    };
    for (Layer* l : tops)
        if (l)
            add(l);
    return out;
}

QRect contentRect(const Layer* l)
{
    if (l->isGroup) {
        if (l->isArtboard())
            return l->artboard;
        QRect r;
        for (const auto& c : l->children)
            r |= contentRect(c.get());
        return r;
    }
    if (l->isSpecial() || l->image.isNull()) {
        if (l->mask.image.isNull())
            return QRect();
        // The part of the mask that differs from what surrounds it.
        const QImage& m = l->mask.image;
        int x0 = m.width(), y0 = m.height(), x1 = -1, y1 = -1;
        for (int y = 0; y < m.height(); ++y) {
            const uchar* s = m.constScanLine(y);
            for (int x = 0; x < m.width(); ++x)
                if (s[x] != l->mask.defaultColor) {
                    x0 = std::min(x0, x);
                    x1 = std::max(x1, x);
                    y0 = std::min(y0, y);
                    y1 = std::max(y1, y);
                }
        }
        return x1 < 0 ? QRect() : QRect(QPoint(x0, y0), QPoint(x1, y1)).translated(l->mask.offset);
    }
    const QImage& img = l->image;
    int x0 = img.width(), x1 = -1, y0 = -1, y1 = -1;
    for (int y = 0; y < img.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        int a = 0;
        while (a < img.width() && !qAlpha(s[a]))
            ++a;
        if (a == img.width())
            continue;
        int b = img.width() - 1;
        while (!qAlpha(s[b]))
            --b;
        if (y0 < 0)
            y0 = y;
        y1 = y;
        x0 = std::min(x0, a);
        x1 = std::max(x1, b);
    }
    return y0 < 0 ? QRect() : QRect(QPoint(x0, y0), QPoint(x1, y1)).translated(l->offset);
}

Saved save(const Layer* l)
{
    Saved s;
    s.id = l->id();
    s.copy = std::make_shared<Layer>(*l);
    s.copy->children.clear();
    s.copy->parent = nullptr;
    return s;
}

void restore(Layer* l, const Saved& s)
{
    const Layer& b = *s.copy;
    l->image = b.image;
    l->offset = b.offset;
    l->hi = b.hi;
    l->hiOffset = b.hiOffset;
    l->mask = b.mask;
    l->vmask = b.vmask;
    l->text = b.text;
    l->shape = b.shape;
    l->smart = b.smart;
    l->frameRect = b.frameRect;
    l->frameShape = b.frameShape;
    l->artboard = b.artboard;
    l->isBackground = b.isBackground;
    l->name = b.name;
    l->cloneDelta = b.cloneDelta;
    l->cloneSeen = b.cloneSeen;
}

void applyMasks(Layer* l, const QTransform& t, bool quick, const QSize& canvas)
{
    QPoint by;
    const bool move = wholeMove(t, &by);
    if (!l->mask.image.isNull()) {
        if (move) {
            l->mask.offset += by;
        } else {
            const QRect out = mappedRect(l->mask.bounds(), t, canvas);
            const int def = l->mask.defaultColor;
            if (!out.isEmpty()) {
                l->mask.image = draw(l->mask.image.convertToFormat(QImage::Format_RGB32), l->mask.offset, t, out,
                                     QImage::Format_ARGB32_Premultiplied, quick, QColor(def, def, def))
                                    .convertToFormat(QImage::Format_Grayscale8);
                l->mask.offset = out.topLeft();
            }
        }
    }
    if (l->vmask && !l->vmask->path.isEmpty()) {
        VectorPath vp = l->vmask->path;
        vp.transform(t);
        l->vmask = VectorMask::withPath(*l->vmask, vp);
    }
}

void apply(Document* doc, Layer* l, const QTransform& t, bool quick)
{
    if (!l)
        return;
    applyMasks(l, t, quick, doc->size());
    if (l->isArtboard())
        l->artboard = t.mapRect(QRectF(l->artboard)).toRect();
    if (l->frameShape)
        l->frameRect = t.mapRect(QRectF(l->frameRect)).toRect();
    if (l->isGroup || l->isSpecial())
        return;
    if (quick) {
        applyPixels(doc, l, t, true);
        return;
    }
    if (l->smart && !l->smart->source.isNull()) {
        auto data = std::make_shared<SmartObjectData>(*l->smart);
        data->quad = t.map(l->smart->currentQuad(*l));
        SmartObjects::apply(l, data, doc->size());
        return;
    }
    if (l->text && t.isAffine()) {
        TextData data = *l->text;
        const QPoint moved = l->offset - data.rasterOffset; // by the Move tool
        data.transform = data.transform * QTransform::fromTranslate(moved.x(), moved.y()) * t;
        TextTool::renderInto(doc, l, data);
        l->text = std::make_shared<TextData>(data);
        return;
    }
    l->text.reset(); // type in perspective becomes pixels
    if (l->shape) {
        ShapeData sd = Shapes::current(*l);
        // A live rectangle or ellipse stays live while it keeps its sides straight.
        QPoint by;
        const bool move = wholeMove(t, &by);
        sd.path.transform(t);
        if (move)
            sd.box.translate(by);
        else
            sd.kind = 0;
        Shapes::render(l, sd, doc->size());
        return;
    }
    applyPixels(doc, l, t, false);
}

void applyAll(Document* doc, const std::vector<Layer*>& layers, const QTransform& t, bool quick)
{
    for (Layer* l : layers)
        apply(doc, l, t, quick);
    // A clone that moved along with its source keeps the distance it has now.
    for (Layer* l : layers) {
        if (!l->cloneOf)
            continue;
        for (Layer* s : layers)
            if (s->id() == l->cloneOf) {
                l->cloneDelta = l->offset - s->offset;
                l->cloneSeen = s->offset;
            }
    }
}

} // namespace LayerTransform
