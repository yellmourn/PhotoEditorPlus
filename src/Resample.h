#pragma once

#include <QImage>
#include <QStringList>

// Image > Image Size: high quality scaling of 8, 16 and 32-bit pictures and grey masks.
namespace Resample {

// The order of the Resample box (saved in actions by number: add new ones at the end).
enum Method { Automatic, PreserveDetails, BicubicSmoother, BicubicSharper, Bicubic, Nearest, Bilinear, MethodCount };
QStringList methodNames();
// What Automatic stands for: Preserve Details' softer sibling when enlarging, a crisp one when reducing.
Method resolve(Method m, bool enlarging);

// Scales `src` to `size`. noiseReduction (0..100) is used by Preserve Details only.
// The format of the result is the one of `src` (ARGB32 premultiplied, RGBA64 / RGBA32F premultiplied or Grayscale8).
QImage scale(const QImage& src, const QSize& size, Method m, int noiseReduction = 0);

} // namespace Resample
