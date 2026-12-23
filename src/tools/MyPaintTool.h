#pragma once

#include "DrawGuides.h"
#include "MyPaint.h"
#include "tools/MaskBrushTools.h"

#include <QElapsedTimer>
#include <QTimer>

// MyPaint Brush: paints with the brushes of MyPaint (see MyPaint.h).
class MyPaintTool : public MaskBrushBase
{
public:
    MyPaintTool(CanvasView* view, ToolSettings* settings);
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    void deactivate() override;

protected:
    ToolId brushId() const override { return ToolId::MyPaint; }
    void stamp(const QPointF&) override {}

private:
    void go(const QPointF& p, double seconds);
    void show();  // puts what was painted into the layer
    void finish();
    Layer* m_layer = nullptr;
    std::unique_ptr<MyPaint::Surface> m_surface;
    MyPaint::Brush m_brush;
    QImage m_base;
    bool m_keepAlpha = false;
    QRect m_strokeRect; // layer pixels
    QElapsedTimer m_clock;
    QTimer m_still;     // brushes that keep dripping while the pen doesn't move
    ToolEvent m_pen;
    DrawGuides::Follower m_guide;
};
