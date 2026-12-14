#pragma once

#include "tools/Tool.h"

class BucketTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    QCursor cursor() const override { return Qt::CrossCursor; }
};

class GradientTool : public Tool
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
    QPointF m_start, m_end;
};
