#pragma once

#include <QImage>
#include <QPoint>
#include <QRgba64>

class Document;
class Layer;

// 16 bits per channel (Image > Mode > 16 Bits/Channel). Pixel layers of a 16-bit document keep a
// second copy of their pixels at 16 bits (Layer::hi, Format_RGBA64_Premultiplied, at Layer::hiOffset).
// The 8-bit Layer::image stays what the tools paint on. Wherever the two still agree, the 16-bit
// value is used for compositing, adjustments and saving; pixels a tool changed at 8 bits simply
// use their new 8-bit value. So gradients, adjustments, opening and saving keep 16 bits, while
// painting and most filters work at 8-bit precision on the pixels they touch.
namespace HighBit {

bool isDeep(const Document* doc);                 // 16-bit document
bool has(const Layer& l);                         // layer has 16-bit pixels
inline QRgb to8(QRgba64 p) { return p.toArgb32(); }

// The 16-bit value of the layer pixel at image position (x, y) whose 8-bit value is p8, or
// false when only the 8-bit value is valid there.
inline bool pixel(const Layer& l, const QImage& hi, const QPoint& hiOffset, const QPoint& imageOffset,
                  const QSize& imageSize, int x, int y, QRgb p8, QRgba64* out)
{
    // Same document position first (painting grows layers), then the same spot in a moved layer.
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
    (void)l;
    return false;
}

// The layer's pixels at 16 bits (same size and place as `image8`, which is usually l.image).
QImage merged16(const Layer& l, const QImage& image8);
QImage merged16(const Layer& l);
// Sets both copies from a 16-bit image placed at the layer's offset.
void set16(Layer* l, const QImage& img16);
// Image > Mode > 8 / 16 Bits/Channel for every pixel layer (the caller records history).
void convert(Document* doc, int bits);
// After `l->image = Adjustments::apply(...)` on a 16-bit layer: keeps the 16-bit result.
void adopt(Layer* l);
// Used by Adjustments::apply to hand its 16-bit result to adopt().
void remember(const QImage& out8, const QImage& out16);

} // namespace HighBit
