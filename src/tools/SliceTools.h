#pragma once

#include "Slices.h"
#include "tools/Tool.h"

// Slice Select tool: click a slice to choose it, drag to move or resize it, double-click for its web options.
class SliceSelectTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    QCursor cursor() const override { return m_cursor; }

    // The outlines and numbers of every slice (all tools, View > Show > Slices).
    static void draw(QPainter& p, const CanvasView* view);

private:
    int handleAt(const QPointF& pos) const; // 0..7 around the only selected slice, -1 none

    QCursor m_cursor = Qt::ArrowCursor;
    int m_drag = -2;                        // -2 none, -1 whole slice, 0..7 a handle
    QPointF m_start;
    SliceList m_before;
    bool m_changed = false;
    qint64 m_lastClick = 0;
    int m_lastHit = 0;
};

// Slice tool: drag to cut out a slice. Hold Ctrl for the Slice Select tool.
class SliceTool : public Tool
{
public:
    SliceTool(CanvasView* view, ToolSettings* settings) : Tool(view, settings), m_select(view, settings) {}
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override { return m_select.key(e); }
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override { return Qt::CrossCursor; }

private:
    QRect rect(const ToolEvent& e) const;

    SliceSelectTool m_select;
    bool m_selecting = false;
    bool m_dragging = false;
    QPointF m_start;
    QRect m_rect;
};
