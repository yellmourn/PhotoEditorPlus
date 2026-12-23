#pragma once

#include <QImage>
#include <QJsonObject>
#include <QPoint>
#include <QSize>

namespace Filters { namespace util { struct FImg; } }

// Lens Blur with a depth map: things at the focus distance stay sharp, everything nearer or farther goes
// out of focus the way a camera lens does it (iris shape, glowing highlights, no smearing across edges).
namespace LensBlur {

// Settings (JSON): engine 2, radius (px at the farthest point), focus 0..100, range 0..100 (depth of the
// sharp zone), invert, blades 0 (round) or 3..8, curve 0..100, angle, brightness, threshold, noise,
// source ("ai", "subject", "brightness", "mask", "selection" or "none") and depthPng (Grayscale8, near = bright,
// covering the whole document; left out for "none": all is blurred alike).
void run(Filters::util::FImg& img, const QJsonObject& p, QPoint offset, QSize docSize, double scale = 1.0);

// The depth map as it is stored in the settings, and read back.
QString encodeDepth(const QImage& depth);
QImage decodeDepth(const QJsonObject& p);
// Lines a coarse depth map up with the outlines in the picture. Returns Grayscale8, at most 1600 px.
QImage refineDepth(const QImage& depth, const QImage& picture);

} // namespace LensBlur
