#include "looks/ValueBar.h"

#include "ScrubField.h"
#include "Theme.h"
#include "UiStyle.h"
#include "looks/Look.h"

#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace {
bool krita() { return Look::style() == UiStyle::Krita; }
bool gimp() { return Look::style() == UiStyle::Gimp; }

QString plain(QString label)
{
    label = label.trimmed();
    return label.endsWith(':') ? label.chopped(1) : label;
}
} // namespace

bool ValueBar::usedBy(int style) { return style == UiStyle::Krita || style == UiStyle::Gimp || style == UiStyle::PaintNet; }

ValueBar::ValueBar(ScrubField* field) : QWidget(field), m_field(field)
{
    setMouseTracking(true);
    setToolTip("Drag in the bar, or double-click to type a value or a sum (100+20, *2). The mouse wheel steps it.");
    updateSize();
}

void ValueBar::updateSize()
{
    const QFontMetrics fm(font());
    const QString widest = QString::number(std::abs(m_field->m_min) > m_field->m_max ? m_field->m_min : m_field->m_max) + m_field->m_suffix;
    const int value = fm.horizontalAdvance(widest);
    const int label = fm.horizontalAdvance(plain(m_field->m_barLabel));
    int w, h;
    if (krita()) {
        h = Theme::touch(24);
        w = label + value + Theme::touch(16) + 26;
    } else if (gimp()) {
        h = Theme::touch(24);
        w = label + value + 2 * Theme::touch(20) + 22;
    } else {
        h = Theme::touch(21);
        w = labelWidth() + 2 * Theme::touch(17) + std::max(value + 16, m_field->m_slider ? 84 : 46);
    }
    if (m_field->m_barWidth > 0) // (Paint.NET: the bar alone, between its label and buttons)
        w = m_field->m_barWidth + (krita() || gimp() ? 0 : labelWidth() + 2 * Theme::touch(17));
    setFixedHeight(h);
    if (m_field->m_barWidth < 0) {
        setMinimumWidth(std::min(w, 60));
        setMaximumWidth(QWIDGETSIZE_MAX);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    } else {
        setFixedWidth(w);
    }
    update();
}

// Paint.NET style: the caption stands left of the - button.
int ValueBar::labelWidth() const
{
    if (krita() || gimp() || m_field->m_barLabel.isEmpty())
        return 0;
    return fontMetrics().horizontalAdvance(m_field->m_barLabel) + 6;
}

QRect ValueBar::stepRect(bool up) const
{
    if (krita()) {
        const int w = Theme::touch(13);
        return QRect(width() - w, up ? 0 : height() / 2, w, height() / 2);
    }
    if (gimp()) {
        const int w = Theme::touch(20);
        return QRect(width() - (up ? w : 2 * w), 0, w, height());
    }
    const int w = Theme::touch(17);
    return up ? QRect(width() - w, 0, w, height()) : QRect(labelWidth(), 0, w, height());
}

QRect ValueBar::barRect() const
{
    if (krita())
        return rect().adjusted(0, 0, -Theme::touch(13), 0);
    if (gimp())
        return rect().adjusted(0, 0, -2 * Theme::touch(20), 0);
    return QRect(stepRect(false).right() + 2, 0, stepRect(true).left() - stepRect(false).right() - 3, height());
}

// Long ranges (brush size) are bent, so small values can still be picked with the pointer.
double ValueBar::fraction() const
{
    const double lo = m_field->m_min, hi = std::max(m_field->m_min + 1, m_field->m_sliderMax);
    const double t = std::clamp((m_field->m_value - lo) / (hi - lo), 0.0, 1.0);
    return hi - lo > 400 && lo >= 0 ? std::cbrt(t) : t;
}

void ValueBar::setFromX(int x)
{
    const QRect r = barRect();
    const double t = std::clamp((x - r.left()) / double(std::max(1, r.width() - 1)), 0.0, 1.0);
    const double lo = m_field->m_min, hi = std::max(m_field->m_min + 1, m_field->m_sliderMax);
    const double k = hi - lo > 400 && lo >= 0 ? t * t * t : t;
    m_field->applyValue(int(std::lround(lo + (hi - lo) * k)), false);
}

void ValueBar::step(int by, bool finished) { m_field->applyValue(m_field->m_value + by, finished); }

void ValueBar::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    if (!isEnabled())
        p.setOpacity(0.45);
    const QRect r = barRect();
    const QString value = QString::number(m_field->m_value) + m_field->m_suffix;
    const QString label = plain(m_field->m_barLabel);
    const bool fills = m_field->m_slider != nullptr;
    const int fill = fills ? int(std::lround((r.width() - 2) * fraction())) : 0;
    if (krita()) {
        p.fillRect(rect(), QColor(0x38, 0x38, 0x38));
        p.fillRect(QRect(r.left() + 1, 1, fill, height() - 2), Look::accent());
        p.setPen(QColor(0x33, 0x33, 0x33));
        p.drawRect(rect().adjusted(0, 0, -1, -1));
        for (bool up : {true, false}) {
            const QRect s = stepRect(up);
            p.fillRect(s.adjusted(0, up ? 1 : 0, -1, up ? 0 : -1), m_hot == (up ? 1 : -1) ? QColor(0x5a, 0x5a, 0x5a) : QColor(0x4b, 0x4b, 0x4b));
            const QPointF c = QRectF(s).center();
            const double d = up ? 1 : -1;
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0xa0, 0xa0, 0xa0));
            p.drawPolygon(QPolygonF({c + QPointF(-3, 1.6 * d), c + QPointF(3, 1.6 * d), c + QPointF(0, -1.8 * d)}));
            p.setRenderHint(QPainter::Antialiasing, false);
        }
        p.setPen(QColor(0xe4, 0xe4, 0xe4));
        p.drawText(r, Qt::AlignCenter, label.isEmpty() ? value : label + ": " + value);
    } else if (gimp()) {
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QColor(0x24, 0x24, 0x24));
        p.setBrush(QColor(0x2a, 0x2a, 0x2a));
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 4, 4);
        if (fill > 0) {
            p.setPen(Qt::NoPen);
            p.setBrush(Look::accent());
            p.setClipRect(QRect(1, 1, fill, height() - 2));
            p.drawRoundedRect(QRectF(1, 1, r.width() + 6, height() - 2), 3, 3);
            p.setClipping(false);
        }
        p.setRenderHint(QPainter::Antialiasing, false);
        for (bool up : {false, true}) {
            const QRect s = stepRect(up);
            if (m_hot == (up ? 1 : -1))
                p.fillRect(s.adjusted(1, 1, -1, -1), QColor(0x4b, 0x4b, 0x4b));
            p.fillRect(QRect(s.left(), 1, 1, height() - 2), QColor(0x3c, 0x3c, 0x3c));
            const bool possible = up ? m_field->m_value < m_field->m_max : m_field->m_value > m_field->m_min;
            const QColor c = possible ? QColor(0xe6, 0xe6, 0xe6) : QColor(0x70, 0x70, 0x70);
            const QPoint m = s.center() + QPoint(1, 0);
            p.fillRect(QRect(m.x() - 5, m.y(), 11, 2), c);
            if (up)
                p.fillRect(QRect(m.x() - 1, m.y() - 4, 2, 11), c);
        }
        p.setPen(QColor(0xdc, 0xdc, 0xdc));
        const int vw = fontMetrics().horizontalAdvance(value);
        p.drawText(r.adjusted(6, 0, -3, 0), Qt::AlignVCenter | Qt::AlignRight, value);
        p.drawText(r.adjusted(6, 0, -vw - 7, 0), Qt::AlignVCenter | Qt::AlignLeft,
                   fontMetrics().elidedText(label, Qt::ElideRight, r.width() - vw - 14));
    } else {
        const QColor text(0x1c, 0x1c, 0x1c), blue = Look::accent();
        p.setPen(text);
        p.drawText(QRect(0, 0, labelWidth(), height()), Qt::AlignVCenter | Qt::AlignLeft, m_field->m_barLabel);
        for (bool up : {false, true}) {
            // A small boxed - or +.
            const QRect s = stepRect(up);
            const QPoint c = s.center();
            if (m_hot == (up ? 1 : -1))
                p.fillRect(s.adjusted(0, 2, 0, -2), QColor(0xdc, 0xeb, 0xf8));
            p.setPen(QColor(0x5a, 0x6e, 0x88));
            p.drawRect(QRect(c.x() - 4, c.y() - 4, 8, 8));
            p.fillRect(QRect(c.x() - 2, c.y(), 5, 1), QColor(0x10, 0x30, 0x60));
            if (up)
                p.fillRect(QRect(c.x(), c.y() - 2, 1, 5), QColor(0x10, 0x30, 0x60));
        }
        p.fillRect(r, Qt::white);
        const QRect filled(r.left() + 1, 1, fill, height() - 2);
        p.fillRect(filled, blue);
        p.setPen(QColor(0x82, 0x87, 0x90));
        p.drawRect(r.adjusted(0, 0, -1, -1));
        // The value is white over the filled part, dark over the rest.
        const QRect tr = r.adjusted(4, 0, -2, 0);
        p.setClipRect(filled);
        p.setPen(Qt::white);
        p.drawText(tr, Qt::AlignVCenter | Qt::AlignLeft, value);
        p.setClipRect(QRect(filled.right() + 1, 0, width(), height()));
        p.setPen(text);
        p.drawText(tr, Qt::AlignVCenter | Qt::AlignLeft, value);
    }
}

void ValueBar::mousePressEvent(QMouseEvent* e)
{
    const QPoint at = e->position().toPoint();
    if (e->button() == Qt::RightButton)
        return type();
    if (e->button() == Qt::MiddleButton)
        return m_field->resetToDefault();
    if (e->button() != Qt::LeftButton)
        return;
    const int by = e->modifiers() & Qt::ShiftModifier ? 10 : 1;
    for (bool up : {true, false})
        if (stepRect(up).contains(at)) {
            m_pressed = up ? by : -by;
            step(m_pressed, false);
            // Holding the button keeps stepping.
            const int run = ++m_repeat;
            auto* t = new QTimer(this);
            t->setInterval(400);
            QObject::connect(t, &QTimer::timeout, this, [this, t, run] {
                if (!m_pressed || run != m_repeat)
                    return t->deleteLater();
                t->setInterval(45);
                step(m_pressed, false);
            });
            t->start();
            return;
        }
    if (!barRect().contains(at))
        return;
    if (!m_field->m_slider)
        return type();
    m_dragging = true;
    setFromX(at.x());
}

void ValueBar::mouseMoveEvent(QMouseEvent* e)
{
    const QPoint at = e->position().toPoint();
    if (m_dragging)
        return setFromX(at.x());
    const int hot = stepRect(true).contains(at) ? 1 : stepRect(false).contains(at) ? -1 : 0;
    if (hot != m_hot) {
        m_hot = hot;
        update();
    }
    setCursor(barRect().contains(at) && m_field->m_slider ? Qt::SplitHCursor : Qt::ArrowCursor);
}

void ValueBar::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() != Qt::LeftButton || (!m_dragging && !m_pressed))
        return;
    m_dragging = false;
    m_pressed = 0;
    emit m_field->editingFinished();
}

void ValueBar::mouseDoubleClickEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton && barRect().contains(e->position().toPoint())) {
        m_dragging = false;
        type();
    } else {
        mousePressEvent(e);
    }
}

void ValueBar::wheelEvent(QWheelEvent* e)
{
    const int dir = e->angleDelta().y() > 0 ? 1 : e->angleDelta().y() < 0 ? -1 : 0;
    // In a scrolling panel the wheel scrolls; Ctrl steps the value there.
    if (!dir || (m_field->m_barWidth < 0 && !(e->modifiers() & Qt::ControlModifier)))
        return e->ignore();
    step(dir * (e->modifiers() & Qt::ShiftModifier ? 10 : 1), true);
    e->accept();
}

void ValueBar::leaveEvent(QEvent*)
{
    m_hot = 0;
    update();
}

void ValueBar::type()
{
    if (!m_edit) {
        m_edit = new QLineEdit(this);
        m_edit->installEventFilter(this);
        QObject::connect(m_edit, &QLineEdit::editingFinished, this, [this] {
            if (m_edit->isHidden())
                return;
            m_edit->hide();
            m_field->m_edit->setText(m_edit->text());
            m_field->commitText();
        });
    }
    m_edit->setStyleSheet("QLineEdit { padding: 0 3px; min-height: 0; border-radius: 0; }");
    m_edit->setGeometry(barRect());
    m_edit->setText(QString::number(m_field->m_value));
    m_edit->show();
    m_edit->setFocus();
    m_edit->selectAll();
}

bool ValueBar::eventFilter(QObject* o, QEvent* e)
{
    if (o == m_edit && e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape) {
        m_edit->hide();
        return true;
    }
    return QWidget::eventFilter(o, e);
}
