#pragma once

#include "LineArt.h"
#include "tools/MaskBrushTools.h"

// Auto Color: rough strokes in the colors you want, and the areas of a line drawing fill themselves up to the lines
// (small gaps are ignored). The strokes stay on a hidden "Color Strokes" layer, so any of them can be changed later;
// the result is the "Colors" layer (Multiply, so the lines stay on top).
class AutoColorTool : public MaskBrushBase
{
public:
    using MaskBrushBase::MaskBrushBase;
    void press(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    void paintOverlay(QPainter& p) override;
    void deactivate() override;

    // Works the colors out again after a change of the options.
    void update();
    void clearStrokes();
    void finish(); // done: the strokes go, the colors stay

    static Layer* strokesLayer(const Document* doc);
    static Layer* colorsLayer(const Document* doc);
    // The colors for a document from its strokes; `cache` keeps the areas between two strokes.
    struct Cache {
        QImage drawing;
        int lines = -1;
        double gap = -1;
        LineArt::Areas areas;
    };
    static bool apply(Document* doc, int lines, double gap, Cache* cache);

    static constexpr int kKeepEmpty = 180; // strokes with this opacity keep their area without a color

protected:
    ToolId brushId() const override { return ToolId::AutoColor; }
    void stamp(const QPointF& at) override;

private:
    QImage m_strokes; // document-sized
    Cache m_cache;
};
