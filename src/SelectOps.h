#pragma once

#include <QColor>
#include <QImage>
#include <QPoint>
#include <QPointF>

#include <vector>

class Document;

// Selection masks (Format_Grayscale8, 255 = selected) and the maths behind the
// selection tools and the Select menu.
namespace SelectOps {

// Pixels similar to the one at `seed` (Magic Wand, Paint Bucket, Magic Eraser).
// `source` is ARGB32 (premultiplied or not). Tolerance is 0..255 per channel.
QImage floodMask(const QImage& source, const QPoint& seed, int tolerance, bool contiguous, bool antiAlias = false);

// Distance from every pixel to the nearest one that is selected (or not selected).
std::vector<float> distanceTo(const QImage& mask, bool toSelected);

// Soft mask of pixels close to `color` (Select > Color Range). Fuzziness 0..200.
QImage colorRangeMask(const QImage& source, const QColor& color, int fuzziness);

// Grow (r > 0) or shrink (r < 0) a mask by a round brush of radius |r|.
QImage expand(const QImage& mask, int radius);
QImage contract(const QImage& mask, int radius);
// A band of `width` pixels around the edge of the selection.
QImage border(const QImage& mask, int width);
// Removes specks and rounds corners.
QImage smooth(const QImage& mask, int radius);
// Mask -> 0/255 at the 50% level.
QImage threshold(const QImage& mask, int level = 128);
// Soften edges (Gaussian-like blur).
QImage feather(const QImage& mask, double radius);

// Select > Grow / Similar: every pixel within tolerance of a selected colour,
// touching the selection (grow) or anywhere (similar).
QImage growSimilar(const QImage& source, const QImage& mask, int tolerance, bool contiguous);

// Select and Mask edge adjustments, in this order: smooth, feather, contrast, shift edge (-100..100 %).
QImage refine(const QImage& mask, int smoothRadius, double featherRadius, int contrast, int shiftEdge);

// Gradient magnitude (0..255) used by the Magnetic Lasso to find edges.
QImage edgeMap(const QImage& source);

// Quick Selection: adds what lies under a round brush of `size` at `center`, and similar colours next to
// it up to the nearest edges, to `stroke` (Grayscale8). `edges` is edgeMap(source).
void quickGrow(const QImage& source, const QImage& edges, QImage& stroke, const QPointF& center, int size);

// Pixels to compare colours on: the whole image or the active layer, in document coordinates.
QImage samplingImage(Document* doc, bool allLayers);

} // namespace SelectOps
