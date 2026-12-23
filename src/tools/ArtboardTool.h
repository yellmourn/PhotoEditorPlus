#pragma once

#include "tools/Tool.h"

#include <QColor>
#include <QPointer>
#include <QRect>

// Artboard tool: drag on an empty place for a new artboard, drag an artboard to move it with everything on it,
// drag its handles to resize it, and use the plus signs around it to add another one of the same size.
class ArtboardTool : public Tool
{
public:
    using Tool::Tool;
    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override { return m_cursor; }
    void deactivate() override { release(ToolEvent()); }
    bool isBusy() const override { return m_mode != None; }

    // The artboard the selected layer is (on), or nullptr.
    static Layer* active(Document* doc);
    // Adds an artboard and makes the canvas big enough for it. One history step.
    static Layer* add(Document* doc, QRect frame, const QColor& color, const QColor& canvasColor);
    // Changes an artboard's frame only. One history step.
    static void resize(Document* doc, Layer* artboard, const QRect& frame, const QColor& canvasColor);
    static QRect beside(const Document* doc, const QRect& from, const QPoint& direction, const QSize& size);
    static QColor color(int index) { return index == 1 ? QColor(Qt::black) : index == 2 ? QColor(0, 0, 0, 0) : QColor(Qt::white); }

private:
    enum Mode { None, Draw, Resize, MoveBoard };
    int handleAt(const QPointF& pos) const; // 0..7, -1
    int plusAt(const QPointF& pos) const;   // 0 left, 1 right, 2 above, 3 below, -1
    QRect plusRect(int side) const;         // view pixels
    QRect snapped(const QRectF& r) const;

    Mode m_mode = None;
    int m_handle = -1;
    quint64 m_id = 0;
    QPointF m_start;
    QRect m_from, m_rect;
    bool m_moved = false;
    QCursor m_cursor = Qt::CrossCursor;
};
