#include "ImageOps.h"
#include "LayerStyle.h"
#include "LayerTransform.h"
#include "Resample.h"
#include "TextEngine.h"
#include "tools/TextTool.h"
#include "ToolSettings.h"
#include "Compositor.h"
#include "Channels.h"
#include "Slices.h"
#include "SmartObject.h"
#include "HighBit.h"
#include "VectorPath.h"

#include "Document.h"
#include "Layer.h"
#include "tools/Tool.h"

#include <QLineF>
#include <QPainter>
#include <cstring>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <functional>

namespace ImageOps {

namespace {

// Calls fn(layerPixelRow, selectionRowOrNull, layerX0, docX0, count) for each row of the layer that
// overlaps the canvas.
float selectionAt(const Document* doc, int dx, int dy)
{
    if (!doc->hasSelection())
        return 1.f;
    if (dx < 0 || dy < 0 || dx >= doc->width() || dy >= doc->height())
        return 0.f;
    return doc->selection().constScanLine(dy)[dx] / 255.f;
}


inline QRgb unpremul(QRgb p)
{
    const int a = qAlpha(p);
    if (a == 0 || a == 255)
        return p;
    return qRgba(std::min(255, qRed(p) * 255 / a), std::min(255, qGreen(p) * 255 / a),
                 std::min(255, qBlue(p) * 255 / a), a);
}

inline QRgb premul(int r, int g, int b, int a)
{
    return qRgba(r * a / 255, g * a / 255, b * a / 255, a);
}

// Applies a per-pixel function (on un-premultiplied colour) to the layer, limited to the selection.
QImage mapPixels(const QImage& base, const Layer* layer, const Document* doc,
                 const std::function<void(int& r, int& g, int& b)>& fn)
{
    QImage out = base.copy();
    const QPoint off = layer->offset;
    for (int y = 0; y < out.height(); ++y) {
        QRgb* line = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < out.width(); ++x) {
            const QRgb p = line[x];
            const int a = qAlpha(p);
            if (a == 0)
                continue;
            const float s = selectionAt(doc, x + off.x(), y + off.y());
            if (s <= 0.f)
                continue;
            const QRgb u = unpremul(p);
            int r = qRed(u), g = qGreen(u), b = qBlue(u);
            fn(r, g, b);
            if (s < 1.f) {
                r = int(qRed(u) + (r - qRed(u)) * s + 0.5f);
                g = int(qGreen(u) + (g - qGreen(u)) * s + 0.5f);
                b = int(qBlue(u) + (b - qBlue(u)) * s + 0.5f);
            }
            line[x] = premul(r, g, b, a);
        }
    }
    return out;
}

QImage transformMask(const QImage& m, const QTransform& t)
{
    return m.isNull() ? m : m.transformed(t, Qt::FastTransformation);
}

} // namespace

void forEachLayer(Layer* l, const std::function<void(Layer*)>& fn)
{
    for (auto& c : l->children) {
        fn(c.get());
        forEachLayer(c.get(), fn);
    }
}

// ------------------------------------------------------------------ painting helpers

KeepTransparency::KeepTransparency(Layer* layer)
{
    if (!layer || layer->isBackground || !layer->isLocked(Layer::LockTransparency) || layer->image.isNull())
        return;
    m_layer = layer;
    m_before = layer->image;
    m_offset = layer->offset;
    QImage solid = m_before.copy();
    for (int y = 0; y < solid.height(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(solid.scanLine(y));
        for (int x = 0; x < solid.width(); ++x)
            if (qAlpha(o[x]) != 0 && qAlpha(o[x]) != 255)
                o[x] = unpremul(o[x]) | 0xff000000u;
    }
    layer->image = solid;
}

KeepTransparency::~KeepTransparency()
{
    if (m_layer)
        restoreTransparency(m_layer->image, m_layer->offset, m_before, m_offset);
}

void restoreTransparency(QImage& now, const QPoint& nowOffset, const QImage& before, const QPoint& beforeOffset)
{
    const QPoint d = nowOffset - beforeOffset;
    for (int y = 0; y < now.height(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(now.scanLine(y));
        const int by = y + d.y();
        const QRgb* b = by >= 0 && by < before.height() ? reinterpret_cast<const QRgb*>(before.constScanLine(by)) : nullptr;
        for (int x = 0; x < now.width(); ++x) {
            const int bx = x + d.x();
            const QRgb old = b && bx >= 0 && bx < before.width() ? b[bx] : 0;
            const int a = qAlpha(old);
            if (qAlpha(o[x]) == a && a != 0)
                continue;
            if (a == 0 || qAlpha(o[x]) == 0) {
                o[x] = old; // nothing was here, or the colour is gone
                continue;
            }
            const QRgb u = unpremul(o[x]);
            // Unchanged colours keep their exact old value.
            const QRgb was = unpremul(old);
            o[x] = (u & 0xffffffu) == (was & 0xffffffu) ? old : qPremultiply(qRgba(qRed(u), qGreen(u), qBlue(u), a));
        }
    }
}

void fillLayer(Layer* layer, const QImage& docMask, const QColor& color, double opacity, Document* doc)
{
    const KeepTransparency keep(layer);
    const QPoint off = layer->offset;
    const int cr = color.red(), cg = color.green(), cb = color.blue();
    for (int dy = 0; dy < doc->height(); ++dy) {
        const int ly = dy - off.y();
        if (ly < 0 || ly >= layer->image.height())
            continue;
        const uchar* m = docMask.constScanLine(dy);
        QRgb* o = reinterpret_cast<QRgb*>(layer->image.scanLine(ly));
        for (int dx = 0; dx < doc->width(); ++dx) {
            if (!m[dx])
                continue;
            const int lx = dx - off.x();
            if (lx < 0 || lx >= layer->image.width())
                continue;
            const float a = float(m[dx] / 255.0 * opacity * selectionAt(doc, dx, dy));
            if (a <= 0.f)
                continue;
            const QRgb p = o[lx];
            const float k = 1.f - a;
            o[lx] = qRgba(int(cr * a + qRed(p) * k + 0.5f), int(cg * a + qGreen(p) * k + 0.5f),
                          int(cb * a + qBlue(p) * k + 0.5f), int(255 * a + qAlpha(p) * k + 0.5f));
        }
    }
}

QRgb blendPaint(QRgb p, QRgb src, float a, int mode, int x, int y)
{
    int r = qRed(src), g = qGreen(src), bl = qBlue(src);
    if (mode == PaintModes::Clear) {
        const float k = 1.f - a;
        return qRgba(int(qRed(p) * k + 0.5f), int(qGreen(p) * k + 0.5f), int(qBlue(p) * k + 0.5f), int(qAlpha(p) * k + 0.5f));
    }
    if (mode == PaintModes::Behind) {
        const float k = a * (1.f - qAlpha(p) / 255.f);
        return qRgba(int(qRed(p) + r * k + 0.5f), int(qGreen(p) + g * k + 0.5f), int(qBlue(p) + bl * k + 0.5f),
                     int(qAlpha(p) + 255 * k + 0.5f));
    }
    if (mode == int(BlendMode::Dissolve)) {
        const quint32 h = quint32(x) * 73856093u ^ quint32(y) * 19349663u;
        a = (h % 1000) / 1000.f < a ? 1.f : 0.f;
    } else if (mode != int(BlendMode::Normal) && qAlpha(p) > 0) {
        const float ba = qAlpha(p) / 255.f;
        const float br = qRed(p) / 255.f / ba, bg = qGreen(p) / 255.f / ba, bb = qBlue(p) / 255.f / ba;
        float sr = r / 255.f, sg = g / 255.f, sb = bl / 255.f;
        const BlendMode bm = BlendMode(mode);
        if (bm == BlendMode::Hue || bm == BlendMode::Saturation || bm == BlendMode::Color || bm == BlendMode::Luminosity) {
            float bh, bs, bv, ph, ps, pv;
            QColor::fromRgbF(br, bg, bb).getHslF(&bh, &bs, &bv);
            QColor::fromRgbF(sr, sg, sb).getHslF(&ph, &ps, &pv);
            if (bh < 0) bh = 0;
            if (ph < 0) ph = 0;
            const QColor out = bm == BlendMode::Hue ? QColor::fromHslF(ph, bs, bv)
                             : bm == BlendMode::Saturation ? QColor::fromHslF(bh, ps, bv)
                             : bm == BlendMode::Color ? QColor::fromHslF(ph, ps, bv)
                                                      : QColor::fromHslF(bh, bs, pv);
            sr = out.redF(); sg = out.greenF(); sb = out.blueF();
        } else {
            sr = Compositor::blendSeparable(bm, br, sr);
            sg = Compositor::blendSeparable(bm, bg, sg);
            sb = Compositor::blendSeparable(bm, bb, sb);
        }
        r = int(std::clamp((sr * ba + r / 255.f * (1.f - ba)) * 255.f, 0.f, 255.f));
        g = int(std::clamp((sg * ba + g / 255.f * (1.f - ba)) * 255.f, 0.f, 255.f));
        bl = int(std::clamp((sb * ba + bl / 255.f * (1.f - ba)) * 255.f, 0.f, 255.f));
    }
    const float k = 1.f - a;
    return qRgba(int(r * a + qRed(p) * k + 0.5f), int(g * a + qGreen(p) * k + 0.5f), int(bl * a + qBlue(p) * k + 0.5f),
                 int(255 * a + qAlpha(p) * k + 0.5f));
}

void fillLayerWith(Layer* layer, const QImage& docMask, const std::function<QRgb(int, int)>& colorAt, double opacity,
                   int mode, Document* doc)
{
    const KeepTransparency keep(layer);
    const QPoint off = layer->offset;
    for (int dy = 0; dy < doc->height(); ++dy) {
        const int ly = dy - off.y();
        if (ly < 0 || ly >= layer->image.height())
            continue;
        const uchar* m = docMask.constScanLine(dy);
        QRgb* o = reinterpret_cast<QRgb*>(layer->image.scanLine(ly));
        for (int dx = 0; dx < doc->width(); ++dx) {
            if (!m[dx])
                continue;
            const int lx = dx - off.x();
            if (lx < 0 || lx >= layer->image.width())
                continue;
            const float a = float(m[dx] / 255.0 * opacity * selectionAt(doc, dx, dy));
            if (a <= 0.f)
                continue;
            o[lx] = blendPaint(o[lx], colorAt(dx, dy), a, mode, dx, dy);
        }
    }
}

void drawOverLayerMode(Layer* layer, const QImage& docImage, double opacity, int mode, Document* doc)
{
    if (mode == int(BlendMode::Normal)) {
        drawOverLayer(layer, docImage, opacity, doc);
        return;
    }
    const KeepTransparency keep(layer);
    const QPoint off = layer->offset;
    for (int dy = 0; dy < docImage.height(); ++dy) {
        const int ly = dy - off.y();
        if (ly < 0 || ly >= layer->image.height())
            continue;
        const QRgb* src = reinterpret_cast<const QRgb*>(docImage.constScanLine(dy));
        QRgb* o = reinterpret_cast<QRgb*>(layer->image.scanLine(ly));
        for (int dx = 0; dx < docImage.width(); ++dx) {
            const int lx = dx - off.x();
            if (lx < 0 || lx >= layer->image.width() || qAlpha(src[dx]) == 0)
                continue;
            const float a = float(qAlpha(src[dx]) / 255.0 * opacity * selectionAt(doc, dx, dy));
            if (a <= 0.f)
                continue;
            o[lx] = blendPaint(o[lx], qUnpremultiply(src[dx]) | 0xff000000u, a, mode, dx, dy);
        }
    }
}

void fillLayerMasked(Layer* layer, const QImage& docMask, const QColor& color, double opacity, const QSize& docSize)
{
    const KeepTransparency keep(layer);
    const QPoint off = layer->offset;
    const int cr = color.red(), cg = color.green(), cb = color.blue();
    for (int dy = 0; dy < docSize.height(); ++dy) {
        const int ly = dy - off.y();
        if (ly < 0 || ly >= layer->image.height())
            continue;
        const uchar* m = docMask.constScanLine(dy);
        QRgb* o = reinterpret_cast<QRgb*>(layer->image.scanLine(ly));
        for (int dx = 0; dx < docSize.width(); ++dx) {
            const int lx = dx - off.x();
            if (!m[dx] || lx < 0 || lx >= layer->image.width())
                continue;
            const float a = float(m[dx] / 255.0 * opacity);
            const QRgb p = o[lx];
            const float k = 1.f - a;
            o[lx] = qRgba(int(cr * a + qRed(p) * k + 0.5f), int(cg * a + qGreen(p) * k + 0.5f),
                          int(cb * a + qBlue(p) * k + 0.5f), int(255 * a + qAlpha(p) * k + 0.5f));
        }
    }
}

void drawOverLayer(Layer* layer, const QImage& src, double opacity, Document* doc)
{
    const KeepTransparency keep(layer);
    const QPoint off = layer->offset;
    for (int dy = 0; dy < doc->height(); ++dy) {
        const int ly = dy - off.y();
        if (ly < 0 || ly >= layer->image.height())
            continue;
        const QRgb* s = reinterpret_cast<const QRgb*>(src.constScanLine(dy));
        QRgb* o = reinterpret_cast<QRgb*>(layer->image.scanLine(ly));
        for (int dx = 0; dx < doc->width(); ++dx) {
            const int lx = dx - off.x();
            if (lx < 0 || lx >= layer->image.width())
                continue;
            const float f = float(opacity * selectionAt(doc, dx, dy));
            if (f <= 0.f)
                continue;
            const QRgb q = s[dx];
            const float sa = qAlpha(q) / 255.f * f;
            const QRgb p = o[lx];
            const float k = 1.f - sa;
            o[lx] = qRgba(int(qRed(q) * f + qRed(p) * k + 0.5f), int(qGreen(q) * f + qGreen(p) * k + 0.5f),
                          int(qBlue(q) * f + qBlue(p) * k + 0.5f), int(255 * sa + qAlpha(p) * k + 0.5f));
        }
    }
}

// ------------------------------------------------------------------ edit menu

bool fillSelection(Document* doc, const QColor& color, double opacity, const QString& historyName)
{
    Layer* layer = doc->activeLayer();
    if (!layer || layer->isGroup)
        return false;
    QImage all(doc->size(), QImage::Format_Grayscale8);
    all.fill(255);
    if (Layer* m = ToolUtil::maskTarget(doc)) {
        if (doc->refusesEdit(m))
            return false;
        Layer proxy;
        proxy.image = ToolUtil::maskToGray(m, doc->size());
        const int g = qGray(color.rgb());
        fillLayer(&proxy, all, QColor(g, g, g), opacity, doc);
        ToolUtil::grayToMask(m, proxy.image, proxy.image.rect());
        doc->commit(historyName);
        return true;
    }
    if (layer->isSpecial() || layer->smart)
        return false;
    if (doc->refusesEdit(layer))
        return false;
    if (layer->isLocked(Layer::LockPixels)) {
        emit doc->notice(QString("The pixels of \"%1\" are locked. Unlock them in the Layers panel to fill them.").arg(layer->name));
        return false;
    }
    ToolUtil::ensureCoversCanvas(layer, doc->size());
    fillLayer(layer, all, color, opacity, doc);
    doc->commit(historyName);
    return true;
}

bool clearSelection(Document* doc, const QColor& background)
{
    Layer* layer = doc->activeLayer();
    if (!layer || layer->isGroup || !doc->hasSelection())
        return false;
    if (layer->isBackground)
        return fillSelection(doc, background, 1.0, "Delete");
    if (doc->refusesEdit(layer))
        return false;
    if (layer->isLocked(Layer::LockPixels)) {
        emit doc->notice(QString("The pixels of \"%1\" are locked. Unlock them in the Layers panel to clear them.").arg(layer->name));
        return false;
    }
    if (layer->isLocked(Layer::LockTransparency))
        return fillSelection(doc, background, 1.0, "Delete"); // the shape stays, so the background colour goes in
    const QPoint off = layer->offset;
    for (int y = 0; y < layer->image.height(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(layer->image.scanLine(y));
        for (int x = 0; x < layer->image.width(); ++x) {
            const float s = selectionAt(doc, x + off.x(), y + off.y());
            if (s <= 0.f)
                continue;
            const float k = 1.f - s;
            const QRgb p = o[x];
            o[x] = qRgba(int(qRed(p) * k + 0.5f), int(qGreen(p) * k + 0.5f), int(qBlue(p) * k + 0.5f),
                         int(qAlpha(p) * k + 0.5f));
        }
    }
    doc->commit("Delete");
    return true;
}

QImage copySelection(Document* doc, bool merged, QPoint* topLeft)
{
    const QRect bounds = doc->selectionBounds();
    if (bounds.isEmpty())
        return QImage();
    QImage src;
    if (merged) {
        src = doc->image().copy(bounds);
    } else {
        Layer* layer = doc->activeLayer();
        if (!layer || layer->isGroup)
            return QImage();
        src = QImage(bounds.size(), QImage::Format_ARGB32_Premultiplied);
        src.fill(Qt::transparent);
        QPainter p(&src);
        p.drawImage(layer->offset - bounds.topLeft(), layer->image);
    }
    if (doc->hasSelection()) {
        for (int y = 0; y < src.height(); ++y) {
            QRgb* line = reinterpret_cast<QRgb*>(src.scanLine(y));
            const uchar* s = doc->selection().constScanLine(y + bounds.top()) + bounds.left();
            for (int x = 0; x < src.width(); ++x) {
                const int a = s[x];
                if (a == 255)
                    continue;
                const QRgb p = line[x];
                line[x] = qRgba(qRed(p) * a / 255, qGreen(p) * a / 255, qBlue(p) * a / 255, qAlpha(p) * a / 255);
            }
        }
    }
    if (topLeft)
        *topLeft = bounds.topLeft();
    return src;
}

void pasteAsLayer(Document* doc, const QImage& image, const QPoint& topLeft)
{
    auto layer = Layer::createPixelLayer(doc->nextLayerName(), image, topLeft);
    Layer* active = doc->activeLayer();
    Layer* parent = active && active->parent ? active->parent : doc->root();
    const int index = active && active->parent ? active->indexInParent() + 1 : int(parent->children.size());
    parent->addChild(layer, index);
    doc->setActiveLayer(layer.get());
    doc->setSelection(QImage(), "Deselect", false);
    doc->commit("Paste");
}

// ------------------------------------------------------------------ image menu

// Smart objects are redrawn from their contents after a canvas change, so they stay sharp.
// Type sizes are in points, so another resolution would change how big the text is: this keeps it as it was.
void rescaleType(TextData& d, double k)
{
    auto ch = [k](CharStyle& c) {
        c.size *= k;
        c.leading *= k;
        c.baselineShift *= k;
    };
    for (StyleRun& r : d.runs)
        ch(r.style);
    ch(d.typingStyle);
    for (ParaStyle& p : d.paras) {
        p.indentLeft *= k;
        p.indentRight *= k;
        p.indentFirst *= k;
        p.spaceBefore *= k;
        p.spaceAfter *= k;
    }
}

struct SmartRemap {
    std::vector<std::pair<Layer*, QPolygonF>> items;
    std::vector<std::pair<Layer*, TextData>> texts;
    SmartRemap(Document* doc, const std::function<QPointF(const QPointF&)>& map)
    {
        auto mapPath = [&](VectorPath& vp) {
            for (SubPath& sp : vp.subs)
                for (PathPoint& pt : sp.pts) {
                    pt.p = map(pt.p);
                    pt.in = map(pt.in);
                    pt.out = map(pt.out);
                }
        };
        // The same change as a matrix, for type layers (they stay editable).
        const QPointF o = map(QPointF(0, 0)), ex = map(QPointF(1, 0)) - o, ey = map(QPointF(0, 1)) - o;
        const QTransform t(ex.x(), ex.y(), ey.x(), ey.y(), o.x(), o.y());
        const bool moveOnly = QLineF(ex, QPointF(1, 0)).length() < 1e-9 && QLineF(ey, QPointF(0, 1)).length() < 1e-9;
        forEachLayer(doc->root(), [&](Layer* l) {
            if (l->text && !moveOnly) { // (a moved type layer is understood from its offset)
                TextData d = TextTool::currentData(l);
                d.transform = d.transform * t;
                texts.push_back({l, d});
            }
            if (l->frameShape)
                l->frameRect = t.mapRect(QRectF(l->frameRect)).toRect();
            if (l->isArtboard())
                l->artboard = t.mapRect(QRectF(l->artboard)).toRect();
            if (l->shape) {
                ShapeData sd = Shapes::current(*l);
                mapPath(sd.path);
                const QPolygonF box = QPolygonF(sd.box);
                QRectF nb;
                for (const QPointF& p : box)
                    nb |= QRectF(map(p), QSizeF(0, 0));
                sd.box = nb;
                shapes.push_back({l, sd});
            }
            if (l->vmask) {
                VectorPath vp = l->vmask->path;
                mapPath(vp);
                vmasks.push_back({l, vp});
            }
            if (!l->smart)
                return;
            QPolygonF q = l->smart->currentQuad(*l);
            for (QPointF& p : q)
                p = map(p);
            items.push_back({l, q});
        });
        if (doc->root()->slices) {
            SliceList sl = *doc->root()->slices;
            for (Slice& s : sl.items)
                s.rect = t.mapRect(QRectF(s.rect)).toRect();
            doc->root()->slices = std::make_shared<const SliceList>(sl);
        }
        if (doc->root()->paths) {
            PathList pl = *doc->root()->paths;
            for (NamedPath& np : pl.paths)
                mapPath(np.path);
            doc->root()->paths = std::make_shared<PathList>(pl);
        }
    }
    std::vector<std::pair<Layer*, ShapeData>> shapes;
    std::vector<std::pair<Layer*, VectorPath>> vmasks;
    void apply(Document* doc)
    {
        for (auto& [l, vp] : vmasks)
            l->vmask = VectorMask::withPath(*l->vmask, vp);
        for (auto& [l, q] : items) {
            auto d = std::make_shared<SmartObjectData>(*l->smart);
            d->quad = q;
            SmartObjects::apply(l, d, doc->size());
        }
        for (auto& [l, d] : texts) {
            TextTool::renderInto(doc, l, d);
            l->text = std::make_shared<TextData>(d);
        }
        for (auto& [l, sd] : shapes)
            Shapes::render(l, sd, doc->size());
    }
};

void crop(Document* doc, const QRect& rect, bool deletePixels, const QColor& background, const QString& historyName)
{
    const Document::WholeDocument whole(doc);
    const QPoint shift = -rect.topLeft();
    SmartRemap smart(doc, [&](const QPointF& p) { return p + QPointF(shift); });
    forEachLayer(doc->root(), [&](Layer* l) {
        l->offset += shift;
        l->mask.offset += shift;
        const QRect canvas(QPoint(0, 0), rect.size());
        if (!l->isGroup && !l->image.isNull()) {
            if (l->isBackground) {
                // Background always fills the canvas exactly; new areas get the background colour.
                QImage img(rect.size(), QImage::Format_ARGB32_Premultiplied);
                img.fill(background);
                QPainter p(&img);
                p.drawImage(l->offset, l->image);
                p.end();
                l->image = img;
                l->offset = QPoint(0, 0);
            } else if (deletePixels) {
                const QRect keep = l->bounds().intersected(canvas);
                if (keep.isEmpty()) {
                    l->image = QImage(1, 1, QImage::Format_ARGB32_Premultiplied);
                    l->image.fill(Qt::transparent);
                    l->offset = QPoint(0, 0);
                } else {
                    l->image = l->image.copy(keep.translated(-l->offset));
                    l->offset = keep.topLeft();
                }
            }
        }
        if (!l->mask.image.isNull() && deletePixels) {
            const QRect keep = l->mask.bounds().intersected(canvas);
            if (!keep.isEmpty()) {
                l->mask.image = l->mask.image.copy(keep.translated(-l->mask.offset));
                l->mask.offset = keep.topLeft();
            }
        }
    });
    Channels::remap(doc, [&rect](const QImage& img) {
        QImage out(rect.size(), QImage::Format_Grayscale8);
        out.fill(0);
        const QRect both = rect & img.rect();
        for (int y = both.top(); y <= both.bottom(); ++y)
            std::memcpy(out.scanLine(y - rect.top()) + (both.left() - rect.left()), img.constScanLine(y) + both.left(),
                        size_t(both.width()));
        return out;
    });
    doc->setCanvasSize(rect.size());
    smart.apply(doc);
    doc->commit(historyName);
}

namespace {
// Draws every pixel layer and mask through `t` onto a new canvas of `size`.
void remapLayers(Document* doc, const QTransform& t, const QSize& size, const QColor& background)
{
    const int bits = HighBit::depth(doc);
    forEachLayer(doc->root(), [&](Layer* l) {
        if (!l->isBackground) {
            // Type, shapes and smart objects stay editable; masks follow along.
            LayerTransform::apply(doc, l, t, false);
            return;
        }
        bool moved = false;
        if (!l->isGroup && !l->image.isNull() && bits > 8 && HighBit::has(*l)) {
            // Deep layers: move the 16/32-bit pixels and make the 8-bit copy from them.
            const QImage deep = HighBit::mergedHi(*l);
            QImage hi(size, HighBit::isFloatImage(deep) ? QImage::Format_RGBA32FPx4_Premultiplied : QImage::Format_RGBA64_Premultiplied);
            hi.fill(l->isBackground ? background : QColor(Qt::transparent));
            QPainter p(&hi);
            if (p.isActive()) {
                p.setRenderHint(QPainter::SmoothPixmapTransform);
                p.setTransform(QTransform::fromTranslate(l->offset.x(), l->offset.y()) * t);
                p.drawImage(0, 0, deep);
                p.end();
                l->offset = QPoint(0, 0);
                HighBit::setHi(l, hi, bits);
                moved = true;
            }
        }
        if (!moved && !l->isGroup && !l->image.isNull()) {
            QImage img(size, QImage::Format_ARGB32_Premultiplied);
            img.fill(l->isBackground ? background : QColor(Qt::transparent));
            QPainter p(&img);
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.setTransform(QTransform::fromTranslate(l->offset.x(), l->offset.y()) * t);
            p.drawImage(0, 0, l->image);
            p.end();
            l->image = img;
            l->offset = QPoint(0, 0);
        }
        if (!l->mask.image.isNull()) {
            QImage m(size, QImage::Format_ARGB32_Premultiplied);
            const int def = l->mask.defaultColor;
            m.fill(QColor(def, def, def));
            QPainter p(&m);
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.setTransform(QTransform::fromTranslate(l->mask.offset.x(), l->mask.offset.y()) * t);
            p.drawImage(0, 0, l->mask.image.convertToFormat(QImage::Format_RGB32));
            p.end();
            l->mask.image = m.convertToFormat(QImage::Format_Grayscale8);
            l->mask.offset = QPoint(0, 0);
        }
    });
    Channels::remap(doc, [&](const QImage& img) {
        QImage m(size, QImage::Format_RGB32);
        m.fill(Qt::black);
        QPainter p(&m);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.setTransform(t);
        p.drawImage(0, 0, img.convertToFormat(QImage::Format_RGB32));
        p.end();
        return m.convertToFormat(QImage::Format_Grayscale8);
    });
    if (doc->root()->paths) {
        PathList pl = *doc->root()->paths;
        for (NamedPath& np : pl.paths)
            np.path.transform(t);
        doc->root()->paths = std::make_shared<PathList>(pl);
    }
    doc->setSelection(QImage(), "Deselect", false);
    doc->setCanvasSize(size);
}
} // namespace

void rotateCanvasArbitrary(Document* doc, double degrees, bool keepSize, const QColor& background)
{
    const Document::WholeDocument whole(doc);
    const QSizeF old(doc->size());
    QTransform rot;
    rot.rotate(degrees);
    const QRectF bounds = rot.mapRect(QRectF(QPointF(0, 0), old).translated(-old.width() / 2, -old.height() / 2));
    const QSize size = keepSize ? doc->size() : bounds.size().toSize();
    QTransform t = QTransform::fromTranslate(-old.width() / 2, -old.height() / 2) * rot *
                   QTransform::fromTranslate(size.width() / 2.0, size.height() / 2.0);
    remapLayers(doc, t, size, background);
    doc->commit(keepSize ? "Straighten" : "Rotate Canvas");
}

void perspectiveCrop(Document* doc, const QPolygonF& quad, const QSize& size, const QString& historyName)
{
    const Document::WholeDocument whole(doc);
    QTransform t;
    if (quad.size() != 4 || !QTransform::quadToQuad(quad, QPolygonF({QPointF(0, 0), QPointF(size.width(), 0), QPointF(size.width(), size.height()), QPointF(0, size.height())}), t))
        return;
    remapLayers(doc, t, size, Qt::white);
    doc->commit(historyName);
}

void cropToSelection(Document* doc, const QColor& background)
{
    const QRect r = doc->selectionBounds();
    if (!r.isEmpty())
        crop(doc, r, true, background);
}

void resizeImage(Document* doc, const QSize& size, bool smooth, const std::function<QImage(Layer*, const QSize&)>& scaler,
                 const QString& historyName)
{
    ResizeOptions o;
    o.method = smooth ? Resample::Automatic : Resample::Nearest;
    o.scaler = scaler;
    resizeImage(doc, size, o, historyName);
}

void resizeImage(Document* doc, const QSize& size, const ResizeOptions& o, const QString& historyName)
{
    const Document::WholeDocument whole(doc);
    if (size.isEmpty())
        return;
    const double sx = double(size.width()) / doc->width();
    const double sy = double(size.height()) / doc->height();
    const double k = std::sqrt(sx * sy);
    const int bits = HighBit::depth(doc);
    const auto method = Resample::resolve(Resample::Method(o.method), k > 1);
    auto scale = [&](const QImage& img, const QSize& to) { return Resample::scale(img, to, method, o.noiseReduction); };
    auto scaleRect = [&](const QRect& r) {
        const int x0 = int(std::floor(r.left() * sx + 1e-6)), y0 = int(std::floor(r.top() * sy + 1e-6));
        const int x1 = int(std::ceil((r.right() + 1) * sx - 1e-6)), y1 = int(std::ceil((r.bottom() + 1) * sy - 1e-6));
        return QRect(QPoint(x0, y0), QSize(std::max(1, x1 - x0), std::max(1, y1 - y0)));
    };
    SmartRemap smart(doc, [&](const QPointF& p) { return QPointF(p.x() * sx, p.y() * sy); });
    forEachLayer(doc->root(), [&](Layer* l) {
        const bool redrawn = l->text || l->shape || (l->smart && !l->smart->source.isNull()); // by SmartRemap
        if (!l->isGroup && !l->image.isNull() && !redrawn) {
            const QRect r = scaleRect(l->bounds());
            const QImage own = o.scaler ? o.scaler(l, r.size()) : QImage();
            if (!own.isNull()) {
                l->image = scale(own.convertToFormat(QImage::Format_ARGB32_Premultiplied), r.size());
                l->hi = QImage();
                l->offset = r.topLeft();
            } else if (bits > 8 && HighBit::has(*l)) {
                const QImage deep = scale(HighBit::mergedHi(*l), r.size());
                l->offset = r.topLeft();
                HighBit::setHi(l, deep, bits);
            } else {
                l->image = scale(l->image, r.size());
                l->offset = r.topLeft();
            }
        }
        if (!l->mask.image.isNull()) {
            const QRect r = scaleRect(l->mask.bounds());
            l->mask.image = scale(l->mask.image, r.size());
            l->mask.offset = r.topLeft();
        }
        l->mask.feather *= k;
        if (l->vmask && l->vmask->feather > 0) {
            const VectorMask& v = *l->vmask;
            l->vmask = VectorMask::make(v.path, v.invert, v.enabled, v.density, v.feather * k);
        }
        if (o.scaleStyles && l->style)
            l->style = std::make_shared<LayerStyle>(l->style->scaled(k));
        if (l->fill && l->fill->type == FillData::Pattern) {
            FillData f = *l->fill;
            f.scale *= k;
            l->fill = std::make_shared<FillData>(f);
        }
    });
    for (auto& [l, sd] : smart.shapes) {
        sd.stroke.width *= k;
        sd.radius *= k;
        sd.lineWeight *= k;
        if (sd.fill.type == FillData::Pattern)
            sd.fill.scale *= k;
    }
    Channels::remap(doc, [&](const QImage& img) { return scale(img, size); });
    std::vector<Guide> guides = doc->guides();
    for (Guide& g : guides)
        g.pos *= g.vertical ? sx : sy;
    if (!guides.empty())
        doc->setGuides(guides);
    doc->setCanvasSize(size);
    if (o.dpi > 0 && o.dpi != doc->dpi()) {
        for (auto& [l, d] : smart.texts)
            rescaleType(d, doc->dpi() / o.dpi);
        doc->setDpi(o.dpi);
    }
    smart.apply(doc);
    doc->commit(historyName);
}

void changeResolution(Document* doc, double dpi, const QString& historyName)
{
    if (dpi <= 0 || dpi == doc->dpi())
        return;
    const double k = doc->dpi() / dpi;
    forEachLayer(doc->root(), [&](Layer* l) {
        if (!l->text)
            return;
        auto d = std::make_shared<TextData>(*l->text);
        rescaleType(*d, k);
        l->text = d; // (the pixels are already right)
    });
    doc->setDpi(dpi);
    doc->commit(historyName);
}

void resizeCanvas(Document* doc, const QSize& size, const QPoint& anchor, const QColor& background)
{
    // anchor: -1/0/1 for left/centre/right and top/middle/bottom
    const int dx = anchor.x() < 0 ? 0 : anchor.x() > 0 ? size.width() - doc->width() : (size.width() - doc->width()) / 2;
    const int dy = anchor.y() < 0 ? 0 : anchor.y() > 0 ? size.height() - doc->height() : (size.height() - doc->height()) / 2;
    crop(doc, QRect(QPoint(-dx, -dy), size), false, background, "Canvas Size");
}

void rotateCanvas(Document* doc, int degrees)
{
    const Document::WholeDocument whole(doc);
    const QSize old = doc->size();
    const QSize newSize = (degrees == 180) ? old : old.transposed();
    QTransform t;
    t.rotate(degrees);
    // Map a rectangle from old document space to new document space.
    auto mapRect = [&](const QRect& r) {
        QRect m = t.mapRect(QRectF(r)).toAlignedRect();
        const QRect canvas = t.mapRect(QRectF(QPoint(0, 0), old)).toAlignedRect();
        return m.translated(-canvas.topLeft());
    };
    const QPointF canvasTl = t.mapRect(QRectF(QPoint(0, 0), old)).topLeft();
    SmartRemap smart(doc, [&](const QPointF& p) { return t.map(p) - canvasTl; });
    forEachLayer(doc->root(), [&](Layer* l) {
        if (!l->isGroup && !l->image.isNull()) {
            const QRect r = mapRect(l->bounds());
            l->image = l->image.transformed(t, Qt::FastTransformation);
            l->offset = r.topLeft();
        }
        if (!l->mask.image.isNull()) {
            const QRect r = mapRect(l->mask.bounds());
            l->mask.image = transformMask(l->mask.image, t);
            l->mask.offset = r.topLeft();
        }
    });
    Channels::remap(doc, [&t](const QImage& img) { return transformMask(img, t); });
    doc->setCanvasSize(newSize);
    smart.apply(doc);
    doc->commit(degrees == 180 ? "Rotate 180°" : degrees == 90 ? "Rotate 90° Clockwise" : "Rotate 90° Counter Clockwise");
}

void flipCanvas(Document* doc, bool horizontal)
{
    const Document::WholeDocument whole(doc);
    const int W = doc->width(), H = doc->height();
    SmartRemap smart(doc, [&](const QPointF& p) { return horizontal ? QPointF(W - p.x(), p.y()) : QPointF(p.x(), H - p.y()); });
    forEachLayer(doc->root(), [&](Layer* l) {
        if (!l->isGroup && !l->image.isNull()) {
            const QRect b = l->bounds();
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
            l->image = l->image.flipped(horizontal ? Qt::Horizontal : Qt::Vertical);
#else
            l->image = l->image.mirrored(horizontal, !horizontal);
#endif
            l->offset = horizontal ? QPoint(W - b.right() - 1, b.top()) : QPoint(b.left(), H - b.bottom() - 1);
        }
        if (!l->mask.image.isNull()) {
            const QRect b = l->mask.bounds();
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
            l->mask.image = l->mask.image.flipped(horizontal ? Qt::Horizontal : Qt::Vertical);
#else
            l->mask.image = l->mask.image.mirrored(horizontal, !horizontal);
#endif
            l->mask.offset = horizontal ? QPoint(W - b.right() - 1, b.top()) : QPoint(b.left(), H - b.bottom() - 1);
        }
    });
    smart.apply(doc);
    Channels::remap(doc, [horizontal](const QImage& img) { return img.mirrored(horizontal, !horizontal); });
    doc->setSelection(QImage(), "Deselect", false);
    doc->commit(horizontal ? "Flip Canvas Horizontal" : "Flip Canvas Vertical");
}

// ------------------------------------------------------------------ adjustments

Lut identityLut()
{
    Lut l;
    for (int i = 0; i < 256; ++i)
        l[size_t(i)] = uchar(i);
    return l;
}

QImage applyLuts(const QImage& base, const ChannelLuts& luts, const Layer* layer, const Document* doc)
{
    return mapPixels(base, layer, doc, [&](int& r, int& g, int& b) {
        r = luts.r[size_t(r)];
        g = luts.g[size_t(g)];
        b = luts.b[size_t(b)];
    });
}

namespace {
void rgbToHsl(int r, int g, int b, double& h, double& s, double& l)
{
    const double rf = r / 255.0, gf = g / 255.0, bf = b / 255.0;
    const double mx = std::max({rf, gf, bf}), mn = std::min({rf, gf, bf});
    l = (mx + mn) / 2;
    if (mx == mn) {
        h = s = 0;
        return;
    }
    const double d = mx - mn;
    s = l > 0.5 ? d / (2 - mx - mn) : d / (mx + mn);
    if (mx == rf) h = (gf - bf) / d + (gf < bf ? 6 : 0);
    else if (mx == gf) h = (bf - rf) / d + 2;
    else h = (rf - gf) / d + 4;
    h /= 6;
}

double hue2rgb(double p, double q, double t)
{
    if (t < 0) t += 1;
    if (t > 1) t -= 1;
    if (t < 1.0 / 6) return p + (q - p) * 6 * t;
    if (t < 0.5) return q;
    if (t < 2.0 / 3) return p + (q - p) * (2.0 / 3 - t) * 6;
    return p;
}

void hslToRgb(double h, double s, double l, int& r, int& g, int& b)
{
    if (s <= 0) {
        r = g = b = int(std::lround(l * 255));
        return;
    }
    const double q = l < 0.5 ? l * (1 + s) : l + s - l * s;
    const double p = 2 * l - q;
    r = int(std::lround(hue2rgb(p, q, h + 1.0 / 3) * 255));
    g = int(std::lround(hue2rgb(p, q, h) * 255));
    b = int(std::lround(hue2rgb(p, q, h - 1.0 / 3) * 255));
}
} // namespace

QImage applyHueSaturation(const QImage& base, int hue, int saturation, int lightness, bool colorize,
                          const Layer* layer, const Document* doc)
{
    return mapPixels(base, layer, doc, [&](int& r, int& g, int& b) {
        double h, s, l;
        rgbToHsl(r, g, b, h, s, l);
        if (colorize) {
            h = ((hue < 0 ? hue + 360 : hue) % 360) / 360.0;
            s = std::clamp(saturation, 0, 100) / 100.0;
        } else {
            h = std::fmod(h + hue / 360.0 + 1.0, 1.0);
            const double sf = saturation / 100.0;
            s = sf >= 0 ? s + (1 - s) * sf * s : s * (1 + sf); // stronger boost for already-coloured pixels
            s = std::clamp(s, 0.0, 1.0);
        }
        const double lf = lightness / 100.0;
        l = lf >= 0 ? l + (1 - l) * lf : l * (1 + lf);
        hslToRgb(h, s, std::clamp(l, 0.0, 1.0), r, g, b);
        r = std::clamp(r, 0, 255);
        g = std::clamp(g, 0, 255);
        b = std::clamp(b, 0, 255);
    });
}

QImage applyDesaturate(const QImage& base, const Layer* layer, const Document* doc)
{
    return mapPixels(base, layer, doc, [](int& r, int& g, int& b) {
        const int l = (std::max({r, g, b}) + std::min({r, g, b})) / 2;
        r = g = b = l;
    });
}

Lut levelsLut(int inBlack, int inWhite, double gamma, int outBlack, int outWhite)
{
    Lut l;
    inWhite = std::max(inWhite, inBlack + 1);
    for (int i = 0; i < 256; ++i) {
        double v = std::clamp((i - inBlack) / double(inWhite - inBlack), 0.0, 1.0);
        v = std::pow(v, 1.0 / std::max(0.01, gamma));
        l[size_t(i)] = uchar(std::clamp(int(std::lround(outBlack + v * (outWhite - outBlack))), 0, 255));
    }
    return l;
}

Lut brightnessContrastLut(int brightness, int contrast)
{
    Lut l;
    // Brightness shifts midtones more than shadows/highlights; contrast pivots around the middle.
    const double c = contrast >= 0 ? 1.0 + contrast / 100.0 * 2.0 : 1.0 + contrast / 100.0;
    for (int i = 0; i < 256; ++i) {
        double v = i / 255.0;
        if (brightness != 0) {
            const double g = std::pow(2.0, -brightness / 100.0);
            v = std::pow(v, g);
        }
        v = (v - 0.5) * c + 0.5;
        l[size_t(i)] = uchar(std::clamp(int(std::lround(v * 255)), 0, 255));
    }
    return l;
}

Lut curveLut(const std::vector<QPointF>& pts)
{
    Lut l;
    const size_t n = pts.size();
    if (n < 2) {
        return identityLut();
    }
    // Monotone cubic (Fritsch–Carlson) interpolation keeps the curve from overshooting.
    std::vector<double> xs(n), ys(n), m(n), d(n - 1);
    for (size_t i = 0; i < n; ++i) {
        xs[i] = pts[i].x();
        ys[i] = pts[i].y();
    }
    for (size_t i = 0; i + 1 < n; ++i)
        d[i] = (ys[i + 1] - ys[i]) / std::max(1e-6, xs[i + 1] - xs[i]);
    m[0] = d[0];
    m[n - 1] = d[n - 2];
    for (size_t i = 1; i + 1 < n; ++i)
        m[i] = (d[i - 1] * d[i] <= 0) ? 0 : (d[i - 1] + d[i]) / 2;
    for (size_t i = 0; i + 1 < n; ++i) {
        if (d[i] == 0) {
            m[i] = m[i + 1] = 0;
            continue;
        }
        const double a = m[i] / d[i], b = m[i + 1] / d[i];
        const double s = a * a + b * b;
        if (s > 9) {
            const double t = 3 / std::sqrt(s);
            m[i] = t * a * d[i];
            m[i + 1] = t * b * d[i];
        }
    }
    for (int x = 0; x < 256; ++x) {
        double y;
        if (x <= xs[0]) {
            y = ys[0];
        } else if (x >= xs[n - 1]) {
            y = ys[n - 1];
        } else {
            size_t i = 0;
            while (i + 1 < n && xs[i + 1] < x)
                ++i;
            const double h = xs[i + 1] - xs[i];
            const double t = (x - xs[i]) / h;
            const double t2 = t * t, t3 = t2 * t;
            y = (2 * t3 - 3 * t2 + 1) * ys[i] + (t3 - 2 * t2 + t) * h * m[i] + (-2 * t3 + 3 * t2) * ys[i + 1]
                + (t3 - t2) * h * m[i + 1];
        }
        l[size_t(x)] = uchar(std::clamp(int(std::lround(y)), 0, 255));
    }
    return l;
}

std::array<int, 256> histogram(const QImage& image, int channel)
{
    std::array<int, 256> h{};
    for (int y = 0; y < image.height(); ++y) {
        const QRgb* line = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            const QRgb p = unpremul(line[x]);
            if (qAlpha(p) == 0)
                continue;
            int v;
            switch (channel) {
            case 1: v = qRed(p); break;
            case 2: v = qGreen(p); break;
            case 3: v = qBlue(p); break;
            default: v = (qRed(p) * 30 + qGreen(p) * 59 + qBlue(p) * 11) / 100; break;
            }
            ++h[size_t(v)];
        }
    }
    return h;
}

} // namespace ImageOps
