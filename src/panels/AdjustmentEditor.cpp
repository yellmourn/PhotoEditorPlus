#include "panels/AdjustmentEditor.h"
#include "looks/Look.h"
#include <QMessageBox>
#include <QFileInfo>
#include <QFile>
#include <QFileDialog>

#include "Filters.h"
#include "ImageOps.h"
#include "LiveFilter.h"
#include "dialogs/FilterDialog.h"
#include "dialogs/AdjustmentWidgets.h"
#include "dialogs/ColorPickerDialog.h"
#include "dialogs/GradientDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>

#include <cmath>

// Keys written as "@" mean "the array of the channel picked in the channel box".

AdjustmentEditor::AdjustmentEditor(AdjKind kind, const QJsonObject& params, const QImage& histogramSource, QWidget* parent)
    : QWidget(parent), m_kind(kind), m_params(Adjustments::defaults(kind)), m_histSource(histogramSource)
{
    for (auto it = params.begin(); it != params.end(); ++it)
        m_params[it.key()] = it.value();
    m_top = new QVBoxLayout(this);
    m_top->setContentsMargins(0, 0, 0, 0);
    m_grid = new QGridLayout;
    m_grid->setColumnStretch(1, 1);
    build();
    m_top->addLayout(m_grid);
    m_top->addStretch();
    reload();
}

void AdjustmentEditor::setParams(const QJsonObject& p)
{
    m_params = Adjustments::defaults(m_kind);
    for (auto it = p.begin(); it != p.end(); ++it)
        m_params[it.key()] = it.value();
    reload();
}

double AdjustmentEditor::get(const QString& key, int index, double def) const
{
    if (key.startsWith('#')) {
        const int i = key.mid(1).toInt();
        static const char* master[3] = {"hue", "saturation", "lightness"};
        return m_channelKey == "master" ? get(master[i], -1, def) : get(m_channelKey, i, def);
    }
    const QString k = key == "@" ? m_channelKey : key;
    const QJsonValue v = m_params.value(k);
    if (index < 0)
        return v.isBool() ? (v.toBool() ? 1 : 0) : v.toDouble(def);
    const QJsonArray a = v.toArray();
    return index < a.size() ? a[index].toDouble(def) : def;
}

void AdjustmentEditor::set(const QString& key, int index, double value)
{
    if (key.startsWith('#')) {
        const int i = key.mid(1).toInt();
        static const char* master[3] = {"hue", "saturation", "lightness"};
        m_channelKey == "master" ? set(master[i], -1, value) : set(m_channelKey, i, value);
        return;
    }
    const QString k = key == "@" ? m_channelKey : key;
    if (index < 0) {
        m_params[k] = value;
    } else {
        QJsonArray a = m_params.value(k).toArray();
        while (a.size() <= index)
            a.append(0);
        a[index] = value;
        m_params[k] = a;
    }
}

void AdjustmentEditor::emitChanged()
{
    if (m_loading)
        return;
    if (m_hist)
        m_hist->update();
    emit changed();
}

void AdjustmentEditor::reload()
{
    m_loading = true;
    for (auto& f : m_loaders)
        f();
    m_loading = false;
}

void AdjustmentEditor::slider(const QString& label, const QString& key, int index, double min, double max, int decimals,
                              const QString&)
{
    const double scale = std::pow(10.0, decimals);
    auto* l = new QLabel(label, this);
    auto* s = new QSlider(Qt::Horizontal, this);
    s->setRange(int(std::lround(min * scale)), int(std::lround(max * scale)));
    s->setMinimumWidth(120);
    auto* spin = new QDoubleSpinBox(this);
    spin->setDecimals(decimals);
    spin->setRange(min, max);
    spin->setSingleStep(decimals ? 1.0 / scale * 5 : 1);
    spin->setFixedWidth(70);
    spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
    m_grid->addWidget(l, m_row, 0);
    m_grid->addWidget(s, m_row, 1);
    m_grid->addWidget(spin, m_row, 2);
    ++m_row;
    m_loaders.push_back([this, s, spin, key, index, scale] {
        const double v = get(key, index);
        QSignalBlocker b1(s), b2(spin);
        s->setValue(int(std::lround(v * scale)));
        spin->setValue(v);
    });
    connect(s, &QSlider::valueChanged, this, [this, spin, key, index, scale](int v) {
        if (m_loading)
            return;
        QSignalBlocker b(spin);
        spin->setValue(v / scale);
        set(key, index, v / scale);
        emitChanged();
    });
    connect(s, &QSlider::sliderReleased, this, &AdjustmentEditor::committed);
    connect(spin, &QDoubleSpinBox::valueChanged, this, [this, s, key, index, scale](double v) {
        if (m_loading)
            return;
        QSignalBlocker b(s);
        s->setValue(int(std::lround(v * scale)));
        set(key, index, v);
        emitChanged();
    });
    connect(spin, &QDoubleSpinBox::editingFinished, this, &AdjustmentEditor::committed);
}

// Hue/Saturation sliders write the Master value or the value of the colour range picked in the box.
void AdjustmentEditor::hueSlider(const QString& label, int index, double min, double max)
{
    slider(label, "#" + QString::number(index), -1, min, max);
}

const Adjustments::Processor* AdjustmentEditor::hueProcessor()
{
    if (!m_hueProc) {
        QJsonObject own = m_params;
        own.remove("stack"); // nested adjustments aren't part of these settings
        m_hueProc = std::make_shared<Adjustments::Processor>(AdjustmentData{m_kind, own});
    }
    return m_hueProc.get();
}

QWidget* AdjustmentEditor::number(const QString& key, int index, double min, double max, int decimals, const QString& tip)
{
    auto* spin = new QDoubleSpinBox(this);
    spin->setDecimals(decimals);
    spin->setRange(min, max);
    spin->setSingleStep(decimals ? 0.05 : 1);
    spin->setFixedWidth(62);
    spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
    spin->setToolTip(tip);
    m_loaders.push_back([this, spin, key, index] {
        QSignalBlocker b(spin);
        spin->setValue(get(key, index));
    });
    connect(spin, &QDoubleSpinBox::valueChanged, this, [this, key, index](double v) {
        if (m_loading)
            return;
        set(key, index, v);
        reload();
        emitChanged();
    });
    connect(spin, &QDoubleSpinBox::editingFinished, this, &AdjustmentEditor::committed);
    return spin;
}

// The gradient of a Gradient Map: color1, color2 and the colors between them in "stops"; "gradient" keeps how it was
// made in the Gradient Editor (midpoints, smoothness) for the next time.
void AdjustmentEditor::gradientBar()
{
    auto* b = new QToolButton(this);
    b->setFixedHeight(28);
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    b->setMinimumWidth(200);
    b->setToolTip("Click to edit the gradient or pick another one. Its left end colors the dark parts of the picture.");
    m_grid->addWidget(b, m_row++, 0, 1, 3);
    auto stopsNow = [this] {
        QGradientStops st{{0.0, QColor(m_params.value("color1").toString("#000000"))}};
        for (const QJsonValue& v : m_params.value("stops").toArray())
            st.push_back({v.toArray().at(0).toDouble(), QColor(v.toArray().at(1).toString())});
        st.push_back({1.0, QColor(m_params.value("color2").toString("#ffffff"))});
        std::stable_sort(st.begin(), st.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
        return st;
    };
    auto paint = [this, b, stopsNow] {
        QPixmap pm(240, 18);
        QPainter p(&pm);
        QLinearGradient g(0, 0, 240, 0);
        g.setStops(stopsNow());
        p.fillRect(pm.rect(), g);
        p.end();
        b->setIcon(pm);
        b->setIconSize(pm.size());
    };
    m_loaders.push_back(paint);
    connect(b, &QToolButton::clicked, this, [this, paint, stopsNow] {
        const QJsonObject before = m_params;
        GradientDef def = m_params.contains("gradient") ? GradientDef::fromJson(m_params.value("gradient").toObject())
                                                        : GradientDef::fromStops(stopsNow());
        auto use = [this, paint](const GradientDef& d) {
            const QGradientStops st = d.stops();
            if (st.isEmpty())
                return;
            m_params["color1"] = st.first().second.name();
            m_params["color2"] = st.last().second.name();
            QJsonArray between;
            for (const auto& s : st)
                between << QJsonArray{s.first, s.second.name()};
            if (st.size() > 2 || st.first().first > 0 || st.last().first < 1)
                m_params["stops"] = between;
            else
                m_params.remove("stops");
            m_params["gradient"] = d.toJson();
            paint();
            emitChanged();
        };
        if (GradientDialog::edit(def, this, Qt::black, Qt::white, use)) {
            use(def);
            emit committed();
        } else if (m_params != before) {
            m_params = before;
            reload();
            emitChanged();
        }
    });
}

void AdjustmentEditor::check(const QString& label, const QString& key)
{
    auto* c = new QCheckBox(label, this);
    m_grid->addWidget(c, m_row++, 0, 1, 3);
    m_loaders.push_back([this, c, key] {
        QSignalBlocker b(c);
        c->setChecked(m_params.value(key).toBool());
    });
    connect(c, &QCheckBox::toggled, this, [this, key](bool on) {
        if (m_loading)
            return;
        m_params[key] = on;
        emitChanged();
        emit committed();
    });
}

void AdjustmentEditor::color(const QString& label, const QString& key)
{
    auto* l = new QLabel(label, this);
    auto* b = new QToolButton(this);
    b->setFixedSize(56, 20);
    m_grid->addWidget(l, m_row, 0);
    m_grid->addWidget(b, m_row++, 1, 1, 2, Qt::AlignLeft);
    auto paint = [this, b, key] {
        QPixmap pm(50, 14);
        pm.fill(QColor(m_params.value(key).toString()));
        b->setIcon(pm);
        b->setIconSize(pm.size());
    };
    m_loaders.push_back(paint);
    connect(b, &QToolButton::clicked, this, [this, key, paint] {
        const QColor c = ColorPickerDialog::getColor(QColor(m_params.value(key).toString()), this, "Choose a Color");
        if (!c.isValid())
            return;
        m_params[key] = c.name();
        paint();
        emitChanged();
        emit committed();
    });
}

void AdjustmentEditor::channelCombo(const QStringList& names, const QStringList& keys)
{
    auto* combo = new QComboBox(this);
    combo->addItems(names);
    m_channelKeys = keys;
    m_channelKey = keys.value(0);
    auto* row = new QHBoxLayout;
    row->addWidget(combo, 1);
    m_top->addLayout(row);
    connect(combo, &QComboBox::currentIndexChanged, this, [this](int i) {
        m_channelKey = m_channelKeys.value(i);
        reload();
    });
}

void AdjustmentEditor::build()
{
    switch (m_kind) {
    case AdjKind::BrightnessContrast:
        slider("Brightness", "brightness", -1, -150, 150);
        slider("Contrast", "contrast", -1, -50, 100);
        check("Use Legacy", "legacy");
        break;
    case AdjKind::Levels: {
        channelCombo({"RGB", "Red", "Green", "Blue"}, {"rgb", "r", "g", "b"});
        m_hist = new HistogramWidget(this);
        m_top->addWidget(m_hist, 0, Qt::AlignHCenter);
        m_hist->decorate = [this](QPainter& p) {
            p.setPen(QPen(QColor(0x2d, 0x7d, 0xe0), 1));
            const int b = int(get("@", 0)), w = int(get("@", 1, 255));
            if (b > 0)
                p.drawLine(b + 1, 0, b + 1, 130);
            if (w < 255)
                p.drawLine(w + 1, 0, w + 1, 130);
        };
        m_loaders.push_back([this] {
            const int ch = std::max(0, int(m_channelKeys.indexOf(m_channelKey)));
            m_hist->setData(ImageOps::histogram(m_histSource, ch));
        });
        auto handles = [this](bool output) {
            auto* h = new LevelHandles(output, this);
            const int from = output ? 3 : 0;
            h->value = [this, from](int i) { return get("@", from + i, i == 0 ? 0 : i == 1 ? 255 : 1); };
            h->moved = [this, from](int i, double v) {
                set("@", from + i, v);
                reload();
                emitChanged();
            };
            h->released = [this] { emit committed(); };
            m_loaders.push_back([h] { h->update(); });
            m_top->addWidget(h, 0, Qt::AlignHCenter);
        };
        auto fields = [this](const std::vector<QWidget*>& boxes) {
            auto* w = new QWidget(this);
            w->setFixedWidth(270);
            auto* row = new QHBoxLayout(w);
            row->setContentsMargins(0, 0, 0, 6);
            for (size_t k = 0; k < boxes.size(); ++k) {
                if (k)
                    row->addStretch(1);
                row->addWidget(boxes[k]);
            }
            m_top->addWidget(w, 0, Qt::AlignHCenter);
        };
        handles(false);
        fields({number("@", 0, 0, 253, 0, "Shadows: this and everything darker turns black"),
                number("@", 2, 0.1, 9.99, 2, "Midtones: above 1 brighter, below 1 darker"),
                number("@", 1, 2, 255, 0, "Highlights: this and everything brighter turns white")});
        m_top->addWidget(new QLabel("Output Levels", this));
        handles(true);
        fields({number("@", 3, 0, 255, 0, "How dark black may be"), number("@", 4, 0, 255, 0, "How bright white may be")});
        auto* autoBtn = new QPushButton("Auto", this);
        m_grid->addWidget(autoBtn, m_row++, 0);
        connect(autoBtn, &QPushButton::clicked, this, [this] {
            // Clip 0.1% of the darkest and brightest pixels in each colour channel.
            const char* keys[3] = {"r", "g", "b"};
            for (int c = 1; c <= 3; ++c) {
                const auto h = ImageOps::histogram(m_histSource, c);
                long long total = 0;
                for (int v : h)
                    total += v;
                const long long clip = total / 1000;
                long long acc = 0;
                int lo = 0, hi = 255;
                for (int i = 0; i < 256; ++i) { acc += h[size_t(i)]; if (acc > clip) { lo = i; break; } }
                acc = 0;
                for (int i = 255; i >= 0; --i) { acc += h[size_t(i)]; if (acc > clip) { hi = i; break; } }
                QJsonArray a = m_params.value(keys[c - 1]).toArray();
                a[0] = lo;
                a[1] = std::max(hi, lo + 2);
                m_params[keys[c - 1]] = a;
            }
            reload();
            emitChanged();
            emit committed();
        });
        break;
    }
    case AdjKind::Curves: {
        channelCombo({"RGB", "Red", "Green", "Blue"}, {"rgb", "r", "g", "b"});
        m_curve = new CurveWidget(this);
        m_top->addWidget(m_curve, 0, Qt::AlignHCenter);
        m_curve->points = &m_curvePoints;
        m_loaders.push_back([this] {
            const QJsonArray a = m_params.value(m_channelKey).toArray();
            m_curvePoints.clear();
            for (int i = 0; i + 1 < a.size(); i += 2)
                m_curvePoints.push_back(QPointF(a[i].toDouble(), a[i + 1].toDouble()));
            const int ch = std::max(0, int(m_channelKeys.indexOf(m_channelKey)));
            const QColor colors[4] = {Look::ui(QColor(0xe0, 0xe0, 0xe0)), QColor(0xff, 0x50, 0x50), QColor(0x50, 0xe0, 0x50),
                                      QColor(0x50, 0x90, 0xff)};
            m_curve->color = colors[ch];
            m_curve->hist = ImageOps::histogram(m_histSource, ch);
            m_curve->update();
        });
        m_curve->changed = [this] {
            QJsonArray a;
            for (const QPointF& p : m_curvePoints) {
                a.append(std::round(p.x()));
                a.append(std::round(p.y()));
            }
            m_params[m_channelKey] = a;
            emitChanged();
        };
        auto* reset = new QPushButton("Reset Channel", this);
        m_top->addWidget(reset, 0, Qt::AlignLeft);
        connect(reset, &QPushButton::clicked, this, [this] {
            m_params[m_channelKey] = QJsonArray{0, 0, 255, 255};
            reload();
            emitChanged();
            emit committed();
        });
        auto* hint = new QLabel("Click the line to add a point, drag to bend it.\nDrag a point off the graph to remove it.", this);
        hint->setStyleSheet("color: #8c8c8c;");
        m_top->addWidget(hint);
        break;
    }
    case AdjKind::Exposure:
        slider("Exposure", "exposure", -1, -20, 20, 2);
        slider("Offset", "offset", -1, -0.5, 0.5, 4);
        slider("Gamma Correction", "gamma", -1, 0.01, 9.99, 2);
        break;
    case AdjKind::Vibrance:
        slider("Vibrance", "vibrance", -1, -100, 100);
        slider("Saturation", "saturation", -1, -100, 100);
        break;
    case AdjKind::HueSaturation: {
        // "Master" changes every colour; the others only a range of hues.
        channelCombo({"Master", "Reds", "Yellows", "Greens", "Cyans", "Blues", "Magentas"},
                     QStringList{"master"} + Adjustments::hueRangeKeys());
        hueSlider("Hue", 0, -180, 180);
        hueSlider("Saturation", 1, -100, 100);
        hueSlider("Lightness", 2, -100, 100);
        check("Colorize", "colorize");
        auto* bar = new HueRangeBar(this);
        m_grid->addWidget(bar, m_row++, 0, 1, 3);
        auto* note = new QLabel(this);
        note->setStyleSheet("color: #8c8c8c;");
        m_grid->addWidget(note, m_row++, 0, 1, 3);
        bar->shown = [this](double hue) {
            const QColor c = QColor::fromHsvF(float(std::clamp(hue / 360.0, 0.0, 0.9999)), 1, 1);
            float r = c.redF(), g = c.greenF(), b = c.blueF();
            hueProcessor()->apply(r, g, b);
            auto to8 = [](float v) { return int(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); };
            return qRgb(to8(r), to8(g), to8(b));
        };
        auto load = [this, bar, note](bool recentre) {
            m_hueProc.reset();
            std::vector<double> r;
            if (m_channelKey != "master")
                for (int i = 3; i < 7; ++i)
                    r.push_back(get(m_channelKey, i));
            bar->setRange(r, recentre);
            const bool colorize = m_params.value("colorize").toBool();
            note->setText(colorize ? "Colorize uses the Master settings for every color."
                                   : r.empty() ? "All colors change."
                                               : QString("%1° / %2°  to  %3° \\ %4°").arg(r[0]).arg(r[1]).arg(r[2]).arg(r[3]));
        };
        m_loaders.push_back([this, load] {
            const bool other = m_shownRange != m_channelKey;
            m_shownRange = m_channelKey;
            load(other);
        });
        connect(this, &AdjustmentEditor::changed, bar, [load] { load(false); });
        bar->changed = [this](const std::vector<double>& r) {
            for (int i = 0; i < 4; ++i)
                set(m_channelKey, 3 + i, r[size_t(i)]);
            emitChanged();
        };
        bar->finished = [this] { emit committed(); };
        break;
    }
    case AdjKind::ColorBalance:
        channelCombo({"Midtones", "Shadows", "Highlights"}, {"midtones", "shadows", "highlights"});
        slider("Cyan ↔ Red", "@", 0, -100, 100);
        slider("Magenta ↔ Green", "@", 1, -100, 100);
        slider("Yellow ↔ Blue", "@", 2, -100, 100);
        check("Preserve Luminosity", "preserveLuminosity");
        break;
    case AdjKind::BlackWhite:
        slider("Reds", "reds", -1, -200, 300);
        slider("Yellows", "yellows", -1, -200, 300);
        slider("Greens", "greens", -1, -200, 300);
        slider("Cyans", "cyans", -1, -200, 300);
        slider("Blues", "blues", -1, -200, 300);
        slider("Magentas", "magentas", -1, -200, 300);
        check("Tint", "tint");
        color("Tint color", "tintColor");
        break;
    case AdjKind::PhotoFilter:
        color("Filter color", "color");
        slider("Density", "density", -1, 1, 100);
        check("Preserve Luminosity", "preserveLuminosity");
        break;
    case AdjKind::ChannelMixer:
        channelCombo({"Output: Red", "Output: Green", "Output: Blue"}, {"red", "green", "blue"});
        slider("Red", "@", 0, -200, 200);
        slider("Green", "@", 1, -200, 200);
        slider("Blue", "@", 2, -200, 200);
        slider("Constant", "@", 3, -200, 200);
        check("Monochrome", "monochrome");
        break;
    case AdjKind::Posterize:
        slider("Levels", "levels", -1, 2, 255);
        break;
    case AdjKind::Threshold: {
        m_hist = new HistogramWidget(this);
        m_top->addWidget(m_hist, 0, Qt::AlignHCenter);
        m_hist->setData(ImageOps::histogram(m_histSource, 0));
        m_hist->decorate = [this](QPainter& p) {
            p.setPen(QPen(QColor(0x2d, 0x7d, 0xe0), 1));
            const int t = int(get("level", -1, 128));
            p.drawLine(t + 1, 0, t + 1, 130);
        };
        slider("Threshold Level", "level", -1, 1, 255);
        break;
    }
    case AdjKind::GradientMap:
        gradientBar();
        check("Reverse", "reverse");
        break;
    case AdjKind::SelectiveColor:
        channelCombo({"Reds", "Yellows", "Greens", "Cyans", "Blues", "Magentas", "Whites", "Neutrals", "Blacks"},
                     {"reds", "yellows", "greens", "cyans", "blues", "magentas", "whites", "neutrals", "blacks"});
        slider("Cyan", "@", 0, -100, 100);
        slider("Magenta", "@", 1, -100, 100);
        slider("Yellow", "@", 2, -100, 100);
        slider("Black", "@", 3, -100, 100);
        check("Absolute (instead of Relative)", "absolute");
        break;
    case AdjKind::ShadowsHighlights:
        slider("Shadows amount", "shadows", -1, 0, 100);
        slider("Highlights amount", "highlights", -1, 0, 100);
        slider("Radius", "radius", -1, 1, 300);
        break;
    case AdjKind::ReplaceColor:
        color("Color to replace", "color");
        slider("Fuzziness", "fuzziness", -1, 1, 200);
        slider("Hue", "hue", -1, -180, 180);
        slider("Saturation", "saturation", -1, -100, 100);
        slider("Lightness", "lightness", -1, -100, 100);
        break;
    case AdjKind::ColorLookup: {
        auto* combo = new QComboBox(this);
        combo->addItems(Adjustments::lookNames());
        combo->addItem("Load 3D LUT…");
        auto* fileLabel = new QLabel(this);
        fileLabel->setStyleSheet("color: #9a9a9a;");
        fileLabel->setWordWrap(true);
        m_grid->addWidget(new QLabel("Look", this), m_row, 0);
        m_grid->addWidget(combo, m_row++, 1, 1, 2);
        m_grid->addWidget(fileLabel, m_row++, 0, 1, 3);
        m_loaders.push_back([this, combo, fileLabel] {
            QSignalBlocker b(combo);
            const QString name = m_params.value("cubeName").toString();
            if (!m_params.value("cube").toString().isEmpty()) {
                if (combo->count() == Adjustments::lookNames().size() + 1)
                    combo->addItem(name);
                combo->setItemText(combo->count() - 1, name);
                combo->setCurrentIndex(combo->count() - 1);
                fileLabel->setText("3D LUT file: " + name);
            } else {
                combo->setCurrentText(m_params.value("look").toString());
                fileLabel->clear();
            }
        });
        connect(combo, &QComboBox::activated, this, [this, combo](int i) {
            const int nLooks = Adjustments::lookNames().size();
            if (i < nLooks) {
                m_params["look"] = combo->itemText(i);
                m_params["cube"] = "";
                m_params["cubeName"] = "";
            } else if (i == nLooks) {
                const QString path = QFileDialog::getOpenFileName(this, "Load 3D LUT", QString(),
                                                                  "3D LUT files (*.cube *.CUBE *.3dl *.3DL)");
                QFile f(path);
                if (path.isEmpty() || !f.open(QIODevice::ReadOnly)) {
                    reload();
                    return;
                }
                const QByteArray text = f.readAll();
                std::vector<float> table;
                int n = 0;
                if (!Adjustments::parseLut(text, table, n)) {
                    QMessageBox::warning(this, "Color Lookup", "This file isn't a 3D LUT that can be read (.cube or .3dl).");
                    reload();
                    return;
                }
                m_params["cube"] = QString::fromLatin1(qCompress(text, 9).toBase64());
                m_params["cubeName"] = QFileInfo(path).fileName();
            } else {
                return;
            }
            reload();
            emitChanged();
            emit committed();
        });
        break;
    }
    case AdjKind::HDRToning:
        slider("Radius", "radius", -1, 1, 500);
        slider("Strength", "strength", -1, 0.1, 4.0, 2);
        slider("Gamma", "gamma", -1, 0.1, 2.0, 2);
        slider("Exposure", "exposure", -1, -5.0, 5.0, 2);
        slider("Detail", "detail", -1, -100, 300);
        slider("Vibrance", "vibrance", -1, -100, 100);
        slider("Saturation", "saturation", -1, -100, 100);
        break;
    case AdjKind::ClarityDehaze:
        slider("Clarity", "clarity", -1, -100, 100);
        slider("Dehaze", "dehaze", -1, -100, 100);
        break;
    case AdjKind::Grain:
        slider("Amount", "amount", -1, 0, 100);
        slider("Size", "size", -1, 0, 100);
        slider("Roughness", "roughness", -1, 0, 100);
        slider("Seed", "seed", -1, 0, 9999);
        break;
    case AdjKind::ColorVibrance:
        slider("Temperature", "temperature", -1, -100, 100);
        slider("Tint", "tint", -1, -100, 100);
        slider("Vibrance", "vibrance", -1, -100, 100);
        slider("Saturation", "saturation", -1, -100, 100);
        break;
    case AdjKind::LiveFilter: {
        // Which filter, and its own settings.
        auto* pick = new QComboBox(this);
        for (const LiveFilter::Choice& c : LiveFilter::choices())
            pick->addItem(c.menu + "  \u203A  " + c.name, c.id);
        pick->setMaxVisibleItems(24);
        pick->setMinimumContentsLength(18);
        pick->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        m_top->addWidget(pick);
        auto* box = new QVBoxLayout;
        m_top->addLayout(box);
        auto shown = std::make_shared<std::pair<QPointer<FilterParamPanel>, QString>>();
        auto rebuild = [this, box, pick, shown] {
            const QString id = m_params.value("filter").toString();
            const QJsonObject p = m_params.value("params").toObject();
            if (shown->first && shown->second == id) {
                bool same = true;
                const QJsonObject mine = shown->first->params();
                for (auto it = mine.begin(); it != mine.end(); ++it)
                    same = same && (!p.contains(it.key()) || p.value(it.key()) == it.value());
                if (same)
                    return;
            }
            if (shown->first)
                shown->first->deleteLater();
            QSignalBlocker b(pick);
            pick->setCurrentIndex(pick->findData(id));
            const Filters::Def* def = Filters::find(id);
            if (!def)
                return;
            auto* panel = new FilterParamPanel(*def, p, this);
            box->addWidget(panel);
            shown->first = panel;
            shown->second = id;
            connect(panel, &FilterParamPanel::changed, this, [this, panel] {
                QJsonObject np = panel->params();
                const QJsonObject old = m_params.value("params").toObject();
                for (auto it = old.begin(); it != old.end(); ++it)
                    if (it.key().startsWith('_')) // the colors it was made with
                        np[it.key()] = it.value();
                m_params["params"] = np;
                emitChanged();
            });
        };
        m_loaders.push_back(rebuild);
        connect(pick, &QComboBox::activated, this, [this, pick, rebuild] {
            const QJsonObject old = m_params.value("params").toObject();
            QJsonObject np;
            for (const char* k : {"_fg", "_bg"})
                if (old.contains(k))
                    np[k] = old.value(k);
            if (const Filters::Def* def = Filters::find(pick->currentData().toString())) {
                const QJsonObject d = Filters::defaults(*def);
                for (auto it = d.begin(); it != d.end(); ++it)
                    np[it.key()] = it.value();
            }
            m_params["filter"] = pick->currentData().toString();
            m_params["params"] = np;
            rebuild();
            emitChanged();
            emit committed();
        });
        break;
    }
    case AdjKind::Light:
        slider("Exposure", "exposure", -1, -5.0, 5.0, 2);
        slider("Contrast", "contrast", -1, -100, 100);
        slider("Highlights", "highlights", -1, -100, 100);
        slider("Shadows", "shadows", -1, -100, 100);
        slider("Whites", "whites", -1, -100, 100);
        slider("Blacks", "blacks", -1, -100, 100);
        break;
    default:
        m_top->addWidget(new QLabel("This adjustment has no settings.", this));
        break;
    }
}
