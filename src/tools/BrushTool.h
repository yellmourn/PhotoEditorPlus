#pragma once

#include "tools/Tool.h"

#include <vector>

// Brush and Eraser: round dabs with hardness, opacity, flow and pen pressure.
class BrushTool : public Tool
{
public:
    BrushTool(CanvasView* view, ToolSettings* settings, bool eraser)
        : Tool(view, settings), m_eraser(eraser) {}
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override;
    bool hidesCursor() const override { return true; }
    void deactivate() override;
    bool isBusy() const override { return m_painting; }

private:
    BrushParams& params() const { return m_eraser ? m_settings->eraser : m_settings->brush; }
    void dabsTo(const QPointF& p, qreal pressure);
    void dab(const QPointF& center, qreal pressure);
    void composite(const QRect& layerRect);
    void endStroke();

    bool m_eraser;
    bool m_painting = false;
    Layer* m_layer = nullptr;
    QImage m_base;                  // layer pixels before the stroke
    std::vector<float> m_mask;      // stroke coverage per layer pixel
    QPointF m_last;
    qreal m_lastPressure = 1;
    double m_carry = 0;             // distance since last dab
    QRect m_dirty;                  // layer coordinates, since last composite
    QRect m_strokeBounds;
    QPointF m_hover{-1e9, -1e9};
    QPointF m_lastStrokeEnd{-1e9, -1e9};
    QColor m_color;
};
