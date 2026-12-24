#include "dialogs/CameraRawDialog.h"

#include "CameraRaw.h"
#include "CameraRawPrep.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QStackedWidget>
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
        m_d->paintPreview(p);
    }
    void mousePressEvent(QMouseEvent* e) override { m_d->previewPress(e); }
    void mouseMoveEvent(QMouseEvent* e) override { m_d->previewMove(e); }
    void mouseReleaseEvent(QMouseEvent* e) override { m_d->previewRelease(e); }
    void leaveEvent(QEvent*) override
    {
        m_d->m_hoverIn = false;
        update();
    }
    void mouseDoubleClickEvent(QMouseEvent* e) override
    {
        if (m_d->m_mode != CameraRawDialog::EditMode && m_d->m_mode != CameraRawDialog::PresetMode)
            return;
        // Double-click: switch between Fit and 100% at that spot.
        if (!m_d->m_actual) {
            const QPointF img = m_d->viewTransform().inverted().map(e->position());
            if (m_d->m_src.rect().contains(img.toPoint()))
                m_d->m_center = img;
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
    if (!m_params.contains("seed"))
        m_params["seed"] = 7;

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(40);
    connect(m_timer, &QTimer::timeout, this, &CameraRawDialog::render);
    connect(&m_watch, &QFutureWatcher<QImage>::finished, this, &CameraRawDialog::rendered);

    // Left: preview with a small bar under it.
    m_preview = new CrPreview(this);
    m_view = m_preview;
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
    m_infoLabel = new QLabel(this);
    m_infoLabel->setStyleSheet("color: #9a9a9a;");
    auto* bar = new QHBoxLayout;
    bar->addWidget(m_zoom);
    bar->addWidget(m_beforeBtn);
    bar->addStretch();
    bar->addWidget(m_infoLabel);
    auto* left = new QVBoxLayout;
    left->addWidget(m_preview, 1);
    left->addLayout(bar);
    buildStrip(left);
    setPicture(src, offset, docSize, info);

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
        buildNoise(l);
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
        buildPointColor(l);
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
        buildLensControls(l);
        auto* manual = new QLabel("<b>Manual</b>", this);
        l->addWidget(manual);
        slider(l, "distortion", "Distortion", -100, 100, 0);
        slider(l, "lensVignette", "Lens Vignetting", -100, 100, 0);
        buildFringes(l);
    }
    buildGeometry(sectionBody("Geometry", false));
    // Effects
    {
        QVBoxLayout* l = sectionBody("Effects", false);
        slider(l, "vignette", "Vignette", -100, 100, 0);
        slider(l, "vignetteMidpoint", "Midpoint", 0, 100, 50);
        slider(l, "grain", "Grain", 0, 100, 0);
        slider(l, "grainSize", "Size", 0, 100, 25);
    }
    buildCalibration(sectionBody("Calibration", false));
    pv->addStretch();
    auto* scroll = new QScrollArea(this);
    scroll->setWidget(panel);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_buttons = buttons;
    auto* resetAll = buttons->addButton("Reset All", QDialogButtonBox::ResetRole);
    connect(resetAll, &QPushButton::clicked, this, [this] {
        // Snapshots stay: they are the way back.
        QJsonObject p{{"seed", m_params.value("seed")}};
        if (m_params.contains("snapshots"))
            p["snapshots"] = m_params.value("snapshots");
        setAll(p);
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    m_panels = new QStackedWidget(this);
    m_panels->addWidget(scroll);
    m_panels->addWidget(buildCropPanel());
    m_panels->addWidget(buildMaskPanel());
    m_panels->addWidget(buildSpotPanel());
    m_panels->addWidget(buildPresetPanel());

    auto* right = new QVBoxLayout;
    right->addWidget(m_hist);
    right->addWidget(m_panels, 1);
    right->addWidget(buttons);
    auto* rightW = new QWidget(this);
    rightW->setLayout(right);
    rightW->setFixedWidth(360);

    // Tool column: Edit, Crop & Rotate, Spots, Masking, Presets.
    auto* tools = new QVBoxLayout;
    tools->setSpacing(4);
    const char* toolText[5] = {"Edit", "Crop", "Mask", "Spots", "Presets"};
    const char* toolTip[5] = {"Edit: the develop settings (E)", "Crop & Rotate: crop and straighten the picture (C)",
                              "Masking: adjust parts of the picture with gradients, a brush or color and brightness ranges (M)",
                              "Spot Removal: cover dust and marks with a place that matches (B)",
                              "Presets and Snapshots: ready-made looks, and versions of your own (Shift+P)"};
    for (int i : {0, 1, 3, 2, 4}) {
        auto* b = new QToolButton(this);
        b->setText(toolText[i]);
        b->setToolTip(toolTip[i]);
        b->setCheckable(true);
        b->setAutoExclusive(true);
        b->setFixedSize(58, 40);
        b->setStyleSheet("QToolButton:checked { background: #2d5f9a; color: white; border-radius: 3px; }");
        tools->addWidget(b);
        m_modeBtns[i] = b;
        connect(b, &QToolButton::clicked, this, [this, i] { setMode(Mode(i)); });
    }
    m_modeBtns[0]->setChecked(true);
    m_modeBtns[1]->setVisible(false);
    tools->addStretch();

    auto* lay = new QHBoxLayout(this);
    lay->addLayout(left, 1);
    lay->addLayout(tools);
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
        s->setStyleSheet(QString("/*color*/QSlider::groove:horizontal { height: 4px; border-radius: 2px; "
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
                                                   {"vignetteMidpoint", 50}, {"grainSize", 25},
                                                   {"lensDistortionAmt", 100}, {"lensVignetteAmt", 100}, {"tScale", 100},
                                                   {"fringePurpleFrom", 250}, {"fringePurpleTo", 325},
                                                   {"fringeGreenFrom", 90}, {"fringeGreenTo", 170}};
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
    syncLensControls();
    syncExtras();
    if (m_angleSetter)
        m_angleSetter(m_params.value("cropAngle").toDouble());
    m_mask = std::min(m_mask, int(masks().size()) - 1);
    refreshMaskList();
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
    const QJsonObject p = effective();
    if (m_actual && CameraRaw::needsPrep(p)) {
        // Spots, straightening and noise removal need the whole picture; they are kept between renders.
        const int margin = 64;
        const QRect r = m_preview->visibleRect().adjusted(-margin, -margin, margin, margin) & m_src.rect();
        m_pendingRect = r;
        const QImage full = m_src;
        const QPoint off = m_offset;
        const QSize doc = m_docSize;
        m_watch.setFuture(QtConcurrent::run([full, p, off, doc, r] {
            return CameraRaw::develop(CameraRaw::prepare(full, p, 1.0, off, doc).copy(r), CameraRaw::afterPrep(p), 1.0, off + r.topLeft(), doc);
        }));
        return;
    }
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
    if (m_photo >= 0 && m_shownRect.isEmpty() && m_try.isEmpty())
        m_strip->item(m_photo)->setIcon(QPixmap::fromImage(m_shown.scaled(96, 68, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
    if (m_mode == EditMode && m_pointShow && m_pointShow->isChecked() && m_point >= 0 && m_point < points().size()) {
        // Show the picked colour's reach: everything else turns grey.
        const QImage in = m_shownRect.isEmpty() ? base(false) : base(true).copy(m_shownRect);
        const QImage w = CameraRaw::pointWeights(in, points().at(m_point).toObject());
        if (w.size() == m_shown.size()) {
            m_shown = m_shown.convertToFormat(QImage::Format_ARGB32);
            for (int y = 0; y < m_shown.height(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(m_shown.scanLine(y));
                const uchar* k = w.constScanLine(y);
                for (int x = 0; x < m_shown.width(); ++x) {
                    const int g = qGray(o[x]);
                    auto c = [&](int v) { return g + (v - g) * k[x] / 255; };
                    o[x] = qRgba(c(qRed(o[x])), c(qGreen(o[x])), c(qBlue(o[x])), qAlpha(o[x]));
                }
            }
        }
    } else if (m_mode == SpotMode && m_spotShow && m_spotShow->isChecked()) {
        m_shown = CameraRaw::visualizeSpots(m_shown, m_spotThreshold / 100.0);
    }
    updateOverlay();
    m_preview->update();
}

void CameraRawDialog::keyPressEvent(QKeyEvent* e)
{
    if (extraKey(e))
        return;
    if ((e->key() == Qt::Key_Backslash || e->key() == Qt::Key_P) && !e->isAutoRepeat()) {
        m_beforeBtn->setChecked(!m_beforeBtn->isChecked());
        return;
    }
    if (e->key() == Qt::Key_Z && !e->modifiers()) {
        m_zoom->setCurrentIndex(m_zoom->currentIndex() == 0 ? 1 : 0);
        return;
    }
    if (!e->modifiers() && (e->key() == Qt::Key_E || e->key() == Qt::Key_M || (e->key() == Qt::Key_C && m_cropAllowed))) {
        setMode(e->key() == Qt::Key_E ? EditMode : e->key() == Qt::Key_C ? CropMode : MaskMode);
        return;
    }
    if (m_mode == MaskMode && (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) && m_mask >= 0) {
        QJsonArray ms = masks();
        QJsonObject m = ms.at(m_mask).toObject();
        QJsonArray comps = m.value("components").toArray();
        if (m_comp >= 0 && m_comp < comps.size() && comps.size() > 1) {
            comps.removeAt(m_comp);
            m["components"] = comps;
            ms[m_mask] = m;
            m_comp = std::min(m_comp, int(comps.size()) - 1);
        } else {
            ms.removeAt(m_mask);
            m_mask = std::min(m_mask, int(ms.size()) - 1);
            m_comp = 0;
        }
        setMasks(ms);
        refreshMaskList();
        return;
    }
    if (e->key() == Qt::Key_Escape && !m_pending.isEmpty()) {
        m_pending.clear();
        m_newMaskPending = false;
        m_preview->unsetCursor();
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

// ---------------------------------------------------------------- shared helpers
std::function<void(double)> CameraRawDialog::makeSlider(QVBoxLayout* into, const QString& label, double min, double max, double def,
                                                        int decimals, const QString& gradient, std::function<void(double)> onChange)
{
    const double k = std::pow(10.0, decimals);
    auto* row = new QHBoxLayout;
    row->setSpacing(6);
    auto* s = new QSlider(Qt::Horizontal, this);
    s->setRange(int(std::lround(min * k)), int(std::lround(max * k)));
    if (!gradient.isEmpty())
        s->setStyleSheet(QString("/*color*/QSlider::groove:horizontal { height: 4px; border-radius: 2px; "
                                 "background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 %1, stop:1 %2); }"
                                 "QSlider::handle:horizontal { background: #ddd; width: 10px; margin: -5px 0; border-radius: 5px; }")
                             .arg(gradient.section(',', 0, 0).trimmed(), gradient.section(',', -1).trimmed()));
    auto* box = new QDoubleSpinBox(this);
    box->setRange(min, max);
    box->setDecimals(decimals);
    box->setSingleStep(decimals ? 1.0 / k * 5 : 1);
    box->setButtonSymbols(QAbstractSpinBox::NoButtons);
    box->setFixedWidth(52);
    box->setAlignment(Qt::AlignRight);
    auto setter = [s, box, k](double v) {
        const QSignalBlocker b1(s), b2(box);
        s->setValue(int(std::lround(v * k)));
        box->setValue(v);
    };
    auto* lab = new ResetLabel(label, [setter, onChange, def] {
        setter(def);
        onChange(def);
    }, this);
    lab->setFixedWidth(118);
    row->addWidget(lab);
    row->addWidget(s, 1);
    row->addWidget(box);
    into->addLayout(row);
    connect(s, &QSlider::valueChanged, this, [box, k, onChange](int v) {
        const QSignalBlocker b(box);
        box->setValue(v / k);
        onChange(v / k);
    });
    connect(box, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [s, k, onChange](double v) {
        const QSignalBlocker b(s);
        s->setValue(int(std::lround(v * k)));
        onChange(v);
    });
    setter(def);
    return setter;
}

void CameraRawDialog::setMode(Mode m)
{
    if (m == CropMode && !m_cropAllowed)
        m = EditMode;
    m_mode = m;
    m_modeBtns[int(m)]->setChecked(true);
    m_panels->setCurrentIndex(int(m));
    m_pending.clear();
    m_newMaskPending = false;
    if (m_straighten)
        m_straighten->setChecked(false);
    if (m == CropMode && m_actual)
        m_zoom->setCurrentIndex(0);
    m_zoom->setEnabled(m != CropMode);
    m_try = QJsonObject();
    changed();
    m_preview->unsetCursor();
    updateOverlay();
    m_preview->update();
}

void CameraRawDialog::setCropAllowed(bool on)
{
    m_cropAllowed = on;
    m_modeBtns[1]->setVisible(on);
    if (!on) {
        for (const char* k : {"cropL", "cropT", "cropR", "cropB", "cropAngle"})
            m_params.remove(k);
        if (m_mode == CropMode)
            setMode(EditMode);
    }
    m_preview->update();
}

// ---------------------------------------------------------------- preview geometry
QTransform CameraRawDialog::viewTransform() const
{
    const QSizeF ws = m_preview->size();
    const double W = m_src.width(), H = m_src.height();
    if (m_actual && m_mode != CropMode)
        return QTransform::fromTranslate(ws.width() / 2.0 - m_center.x(), ws.height() / 2.0 - m_center.y());
    const double angle = m_cropAllowed ? m_params.value("cropAngle").toDouble() : 0.0;
    QTransform rot;
    rot.translate(W / 2, H / 2);
    rot.rotate(angle);
    rot.translate(-W / 2, -H / 2);
    QRectF area;
    if (m_mode == CropMode) {
        area = rot.mapRect(QRectF(0, 0, W, H));
    } else if (m_cropAllowed) {
        const QRectF c = CameraRaw::cropRect(m_params);
        area = QRectF(c.left() * W, c.top() * H, c.width() * W, c.height() * H);
    } else {
        area = QRectF(0, 0, W, H);
    }
    const double avW = std::max(10.0, ws.width() - 16), avH = std::max(10.0, ws.height() - 16);
    double k = std::min(avW / area.width(), avH / area.height());
    k = std::min(k, 2.0 * m_smallScale);
    QTransform fit;
    fit.translate((ws.width() - area.width() * k) / 2, (ws.height() - area.height() * k) / 2);
    fit.scale(k, k);
    fit.translate(-area.left(), -area.top());
    return rot * fit;
}

QPointF CameraRawDialog::toDocFraction(QPointF w) const
{
    const QPointF img = viewTransform().inverted().map(w);
    return QPointF((img.x() + m_offset.x()) / std::max(1, m_docSize.width()), (img.y() + m_offset.y()) / std::max(1, m_docSize.height()));
}

QPointF CameraRawDialog::fromDocFraction(QPointF f) const
{
    const QPointF img(f.x() * m_docSize.width() - m_offset.x(), f.y() * m_docSize.height() - m_offset.y());
    return viewTransform().map(img);
}

namespace {
QRectF handleRect(QPointF c, double r = 5) { return QRectF(c.x() - r, c.y() - r, 2 * r, 2 * r); }

void drawPin(QPainter& p, QPointF c, bool filled)
{
    p.setPen(QPen(Qt::black, 3));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(c, 6, 6);
    p.setPen(QPen(Qt::white, 1.5));
    p.setBrush(filled ? QBrush(QColor(60, 140, 255)) : QBrush(Qt::NoBrush));
    p.drawEllipse(c, 6, 6);
}

// Eight crop handles of a rectangle: TL, T, TR, R, BR, B, BL, L.
std::array<QPointF, 8> cropHandles(const QRectF& r)
{
    return {r.topLeft(), QPointF(r.center().x(), r.top()), r.topRight(), QPointF(r.right(), r.center().y()),
            r.bottomRight(), QPointF(r.center().x(), r.bottom()), r.bottomLeft(), QPointF(r.left(), r.center().y())};
}
} // namespace

void CameraRawDialog::paintPreview(QPainter& p)
{
    p.fillRect(m_preview->rect(), QColor(30, 30, 30));
    const QTransform T = viewTransform();
    const double W = m_src.width(), H = m_src.height();
    const bool showCrop = m_cropAllowed && m_mode != CropMode && !m_actual && CameraRaw::hasCrop(m_params);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    if (showCrop) {
        QPainterPath clip;
        clip.addPolygon(T.map(CameraRaw::cropQuad(m_params, m_src.size())));
        p.setClipPath(clip);
    }
    p.setTransform(T);
    if (!m_actual || m_mode == CropMode) {
        const QImage& show = m_before || m_shown.isNull() || m_actual ? m_small : m_shown;
        p.drawImage(QRectF(0, 0, W, H), show);
        if (m_mode == MaskMode && !m_overlay.isNull() && !m_before)
            p.drawImage(QRectF(0, 0, W, H), m_overlay);
    } else {
        if (m_before) {
            const QRect vr = static_cast<CrPreview*>(m_preview)->visibleRect();
            p.drawImage(QPointF(vr.topLeft()), m_src.copy(vr));
        } else if (!m_shown.isNull()) {
            p.drawImage(QPointF(m_shownRect.topLeft()), m_shown);
            if (m_mode == MaskMode && !m_overlay.isNull())
                p.drawImage(QPointF(m_shownRect.topLeft()), m_overlay);
        }
    }
    p.resetTransform();
    p.setClipping(false);
    p.setRenderHint(QPainter::Antialiasing);

    if (m_mode == CropMode) {
        const QRectF r = T.map(CameraRaw::cropQuad(m_params, m_src.size())).boundingRect();
        QPainterPath outside;
        outside.addRect(QRectF(m_preview->rect()));
        QPainterPath in;
        in.addRect(r);
        p.fillPath(outside.subtracted(in), QColor(0, 0, 0, 150));
        p.setPen(QPen(QColor(255, 255, 255, 110), 1));
        for (int i = 1; i < 3; ++i) {
            p.drawLine(QPointF(r.left() + r.width() * i / 3, r.top()), QPointF(r.left() + r.width() * i / 3, r.bottom()));
            p.drawLine(QPointF(r.left(), r.top() + r.height() * i / 3), QPointF(r.right(), r.top() + r.height() * i / 3));
        }
        p.setPen(QPen(Qt::white, 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawRect(r);
        p.setBrush(Qt::white);
        p.setPen(QPen(Qt::black, 1));
        for (const QPointF& h : cropHandles(r))
            p.drawRect(handleRect(h, 4));
        if (m_cropDrag == 10) {
            p.setPen(QPen(QColor(255, 220, 60), 2));
            p.drawLine(m_pressPos, m_lastPos);
        }
    }

    if (m_mode == MaskMode && !m_before) {
        const QJsonObject c = currentComp();
        const QString type = c.value("type").toString();
        if (type == "linear") {
            const QPointF a = fromDocFraction(QPointF(c.value("x0").toDouble(), c.value("y0").toDouble()));
            const QPointF b = fromDocFraction(QPointF(c.value("x1").toDouble(), c.value("y1").toDouble()));
            const QPointF d = b - a;
            const double len = std::max(1e-6, std::hypot(d.x(), d.y()));
            const QPointF n(-d.y() / len * 2000, d.x() / len * 2000);
            p.setPen(QPen(QColor(255, 255, 255, 200), 1.2));
            p.drawLine(a - n, a + n);
            p.setPen(QPen(QColor(255, 255, 255, 200), 1.2, Qt::DashLine));
            p.drawLine(b - n, b + n);
            p.setPen(QPen(QColor(255, 255, 255, 120), 1));
            p.drawLine(a, b);
            drawPin(p, a, true);
            drawPin(p, b, false);
        } else if (type == "radial") {
            const QPointF ctr = fromDocFraction(QPointF(c.value("cx").toDouble(0.5), c.value("cy").toDouble(0.5)));
            const QPointF ex = fromDocFraction(QPointF(c.value("cx").toDouble(0.5) + c.value("rx").toDouble(0.25), c.value("cy").toDouble(0.5)));
            const QPointF ey = fromDocFraction(QPointF(c.value("cx").toDouble(0.5), c.value("cy").toDouble(0.5) + c.value("ry").toDouble(0.25)));
            const double rx = std::hypot(ex.x() - ctr.x(), ex.y() - ctr.y()), ry = std::hypot(ey.x() - ctr.x(), ey.y() - ctr.y());
            p.save();
            p.translate(ctr);
            p.rotate(c.value("angle").toDouble());
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(Qt::black, 3));
            p.drawEllipse(QPointF(0, 0), rx, ry);
            p.setPen(QPen(Qt::white, 1.2));
            p.drawEllipse(QPointF(0, 0), rx, ry);
            const double f = 1 - std::clamp(c.value("feather").toDouble(50) / 100.0, 0.0, 1.0);
            p.setPen(QPen(QColor(255, 255, 255, 140), 1, Qt::DashLine));
            p.drawEllipse(QPointF(0, 0), rx * f, ry * f);
            p.setBrush(Qt::white);
            p.setPen(QPen(Qt::black, 1));
            for (const QPointF& h : {QPointF(rx, 0), QPointF(-rx, 0), QPointF(0, ry), QPointF(0, -ry)})
                p.drawRect(handleRect(h, 4));
            p.restore();
            drawPin(p, ctr, true);
        } else if (type == "brush" && m_hoverIn) {
            const double size = m_brushSize / std::max(1, m_docSize.width());
            const QPointF a = fromDocFraction(toDocFraction(m_hover));
            const QPointF b = fromDocFraction(toDocFraction(m_hover) + QPointF(size / 2, 0));
            const double r = std::hypot(b.x() - a.x(), b.y() - a.y());
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(Qt::black, 2));
            p.drawEllipse(m_hover, r, r);
            p.setPen(QPen(Qt::white, 1));
            p.drawEllipse(m_hover, r, r);
            p.drawEllipse(m_hover, r * (1 - m_brushFeather / 100.0), r * (1 - m_brushFeather / 100.0));
        }
        if (!m_pending.isEmpty()) {
            p.setPen(Qt::white);
            p.fillRect(QRect(10, 10, 300, 22), QColor(0, 0, 0, 160));
            p.drawText(QRect(10, 10, 300, 22), Qt::AlignCenter,
                       m_pending == "linear" ? "Drag on the picture to place the gradient" : "Drag on the picture to draw the ellipse");
        }
    }

    paintExtras(p);
    if (m_before) {
        p.setPen(Qt::white);
        p.fillRect(QRect(10, 10, 70, 22), QColor(0, 0, 0, 150));
        p.drawText(QRect(10, 10, 70, 22), Qt::AlignCenter, "Before");
    }
}

// ---------------------------------------------------------------- mouse
void CameraRawDialog::previewPress(QMouseEvent* e)
{
    const QPointF pos = e->position();
    m_pressPos = m_lastPos = pos;
    if (e->button() != Qt::LeftButton)
        return;
    if (extraPress(e))
        return;
    if (m_mode == EditMode || m_mode == PresetMode) {
        if (m_actual)
            m_preview->setCursor(Qt::ClosedHandCursor);
        return;
    }
    if (m_mode == CropMode) {
        const QTransform T = viewTransform();
        const QRectF r = T.map(CameraRaw::cropQuad(m_params, m_src.size())).boundingRect();
        m_cropStart = CameraRaw::cropRect(m_params);
        m_angleStart = m_params.value("cropAngle").toDouble();
        m_cropDrag = -1;
        if (m_straighten->isChecked()) {
            m_cropDrag = 10;
            return;
        }
        const auto hs = cropHandles(r);
        for (int i = 0; i < 8; ++i)
            if (handleRect(hs[size_t(i)], 8).contains(pos)) {
                m_cropDrag = i;
                return;
            }
        m_cropDrag = r.contains(pos) ? 8 : 9;
        return;
    }
    // Masking
    const QPointF f = toDocFraction(pos);
    if (!m_pending.isEmpty()) {
        QJsonObject c{{"type", m_pending}};
        if (m_pending == "linear") {
            c["x0"] = f.x();
            c["y0"] = f.y();
            c["x1"] = f.x();
            c["y1"] = f.y() + 0.001;
            m_maskDrag = 1;
        } else {
            c["cx"] = f.x();
            c["cy"] = f.y();
            c["rx"] = 0.002;
            c["ry"] = 0.002;
            c["feather"] = 50;
            c["angle"] = 0;
            m_maskDrag = 8;
        }
        QJsonArray ms = masks();
        if (m_newMaskPending || m_mask < 0) {
            c["op"] = "add";
            ms.append(QJsonObject{{"name", QString("Mask %1").arg(ms.size() + 1)}, {"amount", 100},
                                  {"components", QJsonArray{c}}, {"adj", QJsonObject{}}});
            m_mask = int(ms.size()) - 1;
            m_comp = 0;
        } else {
            c["op"] = m_pendingOp.isEmpty() ? "add" : m_pendingOp;
            QJsonObject m = ms.at(m_mask).toObject();
            QJsonArray comps = m.value("components").toArray();
            comps.append(c);
            m["components"] = comps;
            ms[m_mask] = m;
            m_comp = int(comps.size()) - 1;
        }
        m_pending.clear();
        m_newMaskPending = false;
        m_preview->unsetCursor();
        m_params["masks"] = ms;
        m_dragStartComp = c;
        refreshMaskList();
        return;
    }
    const QJsonObject c = currentComp();
    const QString type = c.value("type").toString();
    m_dragStartComp = c;
    m_maskDrag = -1;
    if (type == "linear") {
        const QPointF a = fromDocFraction(QPointF(c.value("x0").toDouble(), c.value("y0").toDouble()));
        const QPointF b = fromDocFraction(QPointF(c.value("x1").toDouble(), c.value("y1").toDouble()));
        if (handleRect(a, 9).contains(pos))
            m_maskDrag = 0;
        else if (handleRect(b, 9).contains(pos))
            m_maskDrag = 1;
        else
            m_maskDrag = 2;
    } else if (type == "radial") {
        const QPointF ctr = fromDocFraction(QPointF(c.value("cx").toDouble(), c.value("cy").toDouble()));
        const QPointF ex = fromDocFraction(QPointF(c.value("cx").toDouble() + c.value("rx").toDouble(), c.value("cy").toDouble()));
        const QPointF ey = fromDocFraction(QPointF(c.value("cx").toDouble(), c.value("cy").toDouble() + c.value("ry").toDouble()));
        const double rx = std::hypot(ex.x() - ctr.x(), ex.y() - ctr.y()), ry = std::hypot(ey.x() - ctr.x(), ey.y() - ctr.y());
        QTransform rt;
        rt.translate(ctr.x(), ctr.y());
        rt.rotate(c.value("angle").toDouble());
        const QPointF hs[4] = {rt.map(QPointF(rx, 0)), rt.map(QPointF(-rx, 0)), rt.map(QPointF(0, ry)), rt.map(QPointF(0, -ry))};
        for (int i = 0; i < 4; ++i)
            if (handleRect(hs[i], 9).contains(pos))
                m_maskDrag = 3 + i;
        if (m_maskDrag < 0)
            m_maskDrag = 0;
    } else if (type == "brush") {
        QJsonObject cc = c;
        QJsonArray strokes = cc.value("strokes").toArray();
        strokes.append(QJsonObject{{"size", m_brushSize / std::max(1, m_docSize.width())}, {"feather", m_brushFeather}, {"flow", m_brushFlow},
                                   {"erase", m_brushErase->isChecked() || (e->modifiers() & Qt::AltModifier)},
                                   {"pts", QJsonArray{f.x(), f.y()}}});
        cc["strokes"] = strokes;
        setCurrentComp(cc);
        m_maskDrag = 7;
    } else if (type == "color") {
        // Sample the picture as it came in (the colour range looks at those colours).
        const QPointF img = viewTransform().inverted().map(pos);
        if (!m_src.rect().contains(img.toPoint()))
            return;
        const QColor col = pickColor(pos);
        QJsonObject cc = c;
        QJsonArray samples = (e->modifiers() & Qt::ShiftModifier) ? cc.value("samples").toArray() : QJsonArray();
        samples.append(QJsonArray{col.redF(), col.greenF(), col.blueF()});
        cc["samples"] = samples;
        setCurrentComp(cc);
    }
}

void CameraRawDialog::previewMove(QMouseEvent* e)
{
    const QPointF pos = e->position();
    m_hover = pos;
    m_hoverIn = true;
    if (extraMove(e))
        return;
    if (!(e->buttons() & Qt::LeftButton)) {
        if (m_mode == MaskMode) {
            const QString t = currentComp().value("type").toString();
            m_preview->setCursor(!m_pending.isEmpty() || t == "color" ? Qt::CrossCursor : t == "brush" ? Qt::BlankCursor : Qt::ArrowCursor);
            m_preview->update();
        } else if (m_mode == CropMode) {
            const QRectF r = viewTransform().map(CameraRaw::cropQuad(m_params, m_src.size())).boundingRect();
            Qt::CursorShape cur = m_straighten->isChecked() ? Qt::CrossCursor : r.contains(pos) ? Qt::SizeAllCursor : Qt::PointingHandCursor;
            const auto hs = cropHandles(r);
            const Qt::CursorShape hc[8] = {Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor, Qt::SizeHorCursor,
                                           Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor, Qt::SizeHorCursor};
            for (int i = 0; i < 8 && !m_straighten->isChecked(); ++i)
                if (handleRect(hs[size_t(i)], 8).contains(pos))
                    cur = hc[i];
            m_preview->setCursor(cur);
        }
        return;
    }
    if (m_mode == EditMode || m_mode == PresetMode) {
        if (!m_actual)
            return;
        m_center -= pos - m_lastPos;
        m_center.setX(std::clamp(m_center.x(), 0.0, double(m_src.width())));
        m_center.setY(std::clamp(m_center.y(), 0.0, double(m_src.height())));
        m_lastPos = pos;
        m_preview->update();
        return;
    }
    if (m_mode == CropMode) {
        m_lastPos = pos;
        const double W = m_src.width(), H = m_src.height();
        if (m_cropDrag == 10) {
            m_preview->update();
            return;
        }
        if (m_cropDrag == 9) {
            const QRectF r = viewTransform().map(CameraRaw::cropQuad(m_params, m_src.size())).boundingRect();
            const QPointF c = r.center();
            const double a0 = std::atan2(m_pressPos.y() - c.y(), m_pressPos.x() - c.x());
            const double a1 = std::atan2(pos.y() - c.y(), pos.x() - c.x());
            // The picture turns under a fixed crop box, so it follows the pointer the other way round.
            double da = (a1 - a0) * 180.0 / 3.14159265358979323846;
            if (da > 180) da -= 360;
            if (da < -180) da += 360;
            setAngle(m_angleStart - da);
            return;
        }
        // Handles and moving work in the straightened picture's fractions.
        const double angle = m_params.value("cropAngle").toDouble();
        QTransform rot;
        rot.translate(W / 2, H / 2);
        rot.rotate(angle);
        rot.translate(-W / 2, -H / 2);
        const QTransform F = rot.inverted() * viewTransform();
        const QTransform Fi = F.inverted();
        const QPointF p0 = Fi.map(m_pressPos), p1 = Fi.map(pos);
        const double dx = (p1.x() - p0.x()) / W, dy = (p1.y() - p0.y()) / H;
        QRectF r = m_cropStart;
        if (m_cropDrag == 8) {
            r.translate(dx, dy);
            if (m_constrain->isChecked() || angle == 0) {
                // Slide only as far as the picture allows.
                auto fits = [&](double t) {
                    const QRectF q = m_cropStart.translated(dx * t, dy * t);
                    const QRectF f = CameraRaw::fitCrop(q, angle, m_src.size());
                    return std::fabs(f.width() - q.width()) < 1e-6 && q.left() >= -1e-6 && q.top() >= -1e-6 && q.right() <= 1 + 1e-6 && q.bottom() <= 1 + 1e-6;
                };
                double ok = 0;
                if (fits(1)) {
                    ok = 1;
                } else {
                    double lo = 0, hi = 1;
                    for (int i = 0; i < 30; ++i) {
                        const double m = (lo + hi) / 2;
                        (fits(m) ? lo : hi) = m;
                    }
                    ok = lo;
                }
                r = m_cropStart.translated(dx * ok, dy * ok);
            }
            setCrop(r, false);
            return;
        }
        const int h = m_cropDrag;
        const bool left = h == 0 || h == 6 || h == 7, right = h == 2 || h == 3 || h == 4;
        const bool top = h == 0 || h == 1 || h == 2, bottom = h == 4 || h == 5 || h == 6;
        double l = r.left(), t = r.top(), rr = r.right(), b = r.bottom();
        if (left) l += dx;
        if (right) rr += dx;
        if (top) t += dy;
        if (bottom) b += dy;
        const double minF = 0.02;
        if (rr - l < minF) { if (left) l = rr - minF; else rr = l + minF; }
        if (b - t < minF) { if (top) t = b - minF; else b = t + minF; }
        const double asp = cropAspect();
        if (asp > 0) {
            // Keep the shape: the edge being dragged sets the size, the other side follows.
            double wpx = (rr - l) * W, hpx = (b - t) * H;
            if ((left || right) && !(top || bottom)) {
                hpx = wpx / asp;
                const double cy = (t + b) / 2;
                t = cy - hpx / H / 2;
                b = cy + hpx / H / 2;
            } else if ((top || bottom) && !(left || right)) {
                wpx = hpx * asp;
                const double cx = (l + rr) / 2;
                l = cx - wpx / W / 2;
                rr = cx + wpx / W / 2;
            } else {
                hpx = wpx / asp;
                if (top) t = b - hpx / H; else b = t + hpx / H;
            }
        }
        if (angle == 0 || m_constrain->isChecked()) {
            l = std::max(0.0, l);
            t = std::max(0.0, t);
            rr = std::min(1.0, rr);
            b = std::min(1.0, b);
            if (asp > 0) {
                // Clipping at the edge must not change the shape.
                const double wpx = (rr - l) * W, hpx = (b - t) * H;
                if (wpx / hpx > asp) {
                    const double nw = hpx * asp / W;
                    if (left) l = rr - nw; else rr = l + nw;
                } else {
                    const double nh = wpx / asp / H;
                    if (top) t = b - nh; else b = t + nh;
                }
            }
        }
        setCrop(QRectF(QPointF(l, t), QPointF(rr, b)), true);
        return;
    }
    // Masking
    if (m_maskDrag < 0)
        return;
    const QPointF f = toDocFraction(pos);
    const QPointF f0 = toDocFraction(m_pressPos);
    QJsonObject c = m_dragStartComp;
    const QString type = c.value("type").toString();
    if (type == "linear") {
        if (m_maskDrag == 0) {
            c["x0"] = f.x();
            c["y0"] = f.y();
        } else if (m_maskDrag == 1) {
            c["x1"] = f.x();
            c["y1"] = f.y();
        } else {
            for (const char* k : {"x0", "x1"})
                c[k] = m_dragStartComp.value(k).toDouble() + f.x() - f0.x();
            for (const char* k : {"y0", "y1"})
                c[k] = m_dragStartComp.value(k).toDouble() + f.y() - f0.y();
        }
        setCurrentComp(c);
    } else if (type == "radial") {
        const double cx = c.value("cx").toDouble(), cy = c.value("cy").toDouble();
        const double dw = std::max(1, m_docSize.width()), dh = std::max(1, m_docSize.height());
        if (m_maskDrag == 0) {
            c["cx"] = cx + f.x() - f0.x();
            c["cy"] = cy + f.y() - f0.y();
        } else if (m_maskDrag == 8) {
            // Drawing a new ellipse: the drag gives the corner of its box; Shift makes a circle.
            double rx = std::fabs(f.x() - cx), ry = std::fabs(f.y() - cy);
            if (e->modifiers() & Qt::ShiftModifier) {
                const double rpx = std::max(rx * dw, ry * dh);
                rx = rpx / dw;
                ry = rpx / dh;
            }
            c["rx"] = std::max(0.002, rx);
            c["ry"] = std::max(0.002, ry);
        } else {
            // Edge handles: distance along the ellipse's own axis.
            const double a = c.value("angle").toDouble() * 3.14159265358979323846 / 180.0;
            const double px = (f.x() - cx) * dw, py = (f.y() - cy) * dh;
            const double u = px * std::cos(a) + py * std::sin(a), v = -px * std::sin(a) + py * std::cos(a);
            if (m_maskDrag <= 4)
                c["rx"] = std::max(0.002, std::fabs(u) / dw);
            else
                c["ry"] = std::max(0.002, std::fabs(v) / dh);
        }
        setCurrentComp(c);
    } else if (type == "brush" && m_maskDrag == 7) {
        QJsonObject cc = currentComp();
        QJsonArray strokes = cc.value("strokes").toArray();
        if (strokes.isEmpty())
            return;
        QJsonObject st = strokes.last().toObject();
        QJsonArray pts = st.value("pts").toArray();
        pts.append(f.x());
        pts.append(f.y());
        st["pts"] = pts;
        strokes[strokes.size() - 1] = st;
        cc["strokes"] = strokes;
        setCurrentComp(cc);
    }
    m_lastPos = pos;
}

void CameraRawDialog::previewRelease(QMouseEvent* e)
{
    if (extraRelease(e))
        return;
    if (m_mode == EditMode || m_mode == PresetMode) {
        m_preview->unsetCursor();
        if (m_actual)
            changed();
        return;
    }
    if (m_mode == CropMode && m_cropDrag == 10) {
        const QPointF d = m_lastPos - m_pressPos;
        if (std::hypot(d.x(), d.y()) > 8) {
            double a = std::atan2(d.y(), d.x()) * 180.0 / 3.14159265358979323846;
            // A mostly upright line straightens to vertical.
            while (a > 90) a -= 180;
            while (a < -90) a += 180;
            if (a > 45) a -= 90;
            if (a < -45) a += 90;
            setAngle(m_params.value("cropAngle").toDouble() - a);
        }
        m_straighten->setChecked(false);
    }
    m_cropDrag = -1;
    m_maskDrag = -1;
    m_preview->update();
}

// ---------------------------------------------------------------- Optics: lens profiles
void CameraRawDialog::buildLensControls(QVBoxLayout* l)
{
    m_lensOn = new QCheckBox("Use Profile Corrections", this);
    m_lensOn->setToolTip("Correct distortion and vignetting with the measured profile of the lens");
    m_caOn = new QCheckBox("Remove Chromatic Aberration", this);
    m_caOn->setToolTip("Remove the colored fringes at the edges of the picture (from the lens profile)");
    l->addWidget(m_lensOn);
    l->addWidget(m_caOn);
    auto* grid = new QHBoxLayout;
    grid->addWidget(new QLabel("Make", this));
    m_lensMake = new QComboBox(this);
    m_lensMake->addItem("(none)");
    m_lensMake->addItems(LensProfiles::makers());
    grid->addWidget(m_lensMake, 1);
    l->addLayout(grid);
    auto* mrow = new QHBoxLayout;
    mrow->addWidget(new QLabel("Model", this));
    m_lensModel = new QComboBox(this);
    m_lensModel->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_lensModel->setMinimumContentsLength(18);
    mrow->addWidget(m_lensModel, 1);
    l->addLayout(mrow);
    auto* shot = new QHBoxLayout;
    shot->addWidget(new QLabel("Focal length", this));
    m_lensFocal = new QDoubleSpinBox(this);
    m_lensFocal->setRange(0, 2000);
    m_lensFocal->setDecimals(1);
    m_lensFocal->setSuffix(" mm");
    m_lensFocal->setSpecialValueText("unknown");
    shot->addWidget(m_lensFocal);
    shot->addWidget(new QLabel("f/", this));
    m_lensAperture = new QDoubleSpinBox(this);
    m_lensAperture->setRange(0, 64);
    m_lensAperture->setDecimals(1);
    m_lensAperture->setSpecialValueText("?");
    shot->addWidget(m_lensAperture);
    l->addLayout(shot);
    m_lensStatus = new QLabel(this);
    m_lensStatus->setWordWrap(true);
    m_lensStatus->setStyleSheet("color: #9a9a9a;");
    l->addWidget(m_lensStatus);
    slider(l, "lensDistortionAmt", "Distortion", 0, 200, 100);
    slider(l, "lensVignetteAmt", "Vignetting", 0, 200, 100);

    connect(m_lensOn, &QCheckBox::toggled, this, [this](bool on) {
        if (m_loading)
            return;
        m_params["lensProfile"] = on ? 1 : 0;
        changed();
    });
    connect(m_caOn, &QCheckBox::toggled, this, [this](bool on) {
        if (m_loading)
            return;
        m_params["removeCA"] = on ? 1 : 0;
        changed();
    });
    connect(m_lensMake, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        if (m_loading)
            return;
        fillLensModels();
        m_params["lensModel"] = m_lensModel->currentData().toString();
        syncLensControls();
        changed();
    });
    connect(m_lensModel, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        if (m_loading)
            return;
        m_params["lensModel"] = m_lensModel->currentData().toString();
        syncLensControls();
        changed();
    });
    connect(m_lensFocal, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double v) {
        if (m_loading)
            return;
        m_params["lensFocal"] = v;
        changed();
    });
    connect(m_lensAperture, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double v) {
        if (m_loading)
            return;
        m_params["lensAperture"] = v;
        changed();
    });
}

void CameraRawDialog::fillLensModels()
{
    const QSignalBlocker b(m_lensModel);
    m_lensModel->clear();
    const QString make = m_lensMake->currentIndex() > 0 ? m_lensMake->currentText() : QString();
    if (make.isEmpty())
        return;
    for (const auto& lens : LensProfiles::lenses())
        if (lens.maker.compare(make, Qt::CaseInsensitive) == 0)
            m_lensModel->addItem(lens.model, lens.model);
}

void CameraRawDialog::syncLensControls()
{
    if (!m_lensOn)
        return;
    const bool wasLoading = m_loading;
    m_loading = true;
    m_lensOn->setChecked(m_params.value("lensProfile").toDouble() != 0);
    m_caOn->setChecked(m_params.value("removeCA").toDouble() != 0);
    const QString model = m_params.value("lensModel").toString();
    const int li = LensProfiles::lensIndex(model);
    if (li >= 0) {
        const auto& lens = LensProfiles::lenses()[size_t(li)];
        const int mi = m_lensMake->findText(lens.maker, Qt::MatchFixedString);
        if (mi != m_lensMake->currentIndex() || m_lensModel->count() == 0) {
            m_lensMake->setCurrentIndex(std::max(0, mi));
            fillLensModels();
        }
        m_lensModel->setCurrentIndex(m_lensModel->findData(model));
    } else {
        m_lensMake->setCurrentIndex(0);
        fillLensModels();
    }
    m_lensFocal->setValue(m_params.value("lensFocal").toDouble());
    m_lensAperture->setValue(m_params.value("lensAperture").toDouble());
    QString status;
    if (li < 0)
        status = m_shot.lens.isEmpty() ? "Pick the lens: the picture doesn't say which lens took it."
                                       : QString("No profile found for \"%1\". Pick the lens by hand.").arg(m_shot.lens);
    else
        status = QString("Profile: %1%2").arg(LensProfiles::lenses()[size_t(li)].model,
                                              m_params.value("lensAuto").toBool() ? " (found automatically)" : "");
    m_lensStatus->setText(status);
    m_loading = wasLoading;
}

void CameraRawDialog::setShot(const LensProfiles::Shot& shot)
{
    m_shot = shot;
    if (shot.known() && !m_params.contains("lensModel")) {
        const int li = LensProfiles::findLens(shot);
        if (li >= 0) {
            m_params["lensModel"] = LensProfiles::lenses()[size_t(li)].model;
            m_params["lensAuto"] = true;
        }
    }
    if (!m_params.contains("lensFocal") && shot.focal > 0)
        m_params["lensFocal"] = shot.focal;
    if (!m_params.contains("lensAperture") && shot.aperture > 0)
        m_params["lensAperture"] = shot.aperture;
    if (!m_params.contains("lensDistance") && shot.distance > 0)
        m_params["lensDistance"] = shot.distance;
    if (!m_params.contains("lensCrop")) {
        double crop = shot.focal35 > 0 && shot.focal > 0 ? shot.focal35 / shot.focal : LensProfiles::cameraCrop(shot.make, shot.model);
        if (crop > 0)
            m_params["lensCrop"] = crop;
    }
    syncLensControls();
}

// ---------------------------------------------------------------- Crop & Rotate
QWidget* CameraRawDialog::buildCropPanel()
{
    auto* w = new QWidget(this);
    auto* l = new QVBoxLayout(w);
    l->setContentsMargins(6, 4, 10, 4);
    auto* title = new QLabel("<b>Crop &amp; Rotate</b>", w);
    l->addWidget(title);
    auto* arow = new QHBoxLayout;
    arow->addWidget(new QLabel("Aspect", w));
    m_aspect = new QComboBox(w);
    m_aspect->addItem("Custom", 0.0);
    m_aspect->addItem("Original", -1.0);
    m_aspect->addItem("1 : 1", 1.0);
    m_aspect->addItem("4 : 5 (8 : 10)", 5.0 / 4.0);
    m_aspect->addItem("5 : 7", 7.0 / 5.0);
    m_aspect->addItem("2 : 3 (4 : 6)", 1.5);
    m_aspect->addItem("3 : 4", 4.0 / 3.0);
    m_aspect->addItem("9 : 16", 16.0 / 9.0);
    m_aspect->addItem("10 : 16", 1.6);
    arow->addWidget(m_aspect, 1);
    auto* flip = new QToolButton(w);
    flip->setText("⟲");
    flip->setToolTip("Turn the crop box between landscape and portrait");
    arow->addWidget(flip);
    l->addLayout(arow);
    connect(m_aspect, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        const double asp = cropAspect();
        if (asp <= 0)
            return;
        // Largest box of that shape inside the current one.
        const QRectF r = CameraRaw::cropRect(m_params);
        const double W = m_src.width(), H = m_src.height();
        double wpx = r.width() * W, hpx = r.height() * H;
        if (wpx / hpx > asp)
            wpx = hpx * asp;
        else
            hpx = wpx / asp;
        setCrop(QRectF(r.center().x() - wpx / W / 2, r.center().y() - hpx / H / 2, wpx / W, hpx / H), true);
    });
    connect(flip, &QToolButton::clicked, this, [this] {
        const QRectF r = CameraRaw::cropRect(m_params);
        const double W = m_src.width(), H = m_src.height();
        const double wpx = r.height() * H, hpx = r.width() * W;
        double k = std::min({1.0, W / wpx, H / hpx});
        setCrop(QRectF(r.center().x() - wpx * k / W / 2, r.center().y() - hpx * k / H / 2, wpx * k / W, hpx * k / H), true);
    });
    m_angleSetter = makeSlider(l, "Angle", -45, 45, 0, 1, "#888, #888", [this](double v) { setAngle(v); });
    auto* brow = new QHBoxLayout;
    m_straighten = new QToolButton(w);
    m_straighten->setText("Straighten Tool");
    m_straighten->setCheckable(true);
    m_straighten->setToolTip("Drag along something that should be level (or upright) in the picture");
    brow->addWidget(m_straighten);
    auto* level = new QPushButton("Auto", w);
    level->setToolTip("Straighten by the strongest near-level lines in the picture");
    brow->addWidget(level);
    brow->addStretch();
    l->addLayout(brow);
    connect(m_straighten, &QToolButton::toggled, this, [this](bool) { m_preview->update(); });
    connect(level, &QPushButton::clicked, this, [this] {
        // Auto straighten: histogram of edge directions near 0 and 90 degrees on the preview.
        const QImage g = m_small.convertToFormat(QImage::Format_Grayscale8);
        std::vector<double> bins(181, 0.0); // -9..9 degrees in 0.1 steps
        for (int y = 1; y < g.height() - 1; ++y) {
            const uchar* a = g.constScanLine(y - 1);
            const uchar* b = g.constScanLine(y);
            const uchar* c = g.constScanLine(y + 1);
            for (int x = 1; x < g.width() - 1; ++x) {
                const double gx = (a[x + 1] + 2 * b[x + 1] + c[x + 1]) - (a[x - 1] + 2 * b[x - 1] + c[x - 1]);
                const double gy = (c[x - 1] + 2 * c[x] + c[x + 1]) - (a[x - 1] + 2 * a[x] + a[x + 1]);
                const double mag = std::hypot(gx, gy);
                if (mag < 60)
                    continue;
                // Direction of the edge line (perpendicular to the gradient), folded to -45..45.
                double ang = std::atan2(gy, gx) * 180.0 / 3.14159265358979323846 + 90;
                while (ang > 45) ang -= 90;
                while (ang < -45) ang += 90;
                if (std::fabs(ang) <= 9)
                    bins[size_t(std::lround((ang + 9) * 10))] += mag;
            }
        }
        // Smooth and take the peak (ignore exactly-level edges from the frame itself).
        int best = 90;
        double bestV = -1;
        for (int i = 2; i + 2 < int(bins.size()); ++i) {
            const double v = bins[size_t(i - 2)] + 2 * bins[size_t(i - 1)] + 3 * bins[size_t(i)] + 2 * bins[size_t(i + 1)] + bins[size_t(i + 2)];
            if (v > bestV) {
                bestV = v;
                best = i;
            }
        }
        const double a = (best - 90) / 10.0;
        setAngle(-a);
    });
    m_constrain = new QCheckBox("Constrain to Image", w);
    m_constrain->setChecked(true);
    m_constrain->setToolTip("Keep the crop inside the picture when it is straightened (no empty corners)");
    l->addWidget(m_constrain);
    connect(m_constrain, &QCheckBox::toggled, this, [this](bool on) {
        if (on)
            setCrop(CameraRaw::cropRect(m_params), true);
    });
    auto* reset = new QPushButton("Reset Crop", w);
    l->addWidget(reset);
    connect(reset, &QPushButton::clicked, this, [this] {
        for (const char* k : {"cropL", "cropT", "cropR", "cropB", "cropAngle"})
            m_params.remove(k);
        m_angleSetter(0);
        m_aspect->setCurrentIndex(0);
        m_preview->update();
    });
    auto* hint = new QLabel("Drag the corners or edges to crop, inside the box to move it and outside it to rotate. "
                            "The crop is made when you click Open.", w);
    hint->setWordWrap(true);
    hint->setStyleSheet("color: #9a9a9a;");
    l->addWidget(hint);
    l->addStretch();
    return w;
}

double CameraRawDialog::cropAspect() const
{
    if (!m_aspect)
        return 0;
    double a = m_aspect->currentData().toDouble();
    if (a == 0)
        return 0;
    const double W = m_src.width(), H = m_src.height();
    if (a < 0)
        a = std::max(W, H) / std::max(1.0, std::min(W, H));
    // Follow the box's current orientation.
    const QRectF r = CameraRaw::cropRect(m_params);
    const bool portrait = r.height() * H > r.width() * W;
    return portrait ? 1.0 / a : a;
}

void CameraRawDialog::setCrop(QRectF r, bool fit)
{
    const double angle = m_params.value("cropAngle").toDouble();
    r = r.normalized();
    if (fit && (m_constrain->isChecked() || angle == 0)) {
        r = r & QRectF(0, 0, 1, 1);
        r = CameraRaw::fitCrop(r, angle, m_src.size());
    }
    if (r.width() < 0.005 || r.height() < 0.005)
        return;
    m_params["cropL"] = r.left();
    m_params["cropT"] = r.top();
    m_params["cropR"] = r.right();
    m_params["cropB"] = r.bottom();
    m_preview->update();
}

void CameraRawDialog::setAngle(double a)
{
    a = std::clamp(a, -45.0, 45.0);
    m_params["cropAngle"] = a;
    if (m_angleSetter)
        m_angleSetter(a);
    if (m_constrain->isChecked()) {
        // Shrink the box about its centre until it fits the turned picture again; when the angle
        // goes back toward zero it can't grow by itself, like the reference app.
        setCrop(CameraRaw::cropRect(m_params), true);
    }
    m_preview->update();
}

// ---------------------------------------------------------------- Masking
QWidget* CameraRawDialog::buildMaskPanel()
{
    auto* panel = new QWidget;
    auto* l = new QVBoxLayout(panel);
    l->setContentsMargins(6, 4, 10, 4);
    l->setSpacing(3);
    auto* title = new QLabel("<b>Masks</b>", panel);
    l->addWidget(title);

    const QStringList typeNames{"Subject", "Sky", "Background", "Linear Gradient", "Radial Gradient", "Brush", "Luminance Range", "Color Range", "Depth Range"};
    const QStringList types{"subject", "sky", "background", "linear", "radial", "brush", "luminance", "color", "depth"};
    auto* create = new QToolButton(panel);
    create->setText("Create New Mask");
    create->setPopupMode(QToolButton::InstantPopup);
    auto* createMenu = new QMenu(create);
    for (int i = 0; i < types.size(); ++i) {
        const QString t = types[i];
        createMenu->addAction(typeNames[i], this, [this, t] { addMask(t); });
    }
    create->setMenu(createMenu);
    l->addWidget(create);

    m_maskList = new QListWidget(panel);
    m_maskList->setFixedHeight(90);
    l->addWidget(m_maskList);
    connect(m_maskList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (m_loading)
            return;
        m_mask = row;
        m_comp = 0;
        refreshMaskList();
    });
    connect(m_maskList, &QListWidget::itemChanged, this, [this](QListWidgetItem* it) {
        if (m_loading)
            return;
        const int row = m_maskList->row(it);
        QJsonArray ms = masks();
        if (row < 0 || row >= ms.size())
            return;
        QJsonObject m = ms.at(row).toObject();
        m["name"] = it->text();
        m["hidden"] = it->checkState() != Qt::Checked;
        ms[row] = m;
        setMasks(ms);
    });

    auto* opRow = new QHBoxLayout;
    const char* ops[3] = {"add", "subtract", "intersect"};
    const char* opText[3] = {"Add", "Subtract", "Intersect"};
    for (int k = 0; k < 3; ++k) {
        auto* b = new QToolButton(panel);
        b->setText(opText[k]);
        b->setPopupMode(QToolButton::InstantPopup);
        b->setToolTip(QString("%1 another part to the selected mask").arg(opText[k]));
        auto* menu = new QMenu(b);
        const QString op = ops[k];
        for (int i = 0; i < types.size(); ++i) {
            const QString t = types[i];
            menu->addAction(typeNames[i], this, [this, t, op] { addComponent(t, op); });
        }
        b->setMenu(menu);
        opRow->addWidget(b);
    }
    auto* del = new QToolButton(panel);
    del->setText("Delete");
    del->setPopupMode(QToolButton::InstantPopup);
    auto* delMenu = new QMenu(del);
    delMenu->addAction("Delete Part", this, [this] {
        QJsonArray ms = masks();
        if (m_mask < 0 || m_mask >= ms.size())
            return;
        QJsonObject m = ms.at(m_mask).toObject();
        QJsonArray comps = m.value("components").toArray();
        if (comps.size() <= 1) {
            ms.removeAt(m_mask);
            m_mask = std::min(m_mask, int(ms.size()) - 1);
        } else if (m_comp >= 0 && m_comp < comps.size()) {
            comps.removeAt(m_comp);
            m["components"] = comps;
            ms[m_mask] = m;
            m_comp = std::min(m_comp, int(comps.size()) - 1);
        }
        setMasks(ms);
        refreshMaskList();
    });
    delMenu->addAction("Delete Mask", this, [this] {
        QJsonArray ms = masks();
        if (m_mask < 0 || m_mask >= ms.size())
            return;
        ms.removeAt(m_mask);
        m_mask = std::min(m_mask, int(ms.size()) - 1);
        m_comp = 0;
        setMasks(ms);
        refreshMaskList();
    });
    delMenu->addAction("Delete All Masks", this, [this] {
        m_mask = -1;
        setMasks(QJsonArray());
        refreshMaskList();
    });
    del->setMenu(delMenu);
    opRow->addWidget(del);
    l->addLayout(opRow);

    m_compList = new QListWidget(panel);
    m_compList->setFixedHeight(70);
    l->addWidget(m_compList);
    connect(m_compList, &QListWidget::currentRowChanged, this, [this](int row) {
        if (m_loading)
            return;
        m_comp = row;
        refreshMaskControls();
        m_preview->update();
    });
    auto* flags = new QHBoxLayout;
    m_invert = new QCheckBox("Invert", panel);
    m_invert->setToolTip("Turn the selected part inside out");
    m_overlayOn = new QCheckBox("Show Overlay", panel);
    m_overlayOn->setChecked(true);
    flags->addWidget(m_invert);
    flags->addWidget(m_overlayOn);
    flags->addStretch();
    l->addLayout(flags);
    connect(m_invert, &QCheckBox::toggled, this, [this](bool on) {
        if (m_loading)
            return;
        QJsonObject c = currentComp();
        if (c.isEmpty())
            return;
        c["invert"] = on;
        setCurrentComp(c);
    });
    connect(m_overlayOn, &QCheckBox::toggled, this, [this](bool) {
        updateOverlay();
        m_preview->update();
    });

    // Settings of the selected part, one page per kind.
    m_compSettings = new QStackedWidget(panel);
    auto page = [this](const QString& hint) {
        auto* w = new QWidget;
        auto* pl = new QVBoxLayout(w);
        pl->setContentsMargins(0, 2, 0, 2);
        pl->setSpacing(1);
        if (!hint.isEmpty()) {
            auto* h = new QLabel(hint, w);
            h->setWordWrap(true);
            h->setStyleSheet("color: #9a9a9a;");
            pl->addWidget(h);
        }
        m_compSettings->addWidget(w);
        return pl;
    };
    page({});                                                                        // 0 nothing
    page("Drag the solid pin (full effect) or the hollow one (no effect), or the line between them to move it.");  // 1 linear
    {
        QVBoxLayout* pl = page("Drag the middle to move, the squares to resize. Shift while drawing makes a circle.");  // 2 radial
        m_maskSetters["comp:feather"] = makeSlider(pl, "Feather", 0, 100, 50, 0, {}, [this](double v) {
            QJsonObject c = currentComp();
            c["feather"] = v;
            setCurrentComp(c);
        });
        m_maskSetters["comp:angle"] = makeSlider(pl, "Angle", -90, 90, 0, 0, {}, [this](double v) {
            QJsonObject c = currentComp();
            c["angle"] = v;
            setCurrentComp(c);
        });
    }
    {
        QVBoxLayout* pl = page("Paint on the picture. Hold Alt to erase.");  // 3 brush
        makeSlider(pl, "Size", 1, 1500, m_brushSize, 0, {}, [this](double v) { m_brushSize = v; m_preview->update(); });
        makeSlider(pl, "Feather", 0, 100, m_brushFeather, 0, {}, [this](double v) { m_brushFeather = v; m_preview->update(); });
        makeSlider(pl, "Flow", 1, 100, m_brushFlow, 0, {}, [this](double v) { m_brushFlow = v; });
        m_brushErase = new QCheckBox("Erase", this);
        pl->addWidget(m_brushErase);
    }
    {
        QVBoxLayout* pl = page("Picks the parts of the picture in a brightness range.");  // 4 luminance
        m_maskSetters["comp:lo"] = makeSlider(pl, "Range from", 0, 100, 50, 0, "#000, #fff", [this](double v) {
            QJsonObject c = currentComp();
            c["lo"] = v;
            setCurrentComp(c);
        });
        m_maskSetters["comp:hi"] = makeSlider(pl, "Range to", 0, 100, 100, 0, "#000, #fff", [this](double v) {
            QJsonObject c = currentComp();
            c["hi"] = v;
            setCurrentComp(c);
        });
        m_maskSetters["comp:smooth"] = makeSlider(pl, "Smoothness", 0, 100, 10, 0, {}, [this](double v) {
            QJsonObject c = currentComp();
            c["smooth"] = v;
            setCurrentComp(c);
        });
    }
    {
        QVBoxLayout* pl = page("Click a color in the picture; Shift-click to add more colors.");  // 5 colour
        m_maskSetters["comp:amount"] = makeSlider(pl, "Refine", 0, 100, 50, 0, {}, [this](double v) {
            QJsonObject c = currentComp();
            c["amount"] = v;
            setCurrentComp(c);
        });
        auto* clear = new QPushButton("Clear Colors", this);
        pl->addWidget(clear);
        connect(clear, &QPushButton::clicked, this, [this] {
            QJsonObject c = currentComp();
            c["samples"] = QJsonArray();
            setCurrentComp(c);
        });
    }
    {
        QVBoxLayout* pl = page("Picks what is this far away: 0 is right in front of the camera, 100 the far distance.");  // 6 depth
        const std::pair<const char*, const char*> keys[3] = {{"lo", "Distance from"}, {"hi", "Distance to"}, {"smooth", "Smoothness"}};
        for (const auto& [key, label] : keys)
            m_maskSetters[QString("comp:depth:") + key] = makeSlider(pl, label, 0, 100, QByteArray(key) == "hi" ? 40 : QByteArray(key) == "lo" ? 0 : 15, 0, {}, [this, key = QString(key)](double v) {
                QJsonObject c = currentComp();
                c[key] = v;
                setCurrentComp(c);
            });
    }
    l->addWidget(m_compSettings);

    // The selected mask's adjustments.
    m_maskAdjBox = new QWidget(panel);
    auto* al = new QVBoxLayout(m_maskAdjBox);
    al->setContentsMargins(0, 4, 0, 0);
    al->setSpacing(1);
    al->addWidget(new QLabel("<b>Adjust the mask</b>", m_maskAdjBox));
    m_maskSetters["amount"] = makeSlider(al, "Amount", 0, 100, 100, 0, {}, [this](double v) {
        QJsonArray ms = masks();
        if (m_mask < 0 || m_mask >= ms.size())
            return;
        QJsonObject m = ms.at(m_mask).toObject();
        m["amount"] = v;
        ms[m_mask] = m;
        setMasks(ms);
    });
    for (const auto& k : CameraRaw::localKeys()) {
        const QString key = k.key;
        QString grad;
        if (key == "temp")
            grad = "#4a7fd9, #e0c040";
        else if (key == "tint")
            grad = "#40b040, #c040c0";
        else if (key == "exposure")
            grad = "#000, #fff";
        else if (key == "colorHue")
            grad = "#e03030, #e03030";
        m_maskSetters["adj:" + key] = makeSlider(al, k.label, k.min, k.max, 0, k.decimals, grad, [this, key](double v) {
            QJsonArray ms = masks();
            if (m_mask < 0 || m_mask >= ms.size())
                return;
            QJsonObject m = ms.at(m_mask).toObject();
            QJsonObject adj = m.value("adj").toObject();
            adj[key] = v;
            m["adj"] = adj;
            ms[m_mask] = m;
            setMasks(ms);
        });
    }
    l->addWidget(m_maskAdjBox);
    l->addStretch();

    auto* scroll = new QScrollArea(this);
    scroll->setWidget(panel);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    return scroll;
}

void CameraRawDialog::setMasks(const QJsonArray& a)
{
    m_params["masks"] = a;
    changed();
}

QJsonObject CameraRawDialog::currentComp() const
{
    const QJsonArray ms = masks();
    if (m_mask < 0 || m_mask >= ms.size())
        return {};
    const QJsonArray comps = ms.at(m_mask).toObject().value("components").toArray();
    if (m_comp < 0 || m_comp >= comps.size())
        return {};
    return comps.at(m_comp).toObject();
}

void CameraRawDialog::setCurrentComp(const QJsonObject& c)
{
    QJsonArray ms = masks();
    if (m_mask < 0 || m_mask >= ms.size())
        return;
    QJsonObject m = ms.at(m_mask).toObject();
    QJsonArray comps = m.value("components").toArray();
    if (m_comp < 0 || m_comp >= comps.size())
        return;
    comps[m_comp] = c;
    m["components"] = comps;
    ms[m_mask] = m;
    setMasks(ms);
    m_preview->update();
}

void CameraRawDialog::addMask(const QString& type)
{
    if (type == "subject" || type == "sky" || type == "background" || type == "depth") {
        addAiMask(type, "add", true);
        return;
    }
    if (type == "linear" || type == "radial") {
        // Placed by a drag on the picture.
        m_pending = type;
        m_pendingOp = "add";
        m_newMaskPending = true;
        m_preview->setCursor(Qt::CrossCursor);
        m_preview->update();
        return;
    }
    QJsonObject c{{"type", type}, {"op", "add"}};
    if (type == "luminance") {
        c["lo"] = 50;
        c["hi"] = 100;
        c["smooth"] = 10;
    } else if (type == "color") {
        c["samples"] = QJsonArray();
        c["amount"] = 50;
    } else {
        c["strokes"] = QJsonArray();
    }
    QJsonArray ms = masks();
    ms.append(QJsonObject{{"name", QString("Mask %1").arg(ms.size() + 1)}, {"amount", 100},
                          {"components", QJsonArray{c}}, {"adj", QJsonObject{}}});
    m_mask = int(ms.size()) - 1;
    m_comp = 0;
    setMasks(ms);
    refreshMaskList();
}

void CameraRawDialog::addComponent(const QString& type, const QString& op)
{
    if (m_mask < 0 || m_mask >= masks().size()) {
        addMask(type);
        return;
    }
    if (type == "subject" || type == "sky" || type == "background" || type == "depth") {
        addAiMask(type, op, false);
        return;
    }
    if (type == "linear" || type == "radial") {
        m_pending = type;
        m_pendingOp = op;
        m_newMaskPending = false;
        m_preview->setCursor(Qt::CrossCursor);
        m_preview->update();
        return;
    }
    QJsonObject c{{"type", type}, {"op", op}};
    if (type == "luminance") {
        c["lo"] = 50;
        c["hi"] = 100;
        c["smooth"] = 10;
    } else if (type == "color") {
        c["samples"] = QJsonArray();
        c["amount"] = 50;
    } else {
        c["strokes"] = QJsonArray();
    }
    QJsonArray ms = masks();
    QJsonObject m = ms.at(m_mask).toObject();
    QJsonArray comps = m.value("components").toArray();
    comps.append(c);
    m["components"] = comps;
    ms[m_mask] = m;
    m_comp = int(comps.size()) - 1;
    setMasks(ms);
    refreshMaskList();
}

void CameraRawDialog::refreshMaskList()
{
    if (!m_maskList)
        return;
    const bool wasLoading = m_loading;
    m_loading = true;
    const QJsonArray ms = masks();
    m_maskList->clear();
    for (const QJsonValue& v : ms) {
        const QJsonObject m = v.toObject();
        auto* it = new QListWidgetItem(m.value("name").toString("Mask"), m_maskList);
        it->setFlags(it->flags() | Qt::ItemIsEditable | Qt::ItemIsUserCheckable);
        it->setCheckState(m.value("hidden").toBool() ? Qt::Unchecked : Qt::Checked);
        it->setToolTip("Untick to hide this mask's changes; double-click to rename");
    }
    if (m_mask >= ms.size())
        m_mask = int(ms.size()) - 1;
    m_maskList->setCurrentRow(m_mask);
    m_compList->clear();
    if (m_mask >= 0) {
        static const std::map<QString, QString> names{{"linear", "Linear Gradient"}, {"radial", "Radial Gradient"}, {"brush", "Brush"},
                                                      {"luminance", "Luminance Range"}, {"color", "Color Range"},
                                                      {"depth", "Depth Range"}, {"subject", "Subject"}, {"sky", "Sky"}, {"background", "Background"}};
        const QJsonArray comps = ms.at(m_mask).toObject().value("components").toArray();
        int i = 0;
        for (const QJsonValue& v : comps) {
            const QJsonObject c = v.toObject();
            const QString op = c.value("op").toString();
            const QString sign = i == 0 ? "" : op == "subtract" ? "− " : op == "intersect" ? "∩ " : "+ ";
            const auto nm = names.find(c.value("type").toString());
            m_compList->addItem(sign + (nm == names.end() ? c.value("type").toString() : nm->second)
                                + (c.value("invert").toBool() ? " (inverted)" : ""));
            ++i;
        }
        if (m_comp >= comps.size())
            m_comp = int(comps.size()) - 1;
        m_compList->setCurrentRow(m_comp);
    }
    m_loading = wasLoading;
    refreshMaskControls();
    updateOverlay();
    m_preview->update();
}

void CameraRawDialog::refreshMaskControls()
{
    if (!m_maskAdjBox)
        return;
    const bool wasLoading = m_loading;
    m_loading = true;
    const QJsonArray ms = masks();
    const bool has = m_mask >= 0 && m_mask < ms.size();
    m_maskAdjBox->setEnabled(has);
    const QJsonObject m = has ? ms.at(m_mask).toObject() : QJsonObject();
    const QJsonObject adj = m.value("adj").toObject();
    for (const auto& k : CameraRaw::localKeys())
        m_maskSetters["adj:" + QString(k.key)](adj.value(k.key).toDouble());
    m_maskSetters["amount"](m.value("amount").toDouble(100));
    const QJsonObject c = currentComp();
    const QString type = c.value("type").toString();
    {
        const QSignalBlocker b(m_invert);
        m_invert->setChecked(c.value("invert").toBool());
    }
    m_invert->setEnabled(!c.isEmpty());
    const int pageIdx = type == "linear" ? 1 : type == "radial" ? 2 : type == "brush" ? 3 : type == "luminance" ? 4 : type == "color" ? 5 : type == "depth" ? 6 : 0;
    m_compSettings->setCurrentIndex(pageIdx);
    // Only the shown page takes room.
    for (int i = 0; i < m_compSettings->count(); ++i)
        m_compSettings->widget(i)->setSizePolicy(QSizePolicy::Preferred, i == pageIdx ? QSizePolicy::Preferred : QSizePolicy::Ignored);
    m_compSettings->adjustSize();
    if (type == "radial") {
        m_maskSetters["comp:feather"](c.value("feather").toDouble(50));
        m_maskSetters["comp:angle"](c.value("angle").toDouble());
    } else if (type == "luminance") {
        m_maskSetters["comp:lo"](c.value("lo").toDouble(50));
        m_maskSetters["comp:hi"](c.value("hi").toDouble(100));
        m_maskSetters["comp:smooth"](c.value("smooth").toDouble(10));
    } else if (type == "color") {
        m_maskSetters["comp:amount"](c.value("amount").toDouble(50));
    } else if (type == "depth") {
        m_maskSetters["comp:depth:lo"](c.value("lo").toDouble());
        m_maskSetters["comp:depth:hi"](c.value("hi").toDouble(40));
        m_maskSetters["comp:depth:smooth"](c.value("smooth").toDouble(15));
    }
    m_loading = wasLoading;
}

void CameraRawDialog::updateOverlay()
{
    m_overlay = QImage();
    if (m_mode != MaskMode || !m_overlayOn || !m_overlayOn->isChecked())
        return;
    const QJsonArray ms = masks();
    if (m_mask < 0 || m_mask >= ms.size())
        return;
    QImage weights;
    if (m_actual && !m_shownRect.isEmpty())
        weights = CameraRaw::maskWeights(base(true).copy(m_shownRect), ms.at(m_mask).toObject(), 1.0, m_offset + m_shownRect.topLeft(), m_docSize);
    else
        weights = CameraRaw::maskWeights(base(false), ms.at(m_mask).toObject(), m_smallScale, m_offset, m_docSize);
    if (weights.isNull())
        return;
    QImage ov(weights.size(), QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < weights.height(); ++y) {
        const uchar* s = weights.constScanLine(y);
        QRgb* d = reinterpret_cast<QRgb*>(ov.scanLine(y));
        for (int x = 0; x < weights.width(); ++x) {
            const int a = s[x] * 140 / 255;
            d[x] = qRgba(a, 0, 0, a);
        }
    }
    m_overlay = ov;
}
