#pragma once

#include <QImage>
#include <QString>

#include "tools/Tool.h"

class BucketTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    QCursor cursor() const override { return Qt::CrossCursor; }
};

class GradientTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override { return Qt::CrossCursor; }
    bool isBusy() const override { return m_dragging; }
    void deactivate() override { m_live = false; m_handle = 0; }

    // The last gradient stays editable on the canvas: drag its ends (or the middle to move it)
    // and changes to the style, colours or gradient preset redraw it. A click away from the
    // handles starts a new one; Enter or another tool finishes it.
    bool isLive() const;
    void editLast();        // show the handles of the last gradient again (if nothing changed since)
    void settingsChanged(); // redraw the live gradient with the current settings

private:
    bool draw(bool record); // draws m_start..m_end over the saved pixels
    QString signature() const;
    int hitHandle(const QPointF& imagePos) const;

    bool m_dragging = false;
    QPointF m_start, m_end;
    // Live gradient
    bool m_live = false;
    bool m_haveLast = false;
    int m_handle = 0;          // 0 new gradient, 1 start, 2 end, 3 middle (move both)
    QPointF m_grab, m_grabStart, m_grabEnd;
    quint64 m_layerId = 0;
    bool m_onMask = false;
    QImage m_base;             // the layer's pixels (or mask as grey) before the gradient
    QPoint m_baseOffset;
    qint64 m_resultKey = 0;    // pixels after drawing: anything else changing them ends editing
    QString m_signature;       // settings the gradient was drawn with
};
