#pragma once

#include <QWidget>

class ScrubField;
class QLineEdit;

// How the Krita, GIMP and Paint.NET workspace styles show a number (inside a ScrubField): a bar filled up to the
// value. Pressing or dragging in the bar sets it, the wheel and the small buttons step it, a double-click (or a
// right-click) types it, a middle-click goes back to the default.
class ValueBar : public QWidget
{
public:
    explicit ValueBar(ScrubField* field);
    static bool usedBy(int style);
    void updateSize();

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void leaveEvent(QEvent*) override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    QRect barRect() const;
    QRect stepRect(bool up) const;
    int labelWidth() const;
    double fraction() const;
    void setFromX(int x);
    void step(int by, bool finished);
    void type();

    ScrubField* m_field;
    QLineEdit* m_edit = nullptr;
    bool m_dragging = false;
    int m_hot = 0;       // step button under the pointer: 1 up, -1 down
    int m_pressed = 0;
    int m_repeat = 0;
};
