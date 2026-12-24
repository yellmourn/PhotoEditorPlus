#pragma once

#include <QImage>
#include <QJsonObject>
#include <QSize>
#include <QStringList>

#include <memory>

// Product pictures with your own design on them: a shirt, a bag, a mug, a phone, a framed poster... Everything is made here
// (Render3d, or a height map for cloth), in any size and color.
namespace Mockup {

struct Kind {
    const char* id;
    const char* name;
    double aspect;     // width / height of the printed area; 0 = the design's own
    const char* color; // the object's usual color
};
const std::vector<Kind>& kinds();

// What a picture needs to know about every spot; can be colored in again and again without working it out anew.
class Frame;
using FramePtr = std::shared_ptr<const Frame>;
// Settings that change the shape: kind, turn (-100..100), light (-100..100, from the left or right), soft (0..100).
// `design`: width / height of the design. `samples`: 1 = quick, 2 = smooth edges (2 x 2 per pixel).
FramePtr shape(const QJsonObject& settings, double design, const QSize& size, int samples);

struct Result {
    QImage object;     // the picture with a blank object
    QImage design;     // the design as it lies on it, lit (premultiplied, same size)
};
// Settings: color, paper (background), size (percent of the printed area), x, y (-100..100), fill (fill the area or fit in it).
Result color(const Frame& frame, const QImage& design, const QJsonObject& settings);

} // namespace Mockup
