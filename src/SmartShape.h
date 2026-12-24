#pragma once

#include <QPointF>
#include <QPolygonF>
#include <QString>

// Turns a rough stroke into the clean shape it was meant to be: a line, a smooth curve, a zigzag of straight lines, a
// circle or ellipse, a triangle, a square or rectangle, a regular polygon.
namespace SmartShape {

struct Shape {
    enum Kind { None, Line, Curve, Corners, Ellipse, Rectangle, Polygon } kind = None;
    QPolygonF points;     // Line: its ends; Curve: the way; Corners, Polygon: the corners
    QPointF center;       // Ellipse, Rectangle
    double a = 0, b = 0;  // ... half its width and height
    double angle = 0;     // ... turned (radians)
    bool closed() const { return kind == Ellipse || kind == Rectangle || kind == Polygon; }
    QString name() const;
    // As a line to paint along, about one point per `step`.
    QPolygonF outline(double step) const;
};

// `unit` = the size of a screen pixel in the stroke's own measure.
Shape recognize(const QPolygonF& stroke, double unit);
// Still held and dragged on: from `grab` to `now`. A line's end follows; the others grow and turn. `perfect` (Shift) =
// circles, squares, and angles in steps.
Shape dragged(const Shape& s, const QPointF& grab, const QPointF& now, bool perfect);

} // namespace SmartShape
