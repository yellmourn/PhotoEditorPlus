#pragma once

#include "tools/Tool.h"
#include "VectorPath.h"

#include <QElapsedTimer>
#include <QPolygonF>
#include <set>
#include <utility>

// What the pen and path tools edit: the active shape layer's path, or the path selected in
// the Paths panel (the Work Path is made automatically).
namespace PathEdit {

struct Target {
    int kind = 0;            // 0 nothing, 1 shape layer, 2 document path, 3 layer vector mask
    Layer* layer = nullptr;
    int index = -1;
    VectorPath path;
    bool valid() const { return kind != 0; }
};

const PathList& paths(const Document* doc);
void setPaths(Document* doc, const PathList& list);
Target current(Document* doc);
Target selectedPath(Document* doc);
// Writes an edited path back (shape layers are redrawn). An empty name means no history step.
void store(Document* doc, const Target& t, const VectorPath& path, const QString& historyName);
// Makes (or reuses) the Work Path and selects it.
Target workPath(Document* doc);
// A new shape layer above the active one, filled per the tool settings.
Target newShapeLayer(Document* doc, const ToolSettings& s, const QString& name);

using PointSet = std::set<std::pair<int, int>>; // (sub-path, point)

struct Hit {
    int sub = -1;
    int pt = -1;
    int part = -1;           // 0 anchor, 1 in-handle, 2 out-handle, 3 segment (pt = segment start), 4 inside a sub-path
    double t = 0;            // position along the segment
};
Hit hitTest(const CanvasView* view, const VectorPath& path, const QPointF& imagePos, const PointSet& handlesShown,
            bool anchorsOnly = false);
// Splits a segment at t, returning the new point's index.
int insertPoint(VectorPath& path, int sub, int seg, double t);

// Curvature Pen: sets the handles of smooth points so the curve runs evenly through them. `around` limits it to
// the points next to that one (-1 = all).
void autoCurve(SubPath& sub, int around = -1);

void draw(QPainter& p, const CanvasView* view, const VectorPath& path, const PointSet& selected, bool anchors);

} // namespace PathEdit

class PenTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override;
    void deactivate() override;
    bool isBusy() const override { return m_drag != None; }

private:
    PathEdit::Target liveTarget() const;
    enum Drag { None, NewHandles, MoveAnchor, MoveHandle, Convert, Freeform, CloseHandles, CurveMove };
    void pressCurvature(const ToolEvent& e);
    void commitEdit(const QString& name);

    PathEdit::Target m_target;
    int m_drawing = -1;          // sub-path being drawn
    Drag m_drag = None;
    int m_sub = -1, m_pt = -1, m_handle = 0;
    QPointF m_press, m_hover;
    bool m_hoverValid = false;
    bool m_moved = false;
    QPolygonF m_free;
    PathEdit::PointSet m_selected;
    QElapsedTimer m_clickTimer;  // Curvature Pen: double-click makes a corner
    QPointF m_lastClick;
    bool m_curveNew = false;     // the drag started by adding a point
};

class PathSelectTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override { return Qt::ArrowCursor; }
    bool isBusy() const override { return m_dragging; }

private:
    void moveSelection(const QPointF& delta);
    bool direct() const { return m_settings->pathSelectVariant == 1; }

    PathEdit::Target m_target;
    std::set<int> m_subs;            // selected sub-paths (path selection)
    PathEdit::PointSet m_points;     // selected anchors (direct selection)
    bool m_dragging = false, m_moved = false, m_band = false;
    int m_handleSub = -1, m_handlePt = -1, m_handle = 0;
    QPointF m_press, m_last;
    VectorPath m_before;
};

class ShapeTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override { return Qt::CrossCursor; }
    bool isBusy() const override { return m_dragging; }

    // The outline for a drag from a to b with the current options.
    static VectorPath shapeFor(const ToolSettings& s, const QPointF& a, const QPointF& b, QRectF* box);

private:
    QPointF endPoint(const ToolEvent& e) const;
    bool m_dragging = false;
    QPointF m_start, m_end;
    Qt::KeyboardModifiers m_mods;
};
