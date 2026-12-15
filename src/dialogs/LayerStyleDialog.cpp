#include "dialogs/LayerStyleDialog.h"

#include "Document.h"
#include "Layer.h"
#include "Patterns.h"
#include "dialogs/ColorPickerDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

QStringList LayerStyleDialog::pageNames()
{
    return {"Blending Options", "Bevel & Emboss", "Stroke", "Inner Shadow", "Inner Glow", "Satin",
            "Color Overlay", "Gradient Overlay", "Pattern Overlay", "Outer Glow", "Drop Shadow"};
}

LayerStyleDialog::LayerStyleDialog(Document* doc, int page, QWidget* parent)
    : QDialog(parent), m_doc(doc)
{
    setWindowTitle("Layer Style");
    Layer* l = doc->activeLayer();
    m_layerId = l->id();
    m_original = l->style;
    if (l->style)
        m_style = *l->style;
    m_origOpacity = l->opacity;
    m_origFill = l->fillOpacity;
    m_opacity = qRound(l->opacity / 2.55);
    m_fill = qRound(l->fillOpacity / 2.55);
    m_blend = m_origBlend = l->blend;

    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(60);
    connect(m_timer, &QTimer::timeout, this, &LayerStyleDialog::preview);

    m_list = new QListWidget(this);
    m_list->setFixedWidth(190);
    m_pages = new QStackedWidget(this);

    // Blending options
    {
        QFormLayout* f = addPage("Blending Options", nullptr);
        auto* blend = new QComboBox(this);
        for (const auto& m : blendModes())
            if (m.mode != BlendMode::PassThrough || l->isGroup)
                blend->addItem(m.name, int(m.mode));
        f->addRow("Blend Mode:", blend);
        m_loaders.push_back([this, blend] { blend->setCurrentIndex(blend->findData(int(m_blend))); });
        connect(blend, &QComboBox::currentIndexChanged, this, [this, blend] {
            m_blend = BlendMode(blend->currentData().toInt());
            changed();
        });
        intRow(f, "Opacity:", &m_opacity, 0, 100, "%");
        intRow(f, "Fill Opacity:", &m_fill, 0, 100, "%");
        f->addRow(new QLabel("<i>Fill Opacity fades the layer's own pixels but keeps its effects.</i>", this));
        doubleRow(f, "Global Light Angle:", &m_style.globalAngle, -180, 180, "°");
        doubleRow(f, "Global Altitude:", &m_style.globalAltitude, 0, 90, "°");
        checkRow(f, "Effects on (uncheck to hide all effects)", &m_style.enabled);
    }
    // Bevel & Emboss
    {
        BevelFx& b = m_style.bevel;
        QFormLayout* f = addPage("Bevel & Emboss", &b.on);
        comboRow(f, "Style:", &b.style, {"Outer Bevel", "Inner Bevel", "Emboss", "Pillow Emboss", "Stroke Emboss"});
        comboRow(f, "Technique:", &b.technique, {"Smooth", "Chisel Hard", "Chisel Soft"});
        intRow(f, "Depth:", &b.depth, 1, 1000, "%");
        checkRow(f, "Direction Up", &b.up);
        intRow(f, "Size:", &b.size, 0, 250, " px");
        intRow(f, "Soften:", &b.soften, 0, 16, " px");
        doubleRow(f, "Angle:", &b.angle, -180, 180, "°");
        checkRow(f, "Use Global Light", &b.globalLight);
        doubleRow(f, "Altitude:", &b.altitude, 0, 90, "°");
        blendRow(f, &b.highlightBlend);
        colorRow(f, "Highlight Color:", &b.highlightColor);
        intRow(f, "Highlight Opacity:", &b.highlightOpacity, 0, 100, "%");
        blendRow(f, &b.shadowBlend);
        colorRow(f, "Shadow Color:", &b.shadowColor);
        intRow(f, "Shadow Opacity:", &b.shadowOpacity, 0, 100, "%");
    }
    // Stroke
    {
        StrokeFx& s = m_style.stroke;
        QFormLayout* f = addPage("Stroke", &s.on);
        intRow(f, "Size:", &s.size, 1, 250, " px");
        comboRow(f, "Position:", &s.position, {"Outside", "Inside", "Center"});
        blendRow(f, &s.blend);
        intRow(f, "Opacity:", &s.opacity, 0, 100, "%");
        colorRow(f, "Color:", &s.fill.color);
    }
    auto shadowPage = [this](const QString& name, ShadowFx& s, bool drop) {
        QFormLayout* f = addPage(name, &s.on);
        blendRow(f, &s.blend);
        colorRow(f, "Color:", &s.color);
        intRow(f, "Opacity:", &s.opacity, 0, 100, "%");
        doubleRow(f, "Angle:", &s.angle, -180, 180, "°");
        checkRow(f, "Use Global Light", &s.globalLight);
        intRow(f, "Distance:", &s.distance, 0, 30000, " px");
        intRow(f, drop ? "Spread:" : "Choke:", &s.spread, 0, 100, "%");
        intRow(f, "Size:", &s.size, 0, 250, " px");
        if (drop)
            checkRow(f, "Layer Knocks Out Drop Shadow", &s.knockout);
    };
    auto glowPage = [this](const QString& name, GlowFx& g, bool inner) {
        QFormLayout* f = addPage(name, &g.on);
        blendRow(f, &g.blend);
        colorRow(f, "Color:", &g.color);
        intRow(f, "Opacity:", &g.opacity, 0, 100, "%");
        intRow(f, inner ? "Choke:" : "Spread:", &g.spread, 0, 100, "%");
        intRow(f, "Size:", &g.size, 0, 250, " px");
        if (inner)
            checkRow(f, "Source: Center (instead of Edge)", &g.fromCenter);
    };
    shadowPage("Inner Shadow", m_style.innerShadow, false);
    glowPage("Inner Glow", m_style.innerGlow, true);
    {
        SatinFx& s = m_style.satin;
        QFormLayout* f = addPage("Satin", &s.on);
        blendRow(f, &s.blend);
        colorRow(f, "Color:", &s.color);
        intRow(f, "Opacity:", &s.opacity, 0, 100, "%");
        doubleRow(f, "Angle:", &s.angle, -180, 180, "°");
        intRow(f, "Distance:", &s.distance, 1, 250, " px");
        intRow(f, "Size:", &s.size, 0, 250, " px");
        checkRow(f, "Invert", &s.invert);
    }
    {
        OverlayFx& o = m_style.colorOverlay;
        QFormLayout* f = addPage("Color Overlay", &o.on);
        blendRow(f, &o.blend);
        colorRow(f, "Color:", &o.fill.color);
        intRow(f, "Opacity:", &o.opacity, 0, 100, "%");
    }
    {
        OverlayFx& o = m_style.gradientOverlay;
        QFormLayout* f = addPage("Gradient Overlay", &o.on);
        blendRow(f, &o.blend);
        intRow(f, "Opacity:", &o.opacity, 0, 100, "%");
        gradientRows(f, &o.fill);
    }
    {
        OverlayFx& o = m_style.patternOverlay;
        QFormLayout* f = addPage("Pattern Overlay", &o.on);
        blendRow(f, &o.blend);
        intRow(f, "Opacity:", &o.opacity, 0, 100, "%");
        patternRows(f, &o.fill);
    }
    glowPage("Outer Glow", m_style.outerGlow, false);
    shadowPage("Drop Shadow", m_style.dropShadow, true);

    connect(m_list, &QListWidget::currentRowChanged, m_pages, &QStackedWidget::setCurrentIndex);
    connect(m_list, &QListWidget::itemChanged, this, [this](QListWidgetItem* item) {
        if (m_loading)
            return;
        const int row = m_list->row(item);
        if (row > 0 && row < int(m_toggles.size()) + 1 && m_toggles[size_t(row - 1)]) {
            *m_toggles[size_t(row - 1)] = item->checkState() == Qt::Checked;
            changed();
        }
    });

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    auto* clear = buttons->addButton("Clear Effects", QDialogButtonBox::ResetRole);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(clear, &QPushButton::clicked, this, [this] {
        for (bool* t : m_toggles)
            if (t)
                *t = false;
        reload();
        changed();
    });
    auto* top = new QHBoxLayout;
    top->addWidget(m_list);
    top->addWidget(m_pages, 1);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(top, 1);
    lay->addWidget(buttons);
    resize(720, 520);
    reload();
    m_list->setCurrentRow(std::clamp(page, 0, m_list->count() - 1));
    // Opening an effect's page turns it on, like the familiar editor.
    if (page > 0 && page - 1 < int(m_toggles.size()) && m_toggles[size_t(page - 1)] && !*m_toggles[size_t(page - 1)]) {
        *m_toggles[size_t(page - 1)] = true;
        reload();
        changed();
    }
}

QFormLayout* LayerStyleDialog::addPage(const QString& name, bool* toggle)
{
    auto* item = new QListWidgetItem(name, m_list);
    if (toggle) {
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        m_toggles.push_back(toggle);
        m_loaders.push_back([this, item, toggle] { item->setCheckState(*toggle ? Qt::Checked : Qt::Unchecked); });
    } else {
        QFont f = item->font();
        f.setBold(true);
        item->setFont(f);
    }
    auto* w = new QWidget(m_pages);
    auto* outer = new QVBoxLayout(w);
    outer->addWidget(new QLabel("<b>" + name + "</b>", w));
    auto* f = new QFormLayout;
    f->setLabelAlignment(Qt::AlignRight);
    outer->addLayout(f);
    outer->addStretch();
    m_pages->addWidget(w);
    return f;
}

void LayerStyleDialog::intRow(QFormLayout* f, const QString& label, int* v, int min, int max, const QString& suffix)
{
    auto* row = new QHBoxLayout;
    auto* s = new QSlider(Qt::Horizontal, this);
    s->setRange(min, std::min(max, 1000));
    auto* spin = new QSpinBox(this);
    spin->setRange(min, max);
    spin->setSuffix(suffix);
    spin->setFixedWidth(84);
    row->addWidget(s, 1);
    row->addWidget(spin);
    f->addRow(label, row);
    m_loaders.push_back([s, spin, v] {
        QSignalBlocker b1(s), b2(spin);
        s->setValue(*v);
        spin->setValue(*v);
    });
    connect(s, &QSlider::valueChanged, this, [this, spin, v](int x) {
        if (m_loading) return;
        *v = x;
        QSignalBlocker b(spin);
        spin->setValue(x);
        changed();
    });
    connect(spin, &QSpinBox::valueChanged, this, [this, s, v](int x) {
        if (m_loading) return;
        *v = x;
        QSignalBlocker b(s);
        s->setValue(x);
        changed();
    });
}

void LayerStyleDialog::doubleRow(QFormLayout* f, const QString& label, double* v, double min, double max, const QString& suffix)
{
    auto* spin = new QDoubleSpinBox(this);
    spin->setRange(min, max);
    spin->setDecimals(0);
    spin->setSuffix(suffix);
    spin->setFixedWidth(84);
    f->addRow(label, spin);
    m_loaders.push_back([spin, v] {
        QSignalBlocker b(spin);
        spin->setValue(*v);
    });
    connect(spin, &QDoubleSpinBox::valueChanged, this, [this, v](double x) {
        if (m_loading) return;
        *v = x;
        changed();
    });
}

void LayerStyleDialog::blendRow(QFormLayout* f, BlendMode* v)
{
    auto* c = new QComboBox(this);
    for (const auto& m : blendModes())
        if (m.mode != BlendMode::PassThrough)
            c->addItem(m.name, int(m.mode));
    f->addRow("Blend Mode:", c);
    m_loaders.push_back([c, v] {
        QSignalBlocker b(c);
        c->setCurrentIndex(c->findData(int(*v)));
    });
    connect(c, &QComboBox::currentIndexChanged, this, [this, c, v] {
        if (m_loading) return;
        *v = BlendMode(c->currentData().toInt());
        changed();
    });
}

void LayerStyleDialog::colorRow(QFormLayout* f, const QString& label, QColor* v)
{
    auto* b = new QToolButton(this);
    b->setFixedSize(56, 20);
    f->addRow(label, b);
    auto paint = [b, v] {
        QPixmap pm(50, 14);
        pm.fill(*v);
        b->setIcon(pm);
        b->setIconSize(pm.size());
    };
    m_loaders.push_back(paint);
    connect(b, &QToolButton::clicked, this, [this, v, paint] {
        const QColor c = ColorPickerDialog::getColor(*v, this, "Choose a Color");
        if (!c.isValid())
            return;
        *v = c;
        paint();
        changed();
    });
}

void LayerStyleDialog::checkRow(QFormLayout* f, const QString& label, bool* v)
{
    auto* c = new QCheckBox(label, this);
    f->addRow(c);
    m_loaders.push_back([c, v] {
        QSignalBlocker b(c);
        c->setChecked(*v);
    });
    connect(c, &QCheckBox::toggled, this, [this, v](bool on) {
        if (m_loading) return;
        *v = on;
        changed();
    });
}

void LayerStyleDialog::comboRow(QFormLayout* f, const QString& label, int* v, const QStringList& items)
{
    auto* c = new QComboBox(this);
    c->addItems(items);
    f->addRow(label, c);
    m_loaders.push_back([c, v] {
        QSignalBlocker b(c);
        c->setCurrentIndex(*v);
    });
    connect(c, &QComboBox::currentIndexChanged, this, [this, v](int i) {
        if (m_loading) return;
        *v = i;
        changed();
    });
}

void LayerStyleDialog::gradientRows(QFormLayout* f, FillData* fill)
{
    if (fill->stops.size() < 2)
        fill->stops = {{0.0, Qt::black}, {1.0, Qt::white}};
    // Two colour ends are editable here; gradients read from files keep all their stops.
    auto* c1 = new QToolButton(this);
    auto* c2 = new QToolButton(this);
    for (QToolButton* b : {c1, c2})
        b->setFixedSize(56, 20);
    auto paint = [c1, c2, fill] {
        QPixmap a(50, 14), b(50, 14);
        a.fill(fill->stops.first().second);
        b.fill(fill->stops.last().second);
        c1->setIcon(a);
        c1->setIconSize(a.size());
        c2->setIcon(b);
        c2->setIconSize(b.size());
    };
    m_loaders.push_back(paint);
    auto row = new QHBoxLayout;
    row->addWidget(c1);
    row->addWidget(new QLabel("→", this));
    row->addWidget(c2);
    row->addStretch();
    f->addRow("Gradient:", row);
    connect(c1, &QToolButton::clicked, this, [this, fill, paint] {
        const QColor c = ColorPickerDialog::getColor(fill->stops.first().second, this, "Gradient Start");
        if (c.isValid()) { fill->stops.first().second = c; paint(); changed(); }
    });
    connect(c2, &QToolButton::clicked, this, [this, fill, paint] {
        const QColor c = ColorPickerDialog::getColor(fill->stops.last().second, this, "Gradient End");
        if (c.isValid()) { fill->stops.last().second = c; paint(); changed(); }
    });
    comboRow(f, "Style:", &fill->gradientStyle, {"Linear", "Radial", "Angle", "Reflected", "Diamond"});
    doubleRow(f, "Angle:", &fill->angle, -180, 180, "°");
    doubleRow(f, "Scale:", &fill->scale, 10, 150, "%");
    checkRow(f, "Reverse", &fill->reverse);
}

void LayerStyleDialog::patternRows(QFormLayout* f, FillData* fill)
{
    auto* pat = new QComboBox(this);
    pat->setIconSize(QSize(24, 24));
    for (int i = 0; i < int(Patterns::all().size()); ++i)
        pat->addItem(QIcon(QPixmap::fromImage(Patterns::thumbnail(i, 24))), Patterns::at(i).name);
    f->addRow("Pattern:", pat);
    if (fill->pattern.isNull()) {
        fill->pattern = Patterns::at(0).image;
        fill->patternName = Patterns::at(0).name;
    }
    m_loaders.push_back([pat, fill] {
        QSignalBlocker b(pat);
        const int i = pat->findText(fill->patternName);
        pat->setCurrentIndex(std::max(0, i));
    });
    connect(pat, &QComboBox::currentIndexChanged, this, [this, fill](int i) {
        if (m_loading) return;
        fill->pattern = Patterns::at(i).image;
        fill->patternName = Patterns::at(i).name;
        changed();
    });
    doubleRow(f, "Scale:", &fill->scale, 1, 1000, "%");
}

void LayerStyleDialog::reload()
{
    m_loading = true;
    for (auto& f : m_loaders)
        f();
    m_loading = false;
}

void LayerStyleDialog::changed()
{
    if (m_loading)
        return;
    m_loading = true;
    for (int i = 0; i < int(m_toggles.size()); ++i)
        if (QListWidgetItem* item = m_list->item(i + 1))
            item->setCheckState(*m_toggles[size_t(i)] ? Qt::Checked : Qt::Unchecked);
    m_loading = false;
    m_timer->start();
}

void LayerStyleDialog::preview()
{
    Layer* l = m_doc->findLayer(m_layerId);
    if (!l)
        return;
    l->style = std::make_shared<LayerStyle>(m_style);
    l->opacity = qRound(m_opacity * 2.55);
    l->fillOpacity = qRound(m_fill * 2.55);
    l->blend = m_blend;
    m_doc->refresh();
}

void LayerStyleDialog::done(int result)
{
    m_timer->stop();
    Layer* l = m_doc->findLayer(m_layerId);
    if (l) {
        if (result == QDialog::Accepted) {
            const bool any = m_style.any() || !m_style.enabled;
            l->style = any || m_style.activeNames().size() ? std::make_shared<LayerStyle>(m_style) : nullptr;
            if (!m_style.dropShadow.on && !m_style.innerShadow.on && !m_style.outerGlow.on && !m_style.innerGlow.on &&
                !m_style.bevel.on && !m_style.satin.on && !m_style.colorOverlay.on && !m_style.gradientOverlay.on &&
                !m_style.patternOverlay.on && !m_style.stroke.on)
                l->style = nullptr;
            l->opacity = qRound(m_opacity * 2.55);
            l->fillOpacity = qRound(m_fill * 2.55);
            l->blend = m_blend;
            if (l->isBackground && (l->style || m_opacity < 100 || m_fill < 100)) {
                l->isBackground = false; // effects need a normal layer
                l->name = "Layer 0";
            }
            m_doc->commit("Layer Style");
        } else {
            l->style = m_original;
            l->opacity = m_origOpacity;
            l->fillOpacity = m_origFill;
            l->blend = m_origBlend;
            m_doc->refresh();
        }
    }
    QDialog::done(result);
}
