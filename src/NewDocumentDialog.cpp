#include "NewDocumentDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

namespace {
struct Preset {
    const char* name;
    int w, h;
    double dpi;
};
const Preset kPresets[] = {
    {"Default (1920 x 1080 px)", 1920, 1080, 72},
    {"Square (1080 x 1080 px)", 1080, 1080, 72},
    {"HD 720p (1280 x 720 px)", 1280, 720, 72},
    {"4K UHD (3840 x 2160 px)", 3840, 2160, 72},
    {"US Letter (8.5 x 11 in, 300 ppi)", 2550, 3300, 300},
    {"A4 (210 x 297 mm, 300 ppi)", 2480, 3508, 300},
    {"4 x 6 in Photo (300 ppi)", 1800, 1200, 300},
};
enum Unit { Pixels = 0, Inches = 1, Centimeters = 2 };
constexpr int kMaxPixels = 30000;
} // namespace

NewDocumentDialog::NewDocumentDialog(const QString& defaultName, const QColor& backgroundColor, QWidget* parent)
    : QDialog(parent)
    , m_bgColor(backgroundColor)
{
    setWindowTitle("New Document");
    setMinimumWidth(420);

    m_name = new QLineEdit(defaultName, this);

    m_preset = new QComboBox(this);
    for (const Preset& p : kPresets)
        m_preset->addItem(p.name);
    m_preset->addItem("Custom");

    m_width = new QDoubleSpinBox(this);
    m_height = new QDoubleSpinBox(this);
    for (auto* s : {m_width, m_height}) {
        s->setDecimals(0);
        s->setRange(1, kMaxPixels);
        s->setMinimumWidth(110);
    }

    m_units = new QComboBox(this);
    m_units->addItems({"Pixels", "Inches", "Centimeters"});

    m_resolution = new QDoubleSpinBox(this);
    m_resolution->setRange(1, 9999);
    m_resolution->setDecimals(0);
    m_resolution->setSuffix(" pixels/inch");

    m_background = new QComboBox(this);
    m_background->addItems({"White", "Black", "Background Color", "Transparent"});

    m_sizeLabel = new QLabel(this);
    m_sizeLabel->setStyleSheet("color: #9a9a9a;");

    auto* sizeRow = new QHBoxLayout;
    sizeRow->addWidget(m_width);
    sizeRow->addWidget(new QLabel("x", this));
    sizeRow->addWidget(m_height);
    sizeRow->addWidget(m_units);

    auto* form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignRight);
    form->addRow("Name:", m_name);
    form->addRow("Preset:", m_preset);
    form->addRow("Size:", sizeRow);
    form->addRow("Resolution:", m_resolution);
    form->addRow("Background:", m_background);
    form->addRow("", m_sizeLabel);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText("Create");
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* lay = new QVBoxLayout(this);
    lay->addLayout(form);
    lay->addSpacing(8);
    lay->addWidget(buttons);

    connect(m_preset, &QComboBox::currentIndexChanged, this, &NewDocumentDialog::applyPreset);
    connect(m_units, &QComboBox::currentIndexChanged, this, &NewDocumentDialog::unitsChanged);
    auto markCustom = [this] {
        if (!m_updating)
            m_preset->setCurrentIndex(m_preset->count() - 1);
        updateSizeLabel();
    };
    connect(m_width, &QDoubleSpinBox::valueChanged, this, markCustom);
    connect(m_height, &QDoubleSpinBox::valueChanged, this, markCustom);
    connect(m_resolution, &QDoubleSpinBox::valueChanged, this, markCustom);

    // Remember the last settings used.
    QSettings s;
    m_background->setCurrentIndex(s.value("newDoc/background", 0).toInt());
    const int presetIndex = s.value("newDoc/preset", 0).toInt();
    if (presetIndex >= 0 && presetIndex < int(std::size(kPresets))) {
        applyPreset(presetIndex);
        m_preset->setCurrentIndex(presetIndex);
    } else {
        m_updating = true;
        m_resolution->setValue(s.value("newDoc/dpi", 72).toDouble());
        m_width->setValue(s.value("newDoc/width", 1920).toInt());
        m_height->setValue(s.value("newDoc/height", 1080).toInt());
        m_updating = false;
        m_preset->setCurrentIndex(m_preset->count() - 1);
        updateSizeLabel();
    }

    connect(this, &QDialog::accepted, this, [this] {
        QSettings st;
        st.setValue("newDoc/background", m_background->currentIndex());
        st.setValue("newDoc/preset", m_preset->currentIndex());
        st.setValue("newDoc/width", pixelWidth());
        st.setValue("newDoc/height", pixelHeight());
        st.setValue("newDoc/dpi", resolution());
    });
}

void NewDocumentDialog::applyPreset(int index)
{
    if (index < 0 || index >= int(std::size(kPresets)))
        return;
    const Preset& p = kPresets[index];
    m_updating = true;
    m_resolution->setValue(p.dpi);
    m_width->setValue(fromPixels(p.w));
    m_height->setValue(fromPixels(p.h));
    m_updating = false;
    updateSizeLabel();
}

double NewDocumentDialog::toPixels(double v) const
{
    switch (m_currentUnit) {
    case Inches: return v * m_resolution->value();
    case Centimeters: return v / 2.54 * m_resolution->value();
    default: return v;
    }
}

double NewDocumentDialog::fromPixels(double px) const
{
    switch (m_currentUnit) {
    case Inches: return px / m_resolution->value();
    case Centimeters: return px / m_resolution->value() * 2.54;
    default: return px;
    }
}

void NewDocumentDialog::unitsChanged()
{
    const double wPx = toPixels(m_width->value());
    const double hPx = toPixels(m_height->value());
    m_currentUnit = m_units->currentIndex();
    m_updating = true;
    const int decimals = m_currentUnit == Pixels ? 0 : 2;
    const double maxVal = fromPixels(kMaxPixels);
    for (auto* s : {m_width, m_height}) {
        s->setDecimals(decimals);
        s->setRange(m_currentUnit == Pixels ? 1 : 0.01, maxVal);
    }
    m_width->setValue(fromPixels(wPx));
    m_height->setValue(fromPixels(hPx));
    m_updating = false;
    updateSizeLabel();
}

void NewDocumentDialog::updateSizeLabel()
{
    const qint64 bytes = qint64(pixelWidth()) * pixelHeight() * 4;
    m_sizeLabel->setText(QString("%1 x %2 pixels, %3 in memory")
                             .arg(pixelWidth())
                             .arg(pixelHeight())
                             .arg(QLocale().formattedDataSize(bytes)));
}

QString NewDocumentDialog::documentName() const
{
    const QString n = m_name->text().trimmed();
    return n.isEmpty() ? QStringLiteral("Untitled") : n;
}

int NewDocumentDialog::pixelWidth() const { return qBound(1, qRound(toPixels(m_width->value())), kMaxPixels); }
int NewDocumentDialog::pixelHeight() const { return qBound(1, qRound(toPixels(m_height->value())), kMaxPixels); }
double NewDocumentDialog::resolution() const { return m_resolution->value(); }

QColor NewDocumentDialog::fillColor() const
{
    switch (m_background->currentIndex()) {
    case 1: return Qt::black;
    case 2: return m_bgColor;
    case 3: return Qt::transparent;
    default: return Qt::white;
    }
}
