#include "dialogs/WarpTextDialog.h"

#include "dialogs/SelectDialogs.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QRadioButton>
#include <QVBoxLayout>

WarpTextDialog::WarpTextDialog(const TextWarp& warp, QWidget* parent) : QDialog(parent)
{
    setWindowTitle("Warp Text");
    m_style = new QComboBox(this);
    m_style->addItems(warpStyleNames());
    m_style->setCurrentIndex(int(warp.style));
    m_horizontal = new QRadioButton("Horizontal", this);
    m_vertical = new QRadioButton("Vertical", this);
    (warp.vertical ? m_vertical : m_horizontal)->setChecked(true);
    m_bend = new SliderRow("Bend:", -100, 100, warp.bend, "%", this);
    m_h = new SliderRow("Horizontal Distortion:", -100, 100, warp.hDistort, "%", this);
    m_v = new SliderRow("Vertical Distortion:", -100, 100, warp.vDistort, "%", this);

    auto* styleRow = new QFormLayout;
    styleRow->addRow("Style:", m_style);
    auto* dir = new QHBoxLayout;
    dir->addWidget(m_horizontal);
    dir->addWidget(m_vertical);
    dir->addStretch();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(styleRow);
    lay->addLayout(dir);
    lay->addWidget(m_bend);
    lay->addWidget(m_h);
    lay->addWidget(m_v);
    lay->addWidget(buttons);
    resize(420, sizeHint().height());

    connect(m_style, &QComboBox::currentIndexChanged, this, [this] { sync(); emit previewChanged(this->warp()); });
    connect(m_horizontal, &QRadioButton::toggled, this, [this] { emit previewChanged(this->warp()); });
    for (SliderRow* r : {m_bend, m_h, m_v})
        connect(r, &SliderRow::valueChanged, this, [this] { emit previewChanged(this->warp()); });
    sync();
}

void WarpTextDialog::sync()
{
    const bool on = m_style->currentIndex() != 0;
    for (QWidget* w : std::initializer_list<QWidget*>{m_horizontal, m_vertical, m_bend, m_h, m_v})
        w->setEnabled(on);
}

TextWarp WarpTextDialog::warp() const
{
    TextWarp w;
    w.style = WarpStyle(m_style->currentIndex());
    w.vertical = m_vertical->isChecked();
    w.bend = m_bend->value();
    w.hDistort = m_h->value();
    w.vDistort = m_v->value();
    return w;
}
