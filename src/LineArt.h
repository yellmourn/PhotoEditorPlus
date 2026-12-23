#pragma once

#include <QImage>
#include <QPoint>
#include <QSize>

#include <vector>

// Line drawings: finding the areas between the lines even when a line has a small gap, for the Paint Bucket
// ("Close Gaps") and the Auto Color tool.
namespace LineArt {

struct Areas {
    int w = 0, h = 0;
    int count = 0;                  // areas are 1..count
    std::vector<int> label;         // per pixel, 0 = a line
    std::vector<int> size;          // pixels, by label
};
// `open` per pixel: 1 = can be filled, 0 = a line. An opening narrower than `gap` pixels separates two areas.
Areas areas(const std::vector<uchar>& open, int w, int h, double gap);

// Paint Bucket: like SelectOps::floodMask, but doesn't run out through openings narrower than `gap`.
QImage floodMask(const QImage& source, const QPoint& seed, int tolerance, double gap);

// The parts of a drawing that aren't lines. strength 0..100: higher also counts light and thin lines.
std::vector<uchar> openParts(const QImage& drawing, int strength);

// Colors for the areas from rough strokes (`strokes`: solid colors on a see-through picture). An area takes the
// color of the stroke in it; with several, they meet halfway. A stroke that only slips over a line a little
// doesn't count there. Half see-through strokes keep their area empty. The colors go on a bit under the lines, so that nothing shines through.
QImage colored(const Areas& a, const QImage& strokes);

} // namespace LineArt
