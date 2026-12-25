#pragma once

#include "../Layer.h"

#include <QImage>
#include <QPoint>

// Small helpers the readers of other programs' files share.
namespace LayerPixels {

// Cuts away the see-through edge of a picture (any of the three layer formats) and moves `offset` along.
// A picture with nothing in it becomes null.
void trim(QImage& img, QPoint& offset);
// Gives a layer its pixels: `img` is ARGB32, RGBA64 or RGBA32FPx4 (premultiplied), `bits` the depth of the document.
void set(Layer* layer, QImage img, QPoint offset, int bits);
// Layer sizes files may ask for: anything bigger is damage.
bool sane(const QRect& r);

} // namespace LayerPixels
