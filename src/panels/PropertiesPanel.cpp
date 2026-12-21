#include "panels/PropertiesPanel.h"

#include "Adjustments.h"
#include "Document.h"
#include "Layer.h"
#include "LayerStyle.h"
#include "Patterns.h"
#include "dialogs/ColorPickerDialog.h"
#include "panels/AdjustmentEditor.h"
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
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
enum Shown { None = -1, Info = 1000, FillShown = 1001, ShapeShown = 1002 };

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
    lay->addWidget(m_title);
    lay->addWidget(scroll, 1);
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
    m_doc = doc;
    if (doc) {
        m_conns << connect(doc, &Document::activeLayerChanged, this, &PropertiesPanel::rebuild);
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
    while (QLayoutItem* it = m_bodyLayout->takeAt(0)) {
        if (QWidget* w = it->widget())
            w->deleteLater();
        if (QLayout* l = it->layout()) {
            while (QLayoutItem* c = l->takeAt(0)) {
                if (c->widget())
                    c->widget()->deleteLater();
                delete c;
            }
        }
        delete it;
    }
}

void PropertiesPanel::rebuild()
{
    Layer* l = currentLayer();
    if (!l) {
        clearBody();
        m_title->setText("No properties");
        m_shownKind = None;
        m_layerId = 0;
        return;
    }
    int kind = Info;
    if (l->adjustment)
        kind = int(l->adjustment->kind);
    else if (l->fill)
        kind = FillShown;
    else if (l->shape)
        kind = ShapeShown;
    // Same layer, same kind: keep the controls (the user may be dragging a slider).
    if (l->id() == m_layerId && kind == m_shownKind && (m_committing || m_commitTimer->isActive())) {
        return;
    }
    if (l->id() == m_layerId && kind == m_shownKind && m_editor && l->adjustment) {
        m_editor->setParams(l->adjustment->params);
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
    if (l->adjustment)
        buildAdjustment(l);
    else if (l->fill)
        buildFill(l);
    else if (l->shape)
        buildShape(l);
    else
        buildLayerInfo(l);
    if (!l->isGroup)
        buildMaskSection(l);
    m_bodyLayout->addStretch();
}

void PropertiesPanel::buildAdjustment(Layer* l)
{
    const AdjKind k = l->adjustment->kind;
    m_title->setText(Adjustments::name(k));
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
    buildNested(l);
    connect(reset, &QPushButton::clicked, this, [this, id, k] {
        if (Layer* layer = m_doc ? m_doc->findLayer(id) : nullptr) {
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
        auto* c1 = colorButton(m_body, f.stops.isEmpty() ? Qt::black : f.stops.first().second);
        auto* c2 = colorButton(m_body, f.stops.isEmpty() ? Qt::white : f.stops.last().second);
        form->addRow("Start color:", c1);
        form->addRow("End color:", c2);
        pickColor(c1, f.stops.isEmpty() ? QColor(Qt::black) : f.stops.first().second,
                  [](FillData& d, QColor c) { if (d.stops.isEmpty()) d.stops = {{0, c}, {1, Qt::white}}; else d.stops.first().second = c; });
        pickColor(c2, f.stops.isEmpty() ? QColor(Qt::white) : f.stops.last().second,
                  [](FillData& d, QColor c) { if (d.stops.isEmpty()) d.stops = {{0, Qt::black}, {1, c}}; else d.stops.last().second = c; });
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
    // Size and position: live shapes are rebuilt from their box, other paths are scaled.
    const QRectF b = sd.kind ? sd.box : sd.path.bounds();
    auto* form = new QFormLayout;
    m_bodyLayout->addLayout(form);
    auto num = [this](double v, int min, int max) {
        auto* sb = new QSpinBox(m_body);
        sb->setRange(min, max);
        sb->setSuffix(" px");
        sb->setValue(int(std::lround(v)));
        sb->setKeyboardTracking(false);
        return sb;
    };
    auto* w = num(b.width(), 1, 30000);
    auto* h = num(b.height(), 1, 30000);
    auto* x = num(b.left(), -30000, 30000);
    auto* y = num(b.top(), -30000, 30000);
    form->addRow("W:", w);
    form->addRow("H:", h);
    form->addRow("X:", x);
    form->addRow("Y:", y);
    auto geometry = [apply, w, h, x, y] {
        apply([&](ShapeData& d) {
            const QRectF nb(x->value(), y->value(), w->value(), h->value());
            if (d.kind >= 1 && d.kind <= 4) {
                d.box = nb;
                d.path = d.kind == 1 ? Shapes::rectangle(nb, d.radius)
                       : d.kind == 2 ? Shapes::ellipse(nb)
                       : d.kind == 3 ? Shapes::triangle(nb)
                                     : Shapes::polygon(nb, d.sides, d.starRatio);
                return;
            }
            const QRectF ob = d.kind ? d.box : d.path.bounds();
            if (ob.width() < 1e-6 || ob.height() < 1e-6)
                return;
            QTransform t;
            t.translate(nb.left(), nb.top());
            t.scale(nb.width() / ob.width(), nb.height() / ob.height());
            t.translate(-ob.left(), -ob.top());
            d.path.transform(t);
            d.box = nb;
        });
    };
    for (QSpinBox* sb : {w, h, x, y})
        connect(sb, &QSpinBox::valueChanged, this, geometry);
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
    // Appearance.
    auto* head = new QLabel("<b>Appearance</b>", m_body);
    head->setContentsMargins(0, 8, 0, 0);
    m_bodyLayout->addWidget(head);
    auto* app = new QFormLayout;
    m_bodyLayout->addLayout(app);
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

void PropertiesPanel::buildLayerInfo(Layer* l)
{
    QString kind = l->isGroup ? "Group" : l->text ? "Type Layer" : l->smart ? "Smart Object" : "Pixel Layer";
    m_title->setText(kind);
    const QRect r = l->contentBounds();
    auto* grid = new QFormLayout;
    m_bodyLayout->addLayout(grid);
    if (!r.isEmpty()) {
        grid->addRow("W:", new QLabel(QString("%1 px").arg(r.width()), m_body));
        grid->addRow("H:", new QLabel(QString("%1 px").arg(r.height()), m_body));
        grid->addRow("X:", new QLabel(QString("%1 px").arg(r.left()), m_body));
        grid->addRow("Y:", new QLabel(QString("%1 px").arg(r.top()), m_body));
    }
    if (l->style && l->style->any()) {
        auto* fx = new QPushButton("Layer Style: " + l->style->activeNames().join(", "), m_body);
        fx->setStyleSheet("text-align: left;");
        m_bodyLayout->addWidget(fx);
        connect(fx, &QPushButton::clicked, this, &PropertiesPanel::layerStyleRequested);
    }
    if (l->smart) {
        auto* edit = new QPushButton("Edit Contents", m_body);
        m_bodyLayout->addWidget(edit);
        connect(edit, &QPushButton::clicked, this, &PropertiesPanel::smartObjectEditRequested);
    }
}

void PropertiesPanel::buildMaskSection(Layer* l)
{
    const bool hasMask = !l->mask.isNull() || l->isSpecial();
    if (!hasMask)
        return;
    const quint64 id = l->id();
    auto* head = new QLabel("<b>Mask</b>", m_body);
    head->setContentsMargins(0, 10, 0, 0);
    m_bodyLayout->addWidget(head);
    auto* grid = new QGridLayout;
    m_bodyLayout->addLayout(grid);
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
                for (int y = 0; y < img.height(); ++y) {
                    QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
                    for (int x = 0; x < img.width(); ++x) {
                        const int m = layer->mask.enabled ? layer->mask.valueAt(x + layer->offset.x(), y + layer->offset.y()) : 255;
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
