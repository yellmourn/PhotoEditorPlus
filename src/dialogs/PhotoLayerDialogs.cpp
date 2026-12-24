#include "dialogs/PhotoLayerDialogs.h"

#include "BlendIfSlider.h"
#include "Document.h"
#include "FrequencySplit.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>

namespace {
// A strip with all hues and the chosen range marked on it; click or drag to pick the middle.
class HueStrip : public QWidget
{
public:
    HueStrip(LiveMask* m, std::function<void()> changed, QWidget* parent) : QWidget(parent), m_mask(m), m_changed(std::move(changed))
    {
        setFixedHeight(26);
        setMinimumWidth(220);
        setCursor(Qt::PointingHandCursor);
        setToolTip("Click the color the mask should follow");
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        for (int x = 0; x < width(); ++x)
            p.fillRect(x, 0, 1, 16, QColor::fromHsvF(float(x) / width(), 0.85f, 0.95f));
        p.setPen(Qt::NoPen);
        for (int x = 0; x < width(); ++x) {
            double d = std::fabs(x * 360.0 / width() - m_mask->hue);
            d = std::min(d, 360 - d);
            const double k = std::clamp((m_mask->hueWidth + m_mask->hueSoft - d) / std::max(0.5, m_mask->hueSoft), 0.0, 1.0);
            p.fillRect(QRectF(x, 25 - 7 * k, 1, 7 * k), palette().color(QPalette::Highlight));
        }
        const double x = m_mask->hue / 360 * width();
        p.setPen(QPen(Qt::white, 2));
        p.drawLine(QPointF(x, 0), QPointF(x, 16));
    }
    void mousePressEvent(QMouseEvent* e) override { pick(e); }
    void mouseMoveEvent(QMouseEvent* e) override { pick(e); }

private:
    void pick(QMouseEvent* e)
    {
        m_mask->hue = std::clamp(e->position().x() / width() * 360.0, 0.0, 359.9);
        update();
        m_changed();
    }
    LiveMask* m_mask;
    std::function<void()> m_changed;
};
} // namespace

LiveMaskDialog::LiveMaskDialog(Document* doc, quint64 layerId, const LiveMask& start, QWidget* parent)
    : QDialog(parent), m_doc(doc), m_layer(layerId), m_mask(start)
{
    setWindowTitle("Live Mask");
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(60);
    connect(m_timer, &QTimer::timeout, this, &LiveMaskDialog::push);

    auto* all = new QHBoxLayout(this);
    m_preview = new QLabel(this);
    m_preview->setFixedSize(300, 240);
    m_preview->setAlignment(Qt::AlignCenter);
    auto* left = new QVBoxLayout;
    left->addWidget(m_preview);
    auto* say = new QLabel("White: the layer shows. Black: it is hidden.\nThe mask follows the picture when it changes.", this);
    say->setWordWrap(true);
    left->addWidget(say);
    left->addStretch();
    all->addLayout(left);

    auto* right = new QVBoxLayout;
    all->addLayout(right);
    const Layer* l = doc->findLayer(layerId);
    auto* top = new QGridLayout;
    right->addLayout(top);
    auto* source = new QComboBox(this);
    source->addItems({"Everything below this layer", "This layer"});
    source->setCurrentIndex(m_mask.source);
    source->setEnabled(l && !l->isSpecial());
    top->addWidget(new QLabel("Look at:", this), 0, 0);
    top->addWidget(source, 0, 1);
    connect(source, &QComboBox::activated, this, [this](int i) { m_mask.source = i; m_timer->start(); });
    auto* start4 = new QHBoxLayout;
    top->addWidget(new QLabel("Start from:", this), 1, 0);
    top->addLayout(start4, 1, 1);

    auto later = [this] { m_timer->start(); };

    auto* lumBox = new QGroupBox("Brightness", this);
    lumBox->setCheckable(true);
    lumBox->setChecked(m_mask.lumOn);
    connect(lumBox, &QGroupBox::toggled, this, [this](bool on) { m_mask.lumOn = on; m_timer->start(); });
    auto* lumLay = new QVBoxLayout(lumBox);
    auto* lum = new BlendIfSlider(lumBox);
    lum->setToolTip("Drag the triangles: the layer shows between them. Hold Alt to split a triangle for a soft edge.");
    auto setLum = [lum, this] {
        lum->setRange({uchar(m_mask.lum[0]), uchar(m_mask.lum[1]), uchar(m_mask.lum[2]), uchar(m_mask.lum[3])});
    };
    setLum();
    connect(lum, &BlendIfSlider::rangeChanged, this, [this, lum] {
        const auto r = lum->range();
        for (size_t i = 0; i < 4; ++i)
            m_mask.lum[i] = r[i];
        m_timer->start();
    });
    lumLay->addWidget(lum);
    right->addWidget(lumBox);
    for (auto [name, make] : {std::pair{"Shadows", &LiveMask::shadows}, std::pair{"Midtones", &LiveMask::midtones},
                              std::pair{"Highlights", &LiveMask::highlights}}) {
        auto* b = new QPushButton(name, this);
        b->setAutoDefault(false);
        start4->addWidget(b);
        auto fn = make;
        connect(b, &QPushButton::clicked, this, [this, fn, setLum, lumBox] {
            m_mask.lum = fn().lum;
            lumBox->setChecked(true);
            setLum();
            m_timer->start();
        });
    }

    auto* hueBox = new QGroupBox("Color", this);
    hueBox->setCheckable(true);
    hueBox->setChecked(m_mask.hueOn);
    auto* hueLay = new QGridLayout(hueBox);
    auto* strip = new HueStrip(&m_mask, later, hueBox);
    hueLay->addWidget(strip, 0, 0, 1, 3);
    connect(hueBox, &QGroupBox::toggled, this, [this](bool on) { m_mask.hueOn = on; m_timer->start(); });
    slider(hueLay, 1, "Range:", 1, 180, m_mask.hueWidth, "\u00B0", [this, strip](double v) { m_mask.hueWidth = v; strip->update(); });
    slider(hueLay, 2, "Softness:", 0, 120, m_mask.hueSoft, "\u00B0", [this, strip](double v) { m_mask.hueSoft = v; strip->update(); });
    slider(hueLay, 3, "Least color:", 0, 100, m_mask.minSat, "%", [this](double v) { m_mask.minSat = v; },
           "How colorful a pixel must be. Greys have no real hue.");
    right->addWidget(hueBox);

    auto* detBox = new QGroupBox("Detail", this);
    detBox->setCheckable(true);
    detBox->setChecked(m_mask.detailOn);
    connect(detBox, &QGroupBox::toggled, this, [this](bool on) { m_mask.detailOn = on; m_timer->start(); });
    auto* detLay = new QGridLayout(detBox);
    slider(detLay, 0, "Detail size:", 1, 60, m_mask.detailSize, " px", [this](double v) { m_mask.detailSize = v; });
    slider(detLay, 1, "Sensitivity:", 0, 100, m_mask.detailLevel, "%", [this](double v) { m_mask.detailLevel = v; });
    right->addWidget(detBox);

    auto* end = new QGridLayout;
    right->addLayout(end);
    slider(end, 0, "Smooth:", 0, 100, m_mask.smooth, " px", [this](double v) { m_mask.smooth = v; });
    auto* inv = new QCheckBox("Invert", this);
    inv->setChecked(m_mask.invert);
    connect(inv, &QCheckBox::toggled, this, [this](bool on) { m_mask.invert = on; m_timer->start(); });
    end->addWidget(inv, 1, 1);
    right->addStretch();
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(bb, &QDialogButtonBox::accepted, this, [this] {
        m_timer->stop();
        push();
        accept();
    });
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    right->addWidget(bb);
    push();
}

QSlider* LiveMaskDialog::slider(QGridLayout* g, int row, const QString& label, double min, double max, double value, const QString& suffix,
                                const std::function<void(double)>& set, const QString& tip)
{
    auto* l = new QLabel(label, this);
    auto* s = new QSlider(Qt::Horizontal, this);
    s->setRange(int(min), int(max));
    s->setValue(int(std::lround(value)));
    s->setMinimumWidth(170);
    auto* n = new QLabel(QString::number(s->value()) + suffix, this);
    n->setMinimumWidth(46);
    l->setToolTip(tip);
    s->setToolTip(tip);
    g->addWidget(l, row, 0);
    g->addWidget(s, row, 1);
    g->addWidget(n, row, 2);
    connect(s, &QSlider::valueChanged, this, [this, n, suffix, set](int v) {
        n->setText(QString::number(v) + suffix);
        set(v);
        m_timer->start();
    });
    return s;
}

void LiveMaskDialog::push()
{
    Layer* l = m_doc->findLayer(m_layer);
    if (!l)
        return;
    LiveMask m = m_mask;
    m.enabled = true;
    m_mask.enabled = true;
    l->liveMask = std::make_shared<LiveMask>(m);
    m_doc->refresh();
    showMask();
}

void LiveMaskDialog::showMask()
{
    const Layer* l = m_doc->findLayer(m_layer);
    if (!l || l->liveMaskImage.isNull()) {
        m_preview->clear();
        return;
    }
    const qreal dpr = devicePixelRatioF();
    QImage img = l->liveMaskImage.scaled(m_preview->size() * dpr, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    img.setDevicePixelRatio(dpr);
    m_preview->setPixmap(QPixmap::fromImage(img.convertToFormat(QImage::Format_RGB32)));
}

// ---------------------------------------------------------------- Frequency Separation

FrequencyDialog::FrequencyDialog(const QImage& picture, QWidget* parent) : QDialog(parent)
{
    setWindowTitle("Frequency Separation");
    const QSize want(420, 300);
    const QSize s = picture.size().boundedTo(want);
    // The middle of the picture at full size: fine texture has to be judged at 100%.
    m_crop = picture.copy(QRect(QPoint((picture.width() - s.width()) / 2, (picture.height() - s.height()) / 2), s))
                 .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    auto* v = new QVBoxLayout(this);
    m_preview = new QLabel(this);
    m_preview->setFixedSize(want);
    m_preview->setAlignment(Qt::AlignCenter);
    v->addWidget(m_preview);
    auto* g = new QGridLayout;
    v->addLayout(g);
    m_show = new QComboBox(this);
    m_show->addItems({"Texture layer", "Tone and color layer"});
    m_method = new QComboBox(this);
    m_method->addItems({"Gaussian (smooth)", "Median (keeps edges)", "Surface Blur (keeps strong edges)"});
    m_radius = new QDoubleSpinBox(this);
    m_radius->setRange(0.5, 100);
    m_radius->setDecimals(1);
    m_radius->setSuffix(" px");
    m_radius->setValue(std::clamp(std::max(picture.width(), picture.height()) / 500.0, 2.0, 20.0));
    auto* bar = new QSlider(Qt::Horizontal, this);
    bar->setRange(5, 1000);
    bar->setValue(int(m_radius->value() * 10));
    connect(bar, &QSlider::valueChanged, this, [this](int x) { m_radius->setValue(x / 10.0); });
    connect(m_radius, &QDoubleSpinBox::valueChanged, this, [this, bar](double x) {
        QSignalBlocker b(bar);
        bar->setValue(int(x * 10));
        m_timer->start();
    });
    g->addWidget(new QLabel("Show:", this), 0, 0);
    g->addWidget(m_show, 0, 1, 1, 2);
    g->addWidget(new QLabel("Radius:", this), 1, 0);
    g->addWidget(bar, 1, 1);
    g->addWidget(m_radius, 1, 2);
    g->addWidget(new QLabel("Method:", this), 2, 0);
    g->addWidget(m_method, 2, 1, 1, 2);
    auto* say = new QLabel("Raise the radius until skin texture is clear in the texture layer, but faces are not.", this);
    say->setWordWrap(true);
    v->addWidget(say);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    v->addWidget(bb);
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(60);
    connect(m_timer, &QTimer::timeout, this, &FrequencyDialog::refresh);
    connect(m_method, &QComboBox::activated, this, [this] { m_timer->start(); });
    connect(m_show, &QComboBox::activated, this, [this] { m_timer->start(); });
    refresh();
}

double FrequencyDialog::radius() const { return m_radius->value(); }
int FrequencyDialog::method() const { return m_method->currentIndex(); }

void FrequencyDialog::refresh()
{
    const FrequencySplit::Result r = FrequencySplit::split(m_crop, QImage(), radius(), method());
    m_preview->setPixmap(QPixmap::fromImage(m_show->currentIndex() == 0 ? r.texture : r.tones));
}
