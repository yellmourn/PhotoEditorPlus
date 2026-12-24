#pragma once

#include <QImage>
#include <QPoint>
#include <QSize>

// 360-degree photos: a full sphere unrolled into a picture twice as wide as high (equirectangular).
namespace Panorama360 {

// Where someone in the middle of the sphere looks. Degrees.
struct View {
    double yaw = 0;     // to the right, 0 = the middle of the picture
    double pitch = 0;   // up
    double roll = 0;    // clockwise
    double fov = 90;    // how wide the view is
};

bool looksLikeOne(const QSize& size);                 // twice as wide as high
// The flat picture seen in that direction. `picture`: any 32-bit format, result ARGB32 premultiplied.
QImage look(const QImage& picture, const View& v, const QSize& size, bool fine = true);
// The size at which a view shows about every pixel the photo has there.
QSize fullSize(const QSize& picture, const View& v, double aspect = 4.0 / 3.0);
// The other way: what changed between `before` and `after` (flat pictures of view v) on the unrolled
// photo, see-through elsewhere. *at = where the result's top left corner goes.
QImage putBack(const QImage& before, const QImage& after, const View& v, const QSize& picture, QPoint* at);
// Turns the whole sphere: levels a tilted horizon or moves what is in the middle.
QImage turn(const QImage& picture, double yaw, double pitch, double roll);
// The whole sphere as a small round planet (or, inside out, a tunnel).
QImage littlePlanet(const QImage& picture, int size, double zoom, double angle, bool tunnel);

} // namespace Panorama360
