#include "HighBit.h"

#include "Channels.h"
#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"

#include <cmath>

namespace HighBit {
namespace {
thread_local qint64 t_lastKey = 0;
thread_local QImage t_last16;

// FilterScope state (one filter run on this thread at a time).
thread_local int t_scope = 0;
thread_local qint64 t_filterKey = 0;
thread_local QImage t_filterImg; // Format_RGBA32FPx4_Premultiplied

QImage floatFrom8(const QImage& image8)
{
    return image8.convertToFormat(QImage::Format_ARGB32_Premultiplied).convertToFormat(QImage::Format_RGBA32FPx4_Premultiplied);
}
} // namespace

int depth(const Document* doc)
{
    return doc ? Channels::setup(doc).depth : 8;
}

bool isDeep(const Document* doc)
{
    return depth(doc) >= 16;
}

bool isFloat(const Document* doc)
{
    return depth(doc) == 32;
}

bool has(const Layer& l)
{
    return !l.hi.isNull() && !l.image.isNull();
}

QImage mergedFloat(const Layer& l, const QImage& image8In)
{
    const QImage image8 = image8In.format() == QImage::Format_ARGB32_Premultiplied
                              ? image8In
                              : image8In.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage out = floatFrom8(image8);
    if (!has(l) || out.isNull())
        return out;
    for (int y = 0; y < image8.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(image8.constScanLine(y));
        float* o = reinterpret_cast<float*>(out.scanLine(y));
        for (int x = 0; x < image8.width(); ++x)
            pixelF(l.hi, l.hiOffset, l.offset, image8.size(), x, y, s[x], o + size_t(x) * 4);
    }
    return out;
}

QImage merged16(const Layer& l, const QImage& image8In)
{
    const QImage image8 = image8In.format() == QImage::Format_ARGB32_Premultiplied
                              ? image8In
                              : image8In.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage out = image8.convertToFormat(QImage::Format_RGBA64_Premultiplied);
    if (!has(l) || out.isNull())
        return out;
    for (int y = 0; y < image8.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(image8.constScanLine(y));
        QRgba64* o = reinterpret_cast<QRgba64*>(out.scanLine(y));
        for (int x = 0; x < image8.width(); ++x) {
            QRgba64 v;
            if (pixel(l, l.hi, l.hiOffset, l.offset, image8.size(), x, y, s[x], &v))
                o[x] = v;
        }
    }
    return out;
}

QImage merged16(const Layer& l)
{
    return merged16(l, l.image);
}

QImage mergedHi(const Layer& l, const QImage& image8)
{
    return isFloatImage(l.hi) ? mergedFloat(l, image8) : merged16(l, image8);
}

QImage mergedHi(const Layer& l)
{
    return mergedHi(l, l.image);
}

QImage to8Image(const QImage& deepIn)
{
    QImage img8(deepIn.size(), QImage::Format_ARGB32_Premultiplied);
    if (isFloatImage(deepIn)) {
        const QImage d = deepIn.convertToFormat(QImage::Format_RGBA32FPx4_Premultiplied);
        for (int y = 0; y < d.height(); ++y) {
            const float* s = reinterpret_cast<const float*>(d.constScanLine(y));
            QRgb* o = reinterpret_cast<QRgb*>(img8.scanLine(y));
            for (int x = 0; x < d.width(); ++x)
                o[x] = to8(s + size_t(x) * 4);
        }
        return img8;
    }
    const QImage d = deepIn.convertToFormat(QImage::Format_RGBA64_Premultiplied);
    for (int y = 0; y < d.height(); ++y) {
        const QRgba64* s = reinterpret_cast<const QRgba64*>(d.constScanLine(y));
        QRgb* o = reinterpret_cast<QRgb*>(img8.scanLine(y));
        for (int x = 0; x < d.width(); ++x)
            o[x] = to8(s[x]);
    }
    return img8;
}

void setHi(Layer* l, const QImage& deep, int bits)
{
    if (bits == 32) {
        l->hi = deep.convertToFormat(QImage::Format_RGBA32FPx4_Premultiplied);
    } else {
        QImage h(deep.size(), QImage::Format_RGBA64_Premultiplied);
        if (isFloatImage(deep)) {
            // Own rounding, so the 8-bit copy made below matches exactly.
            const QImage d = deep.convertToFormat(QImage::Format_RGBA32FPx4_Premultiplied);
            for (int y = 0; y < d.height(); ++y) {
                const float* s = reinterpret_cast<const float*>(d.constScanLine(y));
                QRgba64* o = reinterpret_cast<QRgba64*>(h.scanLine(y));
                for (int x = 0; x < d.width(); ++x)
                    o[x] = to16(s + size_t(x) * 4);
            }
        } else {
            h = deep.convertToFormat(QImage::Format_RGBA64_Premultiplied);
        }
        l->hi = h;
    }
    l->image = to8Image(l->hi);
    l->hiOffset = l->offset;
}

void set16(Layer* l, const QImage& deep)
{
    setHi(l, deep, isFloatImage(deep) || isFloatImage(l->hi) ? 32 : 16);
}

void convert(Document* doc, int bits, double exposure, double gamma)
{
    const int from = depth(doc);
    const float mul = float(std::pow(2.0, exposure / 2.2)); // stops of light, on gamma-encoded values
    const float invGamma = float(1.0 / std::max(0.1, gamma));
    const bool tone = from == 32 && bits < 32 && (std::abs(exposure) > 1e-6 || std::abs(gamma - 1.0) > 1e-6);
    ImageOps::forEachLayer(doc->root(), [bits, tone, mul, invGamma](Layer* l) {
        if (l->image.isNull() || l->isGroup) {
            l->hi = QImage();
            return;
        }
        if (bits == 8 && !tone) {
            l->hi = QImage();
            return;
        }
        QImage f = mergedFloat(*l, l->image);
        if (tone) {
            for (int y = 0; y < f.height(); ++y) {
                float* p = reinterpret_cast<float*>(f.scanLine(y));
                for (int x = 0; x < f.width(); ++x, p += 4) {
                    if (p[3] <= 0.f)
                        continue;
                    for (int c = 0; c < 3; ++c) {
                        const float v = std::max(0.f, p[c] / p[3] * mul);
                        p[c] = std::min(1.f, std::pow(v, invGamma)) * p[3];
                    }
                }
            }
        }
        if (bits == 8) {
            l->image = to8Image(f);
            l->hi = QImage();
            return;
        }
        setHi(l, f, bits);
    });
    ColorSetup cs = Channels::setup(doc);
    cs.depth = bits;
    doc->root()->colorSetup = std::make_shared<const ColorSetup>(cs);
    doc->refresh();
}

void remember(const QImage& out8, const QImage& out16)
{
    t_lastKey = out8.cacheKey();
    t_last16 = out16;
}

void adopt(Layer* l)
{
    if (!l || t_last16.isNull())
        return;
    if (l->image.cacheKey() == t_lastKey && t_last16.size() == l->image.size())
        set16(l, t_last16);
    t_last16 = QImage();
    t_lastKey = 0;
}

FilterScope::FilterScope(const QImage& src8, const QImage& deep)
{
    ++t_scope;
    if (!deep.isNull() && deep.size() == src8.size()) {
        t_filterImg = deep.convertToFormat(QImage::Format_RGBA32FPx4_Premultiplied);
        t_filterKey = src8.cacheKey();
    } else {
        t_filterImg = QImage();
        t_filterKey = 0;
    }
}

FilterScope::~FilterScope()
{
    if (--t_scope == 0) {
        t_filterImg = QImage();
        t_filterKey = 0;
    }
}

QImage FilterScope::result(const QImage& final8In, int bits) const
{
    (void)bits;
    if (t_filterImg.isNull() || t_filterImg.size() != final8In.size())
        return QImage();
    const QImage final8 = final8In.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage out = t_filterImg.copy();
    for (int y = 0; y < out.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(final8.constScanLine(y));
        float* o = reinterpret_cast<float*>(out.scanLine(y));
        for (int x = 0; x < out.width(); ++x, o += 4) {
            if (to8(o) == s[x])
                continue;
            // Changed at 8 bits after the last float step: use the 8-bit value.
            o[0] = qRed(s[x]) / 255.f;
            o[1] = qGreen(s[x]) / 255.f;
            o[2] = qBlue(s[x]) / 255.f;
            o[3] = qAlpha(s[x]) / 255.f;
        }
    }
    return out;
}

bool filterIsDeep(const QImage& img8) { return t_filterKey && t_filterKey == img8.cacheKey() && !t_filterImg.isNull(); }

bool filterSource(const QImage& img8, std::vector<float>& out)
{
    if (t_scope == 0 || t_filterImg.isNull() || img8.cacheKey() != t_filterKey || img8.size() != t_filterImg.size())
        return false;
    const int w = img8.width(), h = img8.height();
    out.resize(size_t(w) * h * 4);
    for (int y = 0; y < h; ++y) {
        const float* s = reinterpret_cast<const float*>(t_filterImg.constScanLine(y));
        std::copy(s, s + size_t(w) * 4, out.data() + size_t(y) * w * 4);
    }
    return true;
}

void filterResult(const QImage& img8, const std::vector<float>& d, int w, int h)
{
    if (t_scope == 0 || t_filterKey == 0 || img8.width() != w || img8.height() != h)
        return;
    QImage f(w, h, QImage::Format_RGBA32FPx4_Premultiplied);
    if (f.isNull())
        return;
    for (int y = 0; y < h; ++y) {
        float* o = reinterpret_cast<float*>(f.scanLine(y));
        std::copy(d.data() + size_t(y) * w * 4, d.data() + size_t(y + 1) * w * 4, o);
    }
    t_filterImg = f;
    t_filterKey = img8.cacheKey();
}

} // namespace HighBit
