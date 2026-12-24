#pragma once

#include "Video.h"
#include "tools/Tool.h"

#include <QPolygonF>

// Keyframes on the canvas (Timeline > Animate): the layer's box at the playhead. Dragging it, its corners or its handle
// for turning makes a keyframe there; the line shows the way it goes.
class AnimateTool : public Tool
{
public:
    using Tool::Tool;

    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override;
    void deactivate() override;
    bool isBusy() const override { return m_mode != None; }

    // The numbers of the options bar changed; `final` = let go of them.
    void numbersChanged(bool final);
    // "prev", "next", "toggle", "ease", "clear", "preset:<n>"
    void command(const QString& what);
    void sync(); // puts the values at the playhead into the options bar

private:
    enum Mode { None, Drag, Scale, Turn };
    Layer* target() const; // the active layer's track
    QPolygonF box(const Layer* l, const Video::Motion& m) const; // document coordinates; the fifth point is the turning handle
    Mode hit(const QPointF& pos) const;
    void show(const Video::Motion& m);
    void finish(const QString& name);

    Mode m_mode = None;
    Mode m_hover = None;
    quint64 m_layer = 0;
    QPointF m_start;
    Video::Motion m_from, m_now;
    bool m_moved = false;
    bool m_numbers = false; // the options bar is being changed
};
