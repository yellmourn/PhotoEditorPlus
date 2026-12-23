#pragma once

#include <QImage>
#include <QPoint>
#include <QRect>
#include <QSize>

// Content-aware tools: fill a hole from the rest of the picture (PatchMatch, several scales),
// and resize while keeping the important parts (seam carving).
namespace ContentAware {

struct FillOptions {
    int patch = 7;            // patch size in pixels (odd)
    bool wholeLayer = false;  // sample from the whole image, not just around the hole
    bool everywhere = false;  // with an allowed mask: use all of it, however large the picture
    bool colorAdapt = true;   // even out brightness at the edge of the fill
    unsigned seed = 1;
};

// img: ARGB32 premultiplied. hole: Grayscale8, same size, >0 = to fill (soft values blend).
// allowed: optional Grayscale8 (>127 may be copied from); null = everywhere outside the hole.
// Returns the filled image (same size), or a null image if there was nothing usable to copy from.
QImage fill(const QImage& img, const QImage& hole, const QImage& allowed, const FillOptions& o = {});

// Seam carving: changes the image size by taking out (or doubling) the least important lines.
// protect: optional Grayscale8 (>127 kept), protectSkin keeps skin tones.
QImage scale(const QImage& img, const QSize& newSize, const QImage& protect = QImage(), bool protectSkin = false);

// Grayscale8 mask of the pixels > 0 in a selection, cropped/offset into a layer's own coords.
QImage maskForLayer(const QImage& docSelection, const QRect& layerRect);

} // namespace ContentAware
