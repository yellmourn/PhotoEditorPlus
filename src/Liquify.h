#pragma once

#include <QImage>
#include <QJsonObject>
#include <QPointF>
#include <QRect>

#include <vector>

// Liquify: a displacement field over the layer. Each output pixel p shows the original
// pixel at p + D(p). The field may be stored at a coarser grid (`step` pixels per cell).
struct LiquifyField {
    int step = 1;
    int w = 0, h = 0;            // grid size
    QPoint origin;               // document position of grid point (0,0)
    std::vector<float> d;        // dx, dy per grid point (in pixels)
    std::vector<float> frozen;   // 0..1 per grid point (freeze mask)

    void init(const QRect& docRect, int step);
    bool isEmpty() const { return w == 0 || h == 0; }
    bool isIdentity() const;
    // Displacement at a document position (bilinear; zero outside the grid).
    QPointF at(double x, double y) const;
    QJsonObject toJson() const;   // field only (not the freeze mask)
    static LiquifyField fromJson(const QJsonObject& o);
};

namespace Liquify {

enum class Tool { ForwardWarp, Reconstruct, Smooth, TwirlCW, TwirlCCW, Pucker, Bloat, PushLeft, Freeze, Thaw };

struct Brush {
    double size = 100;     // diameter in pixels
    double density = 50;   // 0..100: how soft the edge is
    double pressure = 100; // 0..100
    double rate = 80;      // 0..100: speed of the stationary tools
};

// Applies one brush dab at document position `at` (drag `delta` since the last dab).
// Returns the changed document rectangle.
QRect dab(LiquifyField& f, Tool tool, const Brush& b, const QPointF& at, const QPointF& delta, double penPressure = 1.0);

// Warps `src` (ARGB32 premultiplied, top-left at `offset` in the document) through the field.
// Only `rect` (document coordinates) is computed into `out`, which has the size of `src`.
void render(const QImage& src, const QPoint& offset, const LiquifyField& f, QImage& out, const QRect& rect);

} // namespace Liquify
