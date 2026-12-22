#pragma once

#include "tools/MaskBrushTools.h"
#include "tools/Tool.h"

// Object Selection: drag a box around an object (or click it); offline AI finds its outline, or a
// colour-based guess when the AI add-on isn't installed.
class ObjectSelectTool : public Tool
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
    SelectionMode m_mode = SelectionMode::New;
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
