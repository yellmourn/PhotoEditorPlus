#include "dialogs/AdjustmentDialogs.h"

#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

// ------------------------------------------------------------------ base

AdjustmentDialog::AdjustmentDialog(Document* doc, const QString& title, QWidget* parent)
    : QDialog(parent)
    , m_doc(doc)
    , m_layer(doc->activeLayer())
    , m_base(m_layer->image)
    , m_title(title)
{
    setWindowTitle(title);
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(40);
    connect(m_timer, &QTimer::timeout, this, &AdjustmentDialog::preview);
    m_previewBox = new QCheckBox("Preview", this);
    m_previewBox->setChecked(true);
    connect(m_previewBox, &QCheckBox::toggled, this, &AdjustmentDialog::schedulePreview);
}

bool AdjustmentDialog::canAdjust(Document* doc, QWidget* parent)
{
    Layer* l = doc ? doc->activeLayer() : nullptr;
    if (!l || l->isGroup || l->image.isNull()) {
        QMessageBox::information(parent, "Adjustments", "Select a pixel layer to adjust. Groups can't be adjusted yet.");
        return false;
    }
    return true;
}

void AdjustmentDialog::finishLayout(QLayout* controls)
{
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* bottom = new QHBoxLayout;
    bottom->addWidget(m_previewBox);
    bottom->addStretch();
    bottom->addWidget(buttons);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(controls);
    lay->addSpacing(8);
    lay->addLayout(bottom);
}

void AdjustmentDialog::schedulePreview()
{
    m_timer->start();
}

void AdjustmentDialog::preview()
{
    m_layer->image = m_previewBox->isChecked() ? compute(m_base) : m_base;
    m_doc->refresh(m_layer->bounds());
}

void AdjustmentDialog::done(int result)
{
    m_timer->stop();
    if (result == QDialog::Accepted) {
        m_layer->image = compute(m_base);
        m_doc->commit(m_title);
    } else {
        m_layer->image = m_base;
        m_doc->refresh(m_layer->bounds());
    }
    QDialog::done(result);
}

// A slider + spin box row.
static QSlider* sliderRow(QGridLayout* grid, int row, const QString& label, int min, int max, int* value,
                          QWidget* parent, const std::function<void()>& changed)
{
    auto* l = new QLabel(label, parent);
    auto* slider = new QSlider(Qt::Horizontal, parent);
    slider->setRange(min, max);
    slider->setValue(*value);
    slider->setMinimumWidth(260);
    auto* spin = new QSpinBox(parent);
    spin->setRange(min, max);
    spin->setValue(*value);
    QObject::connect(slider, &QSlider::valueChanged, spin, &QSpinBox::setValue);
    QObject::connect(spin, &QSpinBox::valueChanged, slider, &QSlider::setValue);
    QObject::connect(spin, &QSpinBox::valueChanged, parent, [value, changed](int v) {
        *value = v;
        changed();
    });
    grid->addWidget(l, row, 0);
    grid->addWidget(slider, row, 1);
    grid->addWidget(spin, row, 2);
    return slider;
}

// ------------------------------------------------------------------ brightness / contrast

BrightnessContrastDialog::BrightnessContrastDialog(Document* doc, QWidget* parent)
    : AdjustmentDialog(doc, "Brightness/Contrast", parent)
{
    auto* grid = new QGridLayout;
    sliderRow(grid, 0, "Brightness:", -150, 150, &m_brightness, this, [this] { schedulePreview(); });
    sliderRow(grid, 1, "Contrast:", -50, 100, &m_contrast, this, [this] { schedulePreview(); });
    finishLayout(grid);
}

QImage BrightnessContrastDialog::compute(const QImage& b)
{
    const auto lut = ImageOps::brightnessContrastLut(m_brightness, m_contrast);
    return ImageOps::applyLuts(b, {lut, lut, lut}, layer(), document());
}

// ------------------------------------------------------------------ hue / saturation

HueSaturationDialog::HueSaturationDialog(Document* doc, QWidget* parent)
    : AdjustmentDialog(doc, "Hue/Saturation", parent)
{
    auto* grid = new QGridLayout;
    auto* hue = sliderRow(grid, 0, "Hue:", -180, 180, &m_hue, this, [this] { schedulePreview(); });
    auto* sat = sliderRow(grid, 1, "Saturation:", -100, 100, &m_sat, this, [this] { schedulePreview(); });
    sliderRow(grid, 2, "Lightness:", -100, 100, &m_light, this, [this] { schedulePreview(); });
    // Coloured guide strips on the sliders.
    hue->setStyleSheet("QSlider::groove:horizontal { height: 8px; border: 1px solid #111; background: qlineargradient("
                       "x1:0, y1:0, x2:1, y2:0, stop:0 #00ffff, stop:0.17 #0000ff, stop:0.33 #ff00ff, stop:0.5 #ff0000,"
                       " stop:0.67 #ffff00, stop:0.83 #00ff00, stop:1 #00ffff); }"
                       "QSlider::handle:horizontal { background: #e8e8e8; border: 1px solid #222; width: 8px; margin: -4px 0; }");
    sat->setStyleSheet("QSlider::groove:horizontal { height: 8px; border: 1px solid #111; background: qlineargradient("
                       "x1:0, y1:0, x2:1, y2:0, stop:0 #808080, stop:1 #ff2020); }"
                       "QSlider::handle:horizontal { background: #e8e8e8; border: 1px solid #222; width: 8px; margin: -4px 0; }");
    auto* colorize = new QCheckBox("Colorize", this);
    connect(colorize, &QCheckBox::toggled, this, [this, sat](bool on) {
        m_colorize = on;
        if (on && m_sat <= 0)
            sat->setValue(25);
        schedulePreview();
    });
    grid->addWidget(colorize, 3, 1);
    finishLayout(grid);
}

QImage HueSaturationDialog::compute(const QImage& b)
{
    if (!m_colorize && m_hue == 0 && m_sat == 0 && m_light == 0)
        return b;
    return ImageOps::applyHueSaturation(b, m_hue, m_sat, m_light, m_colorize, layer(), document());
}

// ------------------------------------------------------------------ histogram

class HistogramWidget : public QWidget
{
public:
    explicit HistogramWidget(QWidget* parent) : QWidget(parent) { setFixedSize(258, 130); }
    void setData(const std::array<int, 256>& h) { m_h = h; update(); }
    std::function<void(QPainter&)> decorate;

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(0x22, 0x22, 0x22));
        int mx = 1;
        // Ignore the single tallest bar so one spike doesn't flatten everything.
        std::array<int, 256> sorted = m_h;
        std::sort(sorted.begin(), sorted.end());
        mx = std::max(1, sorted[254]);
        p.setPen(QColor(0xb0, 0xb0, 0xb0));
        for (int i = 0; i < 256; ++i) {
            const int hgt = std::min(height() - 2, int(double(m_h[size_t(i)]) / mx * (height() - 2)));
            p.drawLine(i + 1, height() - 1, i + 1, height() - 1 - hgt);
        }
        if (decorate)
            decorate(p);
    }

private:
    std::array<int, 256> m_h{};
};

// ------------------------------------------------------------------ levels

LevelsDialog::LevelsDialog(Document* doc, QWidget* parent)
    : AdjustmentDialog(doc, "Levels", parent)
{
    auto* channel = new QComboBox(this);
    channel->addItems({"RGB", "Red", "Green", "Blue"});
    auto* hist = new HistogramWidget(this);
    auto* inBlack = new QSpinBox(this);
    auto* gamma = new QDoubleSpinBox(this);
    auto* inWhite = new QSpinBox(this);
    auto* outBlack = new QSpinBox(this);
    auto* outWhite = new QSpinBox(this);
    for (auto* s : {inBlack, inWhite, outBlack, outWhite})
        s->setRange(0, 255);
    gamma->setRange(0.10, 9.99);
    gamma->setSingleStep(0.05);
    gamma->setDecimals(2);

    auto load = [=, this] {
        const Params& pr = m_params[m_channel];
        for (QWidget* w : std::initializer_list<QWidget*>{inBlack, gamma, inWhite, outBlack, outWhite})
            w->blockSignals(true);
        inBlack->setValue(pr.inBlack);
        gamma->setValue(pr.gamma);
        inWhite->setValue(pr.inWhite);
        outBlack->setValue(pr.outBlack);
        outWhite->setValue(pr.outWhite);
        for (QWidget* w : std::initializer_list<QWidget*>{inBlack, gamma, inWhite, outBlack, outWhite})
            w->blockSignals(false);
        hist->setData(ImageOps::histogram(base(), m_channel));
    };
    hist->decorate = [this](QPainter& p) {
        const Params& pr = m_params[m_channel];
        p.setPen(QPen(QColor(0x2d, 0x7d, 0xe0), 1));
        p.drawLine(pr.inBlack + 1, 0, pr.inBlack + 1, 130);
        p.drawLine(pr.inWhite + 1, 0, pr.inWhite + 1, 130);
    };
    auto changed = [=, this] {
        Params& pr = m_params[m_channel];
        pr.inBlack = std::min(inBlack->value(), inWhite->value() - 2);
        pr.inWhite = std::max(inWhite->value(), pr.inBlack + 2);
        pr.gamma = gamma->value();
        pr.outBlack = outBlack->value();
        pr.outWhite = outWhite->value();
        hist->update();
        schedulePreview();
    };
    connect(channel, &QComboBox::currentIndexChanged, this, [this, load](int i) { m_channel = i; load(); });
    for (auto* s : {inBlack, inWhite, outBlack, outWhite})
        connect(s, &QSpinBox::valueChanged, this, changed);
    connect(gamma, &QDoubleSpinBox::valueChanged, this, changed);

    auto* autoBtn = new QPushButton("Auto", this);
    connect(autoBtn, &QPushButton::clicked, this, [=, this] {
        // Clip 0.1% of the darkest and brightest pixels in each colour channel.
        for (int c = 1; c <= 3; ++c) {
            const auto h = ImageOps::histogram(base(), c);
            long long total = 0;
            for (int v : h) total += v;
            const long long clip = total / 1000;
            long long acc = 0;
            int lo = 0, hi = 255;
            for (int i = 0; i < 256; ++i) { acc += h[size_t(i)]; if (acc > clip) { lo = i; break; } }
            acc = 0;
            for (int i = 255; i >= 0; --i) { acc += h[size_t(i)]; if (acc > clip) { hi = i; break; } }
            m_params[c].inBlack = lo;
            m_params[c].inWhite = std::max(hi, lo + 2);
        }
        load();
        schedulePreview();
    });

    auto* form = new QFormLayout;
    form->addRow("Channel:", channel);
    form->addRow(hist);
    auto* inRow = new QHBoxLayout;
    inRow->addWidget(inBlack);
    inRow->addWidget(gamma);
    inRow->addWidget(inWhite);
    form->addRow("Input Levels:", inRow);
    auto* outRow = new QHBoxLayout;
    outRow->addWidget(outBlack);
    outRow->addStretch();
    outRow->addWidget(outWhite);
    form->addRow("Output Levels:", outRow);
    form->addRow("", autoBtn);
    load();
    finishLayout(form);
}

QImage LevelsDialog::compute(const QImage& b)
{
    auto lutFor = [this](int i) {
        const Params& p = m_params[i];
        return ImageOps::levelsLut(p.inBlack, p.inWhite, p.gamma, p.outBlack, p.outWhite);
    };
    const auto master = lutFor(0);
    ImageOps::ChannelLuts luts;
    for (int c = 1; c <= 3; ++c) {
        const auto own = lutFor(c);
        ImageOps::Lut combined;
        for (int i = 0; i < 256; ++i)
            combined[size_t(i)] = master[own[size_t(i)]];
        (c == 1 ? luts.r : c == 2 ? luts.g : luts.b) = combined;
    }
    return ImageOps::applyLuts(b, luts, layer(), document());
}

// ------------------------------------------------------------------ curves

class CurveWidget : public QWidget
{
public:
    CurveWidget(QWidget* parent) : QWidget(parent) { setFixedSize(276, 276); setMouseTracking(true); }
    std::vector<QPointF>* points = nullptr;
    std::array<int, 256> hist{};
    QColor color = QColor(0xe0, 0xe0, 0xe0);
    std::function<void()> changed;

protected:
    QPointF toWidget(const QPointF& v) const { return QPointF(10 + v.x(), 10 + 255 - v.y()); }
    QPointF toValue(const QPointF& w) const
    {
        return QPointF(std::clamp(w.x() - 10, 0.0, 255.0), std::clamp(255 - (w.y() - 10), 0.0, 255.0));
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(0x26, 0x26, 0x26));
        const QRectF area(10, 10, 256, 256);
        // Histogram in the background
        std::array<int, 256> sorted = hist;
        std::sort(sorted.begin(), sorted.end());
        const int mx = std::max(1, sorted[254]);
        p.setPen(QColor(0x3c, 0x3c, 0x3c));
        for (int i = 0; i < 256; ++i)
            p.drawLine(QPointF(10 + i, 266), QPointF(10 + i, 266 - std::min(255.0, hist[size_t(i)] * 255.0 / mx)));
        p.setPen(QPen(QColor(0x50, 0x50, 0x50), 1));
        for (int i = 0; i <= 4; ++i) {
            p.drawLine(QPointF(10 + i * 64, 10), QPointF(10 + i * 64, 266));
            p.drawLine(QPointF(10, 10 + i * 64), QPointF(266, 10 + i * 64));
        }
        p.setPen(QPen(QColor(0x60, 0x60, 0x60), 1, Qt::DashLine));
        p.drawLine(toWidget({0, 0}), toWidget({255, 255}));
        if (!points)
            return;
        const auto lut = ImageOps::curveLut(*points);
        QPainterPath path;
        path.moveTo(toWidget({0, double(lut[0])}));
        for (int i = 1; i < 256; ++i)
            path.lineTo(toWidget({double(i), double(lut[size_t(i)])}));
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(color, 1.5));
        p.drawPath(path);
        p.setBrush(QColor(0x26, 0x26, 0x26));
        for (size_t i = 0; i < points->size(); ++i) {
            p.setPen(QPen(int(i) == m_drag ? Qt::white : color, 1.5));
            p.drawRect(QRectF(toWidget((*points)[i]) - QPointF(4, 4), QSizeF(8, 8)));
        }
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        if (!points)
            return;
        const QPointF v = toValue(e->position());
        m_drag = -1;
        for (size_t i = 0; i < points->size(); ++i)
            if (QLineF(toWidget((*points)[i]), e->position()).length() < 8)
                m_drag = int(i);
        if (m_drag < 0) {
            // Add a point on the curve.
            auto it = std::lower_bound(points->begin(), points->end(), v,
                                       [](const QPointF& a, const QPointF& b) { return a.x() < b.x(); });
            m_drag = int(it - points->begin());
            points->insert(it, v);
        }
        if (changed) changed();
        update();
    }

    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!points || m_drag < 0 || !(e->buttons() & Qt::LeftButton))
            return;
        auto& pts = *points;
        QPointF v = toValue(e->position());
        const bool endpoint = m_drag == 0 || m_drag == int(pts.size()) - 1;
        // Dragging an inner point far outside removes it.
        if (!endpoint && !QRectF(-20, -20, 316, 316).contains(e->position())) {
            pts.erase(pts.begin() + m_drag);
            m_drag = -1;
        } else {
            const double lo = m_drag > 0 ? pts[size_t(m_drag - 1)].x() + 1 : 0;
            const double hi = m_drag + 1 < int(pts.size()) ? pts[size_t(m_drag + 1)].x() - 1 : 255;
            v.setX(std::clamp(v.x(), lo, hi));
            pts[size_t(m_drag)] = v;
        }
        if (changed) changed();
        update();
    }

    void mouseReleaseEvent(QMouseEvent*) override { m_drag = -1; update(); }

private:
    int m_drag = -1;
};

CurvesDialog::CurvesDialog(Document* doc, QWidget* parent)
    : AdjustmentDialog(doc, "Curves", parent)
{
    for (auto& pts : m_points)
        pts = {QPointF(0, 0), QPointF(255, 255)};
    auto* channel = new QComboBox(this);
    channel->addItems({"RGB", "Red", "Green", "Blue"});
    m_curve = new CurveWidget(this);
    const QColor colors[4] = {QColor(0xe0, 0xe0, 0xe0), QColor(0xff, 0x50, 0x50), QColor(0x50, 0xe0, 0x50),
                              QColor(0x50, 0x90, 0xff)};
    auto load = [this, colors] {
        m_curve->points = &m_points[m_channel];
        m_curve->color = colors[m_channel];
        m_curve->hist = ImageOps::histogram(base(), m_channel);
        m_curve->update();
    };
    connect(channel, &QComboBox::currentIndexChanged, this, [this, load](int i) { m_channel = i; load(); });
    m_curve->changed = [this] { schedulePreview(); };
    auto* reset = new QPushButton("Reset", this);
    connect(reset, &QPushButton::clicked, this, [this] {
        m_points[m_channel] = {QPointF(0, 0), QPointF(255, 255)};
        m_curve->update();
        schedulePreview();
    });
    auto* hint = new QLabel("Click the line to add a point, drag to bend it.\nDrag a point off the graph to remove it.", this);
    hint->setStyleSheet("color: #8c8c8c;");
    auto* lay = new QVBoxLayout;
    auto* top = new QHBoxLayout;
    top->addWidget(new QLabel("Channel:", this));
    top->addWidget(channel);
    top->addStretch();
    top->addWidget(reset);
    lay->addLayout(top);
    lay->addWidget(m_curve, 0, Qt::AlignHCenter);
    lay->addWidget(hint);
    load();
    finishLayout(lay);
}

QImage CurvesDialog::compute(const QImage& b)
{
    const auto master = ImageOps::curveLut(m_points[0]);
    ImageOps::ChannelLuts luts;
    for (int c = 1; c <= 3; ++c) {
        const auto own = ImageOps::curveLut(m_points[c]);
        ImageOps::Lut combined;
        for (int i = 0; i < 256; ++i)
            combined[size_t(i)] = master[own[size_t(i)]];
        (c == 1 ? luts.r : c == 2 ? luts.g : luts.b) = combined;
    }
    return ImageOps::applyLuts(b, luts, layer(), document());
}
