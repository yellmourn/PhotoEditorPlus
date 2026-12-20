#pragma once

#include "BlurGallery.h"
#include "tools/Tool.h"

#include <QElapsedTimer>
#include <QJsonObject>

// Filter > Blur Gallery right on the canvas, like the reference app: click to add a pin, drag a
// pin to move it, turn its ring to change the blur. Iris and Spin pins have an ellipse (drag the
// square handles to resize, the outline to rotate, the inner dots for the sharp area), Tilt-Shift
// has sharp (solid) and fade (dashed) lines with turn handles, Path Blur a curve with end points.
// Enter applies through the "blurGallery" filter (smart objects keep it as a smart filter), Esc cancels.
class BlurGalleryTool : public Tool
{
public:
    using Tool::Tool;

    bool begin(BlurGallery::Kind first, const QJsonObject& start); // false: nothing to blur
    bool active() const { return m_active; }
    void apply();
    void cancel();
    void optionsChanged();  // options bar edits (kind, blur value, effects, preview)
    void removeAllPins();
    QJsonObject params() const;
    std::vector<BlurGallery::Pin>& pins() { return m_pins; }

    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override;
    void deactivate() override { apply(); }
    bool isBusy() const override { return m_active; }

private:
    enum class Part { None, Center, Ring, AxisX, AxisY, Outline, Feather, Focus, Fade, Turn, PathStart, PathEnd, PathCtrl };
    struct Hit {
        int pin = -1;
        Part part = Part::None;
        int sign = 1;
    };
    Hit hitTest(const QPointF& docPos) const;
    void refreshPreview(bool final);
    void syncSettings();         // selected pin -> options bar
    void finish(bool applied);
    double maxValue(const BlurGallery::Pin& p) const;
    QString valueText(const BlurGallery::Pin& p) const;

    bool m_active = false;
    Layer* m_layer = nullptr;
    QImage m_before;
    QPoint m_offset;
    QImage m_small;              // m_before at drag-preview scale
    double m_kSmall = 1;
    QImage m_overlay;            // preview drawn over the layer (null: the layer itself shows it)
    double m_overlayK = 1;
    std::vector<BlurGallery::Pin> m_pins;
    BlurGallery::Effects m_fx;
    int m_selected = -1;
    Hit m_drag;
    QPointF m_grab;              // pin centre - pointer at press (document px)
    double m_lastRingAngle = 0;
    double m_angleOffset = 0;    // pin angle - pointer angle at press
    QPointF m_hover;
    bool m_dragging = false;
    bool m_hud = false;
    QElapsedTimer m_throttle;
    QJsonObject m_result;
};
