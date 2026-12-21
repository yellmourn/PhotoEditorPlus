#include "dialogs/CameraRawDialog.h"

#include "CameraRaw.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <algorithm>
#include <array>
#include <cmath>

// ---------------------------------------------------------------- preview
class CrPreview : public QWidget
{
public:
    explicit CrPreview(CameraRawDialog* d) : QWidget(d), m_d(d)
    {
        setMinimumSize(480, 360);
        setMouseTracking(true);
    }
    // Part of the full image (in its pixels) the 100% view shows.
    QRect visibleRect() const
    {
        const QSize s = size();
        QRect r(int(m_d->m_center.x() - s.width() / 2.0), int(m_d->m_center.y() - s.height() / 2.0), s.width(), s.height());
        return r & m_d->m_src.rect();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(30, 30, 30));
        const QImage& img = m_d->m_before ? QImage() : m_d->m_shown;
        if (!m_d->m_actual) {
            const QImage& show = m_d->m_before || img.isNull() ? m_d->m_small : img;
            QSize s = show.size().scaled(size() - QSize(16, 16), Qt::KeepAspectRatio);
            if (s.width() > show.width() * 2)
                s = show.size() * 2;
            const QRect r(QPoint((width() - s.width()) / 2, (height() - s.height()) / 2), s);
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.drawImage(r, show);
        } else {
            const QPointF topLeft(width() / 2.0 - m_d->m_center.x(), height() / 2.0 - m_d->m_center.y());
            if (m_d->m_before) {
                const QRect vr = visibleRect();
                p.drawImage(topLeft + QPointF(vr.topLeft()), m_d->m_src.copy(vr));
            } else if (!img.isNull()) {
                p.drawImage(topLeft + QPointF(m_d->m_shownRect.topLeft()), img);
            }
        }
        if (m_d->m_before) {
            p.setPen(Qt::white);
            p.fillRect(QRect(10, 10, 70, 22), QColor(0, 0, 0, 150));
            p.drawText(QRect(10, 10, 70, 22), Qt::AlignCenter, "Before");
        }
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        m_last = e->position();
        if (m_d->m_actual)
            setCursor(Qt::ClosedHandCursor);
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!(e->buttons() & Qt::LeftButton) || !m_d->m_actual)
            return;
        m_d->m_center -= e->position() - m_last;
        m_d->m_center.setX(std::clamp(m_d->m_center.x(), 0.0, double(m_d->m_src.width())));
        m_d->m_center.setY(std::clamp(m_d->m_center.y(), 0.0, double(m_d->m_src.height())));
        m_last = e->position();
        update();
    }
    void mouseReleaseEvent(QMouseEvent*) override
    {
        unsetCursor();
        if (m_d->m_actual)
            m_d->changed();
    }
    void mouseDoubleClickEvent(QMouseEvent* e) override
    {
        // Double-click: switch between Fit and 100% at that spot.
        if (!m_d->m_actual) {
            const QSize s = m_d->m_small.size().scaled(size() - QSize(16, 16), Qt::KeepAspectRatio);
            const QRect r(QPoint((width() - s.width()) / 2, (height() - s.height()) / 2), s);
            if (r.contains(e->position().toPoint()))
                m_d->m_center = QPointF((e->position().x() - r.x()) / r.width() * m_d->m_src.width(),
                                        (e->position().y() - r.y()) / r.height() * m_d->m_src.height());
            m_d->m_zoom->setCurrentIndex(1);
        } else {
            m_d->m_zoom->setCurrentIndex(0);
        }
    }
    void resizeEvent(QResizeEvent*) override
    {
        if (m_d->m_actual)
            m_d->changed();
    }

private:
    CameraRawDialog* m_d;
    QPointF m_last;
};

// ---------------------------------------------------------------- histogram
class CrHistogram : public QWidget
{
public:
    explicit CrHistogram(CameraRawDialog* d) : QWidget(d), m_d(d) { setFixedHeight(110); }
    void compute(const QImage& imgIn)
    {
        const QImage img = imgIn.convertToFormat(QImage::Format_ARGB32);
        for (auto& c : m_h)
            std::fill(c.begin(), c.end(), 0);
        for (int y = 0; y < img.height(); ++y) {
            const QRgb* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < img.width(); ++x) {
                if (qAlpha(row[x]) == 0)
                    continue;
                m_h[0][size_t(qRed(row[x]))]++;
                m_h[1][size_t(qGreen(row[x]))]++;
                m_h[2][size_t(qBlue(row[x]))]++;
            }
        }
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor(24, 24, 24));
        int mx = 1;
        for (const auto& c : m_h)
            for (int i = 2; i < 254; ++i)
                mx = std::max(mx, c[size_t(i)]);
        const QColor cols[3] = {QColor(230, 60, 60), QColor(60, 200, 60), QColor(70, 110, 240)};
        p.setCompositionMode(QPainter::CompositionMode_Plus);
        for (int k = 0; k < 3; ++k) {
            QPainterPath path;
            path.moveTo(0, height());
            for (int i = 0; i < 256; ++i) {
                const double v = std::min(1.0, std::sqrt(double(m_h[size_t(k)][size_t(i)]) / mx));
                path.lineTo(i * (width() - 1) / 255.0, height() - v * (height() - 4));
            }
            path.lineTo(width(), height());
            QColor c = cols[k];
            c.setAlpha(150);
            p.fillPath(path, c);
        }
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        // Clipping warnings: a lit triangle when many pixels are pure black / white.
        auto clipped = [&](int i) { return m_h[0][size_t(i)] + m_h[1][size_t(i)] + m_h[2][size_t(i)] > 300; };
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(clipped(0) ? QColor(90, 160, 255) : QColor(80, 80, 80));
        p.drawPolygon(QPolygonF({QPointF(3, 3), QPointF(13, 3), QPointF(3, 13)}));
        p.setBrush(clipped(255) ? QColor(255, 90, 90) : QColor(80, 80, 80));
        p.drawPolygon(QPolygonF({QPointF(width() - 3, 3), QPointF(width() - 13, 3), QPointF(width() - 3, 13)}));
    }

private:
    CameraRawDialog* m_d;
    std::array<std::array<int, 256>, 3> m_h{};
};

namespace {
class ResetLabel : public QLabel
{
public:
    ResetLabel(const QString& t, std::function<void()> reset, QWidget* parent) : QLabel(t, parent), m_reset(std::move(reset))
    {
        setToolTip("Double-click to reset");
    }

protected:
    void mouseDoubleClickEvent(QMouseEvent*) override { m_reset(); }

private:
    std::function<void()> m_reset;
};
} // namespace

// ---------------------------------------------------------------- dialog
CameraRawDialog::CameraRawDialog(const QImage& src, QPoint offset, QSize docSize, const QJsonObject& params,
                                 const QString& info, QWidget* parent)
    : QDialog(parent), m_src(src), m_offset(offset), m_docSize(docSize), m_params(params), m_start(params)
{
    setWindowTitle("Camera Raw");
    setWindowFlag(Qt::WindowMaximizeButtonHint, true);
    resize(1280, 820);
    const int maxSide = 1400;
    m_smallScale = std::min(1.0, double(maxSide) / std::max(src.width(), src.height()));
    m_small = m_smallScale < 1 ? src.scaled(src.size() * m_smallScale, Qt::KeepAspectRatio, Qt::SmoothTransformation) : src;
    m_smallScale = double(m_small.width()) / std::max(1, src.width());
    m_center = QPointF(src.width() / 2.0, src.height() / 2.0);
    if (!m_params.contains("seed"))
        m_params["seed"] = 7;

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(40);
    connect(m_timer, &QTimer::timeout, this, &CameraRawDialog::render);
    connect(&m_watch, &QFutureWatcher<QImage>::finished, this, &CameraRawDialog::rendered);

    // Left: preview with a small bar under it.
    m_preview = new CrPreview(this);
    m_zoom = new QComboBox(this);
    m_zoom->addItems({"Fit in View", "100%"});
    connect(m_zoom, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int i) {
        m_actual = i == 1;
        m_shown = QImage();
        changed();
    });
    m_beforeBtn = new QToolButton(this);
    m_beforeBtn->setText("Before / After");
    m_beforeBtn->setCheckable(true);
    m_beforeBtn->setToolTip("Show the picture without these settings (or hold \\ / P)");
    connect(m_beforeBtn, &QToolButton::toggled, this, [this](bool on) {
        m_before = on;
        m_preview->update();
    });
    auto* infoLabel = new QLabel(info + QString("   %1 × %2 px%3").arg(src.width()).arg(src.height())
                                            .arg(src.depth() == 64 ? ", 16 bits" : ", 8 bits"), this);
    infoLabel->setStyleSheet("color: #9a9a9a;");
    auto* bar = new QHBoxLayout;
    bar->addWidget(m_zoom);
    bar->addWidget(m_beforeBtn);
    bar->addStretch();
    bar->addWidget(infoLabel);
    auto* left = new QVBoxLayout;
    left->addWidget(m_preview, 1);
    left->addLayout(bar);

    // Right: histogram + sections.
    m_hist = new CrHistogram(this);
    auto* panel = new QWidget;
    auto* pv = new QVBoxLayout(panel);
    pv->setContentsMargins(6, 4, 10, 4);
    pv->setSpacing(2);

    auto sectionBody = [&](const QString& title, bool open) {
        QWidget* body = section(pv, title, open);
        auto* l = new QVBoxLayout(body);
        l->setContentsMargins(4, 2, 2, 8);
        l->setSpacing(1);
        return l;
    };
    const QString tempGrad = "#4a7fd9, #e0c040", tintGrad = "#40b040, #c040c0";
    // Basic
    {
        QVBoxLayout* l = sectionBody("Basic", true);
        auto* wbRow = new QHBoxLayout;
        wbRow->addWidget(new QLabel("White Balance", this));
        m_wb = new QComboBox(this);
        for (const auto& w : CameraRaw::wbPresets())
            m_wb->addItem(w.name);
        m_wb->addItem("Auto");
        m_wb->addItem("Custom");
        wbRow->addWidget(m_wb, 1);
        l->addLayout(wbRow);
        connect(m_wb, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int i) {
            if (m_loading)
                return;
            double t = 0, n = 0;
            const auto& pr = CameraRaw::wbPresets();
            if (i < int(pr.size())) {
                t = pr[size_t(i)].temp;
                n = pr[size_t(i)].tint;
            } else if (m_wb->itemText(i) == "Auto") {
                CameraRaw::autoWhiteBalance(m_small, &t, &n);
            } else {
                return;
            }
            m_loading = true;
            m_params["temp"] = t;
            m_params["tint"] = n;
            m_setters["temp"](t);
            m_setters["tint"](n);
            m_params["wb"] = m_wb->itemText(i);
            m_loading = false;
            changed();
        });
        slider(l, "temp", "Temperature", -100, 100, 0, 0, tempGrad);
        slider(l, "tint", "Tint", -100, 100, 0, 0, tintGrad);
        auto* autoRow = new QHBoxLayout;
        autoRow->addStretch();
        auto* autoBtn = new QPushButton("Auto", this);
        autoBtn->setToolTip("Let the app balance exposure and contrast");
        auto* bw = new QPushButton("Defaults", this);
        bw->setToolTip("Put Basic back to zero");
        autoRow->addWidget(autoBtn);
        autoRow->addWidget(bw);
        l->addLayout(autoRow);
        connect(autoBtn, &QPushButton::clicked, this, [this] {
            const QJsonObject a = CameraRaw::autoTone(m_small);
            QJsonObject p = m_params;
            for (auto it = a.begin(); it != a.end(); ++it)
                p[it.key()] = it.value();
            setAll(p);
        });
        connect(bw, &QPushButton::clicked, this, [this] {
            QJsonObject p = m_params;
            for (const char* k : {"exposure", "contrast", "highlights", "shadows", "whites", "blacks", "texture", "clarity",
                                  "dehaze", "vibrance", "saturation"})
                p[k] = 0;
            setAll(p);
        });
        slider(l, "exposure", "Exposure", -5, 5, 0, 2, "#000, #fff");
        slider(l, "contrast", "Contrast", -100, 100, 0);
        slider(l, "highlights", "Highlights", -100, 100, 0);
        slider(l, "shadows", "Shadows", -100, 100, 0);
        slider(l, "whites", "Whites", -100, 100, 0);
        slider(l, "blacks", "Blacks", -100, 100, 0);
        slider(l, "texture", "Texture", -100, 100, 0);
        slider(l, "clarity", "Clarity", -100, 100, 0);
        slider(l, "dehaze", "Dehaze", -100, 100, 0);
        slider(l, "vibrance", "Vibrance", -100, 100, 0, 0, "#888, #e04080");
        slider(l, "saturation", "Saturation", -100, 100, 0, 0, "#888, #e04080");
    }
    // Curve
    {
        QVBoxLayout* l = sectionBody("Curve", false);
        slider(l, "curveHighlights", "Highlights", -100, 100, 0);
        slider(l, "curveLights", "Lights", -100, 100, 0);
        slider(l, "curveDarks", "Darks", -100, 100, 0);
        slider(l, "curveShadows", "Shadows", -100, 100, 0);
    }
    // Detail
    {
        QVBoxLayout* l = sectionBody("Detail", false);
        slider(l, "sharpen", "Sharpening", 0, 150, 0);
        slider(l, "sharpenRadius", "Radius", 0.5, 3, 1.0, 1);
        slider(l, "sharpenDetail", "Detail", 0, 100, 25);
        slider(l, "sharpenMasking", "Masking", 0, 100, 0);
        slider(l, "noise", "Noise Reduction", 0, 100, 0);
        slider(l, "colorNoise", "Color Noise Reduction", 0, 100, 0);
    }
    // Color Mixer
    {
        QVBoxLayout* l = sectionBody("Color Mixer", false);
        auto* tabs = new QTabWidget(this);
        const QStringList names{"Reds", "Oranges", "Yellows", "Greens", "Aquas", "Blues", "Purples", "Magentas"};
        const QStringList cols{"#e03030", "#e08a30", "#e0d030", "#40c040", "#40c0c0", "#4060e0", "#8040e0", "#e040c0"};
        const char* prefixes[3] = {"hue_", "sat_", "lum_"};
        const char* tabNames[3] = {"Hue", "Saturation", "Luminance"};
        for (int t = 0; t < 3; ++t) {
            auto* page = new QWidget;
            auto* pl = new QVBoxLayout(page);
            pl->setContentsMargins(2, 4, 2, 2);
            pl->setSpacing(1);
            for (int b = 0; b < 8; ++b) {
                const QString grad = t == 0 ? cols[(b + 7) % 8] + ", " + cols[(b + 1) % 8]
                                   : t == 1 ? "#808080, " + cols[b] : "#000000, " + cols[b] + ", #ffffff";
                slider(pl, prefixes[t] + CameraRaw::bands()[b], names[b], -100, 100, 0, 0, grad);
            }
            tabs->addTab(page, tabNames[t]);
        }
        l->addWidget(tabs);
    }
    // Color Grading
    {
        QVBoxLayout* l = sectionBody("Color Grading", false);
        const QString hueGrad = "#e03030, #e0e030, #30e030, #30e0e0, #3030e0, #e030e0, #e03030";
        const char* parts[3][4] = {{"Shadows", "gradeShadowHue", "gradeShadowSat", "gradeShadowLum"},
                                   {"Midtones", "gradeMidHue", "gradeMidSat", "gradeMidLum"},
                                   {"Highlights", "gradeHighHue", "gradeHighSat", "gradeHighLum"}};
        for (const auto& part : parts) {
            auto* h = new QLabel(QString("<b>%1</b>").arg(part[0]), this);
            l->addWidget(h);
            slider(l, part[1], "Hue", 0, 360, 0, 0, hueGrad);
            slider(l, part[2], "Saturation", 0, 100, 0);
            slider(l, part[3], "Luminance", -100, 100, 0, 0, "#000, #fff");
        }
        slider(l, "gradeBlending", "Blending", 0, 100, 50);
        slider(l, "gradeBalance", "Balance", -100, 100, 0);
    }
    // Optics
    {
        QVBoxLayout* l = sectionBody("Optics", false);
        slider(l, "distortion", "Distortion", -100, 100, 0);
        slider(l, "lensVignette", "Lens Vignetting", -100, 100, 0);
    }
    // Effects
    {
        QVBoxLayout* l = sectionBody("Effects", false);
        slider(l, "vignette", "Vignette", -100, 100, 0);
        slider(l, "vignetteMidpoint", "Midpoint", 0, 100, 50);
        slider(l, "grain", "Grain", 0, 100, 0);
        slider(l, "grainSize", "Size", 0, 100, 25);
    }
    pv->addStretch();
    auto* scroll = new QScrollArea(this);
    scroll->setWidget(panel);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_buttons = buttons;
    auto* resetAll = buttons->addButton("Reset All", QDialogButtonBox::ResetRole);
    connect(resetAll, &QPushButton::clicked, this, [this] { setAll(QJsonObject{{"seed", m_params.value("seed")}}); });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    auto* right = new QVBoxLayout;
    right->addWidget(m_hist);
    right->addWidget(scroll, 1);
    right->addWidget(buttons);
    auto* rightW = new QWidget(this);
    rightW->setLayout(right);
    rightW->setFixedWidth(360);

    auto* lay = new QHBoxLayout(this);
    lay->addLayout(left, 1);
    lay->addWidget(rightW);

    setAll(m_params);
}

QWidget* CameraRawDialog::section(QVBoxLayout* into, const QString& title, bool open)
{
    auto* head = new QToolButton(this);
    head->setText(title);
    head->setCheckable(true);
    head->setChecked(open);
    head->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    head->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
    head->setAutoRaise(true);
    head->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    head->setStyleSheet("QToolButton { font-weight: bold; text-align: left; padding: 4px; border-bottom: 1px solid #444; }");
    auto* body = new QWidget(this);
    body->setVisible(open);
    connect(head, &QToolButton::toggled, body, [head, body](bool on) {
        body->setVisible(on);
        head->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
    });
    into->addWidget(head);
    into->addWidget(body);
    return body;
}

void CameraRawDialog::slider(QVBoxLayout* into, const QString& key, const QString& label, double min, double max, double def,
                             int decimals, const QString& gradient)
{
    const double k = std::pow(10.0, decimals);
    auto* row = new QHBoxLayout;
    row->setSpacing(6);
    auto* s = new QSlider(Qt::Horizontal, this);
    s->setRange(int(std::lround(min * k)), int(std::lround(max * k)));
    if (!gradient.isEmpty())
        s->setStyleSheet(QString("QSlider::groove:horizontal { height: 4px; border-radius: 2px; "
                                 "background: qlineargradient(x1:0, y1:0, x2:1, y2:0, %1); }"
                                 "QSlider::handle:horizontal { background: #ddd; width: 10px; margin: -5px 0; border-radius: 5px; }")
                             .arg([&] {
                                 const QStringList parts = gradient.split(",", Qt::SkipEmptyParts);
                                 QStringList stops;
                                 for (int i = 0; i < parts.size(); ++i)
                                     stops << QString("stop:%1 %2").arg(parts.size() == 1 ? 0.0 : double(i) / (parts.size() - 1))
                                                  .arg(parts[i].trimmed());
                                 return stops.join(", ");
                             }()));
    auto* box = new QDoubleSpinBox(this);
    box->setRange(min, max);
    box->setDecimals(decimals);
    box->setSingleStep(decimals ? 1.0 / k * 5 : 1);
    box->setButtonSymbols(QAbstractSpinBox::NoButtons);
    box->setFixedWidth(52);
    box->setAlignment(Qt::AlignRight);
    auto* lab = new ResetLabel(label, [this, key, def] {
        m_params[key] = def;
        m_setters[key](def);
        changed();
    }, this);
    lab->setFixedWidth(118);
    row->addWidget(lab);
    row->addWidget(s, 1);
    row->addWidget(box);
    into->addLayout(row);
    m_setters[key] = [s, box, k](double v) {
        const QSignalBlocker b1(s), b2(box);
        s->setValue(int(std::lround(v * k)));
        box->setValue(v);
    };
    connect(s, &QSlider::valueChanged, this, [this, key, box, k](int v) {
        const QSignalBlocker b(box);
        box->setValue(v / k);
        m_params[key] = v / k;
        if (key == "temp" || key == "tint") {
            const QSignalBlocker bw(m_wb);
            m_wb->setCurrentText("Custom");
        }
        changed();
    });
    connect(box, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this, key, s, k](double v) {
        const QSignalBlocker b(s);
        s->setValue(int(std::lround(v * k)));
        m_params[key] = v;
        changed();
    });
    // Double-clicking the slider also resets it, like the reference app.
    s->setToolTip(QString("%1 (default %2). Double-click the name to reset.").arg(label).arg(def));
}

void CameraRawDialog::setAll(const QJsonObject& p)
{
    m_loading = true;
    m_params = p;
    if (!m_params.contains("seed"))
        m_params["seed"] = 7;
    static const std::map<QString, double> nonZero{{"sharpenRadius", 1.0}, {"sharpenDetail", 25}, {"gradeBlending", 50},
                                                   {"vignetteMidpoint", 50}, {"grainSize", 25}};
    for (auto& [key, set] : m_setters) {
        const auto nz = nonZero.find(key);
        const double def = nz == nonZero.end() ? 0.0 : nz->second;
        set(m_params.value(key).toDouble(def));
    }
    const QString wb = m_params.value("wb").toString();
    {
        const QSignalBlocker b(m_wb);
        if (!wb.isEmpty() && m_wb->findText(wb) >= 0)
            m_wb->setCurrentText(wb);
        else
            m_wb->setCurrentText(m_params.value("temp").toDouble() == 0 && m_params.value("tint").toDouble() == 0 ? "As Shot" : "Custom");
    }
    m_loading = false;
    changed();
}

void CameraRawDialog::changed()
{
    if (m_loading)
        return;
    m_timer->start();
}

void CameraRawDialog::render()
{
    if (m_watch.isRunning()) {
        m_dirty = true;
        return;
    }
    m_dirty = false;
    const QJsonObject p = m_params;
    if (m_actual) {
        const QRect vr = m_preview->visibleRect();
        const int margin = 64;
        const QRect r = vr.adjusted(-margin, -margin, margin, margin) & m_src.rect();
        m_pendingRect = r;
        const QImage crop = m_src.copy(r);
        const QPoint off = m_offset + r.topLeft();
        const QSize doc = m_docSize;
        // On the graphics card the preview is quick enough to make right here.
        const QImage g = CameraRaw::developOnGpu(crop, p, 1.0, off, doc);
        if (!g.isNull()) {
            showRendered(g);
            return;
        }
        m_watch.setFuture(QtConcurrent::run([crop, p, off, doc] { return CameraRaw::develop(crop, p, 1.0, off, doc); }));
    } else {
        m_pendingRect = QRect();
        const QImage small = m_small;
        const double sc = m_smallScale;
        const QPoint off = m_offset;
        const QSize doc = m_docSize;
        const QImage g = CameraRaw::developOnGpu(small, p, sc, off, doc);
        if (!g.isNull()) {
            showRendered(g);
            return;
        }
        // Offsets and sizes stay in document pixels; the engine scales radii by `sc`.
        m_watch.setFuture(QtConcurrent::run([small, p, sc, off, doc] { return CameraRaw::develop(small, p, sc, off, doc); }));
    }
}

void CameraRawDialog::rendered()
{
    showRendered(m_watch.result());
    if (m_dirty)
        render();
}

void CameraRawDialog::showRendered(const QImage& img)
{
    m_shown = img;
    m_shownRect = m_pendingRect;
    m_hist->compute(m_shown);
    m_preview->update();
}

void CameraRawDialog::keyPressEvent(QKeyEvent* e)
{
    if ((e->key() == Qt::Key_Backslash || e->key() == Qt::Key_P) && !e->isAutoRepeat()) {
        m_beforeBtn->setChecked(!m_beforeBtn->isChecked());
        return;
    }
    if (e->key() == Qt::Key_Z && !e->modifiers()) {
        m_zoom->setCurrentIndex(m_zoom->currentIndex() == 0 ? 1 : 0);
        return;
    }
    QDialog::keyPressEvent(e);
}

void CameraRawDialog::keyReleaseEvent(QKeyEvent* e)
{
    QDialog::keyReleaseEvent(e);
}

void CameraRawDialog::setOkText(const QString& t)
{
    m_buttons->button(QDialogButtonBox::Ok)->setText(t);
}
