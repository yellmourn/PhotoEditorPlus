#include "ColorSwatches.h"

#include "dialogs/ColorPickerDialog.h"
#include "SwatchLibrary.h"
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

ColorSwatches::ColorSwatches(QWidget* parent)
    : QWidget(parent)
{
    setFixedSize(sizeHint());
    setToolTip("Foreground / background colour\nClick a square to choose a colour\nX swaps them, D resets to black and white");
}

QRect ColorSwatches::fgRect() const { return QRect(4, 6, 22, 22); }
QRect ColorSwatches::bgRect() const { return QRect(16, 18, 22, 22); }
QRect ColorSwatches::swapRect() const { return QRect(28, 2, 13, 13); }
QRect ColorSwatches::resetRect() const { return QRect(2, 32, 11, 11); }

void ColorSwatches::setForeground(const QColor& c)
{
    if (!c.isValid() || c == m_fg)
        return;
    m_fg = c;
    update();
    emit foregroundChanged(c);
}

void ColorSwatches::setBackground(const QColor& c)
{
    if (!c.isValid() || c == m_bg)
        return;
    m_bg = c;
    update();
    emit backgroundChanged(c);
}

void ColorSwatches::swap()
{
    std::swap(m_fg, m_bg);
    update();
    emit foregroundChanged(m_fg);
    emit backgroundChanged(m_bg);
}

void ColorSwatches::reset()
{
    setForeground(Qt::black);
    setBackground(Qt::white);
}

void ColorSwatches::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);

    auto drawSwatch = [&](const QRect& r, const QColor& c) {
        p.setPen(QPen(QColor(0x14, 0x14, 0x14), 1));
        p.setBrush(c);
        p.drawRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5));
        p.setPen(QPen(QColor(0xe0, 0xe0, 0xe0), 1));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(r).adjusted(1.5, 1.5, -1.5, -1.5));
    };
    drawSwatch(bgRect(), m_bg);
    drawSwatch(fgRect(), m_fg);

    // Swap arrow (curved, two heads).
    p.setPen(QPen(QColor(0xc8, 0xc8, 0xc8), 1.2));
    const QRectF s = swapRect();
    QPainterPath arc;
    arc.moveTo(s.left() + 2, s.top() + 4);
    arc.quadTo(s.right() - 3, s.top() + 3, s.right() - 3, s.bottom() - 2);
    p.drawPath(arc);
    p.drawLine(QPointF(s.left() + 2, s.top() + 4), QPointF(s.left() + 5, s.top() + 1));
    p.drawLine(QPointF(s.left() + 2, s.top() + 4), QPointF(s.left() + 5, s.top() + 7));
    p.drawLine(QPointF(s.right() - 3, s.bottom() - 2), QPointF(s.right() - 6, s.bottom() - 5));
    p.drawLine(QPointF(s.right() - 3, s.bottom() - 2), QPointF(s.right(), s.bottom() - 5));

    // Mini default-colours icon.
    const QRect r = resetRect();
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(QColor(0xc8, 0xc8, 0xc8));
    p.setBrush(Qt::white);
    p.drawRect(r.adjusted(3, 3, -1, -1));
    p.setBrush(Qt::black);
    p.drawRect(r.adjusted(0, 0, -4, -4));
}

void ColorSwatches::mousePressEvent(QMouseEvent* event)
{
    const QPoint pos = event->position().toPoint();
    if (swapRect().contains(pos)) {
        swap();
    } else if (resetRect().contains(pos)) {
        reset();
    } else if (fgRect().contains(pos)) {
        bool add = false;
        const QColor c = ColorPickerDialog::getColor(m_fg, this, "Color Picker (Foreground Color)", &add);
        if (c.isValid() && add)
            SwatchLibrary::instance()->add(c);
        setForeground(c);
    } else if (bgRect().contains(pos)) {
        bool add = false;
        const QColor c = ColorPickerDialog::getColor(m_bg, this, "Color Picker (Background Color)", &add);
        if (c.isValid() && add)
            SwatchLibrary::instance()->add(c);
        setBackground(c);
    }
}
