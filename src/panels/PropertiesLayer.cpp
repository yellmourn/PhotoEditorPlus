// The Properties panel's pages for ordinary layers: size, position and angle, type, smart objects, groups and
// artboards, several layers at once, aligning and quick actions.
#include "panels/PropertiesPanel.h"
#include "looks/Icons.h"

#include "Document.h"
#include "Layer.h"
#include "LayerStyle.h"
#include "OptionsBar.h"
#include "ScrubField.h"
#include "SmartObject.h"
#include "TextEngine.h"
#include "VectorPath.h"
#include "dialogs/ColorPickerDialog.h"
#include "panels/TypePanels.h"

#include <QAbstractSpinBox>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <cmath>

// ---------------------------------------------------------------- shared pieces

QToolButton* PropertiesPanel::iconButton(const QString& icon, const QString& tip, bool checkable)
{
    auto* b = new QToolButton(m_body);
    b->setIcon(Icons::get(icon));
    b->setIconSize(QSize(20, 20));
    b->setToolTip(tip);
    b->setCheckable(checkable);
    b->setAutoRaise(true);
    b->setFixedSize(30, 30);
    return b;
}

void PropertiesPanel::runCommand(const QString& path)
{
    if (QAction* a = m_findAction ? m_findAction(path) : nullptr)
        if (a->isEnabled())
            a->trigger();
}

void PropertiesPanel::showDocumentPage(bool on)
{
    m_showDoc = on;
    m_shownKind = -1;
    rebuild();
}

void PropertiesPanel::showEvent(QShowEvent* e)
{
    QWidget::showEvent(e);
    if (m_stale)
        runLoaders();
}

bool PropertiesPanel::eventFilter(QObject* obj, QEvent* e)
{
    // Turning the wheel over a box scrolls the panel; it changes the value only after clicking into the box.
    if (e->type() == QEvent::Wheel) {
        auto* w = qobject_cast<QWidget*>(obj);
        if (w && !w->hasFocus()
            && (qobject_cast<QComboBox*>(w) || qobject_cast<QAbstractSpinBox*>(w) || qobject_cast<QSlider*>(w))) {
            e->ignore();
            return true;
        }
    }
    return QWidget::eventFilter(obj, e);
}

void PropertiesPanel::guardWheel()
{
    for (QWidget* w : m_body->findChildren<QWidget*>()) {
        w->installEventFilter(this);
        if (w->focusPolicy() == Qt::WheelFocus)
            w->setFocusPolicy(Qt::StrongFocus); // the wheel must not put the cursor in a box either
    }
}

QString PropertiesPanel::pageKey() const
{
    const Layer* l = currentLayer();
    if (!m_doc || !l)
        return {};
    QStringList k;
    for (const Layer* t : m_doc->selectedTopLayers())
        k << QString::number(t->id()) + (t->isLocked(Layer::LockPosition) ? "locked" : "");
    k << QString("%1%2%3%4%5%6").arg(bool(l->text)).arg(bool(l->smart)).arg(l->isArtboard()).arg(bool(l->vmask))
             .arg(!l->mask.isNull()).arg(l->mask.enabled);
    k << QString::number(m_doc->maskEditing());
    if (l->style && l->style->any())
        k << l->style->activeNames();
    if (l->smart)
        k << l->smart->linkedPath << l->smart->fileName;
    return k.join('/');
}

void PropertiesPanel::runLoaders()
{
    if (!isVisible()) {
        m_stale = true; // done when the panel is shown again
        return;
    }
    m_stale = false;
    const Layer* l = currentLayer();
    if (!l || !m_before.empty())
        return;
    for (const auto& f : m_loaders)
        f(l);
}

// ---------------------------------------------------------------- transform

void PropertiesPanel::loadGeometry()
{
    if (!m_doc || !m_showGeometry)
        return;
    m_geo = LayerGeometry::measure(m_doc, m_doc->selectedTopLayers());
    m_showGeometry();
}

void PropertiesPanel::editGeometry(const LayerGeometry::Change& change, bool finished)
{
    if (!m_doc)
        return;
    if (m_before.empty()) {
        // A field starts to change: remember the layers, so every preview starts from the same place.
        std::vector<quint64> ids;
        for (Layer* l : m_doc->selectedTopLayers())
            ids.push_back(l->id());
        emit aboutToEdit(); // e.g. ends typing, which can remove an empty type layer
        if (!m_doc)
            return;
        const std::vector<Layer*> tops = m_doc->selectedTopLayers();
        std::vector<quint64> now;
        for (Layer* l : tops)
            now.push_back(l->id());
        if (ids != now || !m_showGeometry)
            return;
        m_geo = LayerGeometry::measure(m_doc, tops);
        if (!m_geo.valid)
            return;
        m_geoLayers = ids;
        for (Layer* l : LayerTransform::collect(tops))
            m_before.push_back(LayerTransform::save(l));
    }
    std::vector<Layer*> tops;
    for (quint64 id : m_geoLayers)
        if (Layer* l = m_doc->findLayer(id))
            tops.push_back(l);
    for (const LayerTransform::Saved& s : m_before)
        if (Layer* l = m_doc->findLayer(s.id))
            LayerTransform::restore(l, s);
    LayerGeometry::apply(m_doc, tops, m_geo, change, !finished);
    if (!finished) {
        m_refreshTimer->start();
        return;
    }
    m_before.clear();
    m_refreshTimer->stop();
    m_committing = true; // keep the fields: the user may go on to the next one
    m_doc->commit(change.w || change.h ? "Resize" : change.angle ? "Rotate" : "Move");
    m_committing = false;
    runLoaders();
}

void PropertiesPanel::buildTransform(Layer* l)
{
    QVBoxLayout* c = nullptr;
    section("Transform", c);
    const std::vector<Layer*> tops = m_doc->selectedTopLayers();
    bool locked = false;
    for (const Layer* t : tops)
        locked = locked || t->isBackground || t->isLocked(Layer::LockPosition);
    const bool artboard = tops.size() == 1 && l->isArtboard();

    auto* grid = new QGridLayout;
    grid->setHorizontalSpacing(6);
    auto* link = iconButton(":/icons/link.svg", "Keep the width and height in proportion");
    link->setChecked(QSettings().value("properties/layerLink", true).toBool() && !artboard);
    link->setEnabled(!artboard);
    connect(link, &QToolButton::toggled, this, [](bool on) { QSettings().setValue("properties/layerLink", on); });
    auto* w = new ScrubField("W", 1, 30000, " px", false, m_body);
    auto* h = new ScrubField("H", 1, 30000, " px", false, m_body);
    auto* x = new ScrubField("X", -30000, 30000, " px", false, m_body);
    auto* y = new ScrubField("Y", -30000, 30000, " px", false, m_body);
    w->setObjectName("propsW");
    h->setObjectName("propsH");
    x->setObjectName("propsX");
    y->setObjectName("propsY");
    for (ScrubField* f : {w, h, x, y}) {
        f->setFieldWidth(72);
        f->setScrubStep(1);
    }
    grid->addWidget(link, 0, 0, 2, 1, Qt::AlignVCenter);
    grid->addWidget(w, 0, 1);
    grid->addWidget(x, 0, 2);
    grid->addWidget(h, 1, 1);
    grid->addWidget(y, 1, 2);
    c->addLayout(grid);

    auto* turn = new QHBoxLayout;
    turn->setSpacing(4);
    auto* mark = new QLabel(m_body);
    mark->setPixmap(Icons::get(":/icons/props-angle.svg").pixmap(20, 20));
    mark->setFixedWidth(30);
    mark->setAlignment(Qt::AlignCenter);
    auto* angle = new QDoubleSpinBox(m_body);
    angle->setObjectName("propsAngle");
    angle->setRange(-360, 360);
    angle->setDecimals(2);
    angle->setSuffix("°");
    angle->setKeyboardTracking(false);
    angle->setButtonSymbols(QAbstractSpinBox::NoButtons);
    angle->setFixedWidth(76);
    angle->setToolTip("Turn the layer (clockwise). Type and smart objects remember their angle; "
                      "other layers start again at 0 after each turn.");
    auto* flipH = iconButton(":/icons/props-flip-h.svg", "Flip horizontally", false);
    auto* flipV = iconButton(":/icons/props-flip-v.svg", "Flip vertically", false);
    connect(flipH, &QToolButton::clicked, this, [this] { runCommand("Edit|Transform|Flip Horizontal"); });
    connect(flipV, &QToolButton::clicked, this, [this] { runCommand("Edit|Transform|Flip Vertical"); });
    turn->addWidget(mark);
    turn->addWidget(angle);
    turn->addSpacing(12);
    turn->addWidget(flipH);
    turn->addWidget(flipV);
    turn->addStretch();
    c->addLayout(turn);
    if (locked) {
        auto* note = new QLabel("The position is locked (lock buttons in the Layers panel).", m_body);
        note->setWordWrap(true);
        note->setStyleSheet("color: #a8a8a8;");
        c->addWidget(note);
    }

    m_showGeometry = [=] {
        const LayerGeometry::Info& g = m_geo;
        const QRectF b = g.valid ? g.bounds() : QRectF();
        const std::pair<ScrubField*, double> values[] = {{w, g.box.width()}, {h, g.box.height()}, {x, b.left()}, {y, b.top()}};
        for (const auto& [f, v] : values) {
            f->setValue(int(std::lround(v)));
            f->setDefaultValue(int(std::lround(v)));
            f->setEnabled(g.valid && !locked);
        }
        const QSignalBlocker block(angle);
        angle->setValue(g.angle);
        for (QWidget* wd : std::initializer_list<QWidget*>{angle, flipH, flipV})
            wd->setEnabled(g.valid && !locked && !artboard);
    };
    loadGeometry();
    m_loaders.push_back([this](const Layer*) { loadGeometry(); });

    auto bind = [this, link](ScrubField* f, int what) {
        auto send = [this, f, link, what](bool finished) {
            const LayerGeometry::Info& g = m_geo;
            const QRectF b = g.bounds();
            const double shown = what == 0 ? g.box.width() : what == 1 ? g.box.height() : what == 2 ? b.left() : b.top();
            const int v = f->value();
            if (!g.valid)
                return;
            const bool same = v == int(std::lround(shown));
            if (same && m_before.empty())
                return; // just clicked through the field
            LayerGeometry::Change change;
            if (same) {
                // Scrubbed back to where it was.
            } else if (what == 0) {
                change.w = v;
                if (link->isChecked())
                    change.h = g.box.height() * v / g.box.width();
            } else if (what == 1) {
                change.h = v;
                if (link->isChecked())
                    change.w = g.box.width() * v / g.box.height();
            } else if (what == 2) {
                change.x = v;
            } else {
                change.y = v;
            }
            if (same && finished) {
                for (const LayerTransform::Saved& s : m_before)
                    if (Layer* layer = m_doc->findLayer(s.id))
                        LayerTransform::restore(layer, s);
                m_before.clear();
                m_refreshTimer->start();
                return;
            }
            editGeometry(change, finished);
        };
        // Dragging on the label previews; a typed value arrives finished right away.
        connect(f, &ScrubField::valueChanged, this, [send] {
            if (QApplication::mouseButtons() & Qt::LeftButton)
                send(false);
        });
        connect(f, &ScrubField::editingFinished, this, [send] { send(true); });
    };
    bind(w, 0);
    bind(h, 1);
    bind(x, 2);
    bind(y, 3);
    connect(angle, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        if (std::abs(v - m_geo.angle) < 0.005)
            return;
        LayerGeometry::Change change;
        change.angle = v;
        editGeometry(change, true);
    });
}

// ---------------------------------------------------------------- pages

void PropertiesPanel::buildLayerInfo(Layer* l)
{
    m_title->setText(l->isArtboard() ? "Artboard" : l->isGroup ? "Group" : l->text ? "Type Layer"
                     : l->smart ? (l->smart->linkedPath.isEmpty() ? "Embedded Smart Object" : "Linked Smart Object")
                                : "Pixel Layer");
    buildTransform(l);
    if (l->isArtboard())
        buildArtboard(l);
    if (l->text)
        buildType(l);
    if (l->smart)
        buildSmart(l);
    if (l->style && l->style->any()) {
        auto* fx = new QPushButton("Layer Style: " + l->style->activeNames().join(", "), m_body);
        fx->setStyleSheet("text-align: left;");
        fx->setToolTip("Change the layer style");
        m_bodyLayout->addWidget(fx);
        connect(fx, &QPushButton::clicked, this, &PropertiesPanel::layerStyleRequested);
    }
}

void PropertiesPanel::buildSeveral()
{
    m_title->setText(QString("%1 Layers").arg(m_doc->selectedTopLayers().size()));
    buildTransform(currentLayer());
    buildAlign();
    buildQuickActions({{"Free Transform", "Edit|Free Transform"}, {"Group", "Layer|Group Layers"},
                       {"Merge Layers", "Layer|Merge Down"}, {"To Smart Object", "Layer|Smart Objects|Convert to Smart Object"}});
}

void PropertiesPanel::buildType(Layer* l)
{
    // "More" shows the rarely used rows too; the choice is remembered.
    auto moreButton = [this](QVBoxLayout* into, const QString& key, const std::function<void(bool)>& setCompact) {
        const bool more = QSettings().value(key, false).toBool();
        setCompact(!more);
        auto* b = new QToolButton(m_body);
        b->setAutoRaise(true);
        b->setCheckable(true);
        b->setChecked(more);
        b->setText(more ? "Fewer options" : "More options…");
        into->addWidget(b, 0, Qt::AlignRight);
        connect(b, &QToolButton::toggled, this, [b, key, setCompact](bool on) {
            QSettings().setValue(key, on);
            b->setText(on ? "Fewer options" : "More options…");
            setCompact(!on);
        });
    };
    QVBoxLayout* c = nullptr;
    section("Character", c);
    m_char = new CharacterPanel(m_body);
    c->addWidget(m_char);
    CharacterPanel* chars = m_char;
    moreButton(c, "properties/moreCharacter", [chars](bool compact) { chars->setCompact(compact); });
    connect(m_char, &CharacterPanel::charEdited, this, &PropertiesPanel::charEdited);
    connect(m_char, &CharacterPanel::antiAliasEdited, this, &PropertiesPanel::antiAliasEdited);

    section("Paragraph", c);
    m_para = new ParagraphPanel(m_body);
    c->addWidget(m_para);
    ParagraphPanel* paras = m_para;
    moreButton(c, "properties/moreParagraph", [paras](bool compact) { paras->setCompact(compact); });
    connect(m_para, &ParagraphPanel::paraEdited, this, &PropertiesPanel::paraEdited);

    section("Type Options", c);
    auto* form = new QFormLayout;
    c->addLayout(form);
    auto* orient = new QComboBox(m_body);
    orient->addItems({"Horizontal", "Vertical"});
    auto* kind = new QComboBox(m_body);
    kind->addItems({"Point text", "Paragraph text"});
    kind->setToolTip("Point text runs on until you press Enter; paragraph text wraps inside its box");
    auto* aa = new QComboBox(m_body);
    aa->addItems(TypeUi::antiAliasNames());
    aa->setToolTip("How smooth the letter edges are");
    form->addRow("Orientation", orient);
    form->addRow("Text box", kind);
    form->addRow("Anti-aliasing", aa);
    auto* soften = new QDoubleSpinBox(m_body);
    soften->setRange(0, 100);
    soften->setDecimals(1);
    soften->setSingleStep(0.5);
    soften->setSuffix(" px");
    soften->setKeyboardTracking(false);
    soften->setToolTip("Blurs the letters a little, so they fit into a photo that isn't perfectly sharp. The text stays editable.");
    form->addRow("Soften", soften);
    connect(soften, qOverload<double>(&QDoubleSpinBox::valueChanged), this, &PropertiesPanel::softenEdited);
    auto loadSoft = [soften](const Layer* layer) {
        const QSignalBlocker quiet(soften);
        if (layer->text)
            soften->setValue(layer->text->soften);
    };
    loadSoft(l);
    m_loaders.push_back(loadSoft);
    connect(orient, qOverload<int>(&QComboBox::activated), this, [this](int i) { emit typeOrientationRequested(i == 1); });
    connect(kind, qOverload<int>(&QComboBox::activated), this, [this](int i) {
        const Layer* layer = currentLayer();
        if (layer && layer->text && layer->text->boxText != (i == 1))
            emit typeKindToggleRequested();
    });
    connect(aa, qOverload<int>(&QComboBox::activated), this, &PropertiesPanel::antiAliasEdited);
    m_typeOptions = [orient, kind, aa](int antiAlias, bool vertical, bool box) {
        orient->setCurrentIndex(vertical ? 1 : 0);
        kind->setCurrentIndex(box ? 1 : 0);
        aa->setCurrentIndex(std::clamp(antiAlias, 0, 4));
    };
    // Boxes may get narrower than in their own panels, so the page fits without scrolling sideways.
    for (QWidget* w : std::initializer_list<QWidget*>{m_char, m_para}) {
        for (auto* b : w->findChildren<QDoubleSpinBox*>())
            b->setMinimumWidth(46);
        for (auto* b : w->findChildren<QComboBox*>())
            b->setMinimumWidth(56);
    }
    auto load = [this](const Layer* layer) {
        if (layer->text)
            setTypeState(layer->text->styleAt(1), layer->text->para(0), layer->text->antiAlias, layer->text->vertical,
                         layer->text->boxText);
    };
    load(l);
    m_loaders.push_back(load);
}

void PropertiesPanel::setTypeState(const CharStyle& s, const ParaStyle& p, int antiAlias, bool vertical, bool box)
{
    if (m_char)
        m_char->setState(s, antiAlias);
    if (m_para)
        m_para->setState(p);
    if (m_typeOptions)
        m_typeOptions(antiAlias, vertical, box);
}

void PropertiesPanel::buildSmart(Layer* l)
{
    QVBoxLayout* c = nullptr;
    section("Contents", c);
    const bool linked = !l->smart->linkedPath.isEmpty();
    auto* name = new QLabel(linked ? QFileInfo(l->smart->linkedPath).fileName() : l->smart->fileName, m_body);
    name->setTextFormat(Qt::PlainText);
    name->setWordWrap(true);
    name->setToolTip(linked ? "Linked file: " + l->smart->linkedPath : "Kept inside this document");
    c->addWidget(name);
    if (!l->smart->source.isNull())
        c->addWidget(new QLabel(QString("Original size: %1 x %2 px").arg(l->smart->source.width()).arg(l->smart->source.height()), m_body));
    auto* grid = new QGridLayout;
    grid->setSpacing(6);
    c->addLayout(grid);
    auto button = [this, grid](const QString& text, int row, int col, const std::function<void()>& fn) {
        auto* b = new QPushButton(text, m_body);
        b->setMinimumSize(60, 26); // may get narrower than its text wants, instead of a sideways scroll bar
        connect(b, &QPushButton::clicked, this, fn);
        grid->addWidget(b, row, col);
    };
    const QString menu = "Layer|Smart Objects|";
    button("Edit Contents", 0, 0, [this] { emit smartObjectEditRequested(); });
    button("Replace…", 0, 1, [this, menu] { runCommand(menu + "Replace Contents…"); });
    button("Export…", 1, 0, [this, menu] { runCommand(menu + "Export Contents…"); });
    button("Reset Size", 1, 1, [this, menu] { runCommand(menu + "Reset Transform"); });
    if (linked) {
        button("Relink…", 2, 0, [this, menu] { runCommand(menu + "Relink to File…"); });
        button("Embed", 2, 1, [this, menu] { runCommand(menu + "Embed Linked"); });
    } else {
        button("Make Linked…", 2, 0, [this, menu] { runCommand(menu + "Convert to Linked…"); });
    }
}

void PropertiesPanel::buildArtboard(Layer* l)
{
    QVBoxLayout* c = nullptr;
    section("Artboard", c);
    auto* form = new QFormLayout;
    c->addLayout(form);
    auto* color = new QToolButton(m_body);
    color->setFixedSize(56, 22);
    color->setIconSize(QSize(46, 14));
    color->setToolTip("Background color of the artboard");
    form->addRow("Background", color);
    const quint64 id = l->id();
    auto load = [color](const Layer* layer) { color->setIcon(TypeUi::colorIcon(layer->artboardColor, QSize(46, 14))); };
    load(l);
    m_loaders.push_back(load);
    connect(color, &QToolButton::clicked, this, [this, id] {
        const Layer* layer = m_doc ? m_doc->findLayer(id) : nullptr;
        if (!layer)
            return;
        const QColor picked = ColorPickerDialog::getColor(layer->artboardColor, this, "Artboard Background");
        Layer* now = m_doc ? m_doc->findLayer(id) : nullptr;
        if (picked.isValid() && now) {
            now->artboardColor = picked;
            m_doc->commit("Artboard Background");
        }
    });
}

void PropertiesPanel::buildAlign()
{
    QVBoxLayout* c = nullptr;
    section("Align and Distribute", c);
    static const char* tips[14] = {"Align left edges", "Align horizontal centers", "Align right edges", "Align top edges",
                                   "Align vertical centers", "Align bottom edges", "Distribute left edges",
                                   "Distribute horizontal centers", "Distribute right edges", "Distribute top edges",
                                   "Distribute vertical centers", "Distribute bottom edges",
                                   "Distribute horizontal spacing", "Distribute vertical spacing"};
    static const char* names[14] = {"Left Edges", "Horizontal Centers", "Right Edges", "Top Edges", "Vertical Centers",
                                    "Bottom Edges", "Left Edges", "Horizontal Centers", "Right Edges", "Top Edges",
                                    "Vertical Centers", "Bottom Edges", "Horizontally (equal spacing)",
                                    "Vertically (equal spacing)"};
    const size_t count = m_doc->selectedTopLayers().size();
    auto* grid = new QGridLayout;
    grid->setSpacing(2);
    for (int i = 0; i < 14; ++i) {
        const bool align = i < 6;
        if (!align && count < 3)
            break; // spacing needs three layers
        QToolButton* b = iconButton(QString(), QString(tips[i]) + (align && count == 1 ? " (to the selection or the canvas)" : ""), false);
        b->setIcon(alignIcon(i));
        connect(b, &QToolButton::clicked, this, [this, i, align] {
            runCommand(QString(align ? "Layer|Align|" : "Layer|Distribute|") + names[i]);
        });
        grid->addWidget(b, i < 12 ? i / 6 : 2, i < 12 ? i % 6 : i - 12);
    }
    grid->setColumnStretch(6, 1);
    c->addLayout(grid);
}

void PropertiesPanel::buildQuickActions(const std::vector<std::pair<QString, QString>>& actions)
{
    QVBoxLayout* c = nullptr;
    section("Quick Actions", c);
    auto* grid = new QGridLayout;
    grid->setSpacing(6);
    int n = 0;
    for (const auto& [text, path] : actions) {
        QAction* a = m_findAction ? m_findAction(path) : nullptr;
        if (!a || !a->isVisible())
            continue; // e.g. an offline AI tool that isn't installed
        auto* b = new QPushButton(text, m_body);
        b->setMinimumSize(60, 26);
        connect(b, &QPushButton::clicked, this, [this, p = path] { runCommand(p); });
        grid->addWidget(b, n / 2, n % 2);
        ++n;
    }
    c->addLayout(grid);
}
