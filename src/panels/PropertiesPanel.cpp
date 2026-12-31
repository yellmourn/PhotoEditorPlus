#include "panels/PropertiesPanel.h"
#include "looks/Look.h"
#include "looks/Icons.h"

#include "GradientLibrary.h"
#include "dialogs/GradientDialog.h"

#include "Adjustments.h"
#include "LiveFilter.h"
#include "Document.h"
#include "Layer.h"
#include "LayerStyle.h"
#include "Patterns.h"
#include "dialogs/ColorPickerDialog.h"
#include "panels/AdjustmentEditor.h"
#include "Channels.h"
#include "Preferences.h"
#include "ScrubField.h"
#include <cmath>
#include <QSlider>
#include <QDoubleSpinBox>
#include <QAction>
#include <QColorDialog>
#include <QSettings>
#include <QSignalBlocker>
#include <functional>
#include <QJsonArray>
#include <QDialogButtonBox>
#include <QDialog>

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include "VectorPath.h"
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
enum Shown { None = -1, Info = 1000, FillShown = 1001, ShapeShown = 1002, DocShown = 1003, SeveralShown = 1004 };

QToolButton* colorButton(QWidget* parent, const QColor& c)
{
    auto* b = new QToolButton(parent);
    b->setFixedSize(56, 20);
    QPixmap pm(50, 14);
    pm.fill(c);
    b->setIcon(pm);
    b->setIconSize(pm.size());
    return b;
}
} // namespace

PropertiesPanel::PropertiesPanel(QWidget* parent) : QWidget(parent)
{
    m_title = new QLabel(this);
    m_title->setStyleSheet("font-weight: bold; padding: 2px 0;");
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    m_body = new QWidget(scroll);
    m_bodyLayout = new QVBoxLayout(m_body);
    m_bodyLayout->setContentsMargins(0, 0, 0, 0);
    scroll->setWidget(m_body);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(8, 6, 8, 6);
    auto* head = new QHBoxLayout;
    head->setSpacing(6);
    m_icon = new QLabel(this);
    m_docButton = iconButton(":/icons/props-document.svg", "Show the document's settings: canvas, rulers, grid and guides");
    m_layerButton = iconButton(":/icons/panel-layers.svg", "Show the selected layer's settings");
    for (QToolButton* b : {m_docButton, m_layerButton}) {
        b->setFixedSize(24, 22);
        b->setIconSize(QSize(16, 16));
    }
    connect(m_docButton, &QToolButton::clicked, this, [this] { showDocumentPage(true); });
    connect(m_layerButton, &QToolButton::clicked, this, [this] { showDocumentPage(false); });
    head->addWidget(m_icon);
    head->addWidget(m_title, 1);
    head->addWidget(m_docButton);
    head->addWidget(m_layerButton);
    lay->addLayout(head);
    lay->addWidget(scroll, 1);
    m_loadTimer = new QTimer(this);
    m_loadTimer->setSingleShot(true);
    m_loadTimer->setInterval(150);
    connect(m_loadTimer, &QTimer::timeout, this, &PropertiesPanel::runLoaders);
    // Slider drags send many changes; redraw once for all that arrived meanwhile (big pictures take a while).
    m_refreshTimer = new QTimer(this);
    m_refreshTimer->setSingleShot(true);
    m_refreshTimer->setInterval(0);
    connect(m_refreshTimer, &QTimer::timeout, this, [this] {
        if (m_doc)
            m_doc->refresh();
    });
    m_commitTimer = new QTimer(this);
    m_commitTimer->setSingleShot(true);
    m_commitTimer->setInterval(700);
    connect(m_commitTimer, &QTimer::timeout, this, [this] {
        if (!m_doc)
            return;
        m_committing = true;
        m_doc->commit(m_commitName);
        m_committing = false;
    });
    setDocument(nullptr);
}

void PropertiesPanel::setDocument(Document* doc)
{
    if (m_refreshTimer->isActive() && m_doc) {
        m_refreshTimer->stop();
        m_doc->refresh();
    }
    if (m_commitTimer->isActive() && m_doc) {
        m_commitTimer->stop();
        m_doc->commit(m_commitName);
    }
    for (const auto& c : m_conns)
        disconnect(c);
    m_conns.clear();
    m_before.clear();
    m_showDoc = false;
    m_doc = doc;
    if (doc) {
        auto otherLayer = [this] {
            m_showDoc = false;
            rebuild();
        };
        m_conns << connect(doc, &Document::activeLayerChanged, this, otherLayer);
        m_conns << connect(doc, &Document::layerSelectionChanged, this, otherLayer);
        m_conns << connect(doc, &Document::layersChanged, this, &PropertiesPanel::rebuild);
        m_conns << connect(doc, &Document::maskEditingChanged, this, &PropertiesPanel::rebuild);
    }
    m_shownKind = None;
    rebuild();
}

Layer* PropertiesPanel::currentLayer() const
{
    return m_doc ? m_doc->activeLayer() : nullptr;
}

void PropertiesPanel::scheduleCommit(const QString& name)
{
    m_commitName = name;
    m_commitTimer->start();
}

void PropertiesPanel::clearBody()
{
    m_editor = nullptr;
    m_loaders.clear();
    m_into = m_bodyLayout;
    m_char = nullptr;
    m_para = nullptr;
    m_typeOptions = nullptr;
    m_showGeometry = nullptr;
    m_loadTimer->stop();
    m_stale = false;
    // Gone from view at once (they are deleted a moment later), and silent: a box that loses the keyboard while
    // it goes away must not send its value to the layer that is selected now.
    auto drop = [](QWidget* w) {
        for (QWidget* c : w->findChildren<QWidget*>())
            c->blockSignals(true);
        w->blockSignals(true);
        w->hide();
        w->deleteLater();
    };
    while (QLayoutItem* it = m_bodyLayout->takeAt(0)) {
        if (QWidget* w = it->widget())
            drop(w);
        if (QLayout* l = it->layout()) {
            while (l->count() > 0) { // (a form layout complains about takeAt(0) when it is empty)
                QLayoutItem* c = l->takeAt(0);
                if (c->widget())
                    drop(c->widget());
                delete c;
            }
        }
        delete it;
    }
}

void PropertiesPanel::rebuild()
{
    Layer* l = currentLayer();
    const bool layerPage = l && (!l->isBackground || l->adjustment || l->fill);
    // Locked layers show their settings, greyed out.
    const auto tops = m_doc ? m_doc->selectedTopLayers() : std::vector<Layer*>();
    m_body->setEnabled(!layerPage || m_showDoc || tops.empty() ||
                       !std::all_of(tops.begin(), tops.end(), [](const Layer* t) { return t->isLocked(Layer::LockAll); }));
    m_docButton->setVisible(layerPage);
    m_layerButton->setVisible(layerPage);
    m_docButton->setChecked(m_showDoc);
    m_layerButton->setChecked(!m_showDoc);
    if (!m_doc) {
        clearBody();
        m_icon->clear();
        m_title->setText("No properties");
        m_shownKind = None;
        m_layerId = 0;
        return;
    }
    if (!layerPage || m_showDoc) {
        // No layer, or the Background: the document's own settings (like the reference app).
        const ColorSetup& cs = Channels::setup(m_doc);
        const QString key = QString("%1x%2 %3 %4 %5").arg(m_doc->width()).arg(m_doc->height()).arg(int(cs.mode)).arg(cs.depth).arg(m_doc->dpi());
        if (m_shownKind == DocShown && key == m_docKey)
            return; // nothing on the page changed (e.g. a brush stroke)
        m_docKey = key;
        if (m_commitTimer->isActive()) {
            m_commitTimer->stop();
            m_doc->commit(m_commitName);
            return;
        }
        clearBody();
        m_shownKind = DocShown;
        m_layerId = 0;
        m_icon->setPixmap(Icons::get(":/icons/props-document.svg").pixmap(18, 18));
        buildDocument();
        guardWheel();
        m_bodyLayout->addStretch();
        return;
    }
    const QString key = pageKey();
    int kind = Info;
    if (m_doc->selectedTopLayers().size() > 1)
        kind = SeveralShown;
    else if (l->adjustment)
        kind = int(l->adjustment->kind);
    else if (l->fill)
        kind = FillShown;
    else if (l->shape)
        kind = ShapeShown;
    // Same layer, same kind: keep the controls (the user may be dragging a slider).
    const bool samePage = l->id() == m_layerId && kind == m_shownKind && key == m_pageKey;
    if (samePage && (m_committing || m_commitTimer->isActive()))
        return;
    if (samePage && m_editor && l->adjustment) {
        m_editor->setParams(l->adjustment->params);
        for (const auto& f : m_loaders)
            f(l);
        return;
    }
    if (samePage && (kind == Info || kind == SeveralShown)) {
        m_loadTimer->start(); // the same controls with new values
        return;
    }
    if (m_commitTimer->isActive()) {
        m_commitTimer->stop();
        m_doc->commit(m_commitName);
        return; // commit rebuilds again
    }
    clearBody();
    m_layerId = l->id();
    m_shownKind = kind;
    m_pageKey = key;
    m_before.clear();
    const char* icon = kind == SeveralShown ? "panel-layers" : l->adjustment ? "adjustments" : l->fill ? "bucket"
                       : l->shape ? "shape-rect" : l->text ? "type" : l->isGroup ? "folder" : l->smart ? "duplicate" : "layer-new";
    m_icon->setPixmap(Icons::get(QString(":/icons/%1.svg").arg(icon)).pixmap(18, 18));
    if (kind == SeveralShown)
        buildSeveral();
    else if (l->adjustment)
        buildAdjustment(l);
    else if (l->fill)
        buildFill(l);
    else if (l->shape)
        buildShape(l);
    else
        buildLayerInfo(l);
    if (kind != SeveralShown) {
        if (!l->isGroup) {
            buildMaskSection(l);
        } else if (!l->mask.isNull()) {
            section("Mask", m_into);
            buildMaskSliders(l, false);
        }
        if (l->vmask) {
            section("Vector Mask", m_into);
            buildMaskSliders(l, true);
        }
        if (kind == Info || kind == ShapeShown) {
            buildAlign();
            const QString smart = "Layer|Smart Objects|Convert to Smart Object";
            if (l->text)
                buildQuickActions({{"Convert to Shape", "Type|Convert to Shape"}, {"Convert to Frame", "Type|Convert to Frame"},
                                   {"Warp Text", "Type|Warp Text…"}, {"Free Transform", "Edit|Free Transform"},
                                   {"Rasterize", "Type|Rasterize Type Layer"}, {"To Smart Object", smart}});
            else if (l->shape)
                buildQuickActions({{"Free Transform", "Edit|Free Transform"}, {"Rasterize", "Layer|Rasterize|Shape"},
                                   {"To Smart Object", smart}});
            else if (l->isGroup)
                buildQuickActions({{"Free Transform", "Edit|Free Transform"}, {"Ungroup", "Layer|Ungroup Layers"},
                                   {"Merge Group", "Layer|Merge Down"}, {"To Smart Object", smart}});
            else if (l->smart)
                buildQuickActions({{"Free Transform", "Edit|Free Transform"}, {"Rasterize", "Layer|Rasterize|Smart Object"}});
            else
                buildQuickActions({{"Remove Background", "Layer|Remove Background"}, {"Select Subject", "Select|Subject"},
                                   {"Free Transform", "Edit|Free Transform"}, {"To Smart Object", smart}});
        }
    }
    guardWheel();
    m_bodyLayout->addStretch();
}

void PropertiesPanel::buildAdjustment(Layer* l)
{
    const AdjKind k = l->adjustment->kind;
    m_title->setText(k == AdjKind::LiveFilter ? QString("Live Filter") : Adjustments::name(k));
    // Histograms show the whole image.
    m_editor = new AdjustmentEditor(k, l->adjustment->params, m_doc->image(), m_body);
    m_bodyLayout->addWidget(m_editor);
    const quint64 id = l->id();
    connect(m_editor, &AdjustmentEditor::changed, this, [this, id] {
        Layer* layer = m_doc ? m_doc->findLayer(id) : nullptr;
        if (!layer || !m_editor)
            return;
        AdjustmentData nd = m_editor->data();
        if (layer->adjustment->params.contains("stack")) // keep the nested adjustments
            nd.params["stack"] = layer->adjustment->params.value("stack");
        layer->adjustment = std::make_shared<AdjustmentData>(nd);
        m_refreshTimer->start();
        scheduleCommit("Modify " + Adjustments::name(m_editor->kind()) + " Layer");
    });
    connect(m_editor, &AdjustmentEditor::committed, this, [this] {
        if (m_commitTimer->isActive())
            m_commitTimer->start(50);
    });
    auto* row = new QHBoxLayout;
    auto* clip = new QPushButton(l->clipped ? "Unclip from Layer Below" : "Clip to Layer Below", m_body);
    clip->setToolTip("Affect only the layer directly below (Alt+Ctrl+G)");
    auto* reset = new QPushButton("Reset", m_body);
    row->addWidget(clip);
    row->addWidget(reset);
    row->addStretch();
    m_bodyLayout->addLayout(row);
    connect(clip, &QPushButton::clicked, this, [this, id] {
        if (Layer* layer = m_doc ? m_doc->findLayer(id) : nullptr) {
            m_shownKind = None;
            m_doc->setLayerClipped(layer, !layer->clipped);
        }
    });
    if (k != AdjKind::LiveFilter)
        buildNested(l);
    connect(reset, &QPushButton::clicked, this, [this, id, k] {
        if (Layer* layer = m_doc ? m_doc->findLayer(id) : nullptr) {
            if (k == AdjKind::LiveFilter)
                layer->adjustment = LiveFilter::make(LiveFilter::id(*layer->adjustment), {}, Qt::black, Qt::white);
            else
                layer->adjustment = std::make_shared<AdjustmentData>(AdjustmentData{k, Adjustments::defaults(k)});
            m_shownKind = None;
            m_doc->commit("Reset " + Adjustments::name(k));
        }
    });
}

void PropertiesPanel::buildFill(Layer* l)
{
    const quint64 id = l->id();
    const FillData f = *l->fill;
    static const char* titles[3] = {"Solid Color Fill", "Gradient Fill", "Pattern Fill"};
    m_title->setText(titles[f.type]);
    auto* form = new QFormLayout;
    m_bodyLayout->addLayout(form);
    // Change the fill, preview it, and record one step a moment later.
    auto apply = [this, id](const std::function<void(FillData&)>& fn) {
        Layer* layer = m_doc ? m_doc->findLayer(id) : nullptr;
        if (!layer || !layer->fill)
            return;
        FillData d = *layer->fill;
        fn(d);
        layer->fill = std::make_shared<FillData>(d);
        m_doc->refresh();
        scheduleCommit("Modify Fill Layer");
    };
    auto pickColor = [this, apply](QToolButton* b, const QColor& initial, const std::function<void(FillData&, QColor)>& set) {
        connect(b, &QToolButton::clicked, this, [this, b, initial, apply, set] {
            const QColor c = ColorPickerDialog::getColor(initial, this, "Choose a Color");
            if (!c.isValid())
                return;
            QPixmap pm(50, 14);
            pm.fill(c);
            b->setIcon(pm);
            apply([&](FillData& d) { set(d, c); });
        });
    };
    if (f.type == FillData::Solid) {
        auto* b = colorButton(m_body, f.color);
        form->addRow("Color:", b);
        pickColor(b, f.color, [](FillData& d, QColor c) { d.color = c; });
    } else if (f.type == FillData::Gradient) {
        auto* bar = new QToolButton(m_body);
        bar->setIconSize(QSize(130, 18));
        bar->setToolTip("Change the gradient");
        auto paint = [bar](const FillData& d) { bar->setIcon(QIcon(QPixmap::fromImage(GradientLibrary::swatch(d.stops, QSize(130, 18))))); };
        paint(f);
        form->addRow("Gradient:", bar);
        connect(bar, &QToolButton::clicked, this, [this, id, apply, paint] {
            Layer* layer = m_doc ? m_doc->findLayer(id) : nullptr;
            if (!layer || !layer->fill)
                return;
            const FillData before = *layer->fill;
            auto put = [&](const GradientDef& g) {
                apply([&](FillData& d) { d.setGradient(g); });
                FillData shown = before;
                shown.setGradient(g);
                paint(shown);
            };
            GradientDef g = before.gradientDef();
            if (GradientDialog::edit(g, this, Qt::black, Qt::white, put))
                put(g);
            else
                apply([&](FillData& d) { d.gradient = before.gradient; d.stops = before.stops; });
        });
        auto* c1 = colorButton(m_body, f.stops.isEmpty() ? Qt::black : f.stops.first().second);
        auto* c2 = colorButton(m_body, f.stops.isEmpty() ? Qt::white : f.stops.last().second);
        form->addRow("Start color:", c1);
        form->addRow("End color:", c2);
        pickColor(c1, f.stops.isEmpty() ? QColor(Qt::black) : f.stops.first().second,
                  [](FillData& d, QColor c) { d.setEndColor(false, c); });
        pickColor(c2, f.stops.isEmpty() ? QColor(Qt::white) : f.stops.last().second,
                  [](FillData& d, QColor c) { d.setEndColor(true, c); });
        auto* style = new QComboBox(m_body);
        style->addItems({"Linear", "Radial", "Angle", "Reflected", "Diamond"});
        style->setCurrentIndex(f.gradientStyle);
        form->addRow("Style:", style);
        connect(style, &QComboBox::currentIndexChanged, this, [apply](int i) { apply([i](FillData& d) { d.gradientStyle = i; }); });
        auto* angle = new QSpinBox(m_body);
        angle->setRange(-180, 180);
        angle->setSuffix("°");
        angle->setValue(int(f.angle));
        form->addRow("Angle:", angle);
        connect(angle, &QSpinBox::valueChanged, this, [apply](int v) { apply([v](FillData& d) { d.angle = v; }); });
        auto* scale = new QSpinBox(m_body);
        scale->setRange(10, 1000);
        scale->setSuffix("%");
        scale->setValue(int(f.scale));
        form->addRow("Scale:", scale);
        connect(scale, &QSpinBox::valueChanged, this, [apply](int v) { apply([v](FillData& d) { d.scale = v; }); });
        auto* rev = new QCheckBox("Reverse", m_body);
        rev->setChecked(f.reverse);
        form->addRow(rev);
        connect(rev, &QCheckBox::toggled, this, [apply](bool on) { apply([on](FillData& d) { d.reverse = on; }); });
        auto* align = new QCheckBox("Align with layer", m_body);
        align->setToolTip("On: the gradient stretches across the shape or the part the mask shows.\nOff: it stretches across the whole canvas.");
        align->setChecked(f.alignLayer);
        form->addRow(align);
        connect(align, &QCheckBox::toggled, this, [apply](bool on) { apply([on](FillData& d) { d.alignLayer = on; }); });
    } else {
        auto* pat = new QComboBox(m_body);
        pat->setIconSize(QSize(24, 24));
        int current = -1;
        for (int i = 0; i < int(Patterns::all().size()); ++i) {
            pat->addItem(QIcon(QPixmap::fromImage(Patterns::thumbnail(i, 24))), Patterns::at(i).name);
            if (Patterns::at(i).name == f.patternName)
                current = i;
        }
        if (current >= 0)
            pat->setCurrentIndex(current);
        form->addRow("Pattern:", pat);
        connect(pat, &QComboBox::currentIndexChanged, this, [apply](int i) {
            apply([i](FillData& d) {
                d.pattern = Patterns::at(i).image;
                d.patternName = Patterns::at(i).name;
            });
        });
        auto* scale = new QSpinBox(m_body);
        scale->setRange(1, 1000);
        scale->setSuffix("%");
        scale->setValue(int(f.scale));
        form->addRow("Scale:", scale);
        connect(scale, &QSpinBox::valueChanged, this, [apply](int v) { apply([v](FillData& d) { d.scale = v; }); });
    }
}

void PropertiesPanel::buildShape(Layer* l)
{
    const quint64 id = l->id();
    const ShapeData sd = Shapes::current(*l);
    static const char* titles[] = {"Shape", "Rectangle", "Ellipse", "Triangle", "Polygon", "Line"};
    m_title->setText(QString("%1 Properties").arg(titles[std::clamp(sd.kind, 0, 5)]));
    auto apply = [this, id](const std::function<void(ShapeData&)>& fn) {
        Layer* layer = m_doc ? m_doc->findLayer(id) : nullptr;
        if (!layer || !layer->shape)
            return;
        ShapeData d = Shapes::current(*layer);
        fn(d);
        const QRect before = layer->bounds();
        Shapes::render(layer, d, m_doc->size());
        m_doc->refresh(before.united(layer->bounds()).intersected(QRect(QPoint(0, 0), m_doc->size())));
        scheduleCommit("Modify Shape");
    };
    buildTransform(l);
    QVBoxLayout* look = nullptr;
    section("Appearance", look);
    auto* form = new QFormLayout;
    look->addLayout(form);
    auto num = [this](double v, int min, int max) {
        auto* sb = new QSpinBox(m_body);
        sb->setRange(min, max);
        sb->setSuffix(" px");
        sb->setValue(int(std::lround(v)));
        sb->setKeyboardTracking(false);
        return sb;
    };
    if (sd.kind == 1) {
        auto* r = num(sd.radius, 0, 10000);
        form->addRow("Corner radius:", r);
        connect(r, &QSpinBox::valueChanged, this, [apply](int v) {
            apply([v](ShapeData& d) { d.radius = v; d.path = Shapes::rectangle(d.box, v); });
        });
    } else if (sd.kind == 4) {
        auto* sides = new QSpinBox(m_body);
        sides->setRange(3, 100);
        sides->setValue(sd.sides);
        form->addRow("Sides:", sides);
        connect(sides, &QSpinBox::valueChanged, this, [apply](int v) {
            apply([v](ShapeData& d) { d.sides = v; d.path = Shapes::polygon(d.box, v, d.starRatio); });
        });
    }
    auto* app = form;
    auto colorRow = [this, app, apply](const QString& label, bool on, const QColor& c,
                                       const std::function<void(ShapeData&, bool)>& setOn,
                                       const std::function<void(ShapeData&, QColor)>& setColor) {
        auto* row = new QHBoxLayout;
        auto* check = new QCheckBox(m_body);
        check->setChecked(on);
        auto* b = colorButton(m_body, c);
        row->addWidget(check);
        row->addWidget(b, 1);
        app->addRow(label, row);
        connect(check, &QCheckBox::toggled, this, [apply, setOn](bool v) { apply([&](ShapeData& d) { setOn(d, v); }); });
        connect(b, &QToolButton::clicked, this, [this, b, c, apply, setColor] {
            const QColor nc = ColorPickerDialog::getColor(c, this, "Choose a Color");
            if (!nc.isValid())
                return;
            QPixmap pm(50, 14);
            pm.fill(nc);
            b->setIcon(pm);
            apply([&](ShapeData& d) { setColor(d, nc); });
        });
    };
    colorRow("Fill:", sd.fillEnabled, sd.fill.type == FillData::Solid ? sd.fill.color : QColor(Qt::gray),
             [](ShapeData& d, bool v) { d.fillEnabled = v; },
             [](ShapeData& d, QColor c) { d.fill.type = FillData::Solid; d.fill.color = c; });
    colorRow("Stroke:", sd.stroke.enabled, sd.stroke.color, [](ShapeData& d, bool v) { d.stroke.enabled = v; },
             [](ShapeData& d, QColor c) { d.stroke.color = c; d.stroke.enabled = true; });
    auto* sw = new QSpinBox(m_body);
    sw->setRange(0, 1000);
    sw->setSuffix(" px");
    sw->setValue(int(std::lround(sd.stroke.width)));
    app->addRow("Stroke width:", sw);
    connect(sw, &QSpinBox::valueChanged, this, [apply](int v) { apply([v](ShapeData& d) { d.stroke.width = v; }); });
    auto* align = new QComboBox(m_body);
    align->addItems({"Inside", "Center", "Outside"});
    align->setCurrentIndex(sd.stroke.align);
    app->addRow("Stroke align:", align);
    connect(align, &QComboBox::currentIndexChanged, this, [apply](int v) { apply([v](ShapeData& d) { d.stroke.align = v; }); });
    auto* dash = new QComboBox(m_body);
    dash->addItems({"Solid", "Dashed", "Dotted"});
    dash->setCurrentIndex(sd.stroke.dash.isEmpty() ? 0 : sd.stroke.dash.size() >= 2 && sd.stroke.dash[0] < 1 ? 2 : 1);
    app->addRow("Stroke type:", dash);
    connect(dash, &QComboBox::currentIndexChanged, this, [apply](int v) {
        apply([v](ShapeData& d) {
            d.stroke.dash = v == 0 ? QVector<qreal>() : v == 1 ? QVector<qreal>{4, 2} : QVector<qreal>{0.01, 2};
            if (v == 2)
                d.stroke.cap = 1;
        });
    });
}

QWidget* PropertiesPanel::section(const QString& name, QVBoxLayout*& content, const QString& title)
{
    auto* box = new QWidget(m_body);
    auto* v = new QVBoxLayout(box);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(4);
    auto* head = new QToolButton(box);
    head->setText(QString(title.isEmpty() ? name : title).replace("&", "&&"));
    head->setCheckable(true);
    head->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    head->setAutoRaise(true);
    head->setStyleSheet("QToolButton { font-weight: bold; border: none; padding: 4px 0; }");
    head->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* body = new QWidget(box);
    content = new QVBoxLayout(body);
    content->setContentsMargins(8, 0, 0, 6);
    content->setSpacing(6);
    v->addWidget(head);
    v->addWidget(body);
    auto* line = new QFrame(box);
    line->setFrameShape(QFrame::HLine);
    line->setStyleSheet("color: #3a3a3a;");
    v->addWidget(line);
    const QString key = "properties/folded/" + name;
    const bool open = !QSettings().value(key, false).toBool();
    head->setChecked(open);
    head->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
    body->setVisible(open);
    connect(head, &QToolButton::toggled, box, [head, body, key](bool on) {
        head->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
        body->setVisible(on);
        QSettings().setValue(key, !on);
    });
    m_bodyLayout->addWidget(box);
    return box;
}

// The document page: canvas size and colour setup, rulers and grids, guides and quick actions.
// "Constrain proportions" below a W and an H field; remembered under `key`.
QCheckBox* PropertiesPanel::proportionBox(const QString& key, bool standard)
{
    auto* box = new QCheckBox("Constrain proportions", m_body);
    box->setObjectName("propsConstrain");
    box->setToolTip("Change the width or the height, and the other one follows so that the proportions stay the same");
    box->setChecked(QSettings().value(key, standard).toBool());
    connect(box, &QCheckBox::toggled, this, [key](bool on) { QSettings().setValue(key, on); });
    return box;
}

void PropertiesPanel::buildDocument()
{
    m_title->setText("Document");
    Document* d = m_doc;
    // A button that mirrors a checkable menu command (it stays in step when the menu is used).
    auto commandButton = [this](const QString& icon, const QString& tip, const QString& path) {
        QToolButton* b = iconButton(icon, tip);
        QAction* a = m_findAction ? m_findAction(path) : nullptr;
        b->setEnabled(a != nullptr);
        if (a) {
            b->setChecked(a->isChecked());
            connect(a, &QAction::toggled, b, [b](bool on) {
                const QSignalBlocker block(b);
                b->setChecked(on);
            });
            connect(b, &QToolButton::clicked, a, [a, b] {
                a->trigger();
                const QSignalBlocker block(b);
                b->setChecked(a->isChecked());
            });
        }
        return b;
    };
    auto run = [this](const QString& path) { runCommand(path); };

    // ---- Canvas
    QVBoxLayout* c = nullptr;
    section("Canvas", c);
    auto* sizeRow = new QGridLayout;
    sizeRow->setHorizontalSpacing(6);
    QCheckBox* link = proportionBox("properties/canvasLink", false);
    auto* w = new ScrubField("W", 1, 300000, " px", false, m_body);
    auto* h = new ScrubField("H", 1, 300000, " px", false, m_body);
    auto* x = new ScrubField("X", 0, 0, " px", false, m_body);
    auto* y = new ScrubField("Y", 0, 0, " px", false, m_body);
    for (ScrubField* f : {w, h, x, y}) {
        f->setFieldWidth(72);
        f->setScrubStep(1);
    }
    w->setObjectName("propsCanvasW");
    h->setObjectName("propsCanvasH");
    w->setValue(d->width());
    h->setValue(d->height());
    x->setEnabled(false);
    y->setEnabled(false);
    w->setToolTip("Canvas width: new canvas around the picture (from the center)");
    h->setToolTip("Canvas height: new canvas around the picture (from the center)");
    sizeRow->addWidget(w, 0, 0);
    sizeRow->addWidget(x, 0, 1);
    sizeRow->addWidget(h, 1, 0);
    sizeRow->addWidget(y, 1, 1);
    sizeRow->addWidget(link, 2, 0, 1, 2);
    c->addLayout(sizeRow);
    const QSize docSize = d->size();
    // The other field follows at once, also while dragging on a label.
    auto follow = [w, h, link, docSize](bool widthChanged) {
        if (!link->isChecked() || docSize.isEmpty())
            return;
        if (widthChanged)
            h->setValue(int(std::lround(w->value() * double(docSize.height()) / docSize.width())));
        else
            w->setValue(int(std::lround(h->value() * double(docSize.width()) / docSize.height())));
    };
    auto applySize = [this, w, h, docSize, follow](bool widthChanged) {
        if (QSize(w->value(), h->value()) == docSize)
            return; // just clicked through the field
        follow(widthChanged);
        const QSize size(w->value(), h->value());
        if (size != docSize)
            emit canvasSizeRequested(size, m_canvasFill);
    };
    connect(w, &ScrubField::valueChanged, this, [follow] { follow(true); });
    connect(h, &ScrubField::valueChanged, this, [follow] { follow(false); });
    connect(w, &ScrubField::editingFinished, this, [applySize] { applySize(true); });
    connect(h, &ScrubField::editingFinished, this, [applySize] { applySize(false); });
    // Portrait / landscape: swaps the canvas width and height.
    auto* orient = new QHBoxLayout;
    auto* portrait = iconButton(":/icons/portrait.svg", "Portrait (taller than wide)");
    auto* landscape = iconButton(":/icons/landscape.svg", "Landscape (wider than tall)");
    portrait->setChecked(docSize.height() > docSize.width());
    landscape->setChecked(docSize.width() >= docSize.height());
    orient->addStretch();
    orient->addWidget(portrait);
    orient->addWidget(landscape);
    orient->addStretch();
    c->addLayout(orient);
    auto swap = [this, docSize](bool wantPortrait) {
        if ((docSize.height() > docSize.width()) != wantPortrait && docSize.width() != docSize.height())
            emit canvasSizeRequested(docSize.transposed(), m_canvasFill);
        m_shownKind = None;
        rebuild();
    };
    connect(portrait, &QToolButton::clicked, this, [swap] { swap(true); });
    connect(landscape, &QToolButton::clicked, this, [swap] { swap(false); });
    auto* res = new QLabel(QString("Resolution: %1 pixels/inch").arg(QString::number(d->dpi(), 'g', 4)), m_body);
    res->setAlignment(Qt::AlignCenter);
    c->addWidget(res);
    auto* form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignRight);
    auto* mode = new QComboBox(m_body);
    const QStringList modes = {"Bitmap…", "Grayscale", "Duotone…", "Indexed Color…", "RGB Color", "CMYK Color", "Lab Color"};
    const int modeValues[] = {int(ColorMode::Bitmap), int(ColorMode::Grayscale), int(ColorMode::Duotone), int(ColorMode::Indexed),
                              int(ColorMode::RGB), int(ColorMode::CMYK), int(ColorMode::Lab)};
    const ColorSetup& cs = Channels::setup(d);
    for (int i = 0; i < modes.size(); ++i) {
        mode->addItem(QString(modes[i]).remove(QChar(0x2026)), modes[i]);
        if (modeValues[i] == int(cs.mode))
            mode->setCurrentIndex(i);
    }
    connect(mode, qOverload<int>(&QComboBox::activated), this, [this, mode, run](int i) {
        run("Image|Mode|" + mode->itemData(i).toString());
        m_shownKind = None;
        rebuild();
    });
    form->addRow("Mode", mode);
    auto* bits = new QComboBox(m_body);
    for (int b : {8, 16, 32})
        bits->addItem(QString("%1 Bits/Channel").arg(b), b);
    bits->setCurrentIndex(cs.depth == 16 ? 1 : cs.depth == 32 ? 2 : 0);
    connect(bits, qOverload<int>(&QComboBox::activated), this, [this, bits, run](int i) {
        run("Image|Mode|" + bits->itemText(i));
        m_shownKind = None;
        rebuild();
    });
    form->addRow(QString(), bits);
    // Fill: the colour new canvas gets when W/H above make it bigger.
    auto* fillRow = new QHBoxLayout;
    auto* swatch = new QToolButton(m_body);
    swatch->setFixedSize(22, 22);
    auto paintSwatch = [swatch](const QColor& col) {
        QPixmap pm(18, 18);
        if (col.alpha() == 0) {
            pm.fill(Qt::white);
            QPainter p(&pm);
            p.fillRect(0, 0, 9, 9, QColor(200, 200, 200));
            p.fillRect(9, 9, 9, 9, QColor(200, 200, 200));
        } else {
            pm.fill(col);
        }
        swatch->setIcon(pm);
    };
    paintSwatch(m_canvasFill);
    auto* fill = new QComboBox(m_body);
    fill->addItems({"White", "Black", "Transparent", "Custom…"});
    fill->setCurrentIndex(m_canvasFill == QColor(Qt::white) ? 0 : m_canvasFill == QColor(Qt::black) ? 1
                          : m_canvasFill.alpha() == 0 ? 2 : 3);
    fill->setToolTip("Color of new canvas when the width or height above grows");
    auto pickCustom = [this, paintSwatch] {
        const QColor col = QColorDialog::getColor(m_canvasFill, this, "Canvas Fill");
        if (col.isValid()) {
            m_canvasFill = col;
            paintSwatch(col);
        }
    };
    connect(fill, qOverload<int>(&QComboBox::activated), this, [this, paintSwatch, pickCustom](int i) {
        if (i == 3) {
            pickCustom();
            return;
        }
        m_canvasFill = i == 0 ? QColor(Qt::white) : i == 1 ? QColor(Qt::black) : QColor(Qt::transparent);
        paintSwatch(m_canvasFill);
    });
    connect(swatch, &QToolButton::clicked, this, [pickCustom, fill] {
        pickCustom();
        fill->setCurrentIndex(3);
    });
    fillRow->addWidget(swatch);
    fillRow->addWidget(fill, 1);
    form->addRow("Fill", fillRow);
    c->addLayout(form);

    // ---- Rulers & Grids
    QVBoxLayout* rg = nullptr;
    section("Rulers & Grids", rg);
    auto* rgRow = new QHBoxLayout;
    rgRow->addWidget(commandButton(":/icons/props-rulers.svg", "Rulers (Ctrl+R)", "View|Rulers"));
    rgRow->addWidget(commandButton(":/icons/props-grid.svg", "Grid (Ctrl+')", "View|Show|Grid"));
    rgRow->addWidget(commandButton(":/icons/props-pixelgrid.svg", "Pixel Grid (when zoomed in a long way)", "View|Pixel Grid"));
    auto* units = new QComboBox(m_body);
    units->addItems({"Pixels", "Inches", "Centimeters", "Millimeters", "Points", "Picas", "Percent"});
    units->setCurrentIndex(std::clamp(Preferences::get().rulerUnits, 0, 6));
    units->setToolTip("Ruler units");
    connect(units, qOverload<int>(&QComboBox::activated), this, [](int i) {
        Prefs p = Preferences::get();
        p.rulerUnits = i;
        Preferences::instance()->set(p);
    });
    rgRow->addStretch();
    rgRow->addWidget(units);
    rg->addLayout(rgRow);

    // ---- Guides
    QVBoxLayout* gd = nullptr;
    section("Guides", gd);
    auto* gRow = new QHBoxLayout;
    gRow->addWidget(commandButton(":/icons/props-guides.svg", "Show Guides (Ctrl+;)", "View|Show|Guides"));
    gRow->addWidget(commandButton(":/icons/props-guides-lock.svg", "Lock Guides (Alt+Ctrl+;)", "View|Lock Guides"));
    gRow->addWidget(commandButton(":/icons/props-guides-smart.svg", "Smart Guides", "View|Show|Smart Guides"));
    gRow->addStretch();
    auto* style = new QComboBox(m_body);
    for (int i = 0; i < 2; ++i) {
        QPixmap pm(56, 12);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setPen(QPen(Preferences::get().guideColor, 2, i ? Qt::DashLine : Qt::SolidLine));
        p.drawLine(2, 6, 54, 6);
        p.end();
        style->addItem(QIcon(pm), QString());
        style->setItemData(i, i ? "Dashed lines" : "Lines", Qt::ToolTipRole);
    }
    style->setIconSize(QSize(56, 12));
    style->setCurrentIndex(std::clamp(Preferences::get().guideStyle, 0, 1));
    style->setToolTip("Guide style (the color is in Preferences > Guides, Grid & Slices)");
    connect(style, qOverload<int>(&QComboBox::activated), this, [](int i) {
        Prefs p = Preferences::get();
        p.guideStyle = i;
        Preferences::instance()->set(p);
    });
    gRow->addWidget(style);
    gd->addLayout(gRow);
    auto* layout = new QPushButton("New Guide Layout…", m_body);
    connect(layout, &QPushButton::clicked, this, [run] { run("View|New Guide Layout…"); });
    gd->addWidget(layout);

    // ---- Quick Actions
    QVBoxLayout* qa = nullptr;
    section("Quick Actions", qa);
    auto* grid = new QGridLayout;
    grid->setSpacing(6);
    auto quick = [this, grid](const QString& text, int r, int col, const std::function<void()>& fn) {
        auto* b = new QPushButton(text, m_body);
        b->setMinimumHeight(26);
        connect(b, &QPushButton::clicked, this, fn);
        grid->addWidget(b, r, col);
    };
    quick("Image Size", 0, 0, [run] { run("Image|Image Size…"); });
    quick("Crop", 0, 1, [this, run] {
        if (m_doc && m_doc->hasSelection())
            run("Image|Crop");
        else
            emit cropToolRequested();
    });
    quick("Trim", 1, 0, [run] { run("Image|Trim…"); });
    quick("Rotate", 1, 1, [run] { run("Image|Image Rotation|Arbitrary…"); });
    qa->addLayout(grid);
}

void PropertiesPanel::buildMaskSection(Layer* l)
{
    if (l->liveMask) {
        section("Live Mask", m_into);
        auto* row = new QHBoxLayout;
        auto* edit = new QPushButton("Edit\u2026", m_body);
        edit->setToolTip("Which brightness, colors or details this layer shows on");
        auto* on = new QPushButton(l->liveMask->enabled ? "Disable" : "Enable", m_body);
        auto* bake = new QPushButton("To Layer Mask", m_body);
        bake->setToolTip("Turn it into an ordinary mask you can paint on (it no longer follows the picture)");
        for (auto [b, path] : {std::pair{edit, "Layer|Live Mask|Edit Live Mask\u2026"}, std::pair{on, "Layer|Live Mask|Disable / Enable"},
                               std::pair{bake, "Layer|Live Mask|Convert to Layer Mask"}}) {
            row->addWidget(b);
            const QString p = QString::fromUtf8(path);
            connect(b, &QPushButton::clicked, this, [this, p] {
                if (QAction* a = m_findAction ? m_findAction(p) : nullptr) {
                    m_shownKind = None;
                    a->trigger();
                }
            });
        }
        row->addStretch();
        m_into->addLayout(row);
    }
    const bool hasMask = !l->mask.isNull() || l->isSpecial();
    if (!hasMask)
        return;
    const quint64 id = l->id();
    section("Mask", m_into);
    buildMaskSliders(l, false);
    auto* grid = new QGridLayout;
    m_into->addLayout(grid);
    auto* edit = new QCheckBox("Paint on the mask", m_body);
    edit->setChecked(m_doc->maskEditing());
    edit->setToolTip("When on, painting tools change the mask: black hides, white shows. "
                     "You can also click the mask thumbnail in the Layers panel.");
    grid->addWidget(edit, 0, 0, 1, 2);
    connect(edit, &QCheckBox::toggled, this, [this](bool on) { if (m_doc) m_doc->setMaskEditing(on); });
    auto withLayer = [this, id](const std::function<void(Layer*)>& fn, const QString& name) {
        Layer* layer = m_doc ? m_doc->findLayer(id) : nullptr;
        if (!layer)
            return;
        fn(layer);
        m_shownKind = None;
        m_doc->commit(name);
    };
    auto* invert = new QPushButton("Invert", m_body);
    auto* disable = new QPushButton(l->mask.enabled ? "Disable" : "Enable", m_body);
    grid->addWidget(invert, 1, 0);
    grid->addWidget(disable, 1, 1);
    connect(invert, &QPushButton::clicked, this, [this, withLayer] {
        withLayer([this](Layer* layer) {
            layer->mask.ensureCovers(QRect(QPoint(0, 0), m_doc->size()));
            layer->mask.image.invertPixels();
            layer->mask.defaultColor = uchar(255 - layer->mask.defaultColor);
        }, "Invert Mask");
    });
    connect(disable, &QPushButton::clicked, this, [withLayer] {
        withLayer([](Layer* layer) { layer->mask.enabled = !layer->mask.enabled; }, "Disable Layer Mask");
    });
    if (!l->isSpecial()) {
        auto* apply = new QPushButton("Apply", m_body);
        auto* del = new QPushButton("Delete", m_body);
        apply->setToolTip("Bake the mask into the layer's transparency and remove it");
        grid->addWidget(apply, 2, 0);
        grid->addWidget(del, 2, 1);
        connect(apply, &QPushButton::clicked, this, [this, withLayer] {
            withLayer([this](Layer* layer) {
                if (layer->image.isNull())
                    return;
                QImage img = layer->image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                const LayerMask baked = layer->mask.baked(); // with its density and feather
                for (int y = 0; y < img.height(); ++y) {
                    QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
                    for (int x = 0; x < img.width(); ++x) {
                        const int m = layer->mask.enabled ? baked.valueAt(x + layer->offset.x(), y + layer->offset.y()) : 255;
                        const QRgb p = line[x];
                        line[x] = qRgba(qRed(p) * m / 255, qGreen(p) * m / 255, qBlue(p) * m / 255, qAlpha(p) * m / 255);
                    }
                }
                layer->image = img;
                layer->mask = LayerMask();
                m_doc->setMaskEditing(false);
            }, "Apply Layer Mask");
        });
        connect(del, &QPushButton::clicked, this, [this, withLayer] {
            withLayer([this](Layer* layer) {
                layer->mask = LayerMask();
                m_doc->setMaskEditing(false);
            }, "Delete Layer Mask");
        });
    }
    auto* toSel = new QPushButton("Load as Selection", m_body);
    grid->addWidget(toSel, 3, 0, 1, 2);
    connect(toSel, &QPushButton::clicked, this, [this, id] {
        Layer* layer = m_doc ? m_doc->findLayer(id) : nullptr;
        if (!layer)
            return;
        QImage sel(m_doc->size(), QImage::Format_Grayscale8);
        for (int y = 0; y < sel.height(); ++y) {
            uchar* o = sel.scanLine(y);
            for (int x = 0; x < sel.width(); ++x)
                o[x] = layer->mask.valueAt(x, y);
        }
        m_doc->setSelection(sel, "Load Selection");
    });
}

void PropertiesPanel::buildMaskSliders(Layer* l, bool vector)
{
    const quint64 id = l->id();
    const QString what = vector ? "Vector Mask" : "Layer Mask";
    auto* grid = new QGridLayout;
    grid->setColumnStretch(1, 1);
    m_into->addLayout(grid);
    auto density = [vector](const Layer* layer) -> double {
        return vector ? (layer->vmask ? layer->vmask->density : 255) / 2.55 : layer->mask.density / 2.55;
    };
    auto feather = [vector](const Layer* layer) -> double {
        return vector ? (layer->vmask ? layer->vmask->feather : 0) : layer->mask.feather;
    };
    auto apply = [this, id, vector](double density255, double featherPx) { // negative = leave as it is
        Layer* layer = m_doc ? m_doc->findLayer(id) : nullptr;
        if (!layer || layer->isLocked(Layer::LockAll) || (vector && !layer->vmask))
            return;
        if (vector) {
            const VectorMask& v = *layer->vmask;
            layer->vmask = VectorMask::make(v.path, v.invert, v.enabled, density255 < 0 ? v.density : uchar(density255),
                                            featherPx < 0 ? v.feather : featherPx);
        } else {
            if (density255 >= 0)
                layer->mask.density = uchar(density255);
            if (featherPx >= 0)
                layer->mask.feather = featherPx;
        }
        m_refreshTimer->start();
    };
    // Feather runs on a curve: most uses need only a few pixels, but it goes up to 1000.
    auto toSlider = [](double px) { return int(std::lround(std::sqrt(px / 1000.0) * 1000)); };
    auto fromSlider = [](int v) { return std::round(v / 1000.0 * (v / 1000.0) * 10000.0) / 10.0; };
    for (int row = 0; row < 2; ++row) {
        const bool isFeather = row == 1;
        auto* slider = new QSlider(Qt::Horizontal, m_body);
        slider->setRange(0, isFeather ? 1000 : 100);
        slider->setMinimumWidth(80);
        auto* spin = new QDoubleSpinBox(m_body);
        spin->setRange(0, isFeather ? 1000 : 100);
        spin->setDecimals(isFeather ? 1 : 0);
        spin->setSuffix(isFeather ? " px" : "%");
        spin->setFixedWidth(70);
        spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
        spin->setKeyboardTracking(false);
        const QString tip = isFeather ? "Softens the edge of the mask. The painted mask itself stays as it is, so you can change this any time."
                                      : "How strongly the mask hides: at 100% black hides fully, at 0% the mask has no effect.";
        slider->setToolTip(tip);
        spin->setToolTip(tip);
        grid->addWidget(new QLabel(isFeather ? "Feather" : "Density", m_body), row, 0);
        grid->addWidget(slider, row, 1);
        grid->addWidget(spin, row, 2);
        auto load = [=](const Layer* layer) {
            const QSignalBlocker b1(slider), b2(spin);
            const double v = isFeather ? feather(layer) : density(layer);
            spin->setValue(v);
            slider->setValue(isFeather ? toSlider(v) : int(std::lround(v)));
        };
        load(l);
        m_loaders.push_back(load);
        const QString step = what + (isFeather ? " Feather" : " Density");
        auto change = [this, apply, isFeather, step](double v) {
            isFeather ? apply(-1, v) : apply(std::round(v * 2.55), -1);
            scheduleCommit(step);
        };
        connect(slider, &QSlider::valueChanged, this, [=](int v) {
            const QSignalBlocker b(spin);
            const double value = isFeather ? fromSlider(v) : v;
            spin->setValue(value);
            change(value);
        });
        connect(spin, &QDoubleSpinBox::valueChanged, this, [=](double v) {
            const QSignalBlocker b(slider);
            slider->setValue(isFeather ? toSlider(v) : int(std::lround(v)));
            change(v);
        });
    }
}

// Nested adjustments: more adjustments inside this adjustment layer, applied in order after it.
void PropertiesPanel::buildNested(Layer* l)
{
    const quint64 id = l->id();
    auto* head = new QLabel("<b>Nested adjustments</b>", m_body);
    head->setToolTip("More adjustments inside this layer. They use its mask, opacity and blend mode.");
    m_bodyLayout->addSpacing(6);
    m_bodyLayout->addWidget(head);
    const QJsonArray stack = l->adjustment->params.value("stack").toArray();
    auto change = [this, id](const std::function<void(QJsonArray&)>& fn, const QString& history) {
        Layer* layer = m_doc ? m_doc->findLayer(id) : nullptr;
        if (!layer || !layer->adjustment)
            return;
        AdjustmentData d = *layer->adjustment;
        QJsonArray st = d.params.value("stack").toArray();
        fn(st);
        if (st.isEmpty())
            d.params.remove("stack");
        else
            d.params["stack"] = st;
        layer->adjustment = std::make_shared<AdjustmentData>(d);
        m_shownKind = None;
        m_doc->commit(history);
    };
    for (int i = 0; i < stack.size(); ++i) {
        const QJsonObject o = stack[i].toObject();
        const AdjKind k = AdjKind(o.value("kind").toInt());
        auto* row = new QHBoxLayout;
        auto* on = new QCheckBox(Adjustments::name(k), m_body);
        on->setChecked(o.value("on").toBool(true));
        on->setToolTip("Show or hide this nested adjustment");
        auto* edit = new QPushButton("Edit…", m_body);
        auto* up = new QPushButton(QString::fromUtf8("\u2191"), m_body);
        up->setToolTip("Apply earlier");
        up->setFixedWidth(26);
        up->setEnabled(i > 0);
        auto* del = new QPushButton(QString::fromUtf8("\u2715"), m_body);
        del->setToolTip("Remove");
        del->setFixedWidth(26);
        row->addWidget(on, 1);
        row->addWidget(edit);
        row->addWidget(up);
        row->addWidget(del);
        m_bodyLayout->addLayout(row);
        connect(on, &QCheckBox::toggled, this, [change, i](bool v) {
            change([i, v](QJsonArray& st) { QJsonObject o = st[i].toObject(); o["on"] = v; st[i] = o; }, "Toggle Nested Adjustment");
        });
        connect(up, &QPushButton::clicked, this, [change, i] {
            change([i](QJsonArray& st) { const QJsonValue a = st[i]; st[i] = st[i - 1]; st[i - 1] = a; }, "Reorder Nested Adjustments");
        });
        connect(del, &QPushButton::clicked, this, [change, i] {
            change([i](QJsonArray& st) { st.removeAt(i); }, "Remove Nested Adjustment");
        });
        connect(edit, &QPushButton::clicked, this, [this, id, i, k, o] {
            // A small window with the usual controls; the canvas previews every change.
            QDialog dlg(this);
            dlg.setWindowTitle(Adjustments::name(k) + " (nested)");
            auto* ed = new AdjustmentEditor(k, o.value("params").toObject(), m_doc->image(), &dlg);
            auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
            auto* lay = new QVBoxLayout(&dlg);
            lay->addWidget(ed);
            lay->addWidget(box);
            connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
            connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
            Layer* layer = m_doc->findLayer(id);
            if (!layer || !layer->adjustment)
                return;
            const AdjustmentData before = *layer->adjustment;
            auto setParams = [this, id, i](const QJsonObject& params) {
                Layer* ly = m_doc->findLayer(id);
                if (!ly || !ly->adjustment)
                    return;
                AdjustmentData d = *ly->adjustment;
                QJsonArray st = d.params.value("stack").toArray();
                if (i >= st.size())
                    return;
                QJsonObject so = st[i].toObject();
                so["params"] = params;
                st[i] = so;
                d.params["stack"] = st;
                ly->adjustment = std::make_shared<AdjustmentData>(d);
                m_doc->refresh();
            };
            connect(ed, &AdjustmentEditor::changed, &dlg, [ed, setParams] { setParams(ed->params()); });
            if (dlg.exec() == QDialog::Accepted) {
                setParams(ed->params());
                m_shownKind = None;
                m_doc->commit("Modify Nested " + Adjustments::name(k));
            } else if (Layer* ly = m_doc->findLayer(id)) {
                ly->adjustment = std::make_shared<AdjustmentData>(before);
                m_doc->refresh();
            }
        });
    }
    auto* add = new QComboBox(m_body);
    add->addItem("Add nested adjustment…", -1);
    for (int k = 0; k < int(AdjKind::Count); ++k)
        if (Adjustments::Processor::canNest(AdjKind(k)))
            add->addItem(Adjustments::name(AdjKind(k)), k);
    m_bodyLayout->addWidget(add);
    connect(add, qOverload<int>(&QComboBox::activated), this, [add, change](int idx) {
        const int k = add->itemData(idx).toInt();
        if (k < 0)
            return;
        change([k](QJsonArray& st) {
            st.append(QJsonObject{{"kind", k}, {"params", Adjustments::defaults(AdjKind(k))}, {"on", true}});
        }, "Add Nested " + Adjustments::name(AdjKind(k)));
    });
}
