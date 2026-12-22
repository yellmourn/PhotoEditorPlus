#include "Fade.h"

#include "Compositor.h"
#include "Document.h"
#include "HighBit.h"
#include "Layer.h"

#include <QColor>
#include <algorithm>
#include <cstring>
#include <functional>
#include <vector>

namespace Fade {

namespace {

const Layer* findIn(const Layer* g, quint64 id)
{
    for (const auto& c : g->children) {
        if (c->id() == id)
            return c.get();
        if (const Layer* f = findIn(c.get(), id))
            return f;
    }
    return nullptr;
}

int countLayers(const Layer* g)
{
    int n = 0;
    for (const auto& c : g->children)
        n += 1 + countLayers(c.get());
    return n;
}

// The layer's pixels laid out over `rect`, at the document's depth.
QImage pixels(const Layer& l, const QRect& rect, int bits)
{
    if (bits > 8) {
        const QImage deep = bits == 32 ? HighBit::mergedFloat(l, l.image) : HighBit::merged16(l, l.image);
        QImage out(rect.size(), deep.format());
        out.fill(Qt::transparent);
        const int bpp = deep.depth() / 8;
        const QPoint o = l.offset - rect.topLeft();
        for (int y = 0; y < deep.height(); ++y)
            std::memcpy(out.scanLine(y + o.y()) + qsizetype(o.x()) * bpp, deep.constScanLine(y), size_t(deep.width()) * bpp);
        return out;
    }
    return l.image.copy(rect.translated(-l.offset)).convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

QImage maskPixels(const Layer& l, const QRect& rect)
{
    LayerMask m = l.mask;
    m.ensureCovers(rect);
    return m.image.copy(rect.translated(-m.offset));
}

void blend(BlendMode m, const float* b, const float* s, float* out)
{
    if (m == BlendMode::Hue || m == BlendMode::Saturation || m == BlendMode::Color || m == BlendMode::Luminosity) {
        auto c1 = [](float v) { return std::clamp(v, 0.f, 1.f); };
        float bh, bs, bl, sh, ss, sl;
        QColor::fromRgbF(c1(b[0]), c1(b[1]), c1(b[2])).getHslF(&bh, &bs, &bl);
        QColor::fromRgbF(c1(s[0]), c1(s[1]), c1(s[2])).getHslF(&sh, &ss, &sl);
        bh = std::max(0.f, bh);
        sh = std::max(0.f, sh);
        const QColor c = m == BlendMode::Hue ? QColor::fromHslF(sh, bs, bl)
                         : m == BlendMode::Saturation ? QColor::fromHslF(bh, ss, bl)
                         : m == BlendMode::Color ? QColor::fromHslF(sh, ss, bl)
                                                 : QColor::fromHslF(bh, bs, sl);
        out[0] = c.redF();
        out[1] = c.greenF();
        out[2] = c.blueF();
        return;
    }
    for (int i = 0; i < 3; ++i)
        out[i] = Compositor::blendSeparable(m, b[i], s[i]);
}

// One pixel, premultiplied 0..1 values.
void mixPixel(const float* b, const float* a, float* out, float opacity, BlendMode m)
{
    float src[4] = {a[0], a[1], a[2], a[3]};
    if (m != BlendMode::Normal && a[3] > 0 && b[3] > 0) {
        const float cb[3] = {b[0] / b[3], b[1] / b[3], b[2] / b[3]}, cs[3] = {a[0] / a[3], a[1] / a[3], a[2] / a[3]};
        float r[3];
        blend(m, cb, cs, r);
        for (int i = 0; i < 3; ++i) // where the layer was see-through, the new colour stays plain
            src[i] = ((1 - b[3]) * cs[i] + b[3] * r[i]) * a[3];
    }
    for (int i = 0; i < 4; ++i)
        out[i] = b[i] + (src[i] - b[i]) * opacity;
}

} // namespace

State find(Document* doc, QString* why)
{
    State s;
    auto fail = [&](const QString& text) {
        if (why)
            *why = text;
        return s;
    };
    Layer* l = doc ? doc->activeLayer() : nullptr;
    const int now = doc ? doc->historyIndex() : -1;
    const QString need = "Fade works right after a filter, an adjustment, a fill or a brush stroke.";
    if (!l || l->isGroup || now < 1 || doc->activeSnapshot() >= 0)
        return fail(need);
    if (l->text || l->shape || l->smart)
        return fail("Fade changes pixels, so it doesn't work on type, shapes or smart objects. For a smart filter, change its opacity instead.");
    const Document::HistoryEntry* e = doc->stateAt(now - 1, -1);
    if (!e || e->size != doc->size() || countLayers(e->root.get()) != countLayers(doc->root()))
        return fail(need);
    const Layer* old = findIn(e->root.get(), l->id());
    if (!old || old->locks != l->locks || old->opacity != l->opacity || old->blend != l->blend || old->visible != l->visible || old->text ||
        old->shape || old->smart)
        return fail(need);
    const int bits = HighBit::depth(doc);
    const bool pixelsChanged = old->image.cacheKey() != l->image.cacheKey() && !old->image.isNull() && !l->image.isNull();
    const bool maskChanged = old->mask.image.cacheKey() != l->mask.image.cacheKey() && !old->mask.image.isNull() && !l->mask.image.isNull();
    if (maskChanged && (!pixelsChanged || (old->bounds() == l->bounds() && old->image == l->image))) {
        if (old->mask.defaultColor != l->mask.defaultColor)
            return fail(need);
        s.mask = true;
        s.rect = old->mask.bounds() | l->mask.bounds();
        s.before = maskPixels(*old, s.rect);
        s.after = maskPixels(*l, s.rect);
    } else if (pixelsChanged) {
        s.rect = old->bounds() | l->bounds();
        s.before = pixels(*old, s.rect, bits);
        s.after = pixels(*l, s.rect, bits);
    }
    if (s.before.isNull() || s.before == s.after)
        return fail(need);
    // A moved or transformed layer isn't something to fade.
    static const QStringList moves = {"Move", "Free Transform", "Warp", "Nudge", "Fade"};
    const QString name = doc->history()[size_t(now)].name;
    for (const QString& m : moves)
        if (name.startsWith(m))
            return fail(need);
    s.step = name;
    s.layer = l->id();
    s.ok = true;
    return s;
}

QImage mix(const State& s, double opacity, int blendMode)
{
    const float op = float(std::clamp(opacity, 0.0, 1.0));
    const BlendMode m = BlendMode(blendMode);
    QImage out(s.before.size(), s.before.format());
    const int w = out.width();
    for (int y = 0; y < out.height(); ++y) {
        const uchar *b = s.before.constScanLine(y), *a = s.after.constScanLine(y);
        uchar* o = out.scanLine(y);
        for (int x = 0; x < w; ++x) {
            float pb[4], pa[4], po[4];
            switch (out.format()) {
            case QImage::Format_Grayscale8: {
                const float vb[4] = {b[x] / 255.f, b[x] / 255.f, b[x] / 255.f, 1}, va[4] = {a[x] / 255.f, a[x] / 255.f, a[x] / 255.f, 1};
                mixPixel(vb, va, po, op, m);
                o[x] = uchar(std::clamp(po[0], 0.f, 1.f) * 255.f + 0.5f);
                break;
            }
            case QImage::Format_RGBA32FPx4_Premultiplied:
                mixPixel(reinterpret_cast<const float*>(b) + x * 4, reinterpret_cast<const float*>(a) + x * 4, po, op, m);
                std::copy(po, po + 4, reinterpret_cast<float*>(o) + x * 4);
                break;
            case QImage::Format_RGBA64_Premultiplied: {
                const quint16 *qb = reinterpret_cast<const quint16*>(b) + x * 4, *qa = reinterpret_cast<const quint16*>(a) + x * 4;
                for (int i = 0; i < 4; ++i) {
                    pb[i] = qb[i] / 65535.f;
                    pa[i] = qa[i] / 65535.f;
                }
                mixPixel(pb, pa, po, op, m);
                quint16* q = reinterpret_cast<quint16*>(o) + x * 4;
                po[3] = std::clamp(po[3], 0.f, 1.f);
                for (int i = 0; i < 4; ++i)
                    q[i] = quint16(std::clamp(po[i], 0.f, po[3]) * 65535.f + 0.5f);
                break;
            }
            default: {
                const QRgb qb = reinterpret_cast<const QRgb*>(b)[x], qa = reinterpret_cast<const QRgb*>(a)[x];
                if (qb == qa && m == BlendMode::Normal) {
                    reinterpret_cast<QRgb*>(o)[x] = qb;
                    break;
                }
                const int cb[4] = {qRed(qb), qGreen(qb), qBlue(qb), qAlpha(qb)}, ca[4] = {qRed(qa), qGreen(qa), qBlue(qa), qAlpha(qa)};
                for (int i = 0; i < 4; ++i) {
                    pb[i] = cb[i] / 255.f;
                    pa[i] = ca[i] / 255.f;
                }
                mixPixel(pb, pa, po, op, m);
                po[3] = std::clamp(po[3], 0.f, 1.f);
                auto c8 = [&](int i) { return int(std::clamp(po[i], 0.f, po[3]) * 255.f + 0.5f); };
                reinterpret_cast<QRgb*>(o)[x] = qRgba(c8(0), c8(1), c8(2), c8(3));
            }
            }
        }
    }
    return out;
}

void show(Document* doc, const State& s, double opacity, int blendMode)
{
    Layer* l = doc ? doc->findLayer(s.layer) : nullptr;
    if (!l || !s.ok)
        return;
    const QImage img = mix(s, opacity, blendMode);
    if (s.mask) {
        l->mask.image = img;
        l->mask.offset = s.rect.topLeft();
    } else {
        l->offset = s.rect.topLeft();
        if (img.format() == QImage::Format_ARGB32_Premultiplied) {
            l->image = img;
            l->hi = QImage();
        } else {
            HighBit::setHi(l, img, HighBit::depth(doc));
        }
    }
    doc->refresh(s.mask ? QRect() : s.rect);
}

} // namespace Fade
