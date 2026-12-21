#pragma once

#include "tools/Tool.h"

#include <QJsonObject>
#include <QPolygonF>
#include <QRect>

// Cage Warp on the canvas (Edit > Cage Warp): click around an area to build a cage (click the first
// point, double-click or press Enter to close it), then drag the cage's corners to bend what is inside.
// Dragging inside the cage moves all corners. Enter applies (filter "cageWarp"), Esc cancels.
class CageTool : public Tool
{
public:
    using Tool::Tool;

    bool begin();
    bool active() const { return m_active; }
    bool closed() const { return m_closed; }
    void apply();
    void cancel();
    void reset();            // start the cage again
    void optionsChanged();   // "Clear original area" changed
    QJsonObject params() const;
    // Used by the self-checks.
    void addPoint(const QPointF& doc);
    void closeCage();
    void moveCorner(int index, const QPointF& to, bool final);

    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override;
    void deactivate() override { apply(); }
    bool isBusy() const override { return m_active; }

private:
    void redraw(bool full);
    int cornerAt(const QPointF& doc) const;
    void finish(bool applied);

    bool m_active = false;
    bool m_closed = false;
    Layer* m_layer = nullptr;
    QImage m_before;
    QPoint m_offset;
    double m_k = 1;
    QImage m_small;
    QPolygonF m_cage;    // original corners (document coordinates)
    QPolygonF m_moved;   // where they are now
    int m_selected = -1;
    int m_dragMode = 0;  // 0 none, 1 corner, 2 whole cage
    QPointF m_grab;
    QPointF m_hover;
    QRect m_lastDirty;
    QJsonObject m_result;
};
