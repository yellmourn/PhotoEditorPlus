#pragma once

#include <QImage>
#include <QPoint>
#include <QPointF>

#include <vector>

// Combining several photos: aligning, panoramas, exposure merging (HDR), focus stacking and stack modes.
// All images are ARGB32 premultiplied.
namespace PhotoMerge {

struct Alignment {
    QPointF shift;      // move the image by this to line it up with the reference
    double angle = 0;   // degrees, about the image centre (stacks only)
};

// Same-size images (brackets, focus stacks, stacks): small shift and rotation.
// `exposures`: one is brighter than the other; it stays where it is unless moving it clearly helps.
Alignment alignStack(const QImage& reference, const QImage& image, bool allowRotation, bool exposures = false);
// Panorama neighbours: where `image` overlaps `reference` (offset of image's top-left in reference coords).
// Returns false if no convincing overlap was found.
// `difference`: how well they fit there (0 = perfectly), to choose between neighbours.
bool findOverlap(const QImage& reference, const QImage& image, QPoint* offset, double* difference = nullptr);

// Exposure fusion of aligned brackets (well-exposed, contrasty, saturated pixels win), blended smoothly.
QImage fuseExposures(const std::vector<QImage>& images);
// Per-image masks (Grayscale8, 255 = use) picking the sharpest image at each pixel, softly blended.
std::vector<QImage> focusMasks(const std::vector<QImage>& images);
// Panorama: masks that hand each overlap to the image whose centre is closest, with a soft seam, ready to
// be used as layer masks for layers stacked bottom (index 0) to top.
std::vector<QImage> panoramaMasks(const std::vector<QImage>& images);
// Brightness/colour gain per image so overlaps match (reference = index 0).
void matchExposure(std::vector<QImage>& images);

enum class StackMode { Mean, Median, Minimum, Maximum, Range, Summation, Variance, StdDev, Midrange, Entropy, Skewness, Kurtosis };
QImage stack(const std::vector<QImage>& images, StackMode mode);

} // namespace PhotoMerge
