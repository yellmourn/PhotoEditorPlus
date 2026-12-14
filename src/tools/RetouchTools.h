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

private:
    enum Mode { Idle, Drawing, Dragging };
    Mode m_mode = Idle;
    QPolygonF m_points;
    QPointF m_start, m_current;
    SelectionMode m_selMode = SelectionMode::New;
};
