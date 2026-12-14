#include "ColorPanel.h"

#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QRegularExpressionValidator>
#include <QSlider>
#include <QSpinBox>

ColorPanel::ColorPanel(QWidget* parent)
    : QWidget(parent)
{
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(10, 10, 10, 10);
    grid->setVerticalSpacing(8);
    const char* names[3] = {"R", "G", "B"};
    for (int i = 0; i < 3; ++i) {
        grid->addWidget(new QLabel(names[i], this), i, 0);
        m_sliders[i] = new QSlider(Qt::Horizontal, this);
        m_sliders[i]->setRange(0, 255);
        m_spins[i] = new QSpinBox(this);
        m_spins[i]->setRange(0, 255);
        m_spins[i]->setFixedWidth(56);
        grid->addWidget(m_sliders[i], i, 1);
        grid->addWidget(m_spins[i], i, 2);
        connect(m_sliders[i], &QSlider::valueChanged, m_spins[i], &QSpinBox::setValue);
        connect(m_spins[i], &QSpinBox::valueChanged, m_sliders[i], &QSlider::setValue);
        connect(m_spins[i], &QSpinBox::valueChanged, this, &ColorPanel::fromControls);
    }

    m_preview = new QLabel(this);
    m_preview->setFixedSize(36, 24);
    m_hex = new QLineEdit(this);
    m_hex->setValidator(new QRegularExpressionValidator(QRegularExpression("#?[0-9a-fA-F]{0,6}"), m_hex));
    m_hex->setFixedWidth(80);
    connect(m_hex, &QLineEdit::editingFinished, this, [this] {
        QString t = m_hex->text();
        if (!t.startsWith('#'))
            t.prepend('#');
        const QColor c(t);
        if (c.isValid()) {
            setColor(c);
            emit colorEdited(c);
        }
    });
    grid->addWidget(m_preview, 3, 0, 1, 1);
    auto* hexLabel = new QLabel("Hex", this);
    hexLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    grid->addWidget(hexLabel, 3, 1);
    grid->addWidget(m_hex, 3, 2);
    grid->setRowStretch(4, 1);

    setColor(Qt::black);
}

void ColorPanel::setColor(const QColor& c)
{
    m_color = c;
    m_updating = true;
    m_spins[0]->setValue(c.red());
    m_spins[1]->setValue(c.green());
    m_spins[2]->setValue(c.blue());
    m_updating = false;
    m_hex->setText(c.name().toUpper());
    m_preview->setStyleSheet(QString("background: %1; border: 1px solid #111;").arg(c.name()));
    refreshGradients();
}

void ColorPanel::fromControls()
{
    if (m_updating)
        return;
    const QColor c(m_spins[0]->value(), m_spins[1]->value(), m_spins[2]->value());
    m_color = c;
    m_hex->setText(c.name().toUpper());
    m_preview->setStyleSheet(QString("background: %1; border: 1px solid #111;").arg(c.name()));
    refreshGradients();
    emit colorEdited(c);
}

void ColorPanel::refreshGradients()
{
    // Each slider shows what the colour would look like across its range.
    for (int i = 0; i < 3; ++i) {
        QColor a = m_color, b = m_color;
        if (i == 0) { a.setRed(0); b.setRed(255); }
        if (i == 1) { a.setGreen(0); b.setGreen(255); }
        if (i == 2) { a.setBlue(0); b.setBlue(255); }
        m_sliders[i]->setStyleSheet(QString(
            "QSlider::groove:horizontal { height: 8px; border-radius: 2px; border: 1px solid #111;"
            " background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 %1, stop:1 %2); }"
            "QSlider::handle:horizontal { background: #e8e8e8; border: 1px solid #222; width: 8px;"
            " margin: -4px 0; border-radius: 3px; }").arg(a.name(), b.name()));
    }
}
