#include "Compositor.h"
#include "Channels.h"

#include <atomic>
#include "gpu/GpuCompute.h"

#include <cstring>
#include "HighBit.h"
#include "VectorPath.h"
#include "Preferences.h"
#include "Adjustments.h"
#include "LayerStyle.h"
#include "RawMath.h"
#include "LiveFilter.h"

#include <QtConcurrent/QtConcurrentMap>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

// Layer compositing. Works tile by tile in floating point (non-premultiplied
// colour + alpha) using the standard "source-over with blend function" model:
//   ao = as + ab(1 - as)
//   co = [(1-ab)·as·Cs + as·ab·B(Cb,Cs) + (1-as)·ab·Cb] / ao

namespace {

QSize s_docSize; // size of the document being rendered (fill layers span it)
// Clarity guides: render only the layers below this one (thread_local, so tiles can run in parallel).
thread_local const Layer* t_stopAt = nullptr;
std::atomic<float> s_viewExposureA{0.f}; // 32-bit preview exposure (stops), see setViewExposure
thread_local bool t_hit = false;
QRect s_renderArea;  // the part of the document being drawn (guides patch just that when they can)
bool s_quick = false; // while painting: slow live filters keep their last result (see setQuick)
bool s_stale = false; // ... and one of them did
// Catches the picture a live filter or live mask works on: what is drawn when its layer's turn comes
// (or the layer's own pixels). thread_local, so tiles run in parallel.
struct Capture {
    const Layer* layer = nullptr;
    bool own = false;
    QImage* out = nullptr; // ARGB32 or RGBA32FPx4, premultiplied; its corner sits at `at`
    QPoint at;
};
thread_local Capture t_capture;
int s_guideDepth = 0; // > 0 while drawing a guide (nested guides are not rebuilt then)


struct Px {
    float r, g, b, a;
};

using Buffer = std::vector<Px>;

inline float clamp01(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }

// ---- separable blend functions (per channel)
inline float bColorBurn(float b, float s)
{
    if (b >= 1.f) return 1.f;
    if (s <= 0.f) return 0.f;
    return 1.f - std::min(1.f, (1.f - b) / s);
}
inline float bColorDodge(float b, float s)
{
    if (b <= 0.f) return 0.f;
    if (s >= 1.f) return 1.f;
    return std::min(1.f, b / (1.f - s));
}
inline float bHardLight(float b, float s)
{
    return s <= 0.5f ? b * 2.f * s : 1.f - (1.f - b) * (1.f - (2.f * s - 1.f));
}
inline float bSoftLight(float b, float s)
{
    if (s <= 0.5f)
        return b - (1.f - 2.f * s) * b * (1.f - b);
    return b + (2.f * s - 1.f) * (std::sqrt(b) - b);
}

inline float blendChannel(BlendMode m, float b, float s)
{
    switch (m) {
    case BlendMode::Darken: return std::min(b, s);
    case BlendMode::Multiply: return b * s;
    case BlendMode::ColorBurn: return bColorBurn(b, s);
    case BlendMode::LinearBurn: return std::max(0.f, b + s - 1.f);
    case BlendMode::Lighten: return std::max(b, s);
    case BlendMode::Screen: return b + s - b * s;
    case BlendMode::ColorDodge: return bColorDodge(b, s);
    case BlendMode::LinearDodge: return std::min(1.f, b + s);
    case BlendMode::Overlay: return bHardLight(s, b);
    case BlendMode::SoftLight: return bSoftLight(b, s);
    case BlendMode::HardLight: return bHardLight(b, s);
    case BlendMode::VividLight:
        return s <= 0.5f ? bColorBurn(b, 2.f * s) : bColorDodge(b, 2.f * (s - 0.5f));
    case BlendMode::LinearLight: return clamp01(b + 2.f * s - 1.f);
    case BlendMode::PinLight: return s <= 0.5f ? std::min(b, 2.f * s) : std::max(b, 2.f * s - 1.f);
    case BlendMode::HardMix: return (b + s) >= 1.f ? 1.f : 0.f;
    case BlendMode::Difference: return std::fabs(b - s);
    case BlendMode::Exclusion: return b + s - 2.f * b * s;
    case BlendMode::Subtract: return std::max(0.f, b - s);
    case BlendMode::Divide: return s <= 0.f ? (b <= 0.f ? 0.f : 1.f) : std::min(1.f, b / s);
    default: return s;
    }
}

// ---- non-separable helpers (W3C compositing spec)
inline float lum(float r, float g, float b) { return 0.3f * r + 0.59f * g + 0.11f * b; }

inline void clipColor(float& r, float& g, float& b)
{
    const float l = lum(r, g, b);
    const float n = std::min({r, g, b});
    const float x = std::max({r, g, b});
    if (n < 0.f) {
        const float d = l - n;
        if (d > 1e-6f) { r = l + (r - l) * l / d; g = l + (g - l) * l / d; b = l + (b - l) * l / d; }
    }
    if (x > 1.f) {
        const float d = x - l;
        if (d > 1e-6f) { r = l + (r - l) * (1.f - l) / d; g = l + (g - l) * (1.f - l) / d; b = l + (b - l) * (1.f - l) / d; }
    }
}

inline void setLum(float& r, float& g, float& b, float l)
{
    const float d = l - lum(r, g, b);
    r += d; g += d; b += d;
    clipColor(r, g, b);
}

inline float sat(float r, float g, float b) { return std::max({r, g, b}) - std::min({r, g, b}); }

inline void setSat(float& r, float& g, float& b, float s)
{
    float* c[3] = {&r, &g, &b};
    std::sort(c, c + 3, [](float* x, float* y) { return *x < *y; });
    float& cmin = *c[0];
    float& cmid = *c[1];
    float& cmax = *c[2];
    if (cmax > cmin) {
        cmid = (cmid - cmin) * s / (cmax - cmin);
        cmax = s;
    } else {
        cmid = cmax = 0.f;
    }
    cmin = 0.f;
}

inline void blendPixel(BlendMode m, const Px& bd, const Px& src, float& r, float& g, float& b)
{
    switch (m) {
    case BlendMode::Hue: {
        r = src.r; g = src.g; b = src.b;
        setSat(r, g, b, sat(bd.r, bd.g, bd.b));
        setLum(r, g, b, lum(bd.r, bd.g, bd.b));
        return;
    }
    case BlendMode::Saturation: {
        r = bd.r; g = bd.g; b = bd.b;
        setSat(r, g, b, sat(src.r, src.g, src.b));
        setLum(r, g, b, lum(bd.r, bd.g, bd.b));
        return;
    }
    case BlendMode::Color:
        r = src.r; g = src.g; b = src.b;
        setLum(r, g, b, lum(bd.r, bd.g, bd.b));
        return;
    case BlendMode::Luminosity:
        r = bd.r; g = bd.g; b = bd.b;
        setLum(r, g, b, lum(src.r, src.g, src.b));
        return;
    case BlendMode::DarkerColor:
        if (lum(src.r, src.g, src.b) < lum(bd.r, bd.g, bd.b)) { r = src.r; g = src.g; b = src.b; }
        else { r = bd.r; g = bd.g; b = bd.b; }
        return;
    case BlendMode::LighterColor:
        if (lum(src.r, src.g, src.b) > lum(bd.r, bd.g, bd.b)) { r = src.r; g = src.g; b = src.b; }
        else { r = bd.r; g = bd.g; b = bd.b; }
        return;
    default:
        r = blendChannel(m, bd.r, src.r);
        g = blendChannel(m, bd.g, src.g);
        b = blendChannel(m, bd.b, src.b);
    }
}

// Stable per-pixel noise for Dissolve.
inline float hashNoise(int x, int y)
{
    quint32 h = quint32(x) * 374761393u + quint32(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return (h & 0xFFFFFF) / float(0x1000000);
}

// Composite `src` (already with its final alpha) onto `dst` using mode `m`.
void blendBuffer(Buffer& dst, const Buffer& src, BlendMode m, const QRect& tile)
{
    const int w = tile.width();
    for (size_t i = 0; i < dst.size(); ++i) {
        Px s = src[i];
        if (s.a <= 0.f)
            continue;
        Px& d = dst[i];
        if (m == BlendMode::Dissolve) {
            const int x = tile.left() + int(i) % w, y = tile.top() + int(i) / w;
            if (hashNoise(x, y) >= s.a)
                continue;
            s.a = 1.f;
        }
        if (m == BlendMode::Normal || m == BlendMode::Dissolve || m == BlendMode::PassThrough || d.a <= 0.f) {
            const float ao = s.a + d.a * (1.f - s.a);
            const float kd = d.a * (1.f - s.a);
            d.r = (s.r * s.a + d.r * kd) / ao;
            d.g = (s.g * s.a + d.g * kd) / ao;
            d.b = (s.b * s.a + d.b * kd) / ao;
            d.a = ao;
            continue;
        }
        float br, bg, bb;
        blendPixel(m, d, s, br, bg, bb);
        const float ao = s.a + d.a * (1.f - s.a);
        const float k1 = (1.f - d.a) * s.a, k2 = s.a * d.a, k3 = (1.f - s.a) * d.a;
        d.r = clamp01((k1 * s.r + k2 * br + k3 * d.r) / ao);
        d.g = clamp01((k1 * s.g + k2 * bg + k3 * d.g) / ao);
        d.b = clamp01((k1 * s.b + k2 * bb + k3 * d.b) / ao);
        d.a = ao;
    }
}

// GIMP-style layers: the colours are mixed in linear light (sRGB decoded), then encoded again.
inline float toLin(float v)
{
    static const std::vector<float> lut = [] {
        std::vector<float> t(4097);
        for (int i = 0; i <= 4096; ++i) {
            const double c = i / 4096.0;
            t[size_t(i)] = float(c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4));
        }
        return t;
    }();
    const float f = clamp01(v) * 4096.f;
    const int i = std::min(4095, int(f));
    return lut[size_t(i)] + (lut[size_t(i + 1)] - lut[size_t(i)]) * (f - i);
}

inline float toGamma(float v)
{
    // Looked up on a square-root scale, which is dense near black where the curve is steep.
    static const std::vector<float> lut = [] {
        std::vector<float> t(4097);
        for (int i = 0; i <= 4096; ++i) {
            const double c = (i / 4096.0) * (i / 4096.0);
            t[size_t(i)] = float(c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055);
        }
        return t;
    }();
    const float f = std::sqrt(clamp01(v)) * 4096.f;
    const int i = std::min(4095, int(f));
    return clamp01(lut[size_t(i)] + (lut[size_t(i + 1)] - lut[size_t(i)]) * (f - i));
}

void blendBufferLinear(Buffer& dst, Buffer src, BlendMode m, const QRect& tile)
{
    std::vector<uchar> touched(dst.size(), 0);
    for (size_t i = 0; i < dst.size(); ++i) {
        if (src[i].a <= 0.f)
            continue;
        touched[i] = 1;
        src[i].r = toLin(src[i].r);
        src[i].g = toLin(src[i].g);
        src[i].b = toLin(src[i].b);
        dst[i].r = toLin(dst[i].r);
        dst[i].g = toLin(dst[i].g);
        dst[i].b = toLin(dst[i].b);
    }
    blendBuffer(dst, src, m, tile);
    for (size_t i = 0; i < dst.size(); ++i)
        if (touched[i]) {
            dst[i].r = toGamma(dst[i].r);
            dst[i].g = toGamma(dst[i].g);
            dst[i].b = toGamma(dst[i].b);
        }
}

// Fill and adjustment layers have no pixel bounds: groups holding them can't be skipped by area.
bool unbounded(const Layer& l)
{
    if (l.fill || l.adjustment || l.style)
        return true;
    for (const auto& c : l.children)
        if (unbounded(*c))
            return true;
    return false;
}

// The live mask counts unless the picture it is made from is being caught right now.
inline bool hasLiveMask(const Layer& l)
{
    return l.liveMask && l.liveMask->enabled && !l.liveMaskImage.isNull() && t_capture.layer != &l;
}

// Layer mask, vector mask and live mask together.
inline bool hasMask(const Layer& l)
{
    return (l.mask.enabled && !l.mask.isNull()) || (l.vmask && l.vmask->enabled) || hasLiveMask(l);
}
inline float maskAt(const Layer& l, int x, int y)
{
    float v = l.mask.enabled ? l.mask.shownAt(x, y) : 1.f;
    if (l.vmask && l.vmask->enabled)
        v *= l.vmask->at(x, y);
    if (hasLiveMask(l)) {
        const QImage& m = l.liveMaskImage;
        v *= x < 0 || y < 0 || x >= m.width() || y >= m.height()
                 ? 0.f : reinterpret_cast<const quint16*>(m.constScanLine(y))[x] / 65535.f;
    }
    return v;
}

// Read a pixel layer into a tile buffer (non-premultiplied floats), alpha
// already scaled by opacity, fill opacity and mask.
void loadLayer(const Layer& layer, const QRect& tile, Buffer& out, float extraOpacity, bool useOpacity = true)
{
    const int w = tile.width(), h = tile.height();
    std::fill(out.begin(), out.end(), Px{0, 0, 0, 0});
    if (layer.fill) {
        // Fill layers cover the whole canvas; the mask gives them their shape.
        const float op = extraOpacity * (useOpacity ? (layer.opacity / 255.f * layer.timeOpacity) : 1.f) * (layer.fillOpacity / 255.f);
        const bool useMask = hasMask(layer);
        const FillData& f = *layer.fill;
        const QRectF fillArea = layer.fillArea(s_docSize);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int dx = tile.left() + x, dy = tile.top() + y;
                const QRgb c = f.colorAt(dx + 0.5, dy + 0.5, fillArea);
                float a = qAlpha(c) / 255.f * op;
                if (useMask)
                    a *= maskAt(layer, dx, dy);
                out[size_t(y) * w + x] = Px{qRed(c) / 255.f, qGreen(c) / 255.f, qBlue(c) / 255.f, a};
            }
        return;
    }
    const QRect area = layer.bounds().intersected(tile);
    if (area.isEmpty())
        return;
    const float op = extraOpacity * (useOpacity ? (layer.opacity / 255.f * layer.timeOpacity) : 1.f) * (layer.fillOpacity / 255.f);
    const bool useMask = hasMask(layer);
    const bool hasHi = HighBit::has(layer);
    const float hiMax = HighBit::isFloatImage(layer.hi) ? 65504.f : 1.f;
    for (int y = area.top(); y <= area.bottom(); ++y) {
        const QRgb* line = reinterpret_cast<const QRgb*>(layer.image.constScanLine(y - layer.offset.y()));
        Px* o = &out[size_t(y - tile.top()) * w];
        for (int x = area.left(); x <= area.right(); ++x) {
            const QRgb p = line[x - layer.offset.x()];
            const int a = qAlpha(p);
            if (a == 0)
                continue;
            float alpha = a / 255.f * op;
            if (useMask)
                alpha *= maskAt(layer, x, y);
            Px& px = o[x - tile.left()];
            float deep[4];
            if (hasHi && HighBit::pixelF(layer.hi, layer.hiOffset, layer.offset, layer.image.size(),
                                         x - layer.offset.x(), y - layer.offset.y(), p, deep) && deep[3] > 0.f) {
                // 16/32-bit document: the finer value of this pixel (32-bit values may go above 1.0).
                const float invD = 1.f / deep[3];
                px.r = std::min(hiMax, deep[0] * invD);
                px.g = std::min(hiMax, deep[1] * invD);
                px.b = std::min(hiMax, deep[2] * invD);
                px.a = std::min(1.f, deep[3]) * op * (useMask ? maskAt(layer, x, y) : 1.f);
                continue;
            }
            const float inv = 1.f / a; // un-premultiply
            px.r = std::min(1.f, qRed(p) * inv);
            px.g = std::min(1.f, qGreen(p) * inv);
            px.b = std::min(1.f, qBlue(p) * inv);
            px.a = alpha;
        }
    }
    Q_UNUSED(h);
}

void applyMaskAndOpacity(const Layer& layer, const QRect& tile, Buffer& buf, bool useOpacity = true)
{
    const float op = (useOpacity ? (layer.opacity / 255.f * layer.timeOpacity) : 1.f) * (layer.fillOpacity / 255.f);
    const bool useMask = hasMask(layer);
    const int w = tile.width();
    for (size_t i = 0; i < buf.size(); ++i) {
        if (buf[i].a <= 0.f)
            continue;
        float a = buf[i].a * op;
        if (useMask)
            a *= maskAt(layer, tile.left() + int(i) % w, tile.top() + int(i) / w);
        buf[i].a = a;
    }
}

void compositeChildren(const Layer& group, const QRect& tile, Buffer& dst);
void storeCapture(const Buffer& buf, const QRect& tile);

// Live filter layer: the filtered picture (Layer::live) takes the place of what's below, as far as the
// mask and opacity say. It may also spread into transparent areas.
void applyLiveFilter(const Layer& layer, const QRect& tile, Buffer& dst, const Buffer* clip)
{
    const QImage& img = layer.live;
    if (img.isNull())
        return;
    const bool fl = HighBit::isFloatImage(img);
    const float op = (layer.opacity / 255.f * layer.timeOpacity) * (layer.fillOpacity / 255.f);
    const bool useMask = hasMask(layer);
    const BlendMode mode = layer.blend == BlendMode::PassThrough ? BlendMode::Normal : layer.blend;
    const int w = tile.width();
    for (int y = tile.top(); y <= tile.bottom(); ++y) {
        if (y < 0 || y >= img.height())
            continue;
        const QRgb* l8 = fl ? nullptr : reinterpret_cast<const QRgb*>(img.constScanLine(y));
        const float* lf = fl ? reinterpret_cast<const float*>(img.constScanLine(y)) : nullptr;
        for (int x = std::max(0, tile.left()); x <= std::min(tile.right(), img.width() - 1); ++x) {
            const size_t i = size_t(y - tile.top()) * w + size_t(x - tile.left());
            Px& d = dst[i];
            float k = op;
            if (useMask)
                k *= maskAt(layer, x, y);
            if (clip)
                k *= (*clip)[i].a;
            if (k <= 0.f)
                continue;
            Px f{0, 0, 0, 0};
            if (fl) {
                const float* p = lf + size_t(x) * 4;
                f.a = std::min(1.f, p[3]);
                const float inv = p[3] > 0.f ? 1.f / p[3] : 0.f;
                f.r = p[0] * inv;
                f.g = p[1] * inv;
                f.b = p[2] * inv;
            } else {
                const QRgb p = l8[x];
                const int a = qAlpha(p);
                f.a = a / 255.f;
                const float inv = a ? 1.f / a : 0.f;
                f.r = std::min(1.f, qRed(p) * inv);
                f.g = std::min(1.f, qGreen(p) * inv);
                f.b = std::min(1.f, qBlue(p) * inv);
            }
            if (mode != BlendMode::Normal && d.a > 0.f && f.a > 0.f) {
                float r, g, b;
                blendPixel(mode, d, f, r, g, b);
                f.r = clamp01(r);
                f.g = clamp01(g);
                f.b = clamp01(b);
            }
            // Mixed premultiplied, so transparent pixels bring no color along.
            const float a = d.a + (f.a - d.a) * k;
            if (a <= 0.f) {
                d = Px{0, 0, 0, 0};
                continue;
            }
            const float kd = d.a * (1.f - k) / a, kf = f.a * k / a;
            d.r = d.r * kd + f.r * kf;
            d.g = d.g * kd + f.g * kf;
            d.b = d.b * kd + f.b * kf;
            d.a = a;
        }
    }
}

// Adjustment layer: changes the colours of everything below it (inside its group).
void applyAdjustmentLayer(const Layer& layer, const QRect& tile, Buffer& dst, const Buffer* clip)
{
    const Adjustments::Processor* proc = layer.adjProc.get();
    if (!proc)
        return;
    if (proc->kind() == AdjKind::LiveFilter) {
        applyLiveFilter(layer, tile, dst, clip);
        return;
    }
    const float op = ((layer.opacity / 255.f * layer.timeOpacity)) * (layer.fillOpacity / 255.f);
    const bool useMask = hasMask(layer);
    const BlendMode mode = layer.blend == BlendMode::PassThrough ? BlendMode::Normal : layer.blend;
    const int w = tile.width();
    const bool posAware = proc->needsPosition();
    const std::vector<float>* guide = proc->kind() == AdjKind::ClarityDehaze && proc->clarityAmount() != 0
                                              && layer.adjGuide && !layer.adjGuideSize.isEmpty()
                                          ? layer.adjGuide.get() : nullptr;
    const int gw = layer.adjGuideSize.width(), gh = layer.adjGuideSize.height();
    for (size_t i = 0; i < dst.size(); ++i) {
        Px& d = dst[i];
        if (d.a <= 0.f)
            continue;
        float k = op;
        if (useMask)
            k *= maskAt(layer, tile.left() + int(i) % w, tile.top() + int(i) / w);
        if (clip)
            k *= (*clip)[i].a;
        if (k <= 0.f)
            continue;
        Px adj = d;
        if (posAware) {
            const int x = tile.left() + int(i) % w, y = tile.top() + int(i) / w;
            float local = 0.f;
            if (guide) {
                // Bilinear sample of the quarter-size blurred brightness.
                const float gx = std::clamp((x + 0.5f) / 4.f - 0.5f, 0.f, float(gw - 1));
                const float gy = std::clamp((y + 0.5f) / 4.f - 0.5f, 0.f, float(gh - 1));
                const int x0 = int(gx), y0 = int(gy);
                const int x1 = std::min(x0 + 1, gw - 1), y1 = std::min(y0 + 1, gh - 1);
                const float fx = gx - x0, fy = gy - y0;
                const float* gp = guide->data();
                const float top = gp[size_t(y0) * gw + x0] * (1 - fx) + gp[size_t(y0) * gw + x1] * fx;
                const float bot = gp[size_t(y1) * gw + x0] * (1 - fx) + gp[size_t(y1) * gw + x1] * fx;
                local = RawMath::lum(d.r, d.g, d.b) - (top * (1 - fy) + bot * fy);
            }
            proc->applyAt(adj.r, adj.g, adj.b, x, y, local);
        } else {
            proc->apply(adj.r, adj.g, adj.b);
        }
        float r = adj.r, g = adj.g, b = adj.b;
        if (mode != BlendMode::Normal)
            blendPixel(mode, d, adj, r, g, b);
        d.r += (clamp01(r) - d.r) * k;
        d.g += (clamp01(g) - d.g) * k;
        d.b += (clamp01(b) - d.b) * k;
    }
}

// Before drawing: build adjustment processors and layer-effect images (not thread safe, so
// done once up front).
void prepare(const Layer& layer)
{
    if (layer.adjustment && layer.adjProcFor != layer.adjustment->serial.n) {
        layer.adjProc = std::make_shared<const Adjustments::Processor>(*layer.adjustment);
        layer.adjProcFor = layer.adjustment->serial.n;
    }
    if (layer.fill)
        layer.fillArea(s_docSize); // (measured once, before the threads start)
    if (layer.style && layer.visible)
        LayerStyles::prepare(layer, s_docSize);
    if (layer.mask.enabled && layer.mask.feather > 0)
        layer.mask.prepareSoft();
    for (const auto& c : layer.children)
        prepare(*c);
}

// Renders one layer (pixel layer or isolated group) into `out` with its final alpha.
void renderLayerSource(const Layer& layer, const QRect& tile, Buffer& out, bool useOpacity = true)
{
    if (layer.isGroup) {
        std::fill(out.begin(), out.end(), Px{0, 0, 0, 0});
        if (layer.isArtboard()) {
            // Background colour inside the frame, children cut off at its edges.
            const QRect frame = layer.artboard.intersected(tile);
            const QColor c = layer.artboardColor;
            const Px bg{float(c.redF()), float(c.greenF()), float(c.blueF()), float(c.alphaF())};
            for (int y = frame.top(); y <= frame.bottom(); ++y)
                for (int x = frame.left(); x <= frame.right(); ++x)
                    out[size_t(y - tile.top()) * tile.width() + size_t(x - tile.left())] = bg;
            compositeChildren(layer, tile, out);
            for (int y = tile.top(); y <= tile.bottom(); ++y)
                for (int x = tile.left(); x <= tile.right(); ++x)
                    if (!frame.contains(x, y))
                        out[size_t(y - tile.top()) * tile.width() + size_t(x - tile.left())] = Px{0, 0, 0, 0};
        } else {
            compositeChildren(layer, tile, out);
        }
        applyMaskAndOpacity(layer, tile, out, useOpacity);
    } else {
        loadLayer(layer, tile, out, 1.f, useOpacity);
    }
}

// Reads a premultiplied image placed at `offset` into a tile buffer.
void loadImage(const QImage& img, const QPoint& offset, const QRect& tile, Buffer& out, float opacity)
{
    std::fill(out.begin(), out.end(), Px{0, 0, 0, 0});
    const QRect area = QRect(offset, img.size()).intersected(tile);
    const int w = tile.width();
    for (int y = area.top(); y <= area.bottom(); ++y) {
        const QRgb* line = reinterpret_cast<const QRgb*>(img.constScanLine(y - offset.y()));
        Px* o = &out[size_t(y - tile.top()) * w];
        for (int x = area.left(); x <= area.right(); ++x) {
            const QRgb p = line[x - offset.x()];
            const int a = qAlpha(p);
            if (!a)
                continue;
            const float inv = 1.f / a;
            o[x - tile.left()] = Px{std::min(1.f, qRed(p) * inv), std::min(1.f, qGreen(p) * inv),
                                    std::min(1.f, qBlue(p) * inv), a / 255.f * opacity};
        }
    }
}

// How much a value (0..1) passes a Blend If range: 0 outside, 1 inside, fading between split handles.
float blendRangeWeight(float v, const Layer::BlendRange& r)
{
    const float x = v * 255.f;
    float w = 1.f;
    if (x < r[0])
        return 0.f;
    if (x < r[1])
        w = (x - r[0]) / float(std::max(1, r[1] - r[0]));
    if (x > r[3])
        return 0.f;
    if (x > r[2])
        w = std::min(w, (r[3] - x) / float(std::max(1, r[3] - r[2])));
    return w;
}

// Blend If: hides the layer's pixels by their own values and by the values underneath.
void applyBlendIf(const Layer& layer, const Buffer& under, Buffer& src)
{
    auto open = [](const Layer::BlendRange& r) { return r[0] == 0 && r[1] == 0 && r[2] == 255 && r[3] == 255; };
    bool useThis[4], useUnder[4];
    for (int c = 0; c < 4; ++c) {
        useThis[c] = !open(layer.blendThis[size_t(c)]);
        useUnder[c] = !open(layer.blendUnder[size_t(c)]);
    }
    for (size_t i = 0; i < src.size(); ++i) {
        Px& s = src[i];
        if (s.a <= 0.f)
            continue;
        const Px& u = under[i];
        const float sv[4] = {RawMath::lum(s.r, s.g, s.b), s.r, s.g, s.b};
        const float uv[4] = {RawMath::lum(u.r, u.g, u.b), u.r, u.g, u.b};
        float k = 1.f;
        for (int c = 0; c < 4 && k > 0.f; ++c) {
            if (useThis[c])
                k *= blendRangeWeight(sv[c], layer.blendThis[size_t(c)]);
            if (useUnder[c])
                k *= blendRangeWeight(uv[c], layer.blendUnder[size_t(c)]);
        }
        s.a *= k;
    }
}

// Video transitions on one layer's pixels: tint towards a colour, wipe / iris coverage.
void applyTimeFx(const Layer& layer, const QRect& tile, Buffer& src)
{
    const Layer::TimeFx& fx = layer.timeFx;
    const int w = tile.width();
    if (fx.tintAmount > 0.f) {
        const float k = std::min(1.f, fx.tintAmount);
        const float tr = qRed(fx.tint) / 255.f, tg = qGreen(fx.tint) / 255.f, tb = qBlue(fx.tint) / 255.f;
        for (Px& p : src) {
            p.r += (tr - p.r) * k;
            p.g += (tg - p.g) * k;
            p.b += (tb - p.b) * k;
        }
    }
    if (fx.wipe && fx.reveal < 1.f) {
        const float W = float(std::max(1, fx.canvas.width())), H = float(std::max(1, fx.canvas.height()));
        const float R = std::hypot(W, H) / 2.f;
        const float span = fx.wipe <= 2 ? W : fx.wipe <= 4 ? H : R;
        const float soft = std::max(1.f, span * 0.03f);
        const float edge = std::max(0.f, fx.reveal) * (span + soft);
        for (size_t k = 0; k < src.size(); ++k) {
            const float x = float(tile.left() + int(k) % w) + 0.5f, y = float(tile.top() + int(k) / w) + 0.5f;
            float d;
            switch (fx.wipe) {
            case 1: d = x; break;
            case 2: d = W - x; break;
            case 3: d = y; break;
            case 4: d = H - y; break;
            default: d = std::hypot(x - W / 2.f, y - H / 2.f); break;
            }
            src[k].a *= clamp01((edge - d) / soft);
        }
    }
}

// Writes a tile into the picture being caught.
void storeCapture(const Buffer& buf, const QRect& tile)
{
    QImage& img = *t_capture.out;
    const QRect area = tile & QRect(t_capture.at, img.size());
    const bool fl = HighBit::isFloatImage(img);
    for (int y = area.top(); y <= area.bottom(); ++y) {
        const Px* p = &buf[size_t(y - tile.top()) * tile.width() + size_t(area.left() - tile.left())];
        // (several threads write different tiles: `out` is detached beforehand)
        uchar* line = img.bits() + qsizetype(y - t_capture.at.y()) * img.bytesPerLine();
        const int x0 = area.left() - t_capture.at.x();
        if (fl) {
            float* o = reinterpret_cast<float*>(line) + size_t(x0) * 4;
            for (int x = 0; x < area.width(); ++x, o += 4) {
                const float a = clamp01(p[x].a);
                o[0] = std::max(0.f, p[x].r) * a;
                o[1] = std::max(0.f, p[x].g) * a;
                o[2] = std::max(0.f, p[x].b) * a;
                o[3] = a;
            }
        } else {
            QRgb* o = reinterpret_cast<QRgb*>(line) + x0;
            for (int x = 0; x < area.width(); ++x) {
                const float a = clamp01(p[x].a);
                o[x] = qRgba(int(clamp01(p[x].r) * a * 255.f + 0.5f), int(clamp01(p[x].g) * a * 255.f + 0.5f),
                             int(clamp01(p[x].b) * a * 255.f + 0.5f), int(a * 255.f + 0.5f));
            }
        }
    }
}

void compositeChildren(const Layer& group, const QRect& tile, Buffer& dst)
{
    const size_t n = size_t(tile.width()) * tile.height();
    Buffer src(n);
    bool baseVisible = false;
    Buffer adjustBase; // clipped layers above an adjustment layer use its mask as their shape

    // A layer with clipped layers above it: they are put together first (`mix`), cut out with the
    // layer's own shape, get its effects and opacity, and only then meet what's below.
    const Layer* base = nullptr;
    Buffer mix;
    std::vector<float> shape;
    std::shared_ptr<const LayerStyles::Rendered> baseFx;

    auto finish = [&](const Layer& layer, Buffer& buf) {
        if (layer.timeFx.active())
            applyTimeFx(layer, tile, buf);
        if (layer.blendIfActive())
            applyBlendIf(layer, dst, buf);
        const BlendMode mode = layer.blend == BlendMode::PassThrough ? BlendMode::Normal : layer.blend;
        if (layer.linearBlend)
            blendBufferLinear(dst, buf, mode, tile);
        else
            blendBuffer(dst, buf, mode, tile);
    };
    // Effects that sit on the layer, then its opacity.
    auto dress = [&](const Layer& layer, const LayerStyles::Rendered* fx, Buffer& buf) {
        if (fx) {
            Buffer fxBuf(n);
            for (const auto& e : fx->effects) {
                if (e.behind)
                    continue;
                loadImage(e.image, e.offset, tile, fxBuf, 1.f);
                blendBuffer(buf, fxBuf, e.blend, tile);
            }
        }
        const float op = layer.opacity / 255.f * layer.timeOpacity;
        if (op < 1.f)
            for (Px& p : buf)
                p.a *= op;
    };
    auto closeBase = [&] {
        if (!base)
            return;
        for (size_t k = 0; k < n; ++k)
            mix[k].a = shape[k];
        dress(*base, baseFx.get(), mix);
        finish(*base, mix);
        base = nullptr;
        baseFx.reset();
    };

    for (size_t i = 0; i < group.children.size(); ++i) {
        const Layer& real = *group.children[i];
        const Layer& layer = real.timeStand ? *real.timeStand : real; // (keyframes: its moved picture)
        const bool isClipped = layer.clipped && i > 0;
        if (!isClipped) {
            closeBase();
            baseVisible = layer.visible && layer.timeOpacity > 0.f;
            adjustBase.clear();
        }
        if (&real == t_stopAt) {
            closeBase();
            t_hit = true;
            return;
        }
        if (!layer.visible || layer.timeOpacity <= 0.f || (isClipped && !baseVisible))
            continue;
        if (isClipped && !base && adjustBase.empty())
            continue; // the layer it is clipped to has nothing in this tile
        Buffer& below = base ? mix : dst;
        if (t_capture.layer == &real) {
            if (t_capture.own)
                renderLayerSource(layer, tile, src, false);
            storeCapture(t_capture.own ? src : below, tile);
            base = nullptr; // (nothing drawn from here on is used)
            t_hit = true;
            return;
        }
        if (layer.adjustment) {
            applyAdjustmentLayer(layer, tile, below, isClipped && !base ? &adjustBase : nullptr);
            if (!isClipped) {
                adjustBase.assign(n, Px{0, 0, 0, 1.f});
                if (hasMask(layer))
                    for (size_t k = 0; k < n; ++k)
                        adjustBase[k].a = maskAt(layer, tile.left() + int(k) % tile.width(),
                                                           tile.top() + int(k) / tile.width());
            }
            continue;
        }
        if (!layer.isGroup && !layer.fill && layer.image.isNull())
            continue;
        if (!layer.fill && !layer.style && !layer.isArtboard() && !layer.contentBounds().intersects(tile)
            && !(layer.isGroup && unbounded(layer)))
            continue;

        bool carries = false; // visible clipped layers above this one
        for (size_t k = i + 1; !isClipped && k < group.children.size() && group.children[k]->clipped; ++k)
            carries |= group.children[k]->visible && group.children[k]->timeOpacity > 0.f;

        const bool passThrough = layer.isGroup && !layer.isArtboard() && layer.blend == BlendMode::PassThrough
                                 && layer.opacity == 255 && layer.timeOpacity >= 1.f && layer.fillOpacity == 255 && !hasMask(layer)
                                 && !layer.timeFx.active()
                                 && !(layer.style && layer.style->enabled && layer.style->any()); // effects need the group's own shape
        if (passThrough && !isClipped && !carries) {
            // Children blend straight onto what's below.
            compositeChildren(layer, tile, dst);
            if (t_hit)
                return;
            continue;
        }

        auto fx = layer.style ? LayerStyles::rendered(layer) : nullptr;
        if (fx && (fx->effects.empty() || !fx->bounds.intersects(tile)))
            fx.reset();
        if (fx) {
            // Effects behind the layer (drop shadow, outer glow) blend straight onto what's below.
            Buffer fxBuf(n);
            const float op = (layer.opacity / 255.f * layer.timeOpacity);
            for (const auto& e : fx->effects) {
                if (!e.behind)
                    continue;
                loadImage(e.image, e.offset, tile, fxBuf, op);
                if (!adjustBase.empty())
                    for (size_t k = 0; k < n; ++k)
                        fxBuf[k].a *= adjustBase[k].a;
                blendBuffer(below, fxBuf, e.blend, tile);
            }
        }
        // The layer with fill opacity only, then the effects that sit on it.
        renderLayerSource(layer, tile, src, false);
        if (carries && !t_hit) {
            base = &layer;
            baseFx = fx;
            shape.resize(n);
            mix = src;
            for (size_t k = 0; k < n; ++k) {
                shape[k] = src[k].a;
                mix[k].a = src[k].a > 0.f ? 1.f : 0.f;
            }
            continue;
        }
        dress(layer, fx.get(), src);
        if (!adjustBase.empty())
            for (size_t k = 0; k < n; ++k)
                src[k].a *= adjustBase[k].a;
        if (base) {
            // Clipped: onto the layers it is clipped with.
            if (layer.timeFx.active())
                applyTimeFx(layer, tile, src);
            if (layer.blendIfActive())
                applyBlendIf(layer, mix, src);
            const BlendMode mode = layer.blend == BlendMode::PassThrough ? BlendMode::Normal : layer.blend;
            if (layer.linearBlend)
                blendBufferLinear(mix, src, mode, tile);
            else
                blendBuffer(mix, src, mode, tile);
            if (t_hit)
                closeBase();
        } else {
            finish(layer, src);
        }
        if (t_hit)
            return; // the stop layer was inside this group: nothing above it is drawn
    }
    closeBase();
}

void renderTile(const Layer& root, QImage& target, const QRect& tile, const Layer* stopAt = nullptr, QPoint off = QPoint(),
                float exposure = 0.f)
{
    const size_t n = size_t(tile.width()) * tile.height();
    Buffer buf(n, Px{0, 0, 0, 0});
    t_stopAt = stopAt;
    t_hit = false;
    compositeChildren(root, tile, buf);
    t_stopAt = nullptr;
    t_hit = false;

    if (target.format() == QImage::Format_RGBA32FPx4_Premultiplied) {
        // 32-bit documents: colours above 1.0 are kept.
        for (int y = 0; y < tile.height(); ++y) {
            float* line = reinterpret_cast<float*>(target.scanLine(tile.top() - off.y() + y)) + size_t(tile.left() - off.x()) * 4;
            const Px* p = &buf[size_t(y) * tile.width()];
            for (int x = 0; x < tile.width(); ++x, line += 4) {
                const float a = clamp01(p[x].a);
                line[0] = std::max(0.f, p[x].r) * a;
                line[1] = std::max(0.f, p[x].g) * a;
                line[2] = std::max(0.f, p[x].b) * a;
                line[3] = a;
            }
        }
        return;
    }
    if (exposure != 0.f && target.format() == QImage::Format_ARGB32_Premultiplied) {
        // 32-bit preview exposure (View only).
        const float mul = std::pow(2.f, exposure / 2.2f); // stops of light, on gamma-encoded values
        for (int y = 0; y < tile.height(); ++y) {
            QRgb* line = reinterpret_cast<QRgb*>(target.scanLine(tile.top() - off.y() + y)) + tile.left() - off.x();
            const Px* p = &buf[size_t(y) * tile.width()];
            for (int x = 0; x < tile.width(); ++x) {
                const float a = clamp01(p[x].a);
                line[x] = qRgba(int(clamp01(p[x].r * mul) * a * 255.f + 0.5f), int(clamp01(p[x].g * mul) * a * 255.f + 0.5f),
                                int(clamp01(p[x].b * mul) * a * 255.f + 0.5f), int(a * 255.f + 0.5f));
            }
        }
        return;
    }
    if (target.format() == QImage::Format_RGBA64_Premultiplied) {
        for (int y = 0; y < tile.height(); ++y) {
            QRgba64* line = reinterpret_cast<QRgba64*>(target.scanLine(tile.top() - off.y() + y)) + tile.left() - off.x();
            const Px* p = &buf[size_t(y) * tile.width()];
            for (int x = 0; x < tile.width(); ++x) {
                const float a = clamp01(p[x].a);
                auto q = [a](float v) { return quint16(clamp01(v) * a * 65535.f + 0.5f); };
                line[x] = qRgba64(q(p[x].r), q(p[x].g), q(p[x].b), quint16(a * 65535.f + 0.5f));
            }
        }
        return;
    }
    for (int y = 0; y < tile.height(); ++y) {
        QRgb* line = reinterpret_cast<QRgb*>(target.scanLine(tile.top() - off.y() + y)) + tile.left() - off.x();
        const Px* p = &buf[size_t(y) * tile.width()];
        for (int x = 0; x < tile.width(); ++x) {
            const float a = clamp01(p[x].a);
            const int ai = int(a * 255.f + 0.5f);
            line[x] = qRgba(int(clamp01(p[x].r) * a * 255.f + 0.5f), int(clamp01(p[x].g) * a * 255.f + 0.5f),
                            int(clamp01(p[x].b) * a * 255.f + 0.5f), ai);
        }
    }
}

// Graphics card ---------------------------------------------------------------------
// The same compositing as compositeChildren, written as a list of steps for composite.comp.
// Only trees of plain pixel layers, groups and layer masks: anything else
// (clipped layers, adjustments, fills, styles, vector masks, Blend If, 16-bit, artboards...) stays on the processor.
struct GpuSteps {
    GpuCompute::CompositeInput in;
    int depth = 0, clipDepth = 0;
    bool ok = true;
};

void gpuStep(GpuSteps& g, int kind, const Layer* l, bool clipped)
{
    qint32 st[16] = {kind, 0, clipped ? 1 : 0, 0, 0, 0, 0, 0, 0, -1, 0, 0, 0, 0, 255, 0};
    if (l && (kind == 0 || kind == 2)) {
        const BlendMode m = l->blend == BlendMode::PassThrough ? BlendMode::Normal : l->blend;
        st[1] = int(m);
        const float op = kind == 0 ? 1.f * (l->opacity / 255.f * l->timeOpacity) * (l->fillOpacity / 255.f)
                                   : (l->opacity / 255.f * l->timeOpacity) * (l->fillOpacity / 255.f);
        std::memcpy(&st[8], &op, 4);
        if (kind == 0) {
            st[3] = int(g.in.images.size());
            g.in.images.push_back(&l->image);
            st[4] = l->offset.x();
            st[5] = l->offset.y();
            st[6] = l->image.width();
            st[7] = l->image.height();
        }
        if (l->mask.enabled && !l->mask.isNull()) {
            if (!l->mask.image.isNull() && l->mask.image.format() != QImage::Format_Grayscale8) {
                g.ok = false;
                return;
            }
            st[9] = int(g.in.masks.size());
            g.in.masks.push_back(&l->mask.image);
            st[10] = l->mask.offset.x();
            st[11] = l->mask.offset.y();
            st[12] = l->mask.image.width();
            st[13] = l->mask.image.height();
            st[14] = l->mask.defaultColor;
        }
    }
    g.in.steps.insert(g.in.steps.end(), st, st + 16);
}

void gpuChildren(GpuSteps& g, const Layer& group)
{
    bool baseVisible = false;
    for (size_t i = 0; i < group.children.size() && g.ok; ++i) {
        const Layer& layer = group.children[i]->timeStand ? *group.children[i]->timeStand : *group.children[i];
        const bool isClipped = layer.clipped && i > 0;
        if (!isClipped) {
            baseVisible = layer.visible && layer.timeOpacity > 0.f;
            gpuStep(g, 5, nullptr, false);
        } else if (baseVisible && layer.visible) {
            g.ok = false; // clipped layers are mixed with the layer below them first (see compositeChildren)
            return;
        }
        if (!layer.visible || layer.timeOpacity <= 0.f || (isClipped && !baseVisible))
            continue;
        if (layer.adjustment || layer.fill || layer.style || layer.isArtboard() || (layer.vmask && layer.vmask->enabled) ||
            layer.blendIfActive() || layer.linearBlend || HighBit::has(layer) || layer.timeFx.active() || (layer.mask.enabled && layer.mask.isSoft()) || (layer.liveMask && layer.liveMask->enabled)) {
            g.ok = false;
            return;
        }
        if (!layer.isGroup && layer.image.isNull())
            continue;
        if (!layer.isGroup && layer.image.format() != QImage::Format_ARGB32_Premultiplied) {
            g.ok = false;
            return;
        }
        const bool passThrough = layer.isGroup && layer.blend == BlendMode::PassThrough && layer.opacity == 255 &&
                                 layer.timeOpacity >= 1.f && layer.fillOpacity == 255 && !hasMask(layer);
        if (passThrough && !isClipped) {
            if (++g.clipDepth >= 15) {
                g.ok = false;
                return;
            }
            gpuStep(g, 3, nullptr, false);
            gpuChildren(g, layer);
            gpuStep(g, 4, nullptr, false);
            --g.clipDepth;
            continue;
        }
        if (layer.isGroup) {
            if (++g.depth >= 7 || ++g.clipDepth >= 15) {
                g.ok = false;
                return;
            }
            gpuStep(g, 1, nullptr, false);
            gpuChildren(g, layer);
            gpuStep(g, 2, &layer, isClipped);
            --g.depth;
            --g.clipDepth;
        } else {
            gpuStep(g, 0, &layer, isClipped);
        }
    }
}

bool renderOnGpu(const Layer& root, QImage& target, const QRect& area)
{
    if (target.format() != QImage::Format_ARGB32_Premultiplied || !GpuCompute::usable(qint64(area.width()) * area.height()))
        return false;
    GpuSteps g;
    g.in.area = area;
    gpuChildren(g, root);
    if (!g.ok || g.in.steps.empty())
        return false;
    return GpuCompute::composite(g.in, target);
}

// Clarity guides ------------------------------------------------------------------

void hashMix(quint64& h, quint64 v)
{
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
}

// Mixes everything about a layer that changes how it draws.
// pixels = false leaves out the pixel and mask contents (what a brush changes in one place only).
void hashLayer(quint64& h, const Layer& l, bool pixels = true)
{
    if (pixels)
        hashMix(h, quint64(l.image.cacheKey()));
    hashMix(h, quint64(quint32(l.offset.x())) << 32 | quint32(l.offset.y()));
    hashMix(h, quint64(l.visible) | quint64(l.opacity) << 8 | quint64(l.fillOpacity) << 16 | quint64(int(l.blend)) << 24
                   | quint64(l.clipped) << 40 | quint64(l.isGroup) << 41 | quint64(l.mask.enabled) << 42
                   | quint64(l.linearBlend) << 43);
    hashMix(h, quint64(l.timeOpacity * 65535.f));
    hashMix(h, l.timeStand ? l.timeStandKey : 0);
    hashMix(h, quint64(l.timeFx.wipe) ^ (quint64(l.timeFx.reveal * 65535.f) << 8) ^ (quint64(l.timeFx.tintAmount * 65535.f) << 24)
                   ^ (quint64(l.timeFx.tint) << 32));
    if (pixels)
        hashMix(h, quint64(l.mask.image.cacheKey()));
    hashMix(h, quint64(quint32(l.mask.offset.x())) << 32 | quint32(l.mask.offset.y()) | quint64(l.mask.defaultColor) << 24);
    if (l.mask.isSoft())
        hashMix(h, quint64(l.mask.density) << 40 ^ quint64(l.mask.feather * 16.0));
    hashMix(h, l.adjustment ? l.adjustment->serial.n : 0);
    hashMix(h, l.fill ? l.fill->serial.n : 0);
    hashMix(h, l.style ? l.style->serial.n : 0);
    hashMix(h, l.vmask ? l.vmask->serial.n : 0);
    if (pixels)
        hashMix(h, quint64(l.hi.cacheKey()));
    if (l.liveMask)
        hashMix(h, quint64(quintptr(l.liveMask.get())) ^ quint64(l.liveMask->enabled));
    if (l.blendIfActive())
        for (const auto* set : {&l.blendThis, &l.blendUnder})
            for (const auto& range : *set)
                hashMix(h, quint64(range[0]) | quint64(range[1]) << 8 | quint64(range[2]) << 16 | quint64(range[3]) << 24);
    hashMix(h, quint64(l.artboard.x()) ^ quint64(l.artboard.width()) << 20 ^ quint64(l.artboard.height()) << 40);
}

void renderBelow(const Layer& root, const Layer& stop, QImage& target);

// Quarter-size brightness of `below` (which covers the document pixels `px`, a multiple of 4 from the
// top left) into the cells `cells` of a plane gw wide.
void guideCells(const QImage& below, const QRect& px, const QRect& cells, std::vector<float>& raw, int gw)
{
    for (int gy = cells.top(); gy <= cells.bottom(); ++gy)
        for (int gx = cells.left(); gx <= cells.right(); ++gx) {
            float acc = 0, cnt = 0;
            for (int y = gy * 4; y < std::min(gy * 4 + 4, s_docSize.height()); ++y) {
                const QRgb* line = reinterpret_cast<const QRgb*>(below.constScanLine(y - px.top()));
                for (int x = gx * 4; x < std::min(gx * 4 + 4, s_docSize.width()); ++x) {
                    const QRgb c = line[x - px.left()];
                    const int a = qAlpha(c);
                    if (a)
                        acc += RawMath::lum(qRed(c) / float(a), qGreen(c) / float(a), qBlue(c) / float(a));
                    cnt += 1;
                }
            }
            raw[size_t(gy) * gw + gx] = cnt > 0 ? acc / cnt : 0.f;
        }
}

// Builds (or, when only part of the picture changed, patches) a Clarity layer's guide: the brightness
// of everything below it at quarter size, blurred.
void updateGuide(const Layer& root, const Layer& l, quint64 key, quint64 structKey)
{
    const int gw = std::max(1, (s_docSize.width() + 3) / 4), gh = std::max(1, (s_docSize.height() + 3) / 4);
    const int radius = std::max(1, int(RawMath::clarityRadius(s_docSize.width(), s_docSize.height()) / 4.0 + 0.5));
    const QRect docRect(QPoint(0, 0), s_docSize);
    const QRect area = s_renderArea & docRect;
    // (only pixels changed below, and only inside the part being drawn)
    const bool partial = l.adjGuide && l.adjGuideRaw && l.adjGuideSize == QSize(gw, gh) && !area.isEmpty()
        && l.adjGuideStructKey == structKey
        && qint64(area.width()) * area.height() * 4 < qint64(docRect.width()) * docRect.height();
    if (!partial) {
        QImage below(s_docSize, QImage::Format_ARGB32_Premultiplied);
        below.fill(Qt::transparent);
        ++s_guideDepth;
        renderBelow(root, l, below);
        --s_guideDepth;
        auto raw = std::make_shared<std::vector<float>>(size_t(gw) * gh, 0.f);
        guideCells(below, docRect, QRect(0, 0, gw, gh), *raw, gw);
        auto g = std::make_shared<std::vector<float>>(*raw);
        Adjustments::boxBlurPlane(*g, gw, gh, radius);
        l.adjGuideRaw = raw;
        l.adjGuide = g;
        l.adjGuideSize = QSize(gw, gh);
        l.adjGuideKey = key;
        l.adjGuideStructKey = structKey;
        return;
    }
    // Only `area` changed (a brush stroke, a small edit): redo those cells, then re-blur around them.
    const QRect cells = QRect(QPoint(area.left() / 4, area.top() / 4), QPoint(area.right() / 4, area.bottom() / 4))
                            .intersected(QRect(0, 0, gw, gh));
    const QRect px = QRect(cells.left() * 4, cells.top() * 4, cells.width() * 4, cells.height() * 4) & docRect;
    QImage below(px.size(), QImage::Format_ARGB32_Premultiplied);
    below.fill(Qt::transparent);
    {
        std::vector<QRect> tiles;
        for (int y = px.top(); y <= px.bottom(); y += 256)
            for (int x = px.left(); x <= px.right(); x += 256)
                tiles.push_back(QRect(x, y, 256, 256).intersected(px));
        ++s_guideDepth;
        QtConcurrent::blockingMap(tiles, [&](const QRect& t) { renderTile(root, below, t, &l, px.topLeft()); });
        --s_guideDepth;
    }
    auto raw = std::make_shared<std::vector<float>>(*l.adjGuideRaw);
    guideCells(below, px, cells, *raw, gw);
    // Three box passes reach 3 * radius cells: blur a piece twice that big, keep its middle.
    const int reach = 3 * radius + 1;
    const QRect out = cells.adjusted(-reach, -reach, reach, reach) & QRect(0, 0, gw, gh);
    const QRect work = out.adjusted(-reach, -reach, reach, reach) & QRect(0, 0, gw, gh);
    std::vector<float> piece(size_t(work.width()) * work.height());
    for (int y = 0; y < work.height(); ++y)
        std::copy_n(raw->data() + size_t(work.top() + y) * gw + work.left(), work.width(), piece.data() + size_t(y) * work.width());
    Adjustments::boxBlurPlane(piece, work.width(), work.height(), radius);
    auto g = std::make_shared<std::vector<float>>(*l.adjGuide);
    for (int y = out.top(); y <= out.bottom(); ++y)
        std::copy_n(piece.data() + size_t(y - work.top()) * work.width() + (out.left() - work.left()), out.width(),
                    g->data() + size_t(y) * gw + out.left());
    l.adjGuideRaw = raw;
    l.adjGuide = g;
    l.adjGuideKey = key;
}

// What is drawn below `l` (or its own pixels) in `part` of the document.
QImage capturePicture(const Layer& root, const Layer& l, bool own, const QRect& part, bool deep)
{
    QImage img(part.size(), deep ? QImage::Format_RGBA32FPx4_Premultiplied : QImage::Format_ARGB32_Premultiplied);
    if (img.isNull())
        return img;
    img.fill(Qt::transparent);
    img.bits();
    std::vector<QRect> tiles;
    for (int y = part.top(); y <= part.bottom(); y += 256)
        for (int x = part.left(); x <= part.right(); x += 256)
            tiles.push_back(QRect(x, y, 256, 256).intersected(part));
    QtConcurrent::blockingMap(tiles, [&](const QRect& t) {
        Buffer buf(size_t(t.width()) * t.height(), Px{0, 0, 0, 0});
        t_capture = Capture{&l, own, &img, part.topLeft()};
        t_hit = false;
        compositeChildren(root, t, buf);
        t_capture = Capture();
        t_hit = false;
    });
    return img;
}

// Copies the pixels of `from` (whose corner sits at `at`) inside `part` into the document-sized `to`.
void patchInto(QImage& to, const QImage& from, const QPoint& at, const QRect& part)
{
    const size_t px = size_t(to.depth() / 8);
    for (int y = part.top(); y <= part.bottom(); ++y)
        std::memcpy(to.scanLine(y) + size_t(part.left()) * px,
                    from.constScanLine(y - at.y()) + size_t(part.left() - at.x()) * px, size_t(part.width()) * px);
}

// `img` covers `have`; the result covers `want` (bigger), with the outermost pixels repeated.
QImage repeatEdges(const QImage& img, const QRect& have, const QRect& want)
{
    QImage out(want.size(), img.format());
    if (out.isNull())
        return out;
    const size_t px = size_t(img.depth() / 8);
    const int left = have.left() - want.left(), right = want.right() - have.right();
    for (int y = 0; y < want.height(); ++y) {
        const uchar* s = img.constScanLine(std::clamp(y + want.top() - have.top(), 0, img.height() - 1));
        uchar* o = out.scanLine(y);
        for (int x = 0; x < left; ++x)
            std::memcpy(o + size_t(x) * px, s, px);
        std::memcpy(o + size_t(left) * px, s, size_t(img.width()) * px);
        for (int x = 0; x < right; ++x)
            std::memcpy(o + size_t(left + img.width() + x) * px, s + size_t(img.width() - 1) * px, px);
    }
    return out;
}

bool opaque(const QImage& img)
{
    const bool fl = HighBit::isFloatImage(img);
    for (int y = 0; y < img.height(); ++y) {
        const uchar* l = img.constScanLine(y);
        for (int x = 0; x < img.width(); ++x)
            if (fl ? reinterpret_cast<const float*>(l)[x * 4 + 3] < 0.999f : qAlpha(reinterpret_cast<const QRgb*>(l)[x]) < 255)
                return false;
    }
    return true;
}

void makeOpaque(QImage& img)
{
    const bool fl = HighBit::isFloatImage(img);
    for (int y = 0; y < img.height(); ++y) {
        uchar* l = img.scanLine(y);
        for (int x = 0; x < img.width(); ++x) {
            if (fl) {
                float* p = reinterpret_cast<float*>(l) + size_t(x) * 4;
                if (p[3] > 0.f && p[3] < 1.f) {
                    for (int c = 0; c < 3; ++c)
                        p[c] /= p[3];
                    p[3] = 1.f;
                }
            } else {
                QRgb& p = reinterpret_cast<QRgb*>(l)[x];
                if (qAlpha(p) > 0 && qAlpha(p) < 255)
                    p = qUnpremultiply(p) | 0xff000000u;
            }
        }
    }
}

// Brings a live filter's picture or a live mask up to date. Only the part being drawn is redone when the
// effect reaches a known distance and nothing but pixels changed (a brush stroke below it).
void updateLive(const Layer& root, const Layer& l, quint64 key, quint64 structKey, bool mask)
{
    const QRect docRect(QPoint(0, 0), s_docSize);
    const bool deep = root.colorSetup && root.colorSetup->depth > 8;
    QImage& have = mask ? l.liveMaskImage : l.live;
    quint64 &haveKey = mask ? l.liveMaskKey : l.liveKey, &haveStruct = mask ? l.liveMaskStructKey : l.liveStructKey;
    const int reach = mask ? l.liveMask->reach() : LiveFilter::reach(*l.adjustment);
    const bool own = mask && l.liveMask->source == 1 && !l.adjustment;
    const bool same = have.size() == s_docSize && haveStruct == structKey;
    const QRect area = s_renderArea & docRect;
    if (same && reach < 0 && s_quick) {
        s_stale = true;
        return;
    }
    auto make = [&](const QRect& part) {
        QImage pic = capturePicture(root, l, own, part, deep);
        if (pic.isNull())
            return pic;
        if (mask)
            return l.liveMask->compute(pic);
        // Filters that look at neighbours see the edge pixels repeated beyond the canvas (otherwise a blur
        // would fade out towards the edges of the picture).
        const int pad = reach > 0 ? std::min(reach, 400) : 0;
        const QRect big(QPoint(part.left() > 0 ? part.left() : -pad, part.top() > 0 ? part.top() : -pad),
                        QPoint(part.right() < docRect.right() ? part.right() : docRect.right() + pad,
                               part.bottom() < docRect.bottom() ? part.bottom() : docRect.bottom() + pad));
        const bool blurs = pad == 0 && LiveFilter::isBlur(*l.adjustment) && opaque(pic);
        if (big != part)
            pic = repeatEdges(pic, part, big);
        QImage small = deep ? pic.convertToFormat(QImage::Format_ARGB32_Premultiplied) : pic;
        LiveFilter::run(*l.adjustment, small, deep ? &pic : nullptr, big.topLeft(), s_docSize);
        small = small.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QImage out = deep ? pic : small;
        if (out.size() != big.size())
            return QImage();
        if (big != part)
            out = out.copy(part.translated(-big.topLeft()));
        if (blurs)
            makeOpaque(out);
        return out;
    };
    if (same && reach >= 0 && !area.isEmpty()
        && qint64(area.width()) * area.height() * 2 < qint64(docRect.width()) * docRect.height()) {
        const QRect part = area.adjusted(-reach, -reach, reach, reach) & docRect;
        const QImage piece = make(part);
        if (!piece.isNull() && piece.format() == have.format()) {
            patchInto(have, piece, part.topLeft(), area);
            haveKey = key;
            return;
        }
    }
    have = make(docRect);
    haveKey = key;
    haveStruct = structKey;
}

// Walks the tree in drawing order; every Clarity layer gets a guide made from what's below it.
// `h` covers everything drawn so far.
void prepareGuides(const Layer& root, const Layer& group, quint64& h, quint64& hs)
{
    for (const auto& c : group.children) {
        const Layer& l = *c;
        if (l.adjustment && l.adjustment->kind == AdjKind::ClarityDehaze && l.visible
            && l.adjustment->params.value("clarity").toDouble() != 0) {
            quint64 key = h, skey = hs;
            hashMix(key, quint64(s_docSize.width()) << 32 | quint32(s_docSize.height()));
            hashMix(skey, quint64(s_docSize.width()) << 32 | quint32(s_docSize.height()));
            if (l.adjGuideKey != key || !l.adjGuide)
                updateGuide(root, l, key, skey);
        }
        const bool filter = l.adjustment && l.adjustment->kind == AdjKind::LiveFilter && l.visible;
        const bool mask = l.liveMask && l.liveMask->enabled && l.visible;
        if (!mask && !l.liveMaskImage.isNull()) {
            l.liveMaskImage = QImage();
            l.liveMaskKey = 0;
        }
        if (filter || mask) {
            quint64 key = h, skey = hs;
            for (quint64* k : {&key, &skey}) {
                hashMix(*k, quint64(s_docSize.width()) << 32 | quint32(s_docSize.height()));
                hashMix(*k, quint64(root.colorSetup ? root.colorSetup->depth : 8) << 1 | quint64(l.clipped));
            }
            if (filter) {
                hashMix(key, l.adjustment->serial.n);
                hashMix(skey, l.adjustment->serial.n);
                if (l.liveKey != key || l.live.isNull())
                    updateLive(root, l, key, skey, false);
            }
            if (mask) {
                hashMix(key, quint64(quintptr(l.liveMask.get())));
                hashMix(skey, quint64(quintptr(l.liveMask.get())));
                if (l.liveMask->source == 1 && !l.adjustment) { // its own pixels count too
                    std::function<void(const Layer&)> all = [&](const Layer& x) {
                        hashLayer(key, x);
                        hashLayer(skey, x, false);
                        for (const auto& k : x.children)
                            all(*k);
                    };
                    all(l);
                }
                if (l.liveMaskKey != key || l.liveMaskImage.isNull())
                    updateLive(root, l, key, skey, true);
            }
        }
        if (l.isGroup) {
            hashMix(h, 0x6772ull); // group start
            hashMix(hs, 0x6772ull);
            prepareGuides(root, l, h, hs);
        }
        hashLayer(h, l);
        hashLayer(hs, l, false);
    }
}

void renderBelow(const Layer& root, const Layer& stop, QImage& target)
{
    const QRect area = target.rect();
    std::vector<QRect> tiles;
    for (int y = 0; y < area.height(); y += 256)
        for (int x = 0; x < area.width(); x += 256)
            tiles.push_back(QRect(x, y, 256, 256).intersected(area));
    QtConcurrent::blockingMap(tiles, [&](const QRect& t) { renderTile(root, target, t, &stop); });
}

} // namespace

namespace Compositor {

void renderImpl(const Layer& root, QImage& target, const QRect& rect, float exposure);

float blendSeparable(BlendMode m, float base, float src)
{
    return blendChannel(m, base, src);
}

int liveReach(const Layer& root)
{
    int sum = 0;
    for (const auto& c : root.children) {
        const Layer& l = *c;
        if (!l.visible)
            continue;
        if (l.adjustment && l.adjustment->kind == AdjKind::LiveFilter) {
            const int r = LiveFilter::reach(*l.adjustment);
            if (r < 0)
                return -1;
            sum += r;
        }
        if (l.liveMask && l.liveMask->enabled)
            sum += l.liveMask->reach();
        if (l.isGroup) {
            const int r = liveReach(l);
            if (r < 0)
                return -1;
            sum += r;
        }
    }
    return sum;
}

void setQuick(bool on)
{
    s_quick = on;
    if (on)
        s_stale = false;
}

bool quickLeftWork()
{
    return s_stale;
}

QImage pictureBelow(const Layer& root, const Layer& layer, const QSize& size)
{
    QImage tmp(size, QImage::Format_ARGB32_Premultiplied);
    if (tmp.isNull())
        return tmp;
    render(root, tmp, QRect(0, 0, 1, 1)); // (gets effects, masks and guides ready)
    s_docSize = size;
    return capturePicture(root, layer, false, QRect(QPoint(0, 0), size), false);
}

void render(const Layer& root, QImage& target, const QRect& rect)
{
    renderImpl(root, target, rect, 0.f);
}

void renderImpl(const Layer& root, QImage& target, const QRect& rect, float exposure)
{
    const QRect area = rect.intersected(target.rect());
    if (area.isEmpty())
        return;
    s_docSize = target.size();
    // (not the root itself: its effects are not drawn here, and preparing them would come back to this very place)
    for (const auto& c : root.children)
        prepare(*c);
    if (s_guideDepth == 0) {
        s_renderArea = area;
        quint64 h = 0, hs = 0;
        prepareGuides(root, root, h, hs);
    }
    if (exposure == 0.f && renderOnGpu(root, target, area))
        return;
    // Tile size follows Preferences > Performance > Cache Tile Size.
    const int kb = Preferences::get().cacheTileKB;
    const int kTile = kb <= 256 ? 128 : 256;
    std::vector<QRect> tiles;
    const int x0 = (area.left() / kTile) * kTile;
    const int y0 = (area.top() / kTile) * kTile;
    for (int y = y0; y <= area.bottom(); y += kTile)
        for (int x = x0; x <= area.right(); x += kTile)
            tiles.push_back(QRect(x, y, kTile, kTile).intersected(area));
    if (Preferences::get().multithreadedCompositing) {
        QtConcurrent::blockingMap(tiles, [&](const QRect& t) { renderTile(root, target, t, nullptr, QPoint(), exposure); });
    } else {
        for (const QRect& t : tiles)
            renderTile(root, target, t, nullptr, QPoint(), exposure);
    }
}

QImage renderArea(const Layer& root, const QRect& area)
{
    QImage img(area.size(), QImage::Format_ARGB32_Premultiplied);
    if (img.isNull())
        return img;
    for (const auto& c : root.children)
        prepare(*c);
    std::vector<QRect> tiles;
    for (int y = area.top(); y <= area.bottom(); y += 256)
        for (int x = area.left(); x <= area.right(); x += 256)
            tiles.push_back(QRect(x, y, 256, 256).intersected(area));
    if (Preferences::get().multithreadedCompositing)
        QtConcurrent::blockingMap(tiles, [&](const QRect& t) { renderTile(root, img, t, nullptr, area.topLeft()); });
    else
        for (const QRect& t : tiles)
            renderTile(root, img, t, nullptr, area.topLeft());
    return img;
}

QImage render32(const Layer& root, const QSize& size)
{
    QImage img(size, QImage::Format_RGBA32FPx4_Premultiplied);
    if (img.isNull())
        return img;
    img.fill(Qt::transparent);
    render(root, img, img.rect());
    return img;
}

QImage renderDeep(const Layer& root, const QSize& size, int bits)
{
    return bits == 32 ? render32(root, size) : render16(root, size);
}

void setViewExposure(float stops)
{
    s_viewExposureA = stops;
}

float viewExposure()
{
    return s_viewExposureA;
}

void renderView(const Layer& root, QImage& target, const QRect& rect)
{
    const bool deep32 = root.colorSetup && root.colorSetup->depth == 32;
    renderImpl(root, target, rect, deep32 ? s_viewExposureA.load() : 0.f);
}

QImage render16(const Layer& root, const QSize& size)
{
    QImage img(size, QImage::Format_RGBA64_Premultiplied);
    if (img.isNull())
        return img;
    img.fill(Qt::transparent);
    render(root, img, img.rect());
    return img;
}

QImage render(const Layer& root, const QSize& size)
{
    QImage img(size, QImage::Format_ARGB32_Premultiplied);
    if (img.isNull())
        return img;
    img.fill(Qt::transparent);
    render(root, img, img.rect());
    return img;
}

} // namespace Compositor
