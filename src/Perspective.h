#pragma once

#include <QPointF>
#include <optional>

class CanvasView;
class Document;
class QPainter;

// Perspective guides for drawing: one, two or three vanishing points with lines running to them, and brushes that
// follow those lines. Kept with the document (in our own data of a PSD file); never part of the picture.
namespace Perspective {

struct Guide {
    int points = 0;             // 0 = none, 1..3
    QPointF vp[3];              // document pixels; 0 and 1 are on the horizon, 2 is above or below
    int density = 24;           // lines around each point
    int opacity = 55;           // %
    bool assist = true;         // brush strokes run along the lines
    bool operator==(const Guide& o) const;
};

Guide load(const Document* doc);
void save(Document* doc, const Guide& g); // repaints the views
Guide standard(const Document* doc, int points); // a sensible start for this canvas
void draw(QPainter& p, const CanvasView* view, const Guide& g, bool handles, int hot = -1);

// Keeps one stroke on a line: the first few pixels decide which direction is meant (towards one of the points, or the
// level and upright lines that the kind of perspective leaves straight), the rest of the stroke stays on it.
class Follower
{
public:
    void begin(const Document* doc, const QPointF& start, bool on);
    bool active() const { return m_on; }
    // Where the stroke goes for the pointer at `pos`; nothing while the direction isn't clear yet.
    std::optional<QPointF> at(const QPointF& pos, double zoom);

private:
    bool m_on = false, m_decided = false;
    Guide m_guide;
    QPointF m_start, m_dir;
};

} // namespace Perspective
