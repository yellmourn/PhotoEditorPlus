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
// deselect; without one: select all, transform, adjustments, mask; also mask, type, crop and
// gradient steps). Drag its grip to move it;
// its ⋯ menu hides it, pins it where it is, or puts it back under the selection.
class ContextTaskBar : public QFrame
{
    Q_OBJECT
public:
    // `run` performs a command id ("select/modify/expand", "edit/fill", ...).
    // `checked` answers whether a toggle command is on right now (may be empty).
    ContextTaskBar(CanvasView* view, std::function<void(const QString&)> run,
                   std::function<void(QMenu*)> fillAdjustments, std::function<bool(const QString&)> checked = {});
    // What the bar offers: chosen from the tool and the active layer.
    enum Mode { NoSelection, Selection, Mask, Type, Crop, Gradient };
    static bool enabled();
    static void setEnabled(bool on);

protected:
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void paintEvent(QPaintEvent* e) override;

private:
    void updateState();
    void rebuild(int mode);
    int currentMode() const;
    void place();
    bool menuOpen() const;

    QPointer<CanvasView> m_view;
    std::function<void(const QString&)> m_run;
    std::function<void(QMenu*)> m_fillAdjustments;
    std::function<bool(const QString&)> m_checked;
    QHBoxLayout* m_lay = nullptr;
    QTimer* m_timer = nullptr;
    int m_mode = -1;        // Mode
    bool m_dragging = false;
    QPoint m_dragStart;
    QPoint m_posStart;
    bool m_userPlaced = false;
};
