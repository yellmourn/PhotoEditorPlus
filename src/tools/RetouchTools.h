#pragma once

#include "tools/Tool.h"

#include <QPolygonF>

// Magic Eraser: click to erase similar colours to transparency.
class MagicEraserTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    QCursor cursor() const override { return Qt::CrossCursor; }
};

// Red Eye: click on an eye to remove the red.
class RedEyeTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    QCursor cursor() const override { return Qt::CrossCursor; }
};

// Remove Wire brush: paint roughly along a wire or cable; on release the thin line under the stroke is
// found and filled (smooth colour over sky, copied texture over busy areas).
class WireBrushTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void leave() override { m_hover = QPointF(-1e9, -1e9); }
    void release(const ToolEvent& e) override;
    void paintOverlay(QPainter& p) override;
    bool key(QKeyEvent* e) override;
    QCursor cursor() const override { return Qt::CrossCursor; }
    bool isBusy() const override { return m_drawing; }

private:
    bool m_drawing = false;
    QPolygonF m_points; // document coordinates
    QPointF m_hover{-1e9, -1e9};
};

// Patch: draw around an area (like the Lasso), then drag the selection to an area
// to copy from (Source) or to copy it to (Destination). The result is blended in.
class PatchTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override { return Qt::CrossCursor; }
    bool isBusy() const override { return m_mode != Idle; }

protected:
    // Called when the selection was dragged by `delta` (document pixels).
    virtual void applyDrag(const QPoint& delta);

private:
    enum Mode { Idle, Drawing, Dragging };
    Mode m_mode = Idle;
    QPolygonF m_points;
    QPointF m_start, m_current;
    SelectionMode m_selMode = SelectionMode::New;
};

// Content-Aware Move: select something (like the Lasso), then drag it somewhere else.
// Move mode fills the place it came from with matching surroundings; Extend leaves it and
// adds a copy. The moved piece is blended into its new place.
class ContentAwareMoveTool : public PatchTool
{
public:
    using PatchTool::PatchTool;

protected:
    void applyDrag(const QPoint& delta) override;
};

