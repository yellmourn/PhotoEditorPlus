#include "ScrubField.h"
#include "UiStyle.h"
#include "looks/Look.h"
#include "looks/ValueBar.h"

#include "Theme.h"
#include "MathExpr.h"
#include <QWheelEvent>

#include <QApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QScreen>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

ScrubField::ScrubField(const QString& label, int min, int max, const QString& suffix, bool popupSlider,
                       QWidget* parent)
    : QWidget(parent)
    , m_suffix(suffix)
    , m_min(min)
    , m_max(max)
    , m_value(min)
    , m_sliderMax(max)
{
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    auto* lay = new QHBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(4);

    if (!label.isEmpty()) {
        m_label = new QLabel(label, this);
        m_label->setCursor(Qt::SizeHorCursor);
        m_label->setToolTip("Drag left or right to change the value (Shift: faster, Alt: finer).\n"
                            "Double-click to reset. You can type sums like 100+20 or *2 in the box.");
        m_label->installEventFilter(this);
        lay->addWidget(m_label);
    }

    // The box and its arrow sit together like one control.
    auto* box = new QFrame(this);
    m_box = box;
    m_barLabel = label;
    box->setObjectName("scrubBox");
    box->setStyleSheet("#scrubBox { background: #1e1e1e; border: 1px solid #4a4a4a; border-radius: 2px; }"
                       "#scrubBox QLineEdit { background: transparent; border: none; padding: 0 3px; min-height: 0; }"
                       "#scrubBox QToolButton { border: none; border-left: 1px solid #3a3a3a; padding: 0; }"
                       "#scrubBox QToolButton:hover { background: #3a3a3a; }");
    auto* boxLay = new QHBoxLayout(box);
    boxLay->setContentsMargins(0, 0, 0, 0);
    boxLay->setSpacing(0);
    m_edit = new QLineEdit(box);
    m_edit->setFixedWidth(suffix.size() > 1 ? 50 : 42);
    m_edit->setFixedHeight(Theme::touch(20));
    m_edit->installEventFilter(this);
    m_edit->setToolTip("Type a value or a sum (100+20, *2). Up/Down or the mouse wheel step it; Shift steps by 10.");
    boxLay->addWidget(m_edit);
    connect(m_edit, &QLineEdit::editingFinished, this, &ScrubField::commitText);

    if (popupSlider) {
        m_arrow = new QToolButton(box);
        m_arrow->setArrowType(Qt::DownArrow);
        m_arrow->setFixedSize(Theme::touch(16), Theme::touch(20));
        m_arrow->setFocusPolicy(Qt::NoFocus);
        m_arrow->setToolTip("Show slider");
        boxLay->addWidget(m_arrow);
        connect(m_arrow, &QToolButton::clicked, this, &ScrubField::showPopup);

        m_popup = new QFrame(this, Qt::Popup);
        m_popup->setFrameShape(QFrame::StyledPanel);
        m_popup->setObjectName("scrubPopup");
        m_popup->setStyleSheet("#scrubPopup { background: #323232; border: 1px solid #1a1a1a; }");
        auto* pl = new QVBoxLayout(m_popup);
        pl->setContentsMargins(8, 5, 8, 5);
        m_slider = new QSlider(Qt::Horizontal, m_popup);
        m_slider->setFixedSize(Theme::touch(110), Theme::touch(16));
        // Thin line with a small triangle marker, like the familiar editor's pop-up sliders.
        m_slider->setStyleSheet("QSlider::groove:horizontal { height: 1px; background: #8a8a8a; margin: 0 4px; }"
                                "QSlider::handle:horizontal { image: url(:/icons/slider-handle.svg); width: 10px; height: 8px;"
                                " margin: 0px -5px -8px -5px; background: transparent; border: none; }"
                                "QSlider::sub-page:horizontal, QSlider::add-page:horizontal { background: transparent; }");
        m_slider->setRange(min, max);
        pl->addWidget(m_slider);
        connect(m_slider, &QSlider::valueChanged, this, [this](int v) { applyValue(v, false); });
        connect(m_slider, &QSlider::sliderReleased, this, &ScrubField::editingFinished);
        m_popup->installEventFilter(this);
    }
    lay->addWidget(box);
    updateText();
    applyLook();
    connect(Look::notifier(), &Look::Notifier::changed, this, &ScrubField::applyLook);
}

// The bar of the workspace style in use, or the box again.
void ScrubField::applyLook()
{
    const bool wanted = ValueBar::usedBy(Look::style());
    if (!wanted && !m_bar)
        return;
    if (wanted && !m_bar) {
        m_bar = new ValueBar(this);
        layout()->addWidget(m_bar);
    }
    if (!wanted) {
        m_bar->deleteLater();
        m_bar = nullptr;
    }
    if (m_label)
        m_label->setVisible(!wanted);
    m_box->setVisible(!wanted);
    layoutBar();
    updateGeometry();
}

void ScrubField::layoutBar()
{
    setSizePolicy(m_bar && m_barWidth < 0 ? QSizePolicy::Expanding : QSizePolicy::Fixed, QSizePolicy::Fixed);
    if (m_bar)
        m_bar->updateSize();
}

void ScrubField::setBarWidth(int w)
{
    m_barWidth = w;
    layoutBar();
}

void ScrubField::setBarLabel(const QString& label)
{
    m_barLabel = label;
    layoutBar();
}

void ScrubField::changeEvent(QEvent* e)
{
    QWidget::changeEvent(e);
    if (m_bar && (e->type() == QEvent::FontChange || e->type() == QEvent::EnabledChange))
        layoutBar();
}

void ScrubField::resetToDefault()
{
    applyValue(defaultValue(), true);
}

void ScrubField::setValue(int v)
{
    if (!m_hasDefault) {
        // The first value a field is given is its default.
        m_default = std::clamp(v, m_min, m_max);
        m_hasDefault = true;
    }
    m_value = std::clamp(v, m_min, m_max);
    updateText();
    if (m_slider) {
        QSignalBlocker b(m_slider);
        m_slider->setValue(std::min(m_value, m_sliderMax));
    }
}

void ScrubField::setRange(int min, int max)
{
    m_min = min;
    m_max = max;
    m_sliderMax = std::min(m_sliderMax, max);
    if (m_slider)
        m_slider->setRange(min, m_sliderMax);
    setValue(m_value);
}

void ScrubField::setFieldWidth(int w)
{
    m_edit->setFixedWidth(w);
}

void ScrubField::setSliderMax(int max)
{
    m_sliderMax = max;
    if (m_slider) {
        m_slider->setRange(m_min, max);
        QSignalBlocker b(m_slider);
        m_slider->setValue(std::min(m_value, max));
    }
}

void ScrubField::updateText()
{
    m_edit->setText(QString::number(m_value) + m_suffix);
    if (m_bar)
        m_bar->update();
}

void ScrubField::applyValue(int v, bool finished)
{
    v = std::clamp(v, m_min, m_max);
    if (v != m_value) {
        m_value = v;
        updateText();
        if (m_slider && sender() != m_slider) {
            QSignalBlocker b(m_slider);
            m_slider->setValue(std::min(v, m_sliderMax));
        }
        emit valueChanged(v);
    }
    if (finished)
        emit editingFinished();
}

void ScrubField::commitText()
{
    QString t = m_edit->text();
    if (!m_suffix.trimmed().isEmpty() && t.trimmed().endsWith(m_suffix.trimmed()))
        t = t.trimmed().chopped(m_suffix.trimmed().size());
    double d = 0;
    if (MathExpr::evaluate(t, m_value, &d))
        applyValue(int(std::lround(d)), true);
    updateText();
    // Hand the keyboard back so tool shortcuts work again.
    if (m_edit->hasFocus())
        m_edit->clearFocus();
}

void ScrubField::showPopup()
{
    if (!m_popup)
        return;
    m_popup->adjustSize();
    QPoint p = m_edit->mapToGlobal(QPoint(0, m_edit->height() + 2));
    if (QScreen* s = screen()) {
        const QRect avail = s->availableGeometry();
        p.setX(std::min(p.x(), avail.right() - m_popup->width()));
    }
    m_popup->move(p);
    m_popup->show();
    m_slider->setFocus();
}

bool ScrubField::eventFilter(QObject* obj, QEvent* e)
{
    if (obj == m_label) {
        if (e->type() == QEvent::MouseButtonPress) {
            auto* me = static_cast<QMouseEvent*>(e);
            if (me->button() == Qt::LeftButton) {
                m_scrubbing = true;
                m_scrubStartX = int(me->globalPosition().x());
                m_scrubStartValue = m_value;
                return true;
            }
        } else if (e->type() == QEvent::MouseButtonDblClick) {
            m_scrubbing = false;
            resetToDefault();
            return true;
        } else if (e->type() == QEvent::MouseMove && m_scrubbing) {
            auto* me = static_cast<QMouseEvent*>(e);
            const int dx = int(me->globalPosition().x()) - m_scrubStartX;
            int step = m_scrubStep > 0 ? m_scrubStep : std::max(1, (m_sliderMax - m_min) / 300);
            if (me->modifiers() & Qt::ShiftModifier)
                step *= 10;
            // Alt: finer (one step every 4 pixels).
            const int delta = (me->modifiers() & Qt::AltModifier) ? dx / 4 : dx * step;
            applyValue(m_scrubStartValue + delta, false);
            return true;
        } else if (e->type() == QEvent::MouseButtonRelease && m_scrubbing) {
            m_scrubbing = false;
            emit editingFinished();
            return true;
        }
    } else if (obj == m_edit && e->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(e);
        const int step = (ke->modifiers() & Qt::ShiftModifier) ? 10 : 1;
        if (ke->key() == Qt::Key_Up) {
            commitText();
            applyValue(m_value + step, true);
            return true;
        }
        if (ke->key() == Qt::Key_Down) {
            commitText();
            applyValue(m_value - step, true);
            return true;
        }
        if (ke->key() == Qt::Key_PageUp || ke->key() == Qt::Key_PageDown) {
            commitText();
            applyValue(m_value + (ke->key() == Qt::Key_PageUp ? 10 : -10), true);
            return true;
        }
        if (ke->key() == Qt::Key_Escape) {
            updateText();
            m_edit->clearFocus();
            return true;
        }
    } else if (obj == m_edit && e->type() == QEvent::Wheel && m_edit->hasFocus()) {
        // The wheel steps the value only while typing in the box (so scrolling a panel doesn't change it).
        auto* we = static_cast<QWheelEvent*>(e);
        const int dir = we->angleDelta().y() > 0 ? 1 : we->angleDelta().y() < 0 ? -1 : 0;
        if (dir) {
            applyValue(m_value + dir * ((we->modifiers() & Qt::ShiftModifier) ? 10 : 1), true);
            return true;
        }
    } else if (obj == m_popup && e->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(e);
        if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
            m_popup->hide();
            emit editingFinished();
            return true;
        }
    }
    return QWidget::eventFilter(obj, e);
}
