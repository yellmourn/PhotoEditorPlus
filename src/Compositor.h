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

// One channel of a separable blend mode (values 0..1); non-separable modes return s.
float blendSeparable(BlendMode m, float base, float src);

} // namespace Compositor
