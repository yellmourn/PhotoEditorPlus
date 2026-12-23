#include "dialogs/EditDialogs.h"

#include "Layer.h"
#include "Patterns.h"
#include "dialogs/ColorPickerDialog.h"

#include <algorithm>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QRadioButton>
#include <QSettings>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
QComboBox* modeBox(QWidget* parent)
{
    auto* box = new QComboBox(parent);
    for (const BlendModeInfo& m : blendModes())
        if (m.mode != BlendMode::PassThrough) {
            box->addItem(m.name, int(m.mode));
            if (m.separatorAfter)
                box->insertSeparator(box->count());
        }
    box->setCurrentIndex(box->findData(int(BlendMode::Normal)));
    box->setMaxVisibleItems(30);
    return box;
}
} // namespace

FillDialog::FillDialog(const QColor& fg, const QColor& bg, QWidget* parent) : QDialog(parent), m_fg(fg), m_bg(bg)
{
    setWindowTitle("Fill");
    QSettings s;
    m_contents = new QComboBox(this);
    m_contents->addItems({"Foreground Color", "Background Color", "Color…", "Pattern", "History", "Black", "50% Gray", "White", "Content-Aware"});
    m_contents->setCurrentIndex(std::clamp(s.value("fill/contents", 0).toInt(), 0, m_contents->count() - 1));
    m_pattern = new QComboBox(this);
    m_pattern->setIconSize(QSize(24, 24));
    for (int i = 0; i < int(Patterns::all().size()); ++i)
        m_pattern->addItem(QIcon(QPixmap::fromImage(Patterns::thumbnail(i, 24))), Patterns::at(i).name);
    m_pattern->setCurrentIndex(std::min(s.value("fill/pattern", 0).toInt(), m_pattern->count() - 1));
    m_opacity = new QSpinBox(this);
    m_opacity->setRange(1, 100);
    m_opacity->setSuffix("%");
    m_opacity->setValue(s.value("fill/opacity", 100).toInt());
    m_mode = modeBox(this);
    m_preserve = new QCheckBox("Preserve Transparency", this);
    m_adapt = new QCheckBox("Color Adaptation", this);
    m_adapt->setChecked(true);

    auto* form = new QFormLayout;
    form->addRow("Contents:", m_contents);
    form->addRow("Custom Pattern:", m_pattern);
    form->addRow(m_adapt);
    form->addRow("Mode:", m_mode);
    form->addRow("Opacity:", m_opacity);
    form->addRow(m_preserve);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        QSettings st;
        st.setValue("fill/contents", m_contents->currentIndex());
        st.setValue("fill/pattern", m_pattern->currentIndex());
        st.setValue("fill/opacity", m_opacity->value());
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(form);
    lay->addWidget(buttons);
    auto update = [this] {
        m_pattern->setEnabled(m_contents->currentIndex() == Pattern);
        m_adapt->setVisible(m_contents->currentIndex() == ContentAware);
        m_preserve->setEnabled(m_contents->currentIndex() != ContentAware);
        m_mode->setEnabled(m_contents->currentIndex() != ContentAware);
    };
    connect(m_contents, &QComboBox::activated, this, [this](int i) {
        if (i == Color) {
            const QColor c = ColorPickerDialog::getColor(m_custom, this, "Choose a Fill Color");
            if (c.isValid())
                m_custom = c;
        }
    });
    connect(m_contents, &QComboBox::currentIndexChanged, this, update);
    update();
}

FillDialog::Contents FillDialog::contents() const { return Contents(m_contents->currentIndex()); }
int FillDialog::pattern() const { return m_pattern->currentIndex(); }
int FillDialog::mode() const { return m_mode->currentData().toInt(); }
int FillDialog::opacity() const { return m_opacity->value(); }
bool FillDialog::preserveTransparency() const { return m_preserve->isChecked(); }
bool FillDialog::colorAdaptation() const { return m_adapt->isChecked(); }

QJsonObject FillDialog::values() const
{
    return {{"contents", m_contents->currentIndex()}, {"pattern", m_pattern->currentIndex()}, {"opacity", m_opacity->value()},
            {"preserve", m_preserve->isChecked()}, {"adapt", m_adapt->isChecked()}, {"color", m_custom.name()}, {"mode", m_mode->currentText()}};
}

void FillDialog::setValues(const QJsonObject& o)
{
    m_contents->setCurrentIndex(std::clamp(o.value("contents").toInt(), 0, m_contents->count() - 1));
    m_pattern->setCurrentIndex(std::clamp(o.value("pattern").toInt(), 0, std::max(0, m_pattern->count() - 1)));
    m_opacity->setValue(o.value("opacity").toInt(100));
    m_mode->setCurrentIndex(std::max(0, m_mode->findText(o.value("mode").toString("Normal"))));
    m_preserve->setChecked(o.value("preserve").toBool());
    m_adapt->setChecked(o.value("adapt").toBool(true));
    if (o.contains("color"))
        m_custom = QColor(o.value("color").toString());
}

QColor FillDialog::color() const
{
    switch (contents()) {
    case Foreground: return m_fg;
    case Background: return m_bg;
    case Color: return m_custom;
    case Black: return Qt::black;
    case Gray: return QColor(128, 128, 128);
    case White: return Qt::white;
    default: return QColor();
    }
}

StrokeDialog::StrokeDialog(const QColor& color, QWidget* parent) : QDialog(parent), m_color(color)
{
    setWindowTitle("Stroke");
    QSettings s;
    m_width = new QSpinBox(this);
    m_width->setRange(1, 250);
    m_width->setSuffix(" px");
    m_width->setValue(s.value("stroke/width", 3).toInt());
    m_swatch = new QToolButton(this);
    m_swatch->setFixedSize(60, 22);
    auto paint = [this] {
        QPixmap pm(56, 18);
        pm.fill(m_color);
        m_swatch->setIcon(pm);
        m_swatch->setIconSize(pm.size());
    };
    paint();
    connect(m_swatch, &QToolButton::clicked, this, [this, paint] {
        const QColor c = ColorPickerDialog::getColor(m_color, this, "Choose a Stroke Color");
        if (c.isValid()) {
            m_color = c;
            paint();
        }
    });
    m_location = new QButtonGroup(this);
    auto* locBox = new QGroupBox("Location", this);
    auto* locLay = new QHBoxLayout(locBox);
    const char* names[] = {"Inside", "Center", "Outside"};
    for (int i = 0; i < 3; ++i) {
        auto* r = new QRadioButton(names[i], locBox);
        m_location->addButton(r, i);
        locLay->addWidget(r);
    }
    m_location->button(s.value("stroke/location", 1).toInt())->setChecked(true);
    m_opacity = new QSpinBox(this);
    m_opacity->setRange(1, 100);
    m_opacity->setSuffix("%");
    m_opacity->setValue(100);

    auto* form = new QFormLayout;
    form->addRow("Width:", m_width);
    form->addRow("Color:", m_swatch);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        QSettings st;
        st.setValue("stroke/width", m_width->value());
        st.setValue("stroke/location", m_location->checkedId());
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* blend = new QFormLayout;
    m_mode = modeBox(this);
    m_preserve = new QCheckBox("Preserve Transparency", this);
    blend->addRow("Mode:", m_mode);
    blend->addRow("Opacity:", m_opacity);
    blend->addRow(m_preserve);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(form);
    lay->addWidget(locBox);
    lay->addLayout(blend);
    lay->addWidget(buttons);
}

int StrokeDialog::width() const { return m_width->value(); }
StrokeDialog::Location StrokeDialog::location() const { return Location(m_location->checkedId()); }
int StrokeDialog::mode() const { return m_mode->currentData().toInt(); }
bool StrokeDialog::preserveTransparency() const { return m_preserve->isChecked(); }
int StrokeDialog::opacity() const { return m_opacity->value(); }
