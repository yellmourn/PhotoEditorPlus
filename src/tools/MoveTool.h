#pragma once

#include "tools/Tool.h"

#include <QElapsedTimer>
#include "SmartGuides.h"

#include <QPoint>
#include <QRect>
#include <vector>

class MoveTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    QCursor cursor() const override { return Qt::SizeAllCursor; }
    bool isBusy() const override { return m_dragging; }
    void paintOverlay(QPainter& p) override;

private:
    QRect transformBox(); // the current layer's visible pixels, for Show Transform Controls
    QRect m_boxCache;
    qint64 m_boxKey = 0;
    quint64 m_boxLayer = 0;
    bool begin();
    void applyDelta(const QPoint& delta);
    void finish(const QString& name);

    bool m_dragging = false;
    SmartGuides m_guides;
    QRectF m_startRect;          // what is being moved, for the smart guides
    QPointF m_start;
    QElapsedTimer m_lastPress;   // double-clicks on picture frames
    QPointF m_lastPressAt;
    QPoint m_applied;            // delta currently applied
    Layer* m_layer = nullptr;
    std::vector<Layer*> m_others; // other selected layers moving along
    // Moving selected pixels
    bool m_floating = false;
    QImage m_base;               // layer pixels with the selection cut out
    QImage m_float;              // the selected pixels
    QPoint m_floatOrigin;        // layer-local position of m_float
    QImage m_selectionStart;
    QRect m_lastDirty;
};
