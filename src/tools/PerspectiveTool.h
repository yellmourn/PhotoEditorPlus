#pragma once

#include "tools/Tool.h"

// Perspective Guide: drag the vanishing points or the horizon; the options bar has the kind and the look.
class PerspectiveTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override;
    bool isBusy() const override { return m_drag >= 0; }

private:
    int hit(const QPointF& pos) const; // 0..2 a point, 3 the horizon, -1 nothing
    int m_drag = -1, m_hot = -1;
    QPointF m_last;
};
