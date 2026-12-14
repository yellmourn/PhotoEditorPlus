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

} // namespace Compositor
