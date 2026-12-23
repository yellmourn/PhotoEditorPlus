#include "dialogs/SelectDialogs.h"

#include "Document.h"
#include "SelectOps.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

// ------------------------------------------------------------------ slider row

SliderRow::SliderRow(const QString& label, int min, int max, int value, const QString& suffix, QWidget* parent)
    : QWidget(parent)
{
    auto* lay = new QHBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    auto* l = new QLabel(label, this);
    l->setMinimumWidth(80);
    m_slider = new QSlider(Qt::Horizontal, this);
    m_slider->setRange(min, max);
    m_slider->setValue(value);
    m_spin = new QSpinBox(this);
    m_spin->setRange(min, max);
    m_spin->setValue(value);
    m_spin->setSuffix(suffix);
    m_spin->setFixedWidth(76);
    lay->addWidget(l);
    lay->addWidget(m_slider, 1);
    lay->addWidget(m_spin);
    connect(m_slider, &QSlider::valueChanged, this, [this](int v) {
        QSignalBlocker b(m_spin);
        m_spin->setValue(v);
        emit valueChanged(v);
    });
    connect(m_spin, &QSpinBox::valueChanged, this, [this](int v) {
        QSignalBlocker b(m_slider);
        m_slider->setValue(v);
        emit valueChanged(v);
    });
}

int SliderRow::value() const { return m_spin->value(); }
void SliderRow::setValue(int v) { m_spin->setValue(v); }

namespace {
QImage downscale(const QImage& img, int maxSide, double* scale)
{
    const double s = std::min(1.0, double(maxSide) / std::max(img.width(), img.height()));
    if (scale)
        *scale = s;
    if (s >= 1.0)
        return img;
    return img.scaled(std::max(1, int(img.width() * s)), std::max(1, int(img.height() * s)), Qt::IgnoreAspectRatio,
                      Qt::SmoothTransformation);
}

void rgbToHsl(QRgb c, double& h, double& s, double& l)
{
    const QColor q = QColor::fromRgb(c).toHsl();
    h = q.hslHueF() < 0 ? 0 : q.hslHueF() * 360.0;
    s = q.hslSaturationF();
    l = q.lightnessF();
}
} // namespace

// ------------------------------------------------------------------ color range

ColorRangeDialog::ColorRangeDialog(Document* doc, const QColor& start, QWidget* parent)
    : QDialog(parent), m_doc(doc), m_color(start)
{
    setWindowTitle("Color Range");
    m_small = downscale(doc->image().convertToFormat(QImage::Format_ARGB32), 300, nullptr);

    m_select = new QComboBox(this);
    m_select->addItems({"Sampled Colors", "Reds", "Yellows", "Greens", "Cyans", "Blues", "Magentas", "Highlights",
                        "Midtones", "Shadows", "Skin Tones"});
    m_fuzz = new SliderRow("Fuzziness:", 0, 200, 40, "", this);
    m_invert = new QCheckBox("Invert", this);
    m_preview = new QLabel(this);
    m_preview->setFixedSize(300, 300);
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setStyleSheet("background: #1b1b1b;");
    m_preview->installEventFilter(this);
    m_preview->setCursor(Qt::CrossCursor);
    m_preview->setToolTip("Click to sample a colour");
    m_swatch = new QLabel(this);
    m_swatch->setFixedSize(40, 20);

    auto* viewSel = new QComboBox(this);
    viewSel->addItems({"Selection", "Image"});
    connect(viewSel, &QComboBox::currentIndexChanged, this, [this](int i) { m_showImage = i == 1; updatePreview(); });

    auto* form = new QFormLayout;
    form->addRow("Select:", m_select);
    auto* swRow = new QHBoxLayout;
    swRow->addWidget(m_swatch);
    swRow->addWidget(new QLabel("Click the preview to pick a colour", this));
    swRow->addStretch();
    form->addRow("Colour:", swRow);
    form->addRow(m_fuzz);
    form->addRow("Preview:", viewSel);
    form->addRow(m_invert);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* lay = new QVBoxLayout(this);
    lay->addLayout(form);
    lay->addWidget(m_preview, 0, Qt::AlignHCenter);
    lay->addWidget(buttons);

    connect(m_select, &QComboBox::currentIndexChanged, this, [this] { updatePreview(); });
    connect(m_fuzz, &SliderRow::valueChanged, this, [this] { updatePreview(); });
    connect(m_invert, &QCheckBox::toggled, this, [this] { updatePreview(); });
    updatePreview();
}

QImage ColorRangeDialog::compute(const QImage& src) const
{
    const int mode = m_select->currentIndex();
    const int fuzz = m_fuzz->value();
    QImage out;
    if (mode == 0) {
        out = SelectOps::colorRangeMask(src, m_color, fuzz);
    } else {
        out = QImage(src.size(), QImage::Format_Grayscale8);
        // Hue centres for the colour presets.
        const double hues[] = {0, 0, 60, 120, 180, 240, 300};
        for (int y = 0; y < src.height(); ++y) {
            const QRgb* line = reinterpret_cast<const QRgb*>(src.constScanLine(y));
            uchar* o = out.scanLine(y);
            for (int x = 0; x < src.width(); ++x) {
                double h, s, l;
                rgbToHsl(line[x], h, s, l);
                double v = 0;
                if (mode >= 1 && mode <= 6) {
                    double d = std::fabs(h - hues[mode]);
                    d = std::min(d, 360 - d);
                    v = std::clamp(1.0 - (d - 15) / 30.0, 0.0, 1.0) * std::clamp(s * 3.0, 0.0, 1.0);
                } else if (mode == 7) {
                    v = std::clamp((l - 0.65) / 0.15, 0.0, 1.0);
                } else if (mode == 8) {
                    v = std::clamp(1.0 - std::fabs(l - 0.5) / 0.2, 0.0, 1.0);
                } else if (mode == 9) {
                    v = std::clamp((0.35 - l) / 0.15, 0.0, 1.0);
                } else {
                    // Skin tones: warm hues, moderate saturation.
                    const double d = std::fabs(h - 22);
                    v = std::clamp(1.0 - (d - 10) / 20.0, 0.0, 1.0) * (s > 0.15 && s < 0.75 && l > 0.2 && l < 0.9);
                }
                o[x] = uchar(v * 255 + 0.5);
            }
        }
    }
    if (m_invert->isChecked())
        out.invertPixels();
    return out;
}

void ColorRangeDialog::updatePreview()
{
    QPixmap sw(m_swatch->size());
    sw.fill(m_color);
    m_swatch->setPixmap(sw);
    m_swatch->setEnabled(m_select->currentIndex() == 0);
    m_fuzz->setEnabled(m_select->currentIndex() == 0);
    if (m_showImage) {
        m_preview->setPixmap(QPixmap::fromImage(m_small));
        return;
    }
    m_preview->setPixmap(QPixmap::fromImage(compute(m_small)));
}

bool ColorRangeDialog::eventFilter(QObject* obj, QEvent* e)
{
    if (obj == m_preview && e->type() == QEvent::MouseButtonPress) {
        auto* me = static_cast<QMouseEvent*>(e);
        // The pixmap is centred in the label.
        const QPoint off((m_preview->width() - m_small.width()) / 2, (m_preview->height() - m_small.height()) / 2);
        const QPoint p = me->position().toPoint() - off;
        if (QRect(QPoint(0, 0), m_small.size()).contains(p)) {
            m_color = QColor::fromRgb(m_small.pixel(p));
            m_select->setCurrentIndex(0);
            updatePreview();
        }
        return true;
    }
    return QDialog::eventFilter(obj, e);
}

QImage ColorRangeDialog::mask() const
{
    return compute(m_doc->image().convertToFormat(QImage::Format_ARGB32));
}
