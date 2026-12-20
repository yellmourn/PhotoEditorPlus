#include "BrushPicker.h"

#include "ScrubField.h"
#include "ToolSettings.h"

#include <QFrame>
#include <QGridLayout>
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

struct Preset { int size, hardness; };
const Preset kPresets[] = {
    {1, 100}, {3, 100}, {5, 100}, {9, 100}, {13, 100}, {19, 100}, {30, 100}, {45, 100}, {65, 100}, {100, 100},
    {5, 0},   {9, 0},   {13, 0},  {19, 0},  {30, 0},   {45, 0},   {65, 0},   {100, 0},  {200, 0},  {300, 0},
};
} // namespace

BrushPicker::BrushPicker(BrushParams* params, QWidget* parent)
    : QToolButton(parent)
    , m_params(params)
{
    setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    setFocusPolicy(Qt::NoFocus);
    setToolTip("Brush size and hardness");
    setFixedSize(44, 38);
    setStyleSheet("QToolButton { font-size: 9px; padding: 0; border: none; }"
                  "QToolButton:hover { background: #3a3a3a; }");
    connect(this, &QToolButton::clicked, this, &BrushPicker::openPanel);
    updateIcon();
}

QPixmap BrushPicker::tipPixmap(int size, int hardness, int box, qreal dpr)
{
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

void BrushPicker::updateIcon()
{
    setIcon(QIcon(tipPixmap(m_params->size, m_params->hardness, 22, devicePixelRatioF())));
    setIconSize(QSize(22, 22));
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
            slider->setFixedWidth(220);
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
        auto* grid = new QGridLayout;
        grid->setSpacing(2);
        int i = 0;
        const qreal dpr = devicePixelRatioF();
        for (const Preset& pr : kPresets) {
            auto* b = new QToolButton(m_panel);
            b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
            b->setIcon(QIcon(tipPixmap(pr.size, pr.hardness, 26, dpr)));
            b->setIconSize(QSize(26, 26));
            b->setText(QString::number(pr.size));
            b->setToolTip(QString("%1 Round %2 px").arg(pr.hardness >= 100 ? "Hard" : "Soft").arg(pr.size));
            b->setFixedSize(42, 44);
            b->setStyleSheet("QToolButton { font-size: 9px; border: 1px solid #3a3a3a; background: #232323; }"
                             "QToolButton:hover { border-color: #2d7de0; }");
            connect(b, &QToolButton::clicked, this, [this, pr] {
                m_params->size = pr.size;
                m_params->hardness = pr.hardness;
                refresh();
                emit changed();
            });
            grid->addWidget(b, i / 5, i % 5);
            ++i;
        }
        lay->addLayout(grid);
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
