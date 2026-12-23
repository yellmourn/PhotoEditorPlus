#pragma once

#include "tools/MaskBrushTools.h"

// Tone Brush: paint over a pasted object and its light (and color cast) moves towards what lies underneath,
// while its own detail stays. Paints into a "Tone Match" layer clipped to the object, or into its pixels.
class ToneBrushTool : public MaskBrushBase
{
public:
    using MaskBrushBase::MaskBrushBase;
    void press(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    void deactivate() override;

    // `object` (placed at `offset`) with the soft light of `below` (document-sized). `area` = how far
    // around each point is looked at (px). color = false: only lighter and darker.
    static QImage matched(const QImage& object, const QPoint& offset, const QImage& below, double area, bool color);

protected:
    ToolId brushId() const override { return ToolId::ToneBrush; }
    void stamp(const QPointF& at) override;

private:
    void finish();
    Layer* m_target = nullptr; // the layer painted on during a stroke
    bool m_pixels = false;     // straight into the object
    bool m_created = false;
    QImage m_base, m_matched, m_amount;
    QPoint m_matchedAt;
    QRect m_strokeRect;
};
