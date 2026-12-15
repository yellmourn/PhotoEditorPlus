#pragma once

#include <QFrame>
#include <QPointer>

#include <functional>

class CanvasView;
class QHBoxLayout;
class QMenu;
class QTimer;

// The Contextual Task Bar: a small floating bar on the canvas with the next steps that make sense
// right now (with a selection: modify, invert, mask, fill, content-aware fill, transform,
// deselect; without one: select all, transform, adjustments, mask). Drag its grip to move it;
// its ⋯ menu hides it, pins it where it is, or puts it back under the selection.
class ContextTaskBar : public QFrame
{
    Q_OBJECT
public:
    // `run` performs a command id ("select/modify/expand", "edit/fill", ...).
    ContextTaskBar(CanvasView* view, std::function<void(const QString&)> run,
                   std::function<void(QMenu*)> fillAdjustments);
    static bool enabled();
    static void setEnabled(bool on);

protected:
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void paintEvent(QPaintEvent* e) override;

private:
    void updateState();
    void rebuild(bool selection);
    void place();
    bool menuOpen() const;

    QPointer<CanvasView> m_view;
    std::function<void(const QString&)> m_run;
    std::function<void(QMenu*)> m_fillAdjustments;
    QHBoxLayout* m_lay = nullptr;
    QTimer* m_timer = nullptr;
    int m_mode = -1;        // 0 no selection, 1 selection
    bool m_dragging = false;
    QPoint m_dragStart;
    QPoint m_posStart;
    bool m_userPlaced = false;
};
