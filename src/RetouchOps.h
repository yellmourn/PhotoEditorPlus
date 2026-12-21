#pragma once

#include <QImage>
#include <QPoint>
#include <QRect>

#include <functional>
#include <vector>

// Pixel maths for the healing tools.
namespace RetouchOps {

// Box blur (3 passes, close to a Gaussian) of float planes with `channels` values per pixel.
void blurPlanes(std::vector<float>& data, int w, int h, int channels, int radius);

// Healing: puts `src` into `out` where `mask` (0..1 per pixel of the layer, row stride = base width)
// is set, adjusting colour and brightness so it blends with the pixels around it.
// `base` is the untouched layer, `out` the layer being edited (same size). Only `region` changes.
void heal(QImage& out, const QImage& base, const QImage& src, const std::vector<float>& mask, const QRect& region);
// The same on deep pixels (all three Format_RGBA64_Premultiplied, or all Format_RGBA32FPx4_Premultiplied).
void healDeep(QImage& out, const QImage& base, const QImage& src, const std::vector<float>& mask, const QRect& region);

// Finds a nearby offset whose pixels match the surroundings of the masked area best
// (Spot Healing). `bounds` is the masked area in layer coordinates.
QPoint findSourceOffset(const QImage& base, const std::vector<float>& mask, const QRect& bounds, bool thorough);

} // namespace RetouchOps
