#pragma once

#include "tools/Tool.h"
#include "SmartGuides.h"

#include <QPolygonF>

class MarqueeTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override { return Qt::CrossCursor; }
    bool isBusy() const override { return m_dragging || m_movingSel; }
    bool animatesOverlay() const override { return m_dragging; }

private:
    void trackEnd(const ToolEvent& e);
    QRectF currentRect() const;
    SmartGuides m_guides;
    bool m_dragging = false;
    bool m_movingSel = false;   // dragging inside the selection moves its outline
    QPointF m_moveStart;
    QPoint m_moveDelta;
    bool m_startedWithShift = false;
    QPointF m_start, m_end;
    Qt::KeyboardModifiers m_mods;
    SelectionMode m_mode = SelectionMode::New;
};

class LassoTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override { return Qt::CrossCursor; }
    bool isBusy() const override { return m_dragging; }
    bool animatesOverlay() const override { return m_dragging; }

private:
    bool m_dragging = false;
    QPolygonF m_points;
    SelectionMode m_mode = SelectionMode::New;
};

// Polygonal and Magnetic Lasso: click to place corners. Double-click, Enter or a
// click on the first point closes the shape; Backspace removes the last point;
// Esc cancels. The magnetic version follows edges as the mouse moves.
class PolygonLassoTool : public Tool
{
public:
    PolygonLassoTool(CanvasView* view, ToolSettings* settings, bool magnetic)
        : Tool(view, settings), m_magnetic(magnetic) {}
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override { return Qt::CrossCursor; }
    void deactivate() override;
    bool isBusy() const override { return m_dragging; }
    bool animatesOverlay() const override { return m_dragging; }

private:
    void finish();
    void cancel();
    QPointF snap(const QPointF& p) const;
    bool m_magnetic;
    QPolygonF m_points;          // fixed points
    QPolygonF m_live;            // magnetic: points since the last anchor
    QPointF m_cursor;
    qint64 m_lastClick = 0;
    QPointF m_lastClickPos;
    SelectionMode m_mode = SelectionMode::New;
    QImage m_edges;              // magnetic: edge strength of the image
    bool m_dragging = false;     // holding the button: freehand points
};

// Magic Wand: click to select similar colours.
class MagicWandTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    QCursor cursor() const override { return Qt::CrossCursor; }
};

// Quick Selection: paint over an area and the selection grows to its edges.
class QuickSelectTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void leave() override { m_hover = QPointF(-1e9, -1e9); }
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override { return Qt::CrossCursor; }
    bool hidesCursor() const override { return true; }
    bool isBusy() const override { return m_dragging; }
    void deactivate() override;

private:
    void grow(const QPointF& center);
    bool m_dragging = false;
    bool m_subtract = false;
    QImage m_source, m_edges, m_stroke, m_before;
    QPointF m_last;
    QPointF m_hover{-1e9, -1e9};
};
