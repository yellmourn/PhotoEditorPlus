#pragma once

#include "tools/Tool.h"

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
    bool isBusy() const override { return m_dragging; }

private:
    QRectF currentRect() const;
    bool m_dragging = false;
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

private:
    bool m_dragging = false;
    QPolygonF m_points;
    SelectionMode m_mode = SelectionMode::New;
};
