#pragma once

#include <QPointF>
#include <QString>
#include <QStringList>

#include <vector>

class CanvasView;
class Document;
class QPainter;

// Drawing guides: rulers, ellipses, curves and grids that brush strokes follow. Kept with the document (in our own data
// of a PSD file); never part of the picture. Vanishing points are in Perspective.h.
namespace DrawGuides {

enum Kind { Ruler, Parallel, Ellipse, Concentric, Curve, Isometric, FishEye, KindCount };
QStringList names();

struct Guide {
    int kind = Ruler;
    // Ruler, Parallel: two points. Ellipse, Concentric: center, end of one half axis, end of the other.
    // Curve: the points it runs through. Isometric: a crossing and the next one along the level line.
    // Fish-eye: center and a point on the rim.
    std::vector<QPointF> pts;
    bool operator==(const Guide& o) const { return kind == o.kind && pts == o.pts; }
};
struct Set {
    std::vector<Guide> list;
    bool follow = true; // strokes run along the guides
    int opacity = 75;   // %
    bool operator==(const Set& o) const { return list == o.list && follow == o.follow && opacity == o.opacity; }
};

Set load(const Document* doc);
void save(Document* doc, const Set& s); // repaints the views
// The guide that a drag from a to b makes.
Guide make(int kind, const QPointF& a, const QPointF& b);
// Moves one point of a guide (an ellipse keeps its axes square to each other).
void movePoint(Guide& g, int index, const QPointF& to, bool even);
double distance(const Guide& g, const QPointF& p); // to its drawn line (grids: to the crossing)
std::vector<QPointF> line(const Guide& g);         // the drawn main line of rulers, ellipses and curves
void draw(QPainter& p, const CanvasView* view, const Set& s, bool handles, int active = -1, int hot = -1);

// Keeps one stroke on a guide. Rulers, ellipses and curves take strokes that start near them; the others take every
// stroke, along the direction that its first pixels show.
class Follower
{
public:
    // Returns where the stroke really starts.
    QPointF begin(const Document* doc, const QPointF& start, double zoom, bool on);
    bool active() const { return m_on; }
    // The way from the last point to the one nearest to `pos`; empty while the direction isn't clear yet.
    std::vector<QPointF> to(const QPointF& pos, double zoom);

private:
    struct Path { // a line, an ellipse or a row of points
        int type = 0;
        QPointF c, u, v;
        std::vector<QPointF> pts;
        std::vector<double> at; // length up to each point
        double nearest(const QPointF& p) const;
        QPointF point(double t) const;
    };
    static Path straight(const QPointF& p, const QPointF& dir);
    static Path round(const QPointF& c, const QPointF& u, const QPointF& v);
    static Path along(const std::vector<QPointF>& pts);
    static Path arc(const QPointF& a, const QPointF& b, const QPointF& c); // the circle through three points
    void take(const Path& p, const QPointF& start);

    bool m_on = false, m_decided = false;
    std::vector<Path> m_ways; // to choose from
    Path m_path;
    double m_t = 0;
    QPointF m_start;
};

} // namespace DrawGuides
