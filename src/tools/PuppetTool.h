#pragma once

#include "Puppet.h"
#include "tools/Tool.h"

#include <QJsonObject>
#include <QRect>

// Puppet Warp right on the canvas (Edit > Puppet Warp): click to add pins, drag pins to bend
// the active layer. Enter applies (through the "puppetWarp" filter, so smart objects keep it
// as a smart filter), Esc cancels.
class PuppetTool : public Tool
{
public:
    using Tool::Tool;

    bool begin(const QJsonObject& start); // false: nothing to warp (status message shown)
    bool active() const { return m_active; }
    void apply();
    void cancel();
    void optionsChanged();  // mode/density/expansion/mesh from the options bar
    void removeAllPins();
    QJsonObject params() const;
    const std::vector<Puppet::Pin>& pins() const { return m_pins; }
    // Used by the self-checks and the options bar.
    void addPinAt(const QPointF& doc);
    void dragPin(int index, const QPointF& to, bool final);

    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override;
    void deactivate() override { apply(); }
    bool isBusy() const override { return m_active; }

private:
    void rebuild();
    void redeform(bool full);
    int pinAt(const QPointF& doc) const;
    void finish(bool applied);

    bool m_active = false;
    Layer* m_layer = nullptr;
    QImage m_before;         // the layer's own pixels
    QPoint m_offset;
    double m_k = 1;          // preview scale
    QImage m_small;          // m_before at preview scale
    Puppet::Mesh m_mesh;     // preview mesh (document coords at full size)
    Puppet::Mesh m_smallMesh;
    std::vector<Puppet::Pin> m_pins;
    int m_selected = -1;
    bool m_drag = false;
    QPointF m_grab;
    QPointF m_hover;
    QRect m_lastDirty;
    QJsonObject m_result;    // params handed out by apply()
};
