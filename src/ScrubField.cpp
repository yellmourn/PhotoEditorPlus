#include "ScrubField.h"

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
        m_label->setToolTip("Drag left or right to change the value");
        m_label->installEventFilter(this);
        lay->addWidget(m_label);
    }

    // The box and its arrow sit together like one control.
    auto* box = new QFrame(this);
    box->setObjectName("scrubBox");
    box->setStyleSheet("#scrubBox { background: #1e1e1e; border: 1px solid #4a4a4a; border-radius: 2px; }"
                       "#scrubBox QLineEdit { background: transparent; border: none; padding: 0 3px; }"
                       "#scrubBox QToolButton { border: none; border-left: 1px solid #3a3a3a; padding: 0; }"
                       "#scrubBox QToolButton:hover { background: #3a3a3a; }");
    auto* boxLay = new QHBoxLayout(box);
    boxLay->setContentsMargins(0, 0, 0, 0);
    boxLay->setSpacing(0);
    m_edit = new QLineEdit(box);
    m_edit->setFixedWidth(suffix.size() > 1 ? 50 : 42);
    m_edit->setFixedHeight(20);
    m_edit->installEventFilter(this);
    boxLay->addWidget(m_edit);
    connect(m_edit, &QLineEdit::editingFinished, this, &ScrubField::commitText);

    if (popupSlider) {
        m_arrow = new QToolButton(box);
        m_arrow->setArrowType(Qt::DownArrow);
        m_arrow->setFixedSize(16, 20);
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
        m_slider->setFixedSize(110, 16);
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
}

void ScrubField::setValue(int v)
{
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
    t.remove(m_suffix.trimmed());
    bool ok = false;
    const double d = t.trimmed().toDouble(&ok);
    if (ok)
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
        } else if (e->type() == QEvent::MouseMove && m_scrubbing) {
            auto* me = static_cast<QMouseEvent*>(e);
            const int dx = int(me->globalPosition().x()) - m_scrubStartX;
            int step = std::max(1, (m_sliderMax - m_min) / 300);
            if (me->modifiers() & Qt::ShiftModifier)
                step *= 10;
            applyValue(m_scrubStartValue + dx * step, false);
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
        if (ke->key() == Qt::Key_Escape) {
            updateText();
            m_edit->clearFocus();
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
