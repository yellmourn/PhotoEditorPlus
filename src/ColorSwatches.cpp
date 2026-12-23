#include "ColorSwatches.h"

#include "dialogs/ColorPickerDialog.h"
#include "looks/Look.h"
#include "SwatchLibrary.h"
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

ColorSwatches::ColorSwatches(QWidget* parent)
    : QWidget(parent)
{
    setFixedSize(sizeHint());
    setToolTip("Foreground / background color\nClick a square to choose a color\nX swaps them, D resets to black and white");
}

ColorSwatches::ColorSwatches(ColorSwatches* follow, QWidget* parent) : ColorSwatches(parent)
{
    m_main = follow;
    connect(follow, &ColorSwatches::foregroundChanged, this, [this] { update(); });
    connect(follow, &ColorSwatches::backgroundChanged, this, [this] { update(); });
}

void ColorSwatches::setLook(Kind kind)
{
    m_kind = kind;
    setFixedSize(sizeHint());
    update();
}

QSize ColorSwatches::sizeHint() const
{
    switch (m_kind) {
    case Large: return QSize(46, 46);
    case Compact: return QSize(30, 28);
    case Window: return QSize(56, 56);
    case Circles: return QSize(38, 54);
    case CirclesWide: return QSize(44, 42);
    default: return QSize(44, 46);
    }
}

QRect ColorSwatches::fgRect() const
{
    switch (m_kind) {
    case Large: return QRect(1, 3, 26, 26);
    case Compact: return QRect(1, 1, 15, 15);
    case Window: return QRect(1, 1, 34, 34);
    case Circles: return QRect(7, 14, 24, 24);
    case CirclesWide: return QRect(14, 13, 25, 25);
    default: return QRect(4, 6, 22, 22);
    }
}

QRect ColorSwatches::bgRect() const
{
    switch (m_kind) {
    case Large: return QRect(17, 17, 26, 26);
    case Compact: return QRect(14, 13, 15, 15);
    case Window: return QRect(19, 19, 34, 34);
    case Circles: return QRect(7, 2, 24, 24);
    case CirclesWide: return QRect(2, 1, 25, 25);
    default: return QRect(16, 18, 22, 22);
    }
}

QRect ColorSwatches::swapRect() const
{
    switch (m_kind) {
    case Large: return QRect(30, 3, 14, 13);
    case Compact: return QRect(18, 0, 12, 12);
    case Window: return QRect(39, 2, 13, 13);
    case Circles: return QRect(11, 41, 16, 11);
    case CirclesWide: return QRect(29, 0, 13, 13);
    default: return QRect(28, 2, 13, 13);
    }
}

QRect ColorSwatches::resetRect() const
{
    switch (m_kind) {
    case Large: return QRect(1, 33, 12, 12);
    case Compact: return QRect(1, 18, 9, 9);
    case Window: return QRect(1, 39, 13, 13);
    case Circles: return QRect();
    case CirclesWide: return QRect(1, 29, 12, 12);
    default: return QRect(2, 32, 11, 11);
    }
}

void ColorSwatches::setForeground(const QColor& c)
{
    if (m_main)
        return m_main->setForeground(c);
    if (!c.isValid() || c == m_fg)
        return;
    m_fg = c;
    update();
    emit foregroundChanged(c);
}

void ColorSwatches::setBackground(const QColor& c)
{
    if (m_main)
        return m_main->setBackground(c);
    if (!c.isValid() || c == m_bg)
        return;
    m_bg = c;
    update();
    emit backgroundChanged(c);
}

void ColorSwatches::swap()
{
    if (m_main)
        return m_main->swap();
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

    const QColor fg = foreground(), bg = background();
    const QColor line = Look::ui(QColor(0xc8, 0xc8, 0xc8));
    if (m_kind == Circles || m_kind == CirclesWide) {
        // The second color is a ring behind the first one.
        const QRectF b = QRectF(bgRect()).adjusted(1, 1, -1, -1), f = QRectF(fgRect()).adjusted(1, 1, -1, -1);
        QPainterPath ring;
        ring.addEllipse(b);
        ring.addEllipse(b.adjusted(6, 6, -6, -6));
        p.setPen(QPen(QColor(0x5c, 0x5c, 0x5c), 1.4));
        p.setBrush(bg);
        p.drawPath(ring);
        p.setPen(QPen(QColor(0x2a, 0x2a, 0x2a), 2));
        p.setBrush(fg);
        p.drawEllipse(f);
        const QRectF s = QRectF(swapRect()).adjusted(1.5, 1.5, -1.5, -1.5);
        p.setPen(QPen(QColor(0x9a, 0x9a, 0x9a), 1.2));
        p.setBrush(Qt::NoBrush);
        p.drawArc(s.adjusted(0, -s.height(), 0, 0), 200 * 16, 140 * 16);
        p.drawLine(s.topLeft() + QPointF(0, s.height() / 2), s.topLeft() + QPointF(-1, s.height() / 2 - 3));
        p.drawLine(s.topRight() + QPointF(0, s.height() / 2), s.topRight() + QPointF(1, s.height() / 2 - 3));
        if (m_kind == CirclesWide) {
            // Black and white again.
            const QRectF r = QRectF(resetRect()).adjusted(1, 1, -1, -1);
            p.setPen(Qt::NoPen);
            p.setBrush(Qt::white);
            p.drawEllipse(r);
            p.setBrush(Qt::black);
            p.drawPie(r, 45 * 16, 180 * 16);
        }
        return;
    }
    if (m_kind == Large || m_kind == Window || m_kind == Compact) {
        p.setRenderHint(QPainter::Antialiasing, false);
        const QColor edge = m_kind == Window ? QColor(0x30, 0x30, 0x30) : m_kind == Large ? QColor(0xe6, 0xe6, 0xe6) : QColor(0x20, 0x20, 0x20);
        for (const auto& [r, c] : {std::pair<QRect, QColor>{bgRect(), bg}, {fgRect(), fg}}) {
            p.fillRect(r.adjusted(-1, -1, 1, 1), m_kind == Compact ? QColor(0x47, 0x47, 0x47) : m_kind == Large ? QColor(0x3c, 0x3c, 0x3c) : QColor(0xf0, 0xf0, 0xf0));
            p.fillRect(r, edge);
            p.fillRect(r.adjusted(1, 1, -1, -1), m_kind == Window ? QColor(Qt::white) : c);
            p.fillRect(m_kind == Window ? r.adjusted(2, 2, -2, -2) : r.adjusted(1, 1, -1, -1), c);
        }
        if (m_kind == Window) {
            // A small notch marks the color the wheel changes.
            const QRect r = fgRect();
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0xf0, 0xf0, 0xf0));
            const QPointF c(r.center().x() + 1, r.bottom() + 1);
            p.drawPolygon(QPolygonF({c + QPointF(-5, 0), c + QPointF(5, 0), c + QPointF(0, -6)}));
        }
        p.setRenderHint(QPainter::Antialiasing);
    }
    auto drawSwatch = [&](const QRect& r, const QColor& c) {
        p.setPen(QPen(QColor(0x14, 0x14, 0x14), 1));
        p.setBrush(c);
        p.drawRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5));
        p.setPen(QPen(QColor(0xe0, 0xe0, 0xe0), 1));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(r).adjusted(1.5, 1.5, -1.5, -1.5));
    };
    if (m_kind == ToolBar) {
        drawSwatch(bgRect(), bg);
        drawSwatch(fgRect(), fg);
    }

    // Swap arrow (curved, two heads).
    p.setPen(QPen(m_kind == Window ? QColor(0x40, 0x7a, 0xb8) : line, 1.2));
    const QRectF s = swapRect();
    QPainterPath arc;
    arc.moveTo(s.left() + 2, s.top() + 4);
    arc.quadTo(s.right() - 3, s.top() + 3, s.right() - 3, s.bottom() - 2);
    p.setBrush(Qt::NoBrush);
    p.drawPath(arc);
    p.drawLine(QPointF(s.left() + 2, s.top() + 4), QPointF(s.left() + 5, s.top() + 1));
    p.drawLine(QPointF(s.left() + 2, s.top() + 4), QPointF(s.left() + 5, s.top() + 7));
    p.drawLine(QPointF(s.right() - 3, s.bottom() - 2), QPointF(s.right() - 6, s.bottom() - 5));
    p.drawLine(QPointF(s.right() - 3, s.bottom() - 2), QPointF(s.right(), s.bottom() - 5));

    // Mini default-colours icon.
    const QRect r = resetRect();
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(line);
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
        const QColor c = ColorPickerDialog::getColor(foreground(), this, "Color Picker (Foreground Color)", &add);
        if (c.isValid() && add)
            SwatchLibrary::instance()->add(c);
        setForeground(c);
    } else if (bgRect().contains(pos)) {
        bool add = false;
        const QColor c = ColorPickerDialog::getColor(background(), this, "Color Picker (Background Color)", &add);
        if (c.isValid() && add)
            SwatchLibrary::instance()->add(c);
        setBackground(c);
    }
}
