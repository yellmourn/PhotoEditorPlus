#pragma once

#include "tools/Tool.h"

#include <QJsonObject>
#include <QRect>

// Relight on the canvas (Filter > Render > Relight): drag the light around the picture, drag its ring to
// change how far it reaches; the other settings are in the options bar. Enter applies (filter "relight",
// so smart objects keep it as a smart filter), Esc cancels.
class RelightTool : public Tool
{
public:
    using Tool::Tool;

    bool begin();
    bool active() const { return m_active; }
    void apply();
    void cancel();
    void optionsChanged();          // settings changed in the options bar
    QJsonObject params() const;     // current settings (filter params)
    // Used by the self-checks.
    void moveLight(const QPointF& doc, bool final);

    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override;
    void deactivate() override { apply(); }
    bool isBusy() const override { return m_active; }

private:
    QPointF lightPos() const;       // document coordinates
    double ringRadius() const;      // document pixels: where the light is half as bright
    int hit(const QPointF& doc) const; // 0 none, 1 light, 2 ring
    void redraw(bool full);
    void finish(bool applied);

    bool m_active = false;
    Layer* m_layer = nullptr;
    QImage m_before;
    QPoint m_offset;
    double m_k = 1;
    QImage m_small;
    int m_drag = 0;
    QPointF m_grab;
    QPointF m_hover;
    QRect m_lastDirty;
    QJsonObject m_result;
};
