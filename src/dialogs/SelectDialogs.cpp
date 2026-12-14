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

// ------------------------------------------------------------------ select and mask

SelectAndMaskDialog::SelectAndMaskDialog(Document* doc, QWidget* parent) : QDialog(parent), m_doc(doc)
{
    setWindowTitle("Select and Mask");
    m_smallImage = downscale(doc->image(), 640, &m_scale);
    QImage full = doc->selection();
    if (full.isNull()) {
        full = QImage(doc->size(), QImage::Format_Grayscale8);
        full.fill(255);
    }
    m_smallMask = m_scale < 1.0 ? full.scaled(m_smallImage.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                                : full;

    m_preview = new QLabel(this);
    m_preview->setMinimumSize(m_smallImage.size().boundedTo(QSize(640, 640)));
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setStyleSheet("background: #1b1b1b;");

    m_view = new QComboBox(this);
    m_view->addItems({"Overlay", "On Black", "On White", "Black & White", "Marching Ants"});
    m_smooth = new SliderRow("Smooth:", 0, 100, 0, "", this);
    m_feather = new SliderRow("Feather:", 0, 250, 0, " px", this);
    m_contrast = new SliderRow("Contrast:", 0, 100, 0, "%", this);
    m_shift = new SliderRow("Shift Edge:", -100, 100, 0, "%", this);
    m_output = new QComboBox(this);
    m_output->addItems({"Selection", "Layer Mask", "New Layer", "New Layer with Layer Mask"});

    auto* right = new QVBoxLayout;
    auto* viewForm = new QFormLayout;
    viewForm->addRow("View:", m_view);
    right->addLayout(viewForm);
    auto* edgeTitle = new QLabel("<b>Global Refinements</b>", this);
    right->addSpacing(8);
    right->addWidget(edgeTitle);
    right->addWidget(m_smooth);
    right->addWidget(m_feather);
    right->addWidget(m_contrast);
    right->addWidget(m_shift);
    right->addSpacing(8);
    right->addWidget(new QLabel("<b>Output Settings</b>", this));
    auto* outForm = new QFormLayout;
    outForm->addRow("Output To:", m_output);
    right->addLayout(outForm);
    right->addStretch();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    right->addWidget(buttons);

    auto* rightWidget = new QWidget(this);
    rightWidget->setLayout(right);
    rightWidget->setFixedWidth(330);
    auto* lay = new QHBoxLayout(this);
    lay->addWidget(m_preview, 1);
    lay->addWidget(rightWidget);

    for (SliderRow* r : {m_smooth, m_feather, m_contrast, m_shift})
        connect(r, &SliderRow::valueChanged, this, [this] { updatePreview(); });
    connect(m_view, &QComboBox::currentIndexChanged, this, [this] { updatePreview(); });
    updatePreview();
}

QImage SelectAndMaskDialog::mask() const
{
    QImage full = m_doc->selection();
    if (full.isNull()) {
        full = QImage(m_doc->size(), QImage::Format_Grayscale8);
        full.fill(255);
    }
    return SelectOps::refine(full, m_smooth->value() / 4, m_feather->value(), m_contrast->value(), m_shift->value());
}

SelectAndMaskDialog::Output SelectAndMaskDialog::output() const
{
    return Output(m_output->currentIndex());
}

void SelectAndMaskDialog::updatePreview()
{
    const QImage m = SelectOps::refine(m_smallMask, int(std::round(m_smooth->value() / 4 * m_scale)),
                                       m_feather->value() * m_scale, m_contrast->value(), m_shift->value());
    const int mode = m_view->currentIndex();
    QImage out(m_smallImage.size(), QImage::Format_ARGB32_Premultiplied);
    const QImage img = m_smallImage.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < out.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        const uchar* a = m.constScanLine(y);
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < out.width(); ++x) {
            const int k = a[x];
            const QRgb p = s[x];
            switch (mode) {
            case 0: { // red overlay over unselected parts
                const int t = (255 - k) / 2;
                o[x] = qRgb((qRed(p) * (255 - t) + 255 * t) / 255, qGreen(p) * (255 - t) / 255, qBlue(p) * (255 - t) / 255);
                break;
            }
            case 1:
                o[x] = qRgb(qRed(p) * k / 255, qGreen(p) * k / 255, qBlue(p) * k / 255);
                break;
            case 2:
                o[x] = qRgb((qRed(p) * k + 255 * (255 - k)) / 255, (qGreen(p) * k + 255 * (255 - k)) / 255,
                            (qBlue(p) * k + 255 * (255 - k)) / 255);
                break;
            case 3:
                o[x] = qRgb(k, k, k);
                break;
            default:
                o[x] = p;
                break;
            }
        }
    }
    if (mode == 4) {
        // Simple outline for the marching ants view.
        QPainter p(&out);
        p.setPen(QPen(Qt::white, 1));
        for (int y = 1; y < m.height(); ++y) {
            const uchar* a = m.constScanLine(y);
            const uchar* b = m.constScanLine(y - 1);
            for (int x = 1; x < m.width(); ++x)
                if ((a[x] >= 128) != (a[x - 1] >= 128) || (a[x] >= 128) != (b[x] >= 128))
                    p.drawPoint(x, y);
        }
    }
    m_preview->setPixmap(QPixmap::fromImage(out));
}
