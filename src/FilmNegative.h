#pragma once

#include <QColor>
#include <QImage>
#include <QJsonObject>
#include <QRectF>

namespace Filters { namespace util { struct FImg; } }

// Film negatives (a scan, or a photo of one on a light box) to positives. Works in densities, as photo paper sees them:
// the film's own color (the orange of color film) comes off first, then each color layer is stretched by itself.
// Settings: kind (0 color, 1 black and white), base (the film's color, "#rrggbb"), low and high (three numbers each: the
// densities that become black and white; measured from the picture when missing), brightness, contrast, warmth, tint,
// saturation (-100..100). Used by the filter "filmNegative".
namespace FilmNegative {

// The film's own color: the clearest part of the picture, best the edge between two frames.
QColor findBase(const QImage& scan);
// `low` and `high` for this picture, added to the settings. `area`: only this part counts (fractions).
QJsonObject measured(const QImage& scan, const QJsonObject& settings, const QRectF& area = QRectF(0.08, 0.08, 0.84, 0.84));
void run(Filters::util::FImg& img, const QJsonObject& settings);
// Does this look like a color negative? (an orange cast that gets darker towards blue)
bool looksLikeOne(const QImage& img);

} // namespace FilmNegative
