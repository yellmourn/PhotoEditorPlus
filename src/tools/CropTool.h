#pragma once

#include "tools/Tool.h"

#include <QRectF>

class CropTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override;
    void deactivate() override { cancel(); }
    bool isBusy() const override { return m_active; }

    void commit();
    void cancel();
    bool hasCropBox() const { return m_active; }
    // Reshapes the box to the ratio in the settings (keeping its centre, never growing it).
    void applyRatio();

private:
    enum Handle { None = 0, Left = 1, Right = 2, Top = 4, Bottom = 8, Inside = 16 };
    int hitTest(const QPointF& imagePos) const;

    bool m_active = false;   // a crop box exists
    bool m_dragging = false;
    int m_handle = None;
    QRectF m_rect;
    QRectF m_startRect;
    QPointF m_start;
    int m_hover = None;
};
