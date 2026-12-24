#pragma once

#include "DrawGuides.h"
#include "tools/Tool.h"

// Drawing Guide: a drag on the canvas makes a guide of the chosen kind; its points and the guide itself can be dragged.
class DrawGuideTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    void deactivate() override { m_mode = 0; }
    QCursor cursor() const override;
    bool isBusy() const override { return m_mode != 0; }
    void removeActive();

private:
    bool find(const QPointF& pos, int* guide, int* point) const; // point -1 = the line itself
    int m_active = 0;
    int m_mode = 0; // 1 a point, 2 the whole guide, 3 a new one
    int m_point = -1, m_hotGuide = -1, m_hotPoint = -1;
    QPointF m_start, m_last;
};
