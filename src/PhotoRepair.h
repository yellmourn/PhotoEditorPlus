#pragma once

#include <QImage>
#include <QRect>

#include <functional>

// Old photos: finds scratches, dust, cracks and tears, fills them in, and brings faded colors back.
namespace PhotoRepair {

// Grayscale8 mask (255 = damaged) of the picture's size. sensitivity 0..100; `width`: how wide a scratch may be, in
// thousandths of the picture's longer side (1..20). light / dark: which kind to look for.
QImage findDamage(const QImage& picture, int sensitivity, int width, bool light, bool dark);

// Fills narrow damage from its edges, with the picture's own grain. Pixels farther than `reach` from the edge of the
// damage are left for a content-aware fill: *wide (may be null) gets a mask of them.
QImage fillNarrow(const QImage& picture, const QImage& mask, int reach, QImage* wide);
// How far to go with fillNarrow() in a picture of this size.
int narrowReach(const QSize& size);

// Faded prints: each color stretched back to its full range. amount 0..100. `mask`: damage that doesn't count.
QImage unfade(const QImage& picture, int amount, const QImage& mask);

} // namespace PhotoRepair
