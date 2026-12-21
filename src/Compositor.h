#pragma once

#include "Layer.h"

#include <QImage>
#include <QRect>

namespace Compositor {

// Renders the visible layers under `root` into `target` (Format_ARGB32_Premultiplied,
// document-sized). Only the pixels inside `rect` are recomputed.
void render(const Layer& root, QImage& target, const QRect& rect);

// Convenience: renders the whole tree to a new image of the given size.
QImage render(const Layer& root, const QSize& size);
// The same at 16 bits per channel (Format_RGBA64_Premultiplied).
QImage render16(const Layer& root, const QSize& size);
// The same at 32 bits (Format_RGBA32FPx4_Premultiplied; colours may go above 1.0).
QImage render32(const Layer& root, const QSize& size);
// render16 or render32 for a 16- or 32-bit document.
QImage renderDeep(const Layer& root, const QSize& size, int bits);

// What the canvas shows: like render(), but a 32-bit document is shown with the 32-bit preview
// exposure (stops, View > 32-bit Preview Exposure / status bar slider). Only for display.
void renderView(const Layer& root, QImage& target, const QRect& rect);
void setViewExposure(float stops);
float viewExposure();

// One channel of a separable blend mode (values 0..1); non-separable modes return s.
float blendSeparable(BlendMode m, float base, float src);

} // namespace Compositor
