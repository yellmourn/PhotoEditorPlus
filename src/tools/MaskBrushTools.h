#pragma once

#include <QJsonObject>

#include "tools/Tool.h"

#include <QImage>
#include <QPointF>
#include <QRect>
#include <QStringList>

class Layer;

namespace MaskBrush {
// Stamps one soft round dab into a Grayscale8 image (document coordinates minus `offset`).
// `hardness` and `strength` are 0..1. Adding raises values towards 255*strength, erasing lowers
// them towards 255*(1-strength). Returns the changed rectangle in document coordinates.
QRect dab(QImage& gray, const QPoint& offset, const QPointF& at, double diameter, double hardness, double strength,
          bool erase);
} // namespace MaskBrush

// Shared stroke handling: dabs along the mouse path, brush outline under the cursor.
class MaskBrushBase : public Tool
{
public:
    using Tool::Tool;
    void move(const ToolEvent& e) override;
    void leave() override { m_hoverValid = false; }
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override { return Qt::CrossCursor; }
    bool isBusy() const override { return m_painting; }

protected:
    virtual ToolId brushId() const = 0;
    virtual void stamp(const QPointF& at) = 0;
    void beginStroke(const QPointF& at);
    double diameter() const;

    bool m_painting = false;
    bool m_erase = false;
    QPointF m_last, m_hover;
    bool m_hoverValid = false;
};

// Selection Brush: paint to add to the selection, Alt to take away.
class SelectionBrushTool : public MaskBrushBase
{
public:
    using MaskBrushBase::MaskBrushBase;
    void press(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    void paintOverlay(QPainter& p) override;
    void deactivate() override;

protected:
    ToolId brushId() const override { return ToolId::SelectionBrush; }
    void stamp(const QPointF& at) override;

private:
    QImage m_mask;    // the selection being painted
    QImage m_overlay; // blue tint where it's selected, shown while painting
};

// Adjustment Brush: paints where an adjustment layer applies. With an adjustment layer active
// it paints that layer's mask; otherwise the first stroke makes a new one (hidden everywhere).
class AdjustmentBrushTool : public MaskBrushBase
{
public:
    using MaskBrushBase::MaskBrushBase;
    void press(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    void paintOverlay(QPainter& p) override;

    // The adjustments offered in the options bar (AdjKind values) and their names.
    static const std::vector<int>& kinds();
    static QStringList kindNames();
    // Makes a new adjustment layer with a black (hide all) mask; returns it (also active).
    static Layer* newBrushLayer(Document* doc, int kind);
    // Settings a new brush adjustment starts with (a visible change; Properties or "Settings…" change them).
    static QJsonObject startParams(int kind);
    // Settings used when painting straight onto pixels (the options bar's "Settings…"), for the chosen kind.
    static QJsonObject pixelParams(const ToolSettings* s, int kind);

protected:
    ToolId brushId() const override { return ToolId::AdjustmentBrush; }
    void stamp(const QPointF& at) override;

private:
    Layer* target() const;
    QImage overlayFor(Layer* layer) const;
    void stampPixels(const QPointF& at);
    bool m_created = false;
    // Painting onto a pixel layer: the layer before the stroke, fully adjusted, and how much of the
    // adjustment each pixel has got so far.
    Layer* m_pixelLayer = nullptr;
    QImage m_base, m_adjusted, m_amount;
    QRect m_strokeRect;
    mutable QImage m_overlay;
    mutable qint64 m_overlayKey = 0;
    mutable const Layer* m_overlayLayer = nullptr;
};
