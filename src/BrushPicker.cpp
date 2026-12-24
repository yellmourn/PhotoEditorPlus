#include "BrushPicker.h"
#include "UiStyle.h"
#include "looks/Look.h"
#include "looks/Look.h"

#include "BrushLibrary.h"
#include "ScrubField.h"
#include "ToolSettings.h"
#include "panels/BrushList.h"

#include <QFrame>
#include <QLabel>
#include <QPainter>
#include <QRadialGradient>
#include <QScreen>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace {
// Slider positions map to sizes on a curve so small sizes get most of the travel.
int sizeToSlider(int size) { return int(std::lround(std::pow((size - 1) / 4999.0, 1.0 / 3.0) * 1000)); }
int sliderToSize(int pos) { return 1 + int(std::lround(std::pow(pos / 1000.0, 3.0) * 4999)); }
} // namespace

BrushPicker::BrushPicker(BrushParams* params, ToolSettings* settings, QWidget* parent)
    : QToolButton(parent)
    , m_params(params)
    , m_settings(settings)
{
    setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    setFocusPolicy(Qt::NoFocus);
    setToolTip("Brush size, hardness and presets");
    setFixedSize(44, 38);
    setStyleSheet("QToolButton { font-size: 9px; padding: 0; border: none; }"
                  "QToolButton:hover { background: #3a3a3a; }");
    connect(this, &QToolButton::clicked, this, &BrushPicker::openPanel);
    connect(Look::notifier(), &Look::Notifier::changed, this, &BrushPicker::applyLook);
    applyLook();
}

void BrushPicker::applyLook()
{
    if (m_card)
        return;
    // The slim rows have no room for the size below the picture: it stands beside it.
    const bool slim = Look::style() == UiStyle::Affinity || Look::style() == UiStyle::PaintNet;
    setToolButtonStyle(slim ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonTextUnderIcon);
    setFixedSize(slim ? 58 : 44, slim ? 24 : 38);
    m_iconSize = m_iconTip = -1;
    updateIcon();
}

QPixmap BrushPicker::tipPixmap(int box, qreal dpr) const
{
    const int size = m_params->size, hardness = m_params->hardness;
    if (!m_settings->tip.sampled.isNull()) {
        BrushPreset b;
        b.tip = m_settings->tip.sampled;
        QPixmap pm = QPixmap::fromImage(BrushLibrary::thumbnail(b, int(box * dpr)));
        pm.setDevicePixelRatio(dpr);
        return pm;
    }
    QPixmap pm(QSize(box, box) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    // Show bigger brushes bigger, up to the box size.
    const double r = std::clamp(1.0 + std::log2(double(size)) * box / 16.0, 1.0, box / 2.0 - 1);
    QRadialGradient g(QPointF(box / 2.0, box / 2.0), r);
    const double h = hardness / 100.0;
    g.setColorAt(0, QColor(235, 235, 235));
    g.setColorAt(std::min(h, 0.98), QColor(235, 235, 235, hardness >= 100 ? 255 : 200));
    g.setColorAt(1, QColor(235, 235, 235, 0));
    p.setPen(Qt::NoPen);
    p.setBrush(g);
    p.drawEllipse(QPointF(box / 2.0, box / 2.0), r, r);
    return pm;
}

void BrushPicker::setCard(int box)
{
    m_card = box;
    m_iconSize = -1;
    m_iconTip = -1;
    setToolButtonStyle(Qt::ToolButtonIconOnly);
    setFixedSize(box, box);
    updateIcon();
}

void BrushPicker::updateIcon()
{
    const qint64 tip = m_settings->tip.sampled.isNull() ? 0 : m_settings->tip.sampled.cacheKey();
    if (m_iconTip != tip || (!tip && (m_iconSize != m_params->size || m_iconHardness != m_params->hardness))) {
        if (m_card) {
            QImage dark = tipPixmap(m_card, devicePixelRatioF()).toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
            QPixmap card(dark.size());
            card.fill(Qt::white);
            QPainter p(&dark);
            p.setCompositionMode(QPainter::CompositionMode_SourceIn);
            p.fillRect(QRect(QPoint(), dark.size()), Qt::black);
            p.end();
            QPainter c(&card);
            dark.setDevicePixelRatio(1);
            c.drawImage(0, 0, dark);
            c.end();
            card.setDevicePixelRatio(devicePixelRatioF());
            setIcon(QIcon(card));
            setIconSize(QSize(m_card - 2, m_card - 2));
        } else {
            QPixmap tip = tipPixmap(22, devicePixelRatioF());
            if (Look::light()) {
                QPainter p(&tip);
                p.setCompositionMode(QPainter::CompositionMode_SourceIn);
                p.fillRect(QRect(0, 0, 22, 22), QColor(0x20, 0x20, 0x20));
            }
            setIcon(QIcon(tip));
            setIconSize(QSize(22, 22));
        }
        m_iconTip = tip;
        m_iconSize = m_params->size;
        m_iconHardness = m_params->hardness;
    }
    setText(QString::number(m_params->size));
}

void BrushPicker::refresh()
{
    updateIcon();
    if (m_size) {
        m_size->setValue(m_params->size);
        m_hardness->setValue(m_params->hardness);
        QSignalBlocker b1(m_sizeSlider), b2(m_hardSlider);
        m_sizeSlider->setValue(sizeToSlider(m_params->size));
        m_hardSlider->setValue(m_params->hardness);
    }
}

void BrushPicker::openPanelAt(const QPoint& global)
{
    m_openAt = global;
    openPanel();
}

bool BrushPicker::panelVisible() const
{
    return m_panel && m_panel->isVisible();
}

void BrushPicker::openPanel()
{
    if (!m_panel) {
        m_panel = new QFrame(this, Qt::Popup);
        m_panel->setObjectName("brushPanel");
        m_panel->setStyleSheet("#brushPanel { background: #2b2b2b; border: 1px solid #555; }");
        auto* lay = new QVBoxLayout(m_panel);
        lay->setContentsMargins(12, 10, 12, 12);
        lay->setSpacing(6);

        auto addRow = [&](const QString& name, int max, const QString& suffix, ScrubField*& field, QSlider*& slider) {
            field = new ScrubField(name, 0, max, suffix, false, m_panel);
            field->setFieldWidth(60);
            slider = new QSlider(Qt::Horizontal, m_panel);
            slider->setMinimumWidth(220);
            lay->addWidget(field);
            lay->addWidget(slider);
        };
        addRow("Size:", 5000, " px", m_size, m_sizeSlider);
        m_size->setRange(1, 5000);
        m_sizeSlider->setRange(0, 1000);
        lay->addSpacing(4);
        addRow("Hardness:", 100, "%", m_hardness, m_hardSlider);
        m_hardSlider->setRange(0, 100);

        auto setSize = [this](int v) { m_params->size = v; refresh(); emit changed(); };
        auto setHard = [this](int v) { m_params->hardness = v; refresh(); emit changed(); };
        connect(m_size, &ScrubField::valueChanged, this, setSize);
        connect(m_hardness, &ScrubField::valueChanged, this, setHard);
        connect(m_sizeSlider, &QSlider::valueChanged, this, [setSize](int pos) { setSize(sliderToSize(pos)); });
        connect(m_hardSlider, &QSlider::valueChanged, this, setHard);

        lay->addSpacing(8);
        auto* list = new BrushList(m_panel);
        list->setMinimumSize(270, 300);
        connect(list, &BrushList::chosen, this, [this](int i) {
            BrushLibrary::apply(BrushLibrary::instance()->presets()[size_t(i)], *m_settings, m_params);
            refresh();
            emit changed();
        });
        lay->addWidget(list, 1);
        auto* hint = new QLabel("Tip: [ and ] change size, Shift+[ and Shift+] change hardness", m_panel);
        hint->setStyleSheet("color: #8c8c8c; font-size: 10px;");
        hint->setWordWrap(true);
        lay->addWidget(hint);
    }
    refresh();
    m_panel->adjustSize();
    QPoint p = m_openAt.isNull() ? mapToGlobal(QPoint(0, height() + 2)) : m_openAt;
    m_openAt = QPoint();
    if (QScreen* s = screen())
    {
        p.setX(std::min(p.x(), s->availableGeometry().right() - m_panel->width()));
        p.setY(std::min(p.y(), s->availableGeometry().bottom() - m_panel->height()));
    }
    m_panel->move(p);
    m_panel->show();
}
