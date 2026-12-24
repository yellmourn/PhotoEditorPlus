#pragma once

#include "VectorPath.h"

#include <QColor>
#include <QImage>
#include <QJsonObject>
#include <QSize>
#include <QString>
#include <QStringList>

#include <atomic>
#include <vector>

class QPainter;

// Image Trace (Layer > Image Trace): turns a picture into shapes with clean curves.
//
// How it works: the picture's colors are reduced to a few (looking only at real areas, not at the soft pixels along
// their edges), every pixel gets one of them, and the outlines between the areas are followed with sub-pixel
// accuracy, using how much of each color an edge pixel holds. The outlines are then cut at their corners and
// fitted with as few Bezier curves as the tolerance allows. "Lines" mode follows the middle of the lines instead
// and gives strokes with a width.
namespace ImageTrace {

struct Options {
    enum Mode { Color, Gray, BlackWhite, Lines };
    enum Background { Keep, LeaveOutAround, LeaveOutEverywhere };
    int mode = Color;
    bool autoColors = true;  // finds out how many colors there are; else `colors`
    int colors = 6;          // 2..64
    int threshold = 128;     // BlackWhite and Lines: darker than this counts as black (1..255)
    int detail = 70;         // 0..100, how closely the curves follow the picture
    int corners = 60;        // 0..100, higher = more corners stay sharp
    int noise = 10;          // areas with fewer pixels than this are left out
    int smooth = 0;          // 0..10, evens out grain first
    int background = Keep;
    bool overlap = true;     // colors reach a little under the ones above them, so that no gaps show; else side by side
    bool regular = true;     // straight lines, circles and ellipses become exact ones
    double thickest = 12;    // Lines: thicker parts become filled shapes (pixels)

    QJsonObject toJson() const;
    static Options fromJson(const QJsonObject& o);
    bool operator==(const Options& o) const { return toJson() == o.toJson(); }
};

struct Preset {
    QString name, tip;
    Options options;
};
const std::vector<Preset>& presets();

// Everything of one color (or, for lines, of one width), in picture coordinates.
struct Shape {
    VectorPath path;
    std::vector<int> piece;  // for each sub-path: which separate piece it belongs to (an outline and its holes)
    QColor color;
    double stroke = 0;       // > 0: open lines of this width, not filled
};

struct Result {
    QSize size;
    std::vector<Shape> shapes; // bottom to top
    std::vector<QColor> palette;
    int pieces = 0, points = 0;
    bool isEmpty() const { return shapes.empty(); }
    ShapeData data(const Shape& s) const;
};

// Works on any thread. `stop` (may be null): set to true from outside to give up (the result is then empty).
Result trace(const QImage& picture, const Options& o, const std::atomic<bool>* stop = nullptr);

// One shape for each separate piece instead of one for each color.
std::vector<Shape> separate(const Shape& s);

void draw(QPainter& p, const Result& r);
QByteArray svg(const Result& r);

} // namespace ImageTrace
