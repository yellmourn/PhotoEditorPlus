#pragma once

#include <QPointF>
#include <QRectF>
#include <QStringList>

#include <vector>

class CanvasView;
class Document;
class Layer;
class QPainter;

// Smart Guides: while moving, transforming or selecting, show (and snap to) lines where an
// edge or centre lines up with the canvas or with another layer's content.
class SmartGuides
{
public:
    struct Line {
        bool vertical;     // a vertical line at x = pos
        double pos;
        double from, to;   // extent along the line
        int inside = 0;    // +1 / -1: the moving shape lies on that side (the line gets a second pixel there)
    };

    bool enabled() const;  // View > Show > Smart Guides (and Extras)
    // Collect the edges and centres of the canvas and of visible layers (except `exclude` and its children).
    void collect(Document* doc, const Layer* exclude);
    void collect(Document* doc, const std::vector<const Layer*>& exclude);
    // Lines up a moving rectangle; returns the shift to add to it (zero when Snap is off).
    QPointF snapRect(const QRectF& r, double tolerance);
    // Lines up a point (e.g. the corner of a marquee).
    // `towards`: a point on the shape's side (e.g. the marquee's other corner) for the 2-pixel edge line.
    QPointF snapPoint(const QPointF& p, double tolerance, const QPointF& towards = QPointF(qQNaN(), qQNaN()));
    void clear() { m_lines.clear(); }
    // Ctrl held: snapping does the opposite of View > Snap (off when on, on when off).
    void setInvertSnap(bool invert) { m_invertSnap = invert; }
    bool snapping() const;
    void addLine(const Line& l) { m_lines.push_back(l); }
    const std::vector<Line>& lines() const { return m_lines; }
    void draw(QPainter& p, const CanvasView* view) const;

    // Opaque bounds of a layer's pixels in document coordinates (cached per image).
    static QRect contentRect(const Layer* l);

private:
    struct Target {
        double v;
        double from, to;
    };
    std::vector<Target> m_x, m_y;
    std::vector<Line> m_lines;
    bool m_invertSnap = false;
};

namespace ToolUtil {
// A small dark label next to the cursor (W/H while selecting, ΔX/ΔY while moving).
void drawReadout(QPainter& p, const QPointF& viewPos, const QStringList& lines);
}
