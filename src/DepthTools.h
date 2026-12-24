#pragma once

#include <QImage>
#include <QJsonObject>
#include <QSize>

// What a depth map (Grayscale8, near = bright) is good for besides Lens Blur: fog that thickens with the distance, and
// masks that pick a distance (Camera Raw).
namespace DepthTools {

// A guess without any AI: flat ground up to the horizon (0..1 from the top), the sky behind everything.
QImage flatGround(const QSize& size, double horizon);

// Fog for a picture, to lie on it as a layer of its own (ARGB32 premultiplied, the picture's size).
// Settings: density, start (how far away it begins), low (0 = up to the sky, 100 = only near the ground), horizon,
// patches, size (of the patches), glow (light spreads in it): 0..100; color, seed.
QImage fog(const QImage& picture, const QImage& depth, const QJsonObject& settings);

// How much each spot belongs to the distances lo..hi (0 = near, 100 = far), soft over `smooth`.
QImage range(const QImage& depth, double lo, double hi, double smooth);

} // namespace DepthTools
