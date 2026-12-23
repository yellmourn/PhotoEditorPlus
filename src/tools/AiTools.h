#pragma once

#include "tools/MaskBrushTools.h"
#include "tools/Tool.h"

#include <QTimer>

#include <memory>

// Object Selection: drag a box around an object (or click it); offline AI finds its outline, or a
// colour-based guess when the AI add-on isn't installed.
class ObjectSelectTool : public Tool
{
public:
    ObjectSelectTool(CanvasView* view, ToolSettings* settings);
    ~ObjectSelectTool() override;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    void paintOverlay(QPainter& p) override;
    void deactivate() override;
    QCursor cursor() const override { return Qt::CrossCursor; }
    bool isBusy() const override { return m_dragging; }

private:
    void look();           // asks the AI what's under the pointer
    void forget();
    bool lit(const QPointF& at) const; // the highlight covers this point

    bool m_dragging = false;
    QPointF m_start, m_end;
    SelectionMode m_mode = SelectionMode::New;

    // Object Finder: the thing under the pointer, on a copy of the picture at most 1024 px large.
    QTimer m_wait;
    QPointF m_at{-1, -1};
    QImage m_small;        // that copy, for the picture with key m_smallKey
    qint64 m_smallKey = 0;
    QImage m_found;        // Grayscale8, size of m_small; null = nothing lit
    QImage m_glow;         // what's drawn
    bool m_asking = false;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};

// Remove tool: paint over something; when the stroke ends it is filled in (offline AI, or
// Content-Aware without it) on a "Remove" layer.
class RemoveTool : public MaskBrushBase
{
public:
    using MaskBrushBase::MaskBrushBase;
    void press(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    void paintOverlay(QPainter& p) override;
    void deactivate() override;

protected:
    ToolId brushId() const override { return ToolId::RemoveTool; }
    void stamp(const QPointF& at) override;

private:
    QImage m_mask;
    QImage m_overlay;
};
