#pragma once

#include <QImage>
#include <QPoint>
#include <QRgba64>

#include <algorithm>
#include <cmath>
#include <vector>

class Document;
class Layer;

// 16 and 32 bits per channel (Image > Mode > 16 / 32 Bits/Channel). Pixel layers of a deep document
// keep a second copy of their pixels (Layer::hi at Layer::hiOffset): Format_RGBA64_Premultiplied in
// 16-bit documents, Format_RGBA32FPx4_Premultiplied (floats that may go above 1.0, HDR) in 32-bit ones.
// The 8-bit Layer::image stays what most tools work on. Wherever the two still agree, the deep
// value is used for compositing, adjustments, filters and saving; pixels something changed at 8 bits
// simply use their new 8-bit value.
namespace HighBit {

bool isDeep(const Document* doc);                 // 16- or 32-bit document
bool isFloat(const Document* doc);                // 32-bit document
int depth(const Document* doc);                   // 8, 16 or 32
bool has(const Layer& l);                         // layer has deep pixels
inline bool isFloatImage(const QImage& img)
{
    return img.format() == QImage::Format_RGBA32FPx4_Premultiplied || img.format() == QImage::Format_RGBA32FPx4 ||
           img.format() == QImage::Format_RGBX32FPx4;
}
inline QImage::Format formatFor(int bits)
{
    return bits == 32 ? QImage::Format_RGBA32FPx4_Premultiplied : QImage::Format_RGBA64_Premultiplied;
}
inline QRgb to8(QRgba64 p) { return p.toArgb32(); }
// 32-bit documents hold gamma-encoded floats like our 8/16-bit pixels (so tools and blend modes
// behave the same); HDR files (EXR, Radiance, PFM, 32-bit PSD/TIFF) store linear light.
inline float fromLinear(float v) { return v <= 0.f ? 0.f : std::pow(v, 1.f / 2.2f); }
inline float toLinear(float v) { return v <= 0.f ? 0.f : std::pow(v, 2.2f); }
inline int f8(float v) { return v <= 0.f ? 0 : v >= 1.f ? 255 : int(v * 255.f + 0.5f); }
// Premultiplied float pixel (colour may be above alpha: brighter than white) -> 8-bit premultiplied.
inline QRgb to8(const float* p)
{
    const int a = f8(p[3]);
    return qRgba(std::min(f8(p[0]), a), std::min(f8(p[1]), a), std::min(f8(p[2]), a), a);
}
inline QRgba64 to16(const float* p)
{
    auto c = [](float v) { return quint16(v <= 0.f ? 0 : v >= 1.f ? 65535 : int(v * 65535.f + 0.5f)); };
    const quint16 a = c(p[3]);
    return qRgba64(std::min(c(p[0]), a), std::min(c(p[1]), a), std::min(c(p[2]), a), a);
}

// The deep value of the layer pixel at image position (x, y) whose 8-bit value is p8, as premultiplied
// floats (16-bit values scaled to 0..1), or false when only the 8-bit value is valid there.
inline bool pixelF(const QImage& hi, const QPoint& hiOffset, const QPoint& imageOffset, const QSize& imageSize,
                   int x, int y, QRgb p8, float* out)
{
    const bool fl = isFloatImage(hi);
    auto at = [&](int hx, int hy) {
        if (fl) {
            const float* v = reinterpret_cast<const float*>(hi.constScanLine(hy)) + size_t(hx) * 4;
            if (to8(v) != p8)
                return false;
            std::copy(v, v + 4, out);
            return true;
        }
        const QRgba64 v = reinterpret_cast<const QRgba64*>(hi.constScanLine(hy))[hx];
        if (to8(v) != p8)
            return false;
        out[0] = v.red() / 65535.f;
        out[1] = v.green() / 65535.f;
        out[2] = v.blue() / 65535.f;
        out[3] = v.alpha() / 65535.f;
        return true;
    };
    // Same document position first (painting grows layers), then the same spot in a moved layer.
    const int hx = x + imageOffset.x() - hiOffset.x(), hy = y + imageOffset.y() - hiOffset.y();
    if (hx >= 0 && hy >= 0 && hx < hi.width() && hy < hi.height() && at(hx, hy))
        return true;
    if (hi.size() == imageSize && (hx != x || hy != y) && at(x, y))
        return true;
    return false;
}

// The same as a 16-bit value (float values are clipped to 0..1).
inline bool pixel(const Layer& l, const QImage& hi, const QPoint& hiOffset, const QPoint& imageOffset,
                  const QSize& imageSize, int x, int y, QRgb p8, QRgba64* out)
{
    (void)l;
    if (!isFloatImage(hi)) {
        int hx = x + imageOffset.x() - hiOffset.x(), hy = y + imageOffset.y() - hiOffset.y();
        if (hx >= 0 && hy >= 0 && hx < hi.width() && hy < hi.height()) {
            const QRgba64 v = reinterpret_cast<const QRgba64*>(hi.constScanLine(hy))[hx];
            if (to8(v) == p8) {
                *out = v;
                return true;
            }
        }
        if (hi.size() == imageSize && (hx != x || hy != y)) {
            const QRgba64 v = reinterpret_cast<const QRgba64*>(hi.constScanLine(y))[x];
            if (to8(v) == p8) {
                *out = v;
                return true;
            }
        }
        return false;
    }
    float f[4];
    if (!pixelF(hi, hiOffset, imageOffset, imageSize, x, y, p8, f))
        return false;
    *out = to16(f);
    return true;
}

// The layer's pixels at 16 bits (same size and place as `image8`, which is usually l.image).
QImage merged16(const Layer& l, const QImage& image8);
QImage merged16(const Layer& l);
// The same in the layer's own deep format (float in 32-bit documents, 16 bits otherwise).
QImage mergedHi(const Layer& l, const QImage& image8);
QImage mergedHi(const Layer& l);
// The layer's pixels as premultiplied floats (Format_RGBA32FPx4_Premultiplied), deep where possible.
QImage mergedFloat(const Layer& l, const QImage& image8);
// Sets both copies from a deep image placed at the layer's offset. A float image is kept as floats,
// a 16-bit one becomes floats when the layer already holds floats (32-bit document).
void set16(Layer* l, const QImage& deep);
// The same, storing in the format for `bits` (16 or 32).
void setHi(Layer* l, const QImage& deep, int bits);
// 8-bit premultiplied copy of a deep image.
QImage to8Image(const QImage& deep);
// Image > Mode > 8 / 16 / 32 Bits/Channel for every pixel layer (the caller records history).
// Going down from 32 bits, `exposure` (stops) and `gamma` are applied first.
void convert(Document* doc, int bits, double exposure = 0.0, double gamma = 1.0);
// After `l->image = Adjustments::apply(...)` on a deep layer: keeps the deep result.
void adopt(Layer* l);
// Used by Adjustments::apply to hand its 16-bit result to adopt().
void remember(const QImage& out8, const QImage& out16);

// Filters at high bit depth. While a Scope is alive (on this thread), Filters' toF() reads the deep
// copy of an image it is given when that image is `src8` (or a later result of fromF), and fromF()
// keeps its float result. result() is the filter's deep output for `final8`, or a null image.
class FilterScope {
public:
    FilterScope(const QImage& src8, const QImage& deep);
    ~FilterScope();
    QImage result(const QImage& final8, int bits) const;
    FilterScope(const FilterScope&) = delete;
    FilterScope& operator=(const FilterScope&) = delete;
};
// Hooks for Filters::util::toF / fromF: deep floats for an 8-bit image, or false.
bool filterIsDeep(const QImage& img8); // there are such floats
bool filterSource(const QImage& img8, std::vector<float>& out);
void filterResult(const QImage& img8, const std::vector<float>& d, int w, int h);

} // namespace HighBit
