#pragma once

#include "ModelGeometry.h"

#include <QColor>
#include <QJsonObject>

// Lines that lie on the surface of a model: drips that run down it, and the seams, stitches and panel lines of the Line tool.
namespace SurfaceLines {

struct Dot {
    QVector3D place, normal; // on the surface
    float width = 0; // half of it
    float alpha = 1;
    float along = 0; // the way from the start
};
using Path = QVector<Dot>;

// What a texel shows of a path.
struct Spot {
    int path;
    float along, across; // `across` runs from -1 to 1
    float width, alpha;
    float total; // the length of the path
};
// Calls spot(x, y, Spot) for the texels of a material that lie under the paths (the closest path counts). Several threads.
void walk(const ModelPtr& model, int material, const QSize& size, const QVector<Path>& paths, const std::function<void(int, int, const Spot&)>& spot);

// A smooth line through places on the surface. `corners` = straight from one to the next.
Path through(const ModelGeometry& shape, const QVector<QVector3D>& places, float width, bool closed, bool corners);

// Drips for SurfaceMaterial: a mask (Grayscale8).
QImage drips(const ModelPtr& model, int material, const QSize& size, const ModelGeometry::Maps& shape, float amount, float length, float width, int seed);

// ---- the Line tool. A line is a material (SurfaceMaterial.h) whose coats have the wear
//   {"kind": "line", "shape": "stitch", "points": [x, y, z, ...], "width", "closed", "corners"}
// with places measured from the middle of the model in half diagonals, so it can be made anew at any time.
struct Style {
    QString id, name;
    float width; // to start with
    bool colored; // takes the foreground color
};
const QVector<Style>& styles();
struct Line {
    QString style = "groove";
    QVector<QVector3D> points; // of the model
    float width = 0.01f; // of the half diagonal
    bool closed = false, corners = false;
    QColor color;
};
QJsonObject material(const ModelPtr& model, const Line& line);
bool isLine(const QJsonObject& material);
Line lineOf(const ModelPtr& model, const QJsonObject& material);
QImage mask(const ModelPtr& model, int material, const QSize& size, const QJsonObject& wear);

} // namespace SurfaceLines
