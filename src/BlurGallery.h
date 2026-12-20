#pragma once

#include <QJsonObject>
#include <QPointF>
#include <QImage>
#include <vector>

// Filter > Blur Gallery on the canvas: Field, Iris, Tilt-Shift, Path and Spin blurs, any number of
// each, combined into one result (filter id "blurGallery"; positions in document pixels).
namespace BlurGallery {

enum class Kind { Field, Iris, TiltShift, Path, Spin };

struct Pin {
    Kind kind = Kind::Field;
    QPointF c;              // centre (Path: start point)
    double blur = 15;       // px (Spin: degrees of rotation; Path: speed in px)
    double rx = 150, ry = 150; // Iris / Spin ellipse radii
    double angle = 0;       // degrees: ellipse / tilt-shift line rotation
    double feather = 0.5;   // Iris / Spin: share of the ellipse that stays sharp (0..1)
    double focus = 60, trans = 120; // Tilt-Shift: half width of the sharp band and of the fade (px)
    int sides = 0;          // Tilt-Shift: 0 both, 1 one side, 2 the other
    QPointF p2, ctrl;       // Path: end point and curve control point
    double taper = 0;       // Path: 0..1
    bool centered = true;   // Path
};

struct Effects {
    double bokeh = 0;       // Light Bokeh 0..1
    double range = 0.75;    // Light Range: brightness where bokeh starts
    double noise = 0;       // Noise amount 0..1 (added where it is blurred)
    bool monochrome = true;
};

QString kindName(Kind k);
QJsonObject toJson(const std::vector<Pin>& pins, const Effects& fx);
void fromJson(const QJsonObject& o, std::vector<Pin>& pins, Effects& fx);
// A new pin of this kind with sensible sizes for a document.
Pin defaultPin(Kind k, const QPointF& at, const QSize& docSize);

// Renders onto img (ARGB32 premultiplied) whose top-left sits at `offset` in the document.
// `scale` < 1 renders a reduced preview (img is the reduced image, offset in reduced pixels).
void render(QImage& img, const std::vector<Pin>& pins, const Effects& fx, const QPoint& offset, double scale = 1.0);

} // namespace BlurGallery
