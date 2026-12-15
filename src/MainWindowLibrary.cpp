// Batch D panels: Gradients, Patterns, Shapes, Styles, Glyphs, Character/Paragraph Styles, Tool Presets,
// Clone Source, Notes and Measurement Log, plus the measuring tools' options-bar buttons.
#include "MainWindow.h"

#include "Annotations.h"
#include "CanvasView.h"
#include "Compositor.h"
#include "Document.h"
#include "GradientLibrary.h"
#include "ImageOps.h"
#include "Layer.h"
#include "LayerStyle.h"
#include "OptionsBar.h"
#include "Patterns.h"
#include "TextEngine.h"
#include "ToolBox.h"
#include "ToolPresets.h"
#include "VectorPath.h"
#include "panels/LibraryPanels.h"
#include "panels/InfoPanel.h"
#include "tools/TextTool.h"

#include <QApplication>
#include <QClipboard>
#include <QDockWidget>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QListWidget>
#include <QPainter>
#include <QSettings>
#include <QStatusBar>
#include <QVBoxLayout>
#include <QCheckBox>

#include <cmath>

namespace {

// ---- Styles: built-in looks plus the user's own (QSettings "styles/user").
struct StylePreset {
    QString name;
    LayerStyle style;
};

std::vector<StylePreset> builtInStyles()
{
    std::vector<StylePreset> v;
    auto add = [&v](const QString& name, const std::function<void(LayerStyle&)>& fn) {
        StylePreset p;
        p.name = name;
        fn(p.style);
        v.push_back(p);
    };
    add("Drop Shadow", [](LayerStyle& s) { s.dropShadow.on = true; s.dropShadow.distance = 6; s.dropShadow.size = 8; });
    add("Soft Glow", [](LayerStyle& s) { s.outerGlow.on = true; s.outerGlow.size = 14; s.outerGlow.color = QColor(255, 240, 160); });
    add("Bevel", [](LayerStyle& s) { s.bevel.on = true; s.bevel.size = 8; s.dropShadow.on = true; s.dropShadow.distance = 3; });
    add("Pillow", [](LayerStyle& s) { s.bevel.on = true; s.bevel.style = 3; s.bevel.size = 10; });
    add("Black Stroke", [](LayerStyle& s) { s.stroke.on = true; s.stroke.size = 4; s.stroke.fill.color = Qt::black; });
    add("White Stroke + Shadow", [](LayerStyle& s) {
        s.stroke.on = true; s.stroke.size = 5; s.stroke.fill.color = Qt::white;
        s.dropShadow.on = true; s.dropShadow.distance = 5; s.dropShadow.size = 6;
    });
    add("Gold", [](LayerStyle& s) {
        s.gradientOverlay.on = true;
        s.gradientOverlay.fill.type = FillData::Gradient;
        s.gradientOverlay.fill.stops = {{0, QColor(0x8a, 0x5c, 0x10)}, {0.45, QColor(0xf6, 0xd3, 0x6b)}, {0.55, QColor(0xc8, 0x92, 0x2a)}, {1, QColor(0xff, 0xe9, 0xa6)}};
        s.bevel.on = true; s.bevel.size = 6;
        s.dropShadow.on = true; s.dropShadow.distance = 4;
    });
    add("Chrome", [](LayerStyle& s) {
        s.gradientOverlay.on = true;
        s.gradientOverlay.fill.type = FillData::Gradient;
        s.gradientOverlay.fill.stops = {{0, QColor(0x2b, 0x3a, 0x52)}, {0.48, QColor(0xf2, 0xf5, 0xfa)}, {0.52, QColor(0x50, 0x44, 0x33)}, {1, QColor(0xe0, 0xe0, 0xe0)}};
        s.bevel.on = true; s.bevel.size = 5; s.bevel.technique = 1;
    });
    add("Neon", [](LayerStyle& s) {
        s.colorOverlay.on = true; s.colorOverlay.fill.color = QColor(0xff, 0x4f, 0xd8);
        s.outerGlow.on = true; s.outerGlow.size = 18; s.outerGlow.color = QColor(0xff, 0x2f, 0xc8); s.outerGlow.opacity = 90;
        s.innerGlow.on = true; s.innerGlow.color = Qt::white; s.innerGlow.size = 4;
    });
    add("Inset", [](LayerStyle& s) { s.innerShadow.on = true; s.innerShadow.distance = 4; s.innerShadow.size = 6; });
    add("Embossed", [](LayerStyle& s) { s.bevel.on = true; s.bevel.style = 2; s.bevel.size = 6; });
    add("Satin", [](LayerStyle& s) { s.satin.on = true; s.colorOverlay.on = true; s.colorOverlay.fill.color = QColor(0x3d, 0x7d, 0xd8); });
    return v;
}

std::vector<StylePreset> allStyles()
{
    std::vector<StylePreset> v = builtInStyles();
    const QJsonArray arr = QJsonDocument::fromJson(QSettings().value("styles/user").toByteArray()).array();
    for (const auto& x : arr)
        v.push_back({x.toObject().value("name").toString(), LayerStyle::fromJson(x.toObject().value("style").toObject())});
    return v;
}

void saveUserStyles(const std::vector<StylePreset>& user)
{
    QJsonArray arr;
    for (const auto& p : user)
        arr.append(QJsonObject{{"name", p.name}, {"style", p.style.toJson()}});
    QSettings().setValue("styles/user", QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

QImage styleThumb(const LayerStyle& style)
{
    const QSize size(48, 48);
    auto root = std::make_shared<Layer>();
    root->isGroup = true;
    QImage shape(size, QImage::Format_ARGB32_Premultiplied);
    shape.fill(Qt::transparent);
    {
        QPainter p(&shape);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x9a, 0x9a, 0x9a));
        p.drawRoundedRect(QRectF(10, 10, 28, 28), 6, 6);
    }
    auto l = Layer::createPixelLayer("s", shape, QPoint());
    l->style = std::make_shared<const LayerStyle>(style);
    root->addChild(l);
    QImage out(size, QImage::Format_ARGB32_Premultiplied);
    out.fill(QColor(0x3c, 0x3c, 0x3c));
    QPainter p(&out);
    p.drawImage(0, 0, Compositor::render(*root, size));
    return out;
}

QImage patternThumb(int i) { return Patterns::thumbnail(i, 40); }

QImage shapeThumb(int i)
{
    QImage img(40, 40, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillPath(Shapes::custom(i, QRectF(4, 4, 32, 32)).toPainterPath(), QColor(0xd8, 0xd8, 0xd8));
    return img;
}

QImage textStyleThumb(const QString& name, bool para)
{
    QImage img(40, 40, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setPen(QColor(0xd8, 0xd8, 0xd8));
    QFont f;
    f.setPixelSize(para ? 9 : 20);
    p.setFont(f);
    p.drawText(QRect(0, 0, 40, 40), Qt::AlignCenter | Qt::TextWordWrap, para ? "¶ " + name.left(8) : "Aa");
    return img;
}

} // namespace

void MainWindow::createLibraryDocks(const std::function<QDockWidget*(const QString&, const QString&, QWidget*)>& makeDock)
{
    // Gradients
    auto* grads = new PresetGridPanel("New gradient from the current colours", "", this);
    grads->items = [this] {
        std::vector<PresetGridPanel::Item> v;
        const auto& all = GradientLibrary::all();
        for (int i = 0; i < int(all.size()); ++i)
            v.push_back({all[size_t(i)].name, GradientLibrary::swatch(i, QSize(40, 40), m_settings.foreground, m_settings.background),
                         !all[size_t(i)].builtIn});
        return v;
    };
    connect(grads, &PresetGridPanel::chosen, this, [this](int i) {
        m_settings.gradientIndex = i;
        m_toolBox->selectTool(ToolId::Gradient);
        m_optionsBar->refresh();
    });
    connect(grads, &PresetGridPanel::newRequested, this, [this, grads] {
        bool ok = false;
        const QString name = QInputDialog::getText(this, "New Gradient", "Name:", QLineEdit::Normal, "Custom Gradient", &ok);
        if (!ok || name.isEmpty())
            return;
        m_settings.gradientIndex = GradientLibrary::add(name, GradientLibrary::resolve(m_settings.gradientIndex, m_settings.foreground,
                                                                                         m_settings.background));
        grads->reload();
    });
    connect(grads, &PresetGridPanel::deleteRequested, this, [grads](int i) { GradientLibrary::remove(i); grads->reload(); });
    connect(grads, &PresetGridPanel::renameRequested, this, [this, grads](int i) {
        const QString n = QInputDialog::getText(this, "Rename Gradient", "Name:", QLineEdit::Normal, GradientLibrary::all()[size_t(i)].name);
        if (!n.isEmpty()) {
            GradientLibrary::rename(i, n);
            grads->reload();
        }
    });
    m_gradientsPanel = grads;

    // Patterns
    auto* pats = new PresetGridPanel("New pattern from the selection (Edit > Define Pattern)", "", this);
    pats->items = [] {
        std::vector<PresetGridPanel::Item> v;
        const auto& all = Patterns::all();
        for (int i = 0; i < int(all.size()); ++i)
            v.push_back({all[size_t(i)].name, patternThumb(i), !all[size_t(i)].builtIn});
        return v;
    };
    connect(pats, &PresetGridPanel::chosen, this, [this](int i) {
        m_settings.pattern = i;
        m_optionsBar->refresh();
    });
    connect(pats, &PresetGridPanel::activated, this, [this](int i) {
        // Double-click: fill the selection (or layer) with the pattern.
        m_settings.pattern = i;
        m_settings.bucketSource = 1;
        m_toolBox->selectTool(ToolId::PaintBucket);
        m_optionsBar->refresh();
        statusBar()->showMessage("Paint Bucket set to fill with this pattern.", 3000);
    });
    connect(pats, &PresetGridPanel::newRequested, this, [this, pats] { definePattern(); pats->reload(); });
    connect(pats, &PresetGridPanel::deleteRequested, this, [pats](int i) { Patterns::remove(i); pats->reload(); });
    m_patternsPanel = pats;

    // Shapes
    auto* shapes = new PresetGridPanel("Shapes come with the app", "", this);
    shapes->items = [] {
        std::vector<PresetGridPanel::Item> v;
        const QStringList names = Shapes::customNames();
        for (int i = 0; i < names.size(); ++i)
            v.push_back({names[i], shapeThumb(i), false});
        return v;
    };
    connect(shapes, &PresetGridPanel::chosen, this, [this](int i) {
        m_settings.customShape = i;
        m_settings.shapeKind = 6;
        m_toolBox->selectTool(ToolId::Shape);
        m_optionsBar->refresh();
        statusBar()->showMessage("Custom Shape tool: drag on the picture to draw the shape.", 3000);
    });
    m_shapesPanel = shapes;

    // Styles
    auto* styles = new PresetGridPanel("New style from the current layer's effects", "", this);
    styles->items = [] {
        std::vector<PresetGridPanel::Item> v;
        const auto all = allStyles();
        const size_t builtIn = builtInStyles().size();
        for (size_t i = 0; i < all.size(); ++i)
            v.push_back({all[i].name, styleThumb(all[i].style), i >= builtIn});
        return v;
    };
    connect(styles, &PresetGridPanel::chosen, this, [this](int i) {
        CanvasView* v = currentView();
        if (!v)
            return;
        Document* d = v->document();
        Layer* l = d->activeLayer();
        if (!l || l->isGroup || l->isBackground) {
            statusBar()->showMessage("Select a layer (not the Background) to apply a style.", 3000);
            return;
        }
        const auto all = allStyles();
        l->style = std::make_shared<const LayerStyle>(all[size_t(i)].style);
        d->commit("Apply Style");
    });
    connect(styles, &PresetGridPanel::newRequested, this, [this, styles] {
        CanvasView* v = currentView();
        Layer* l = v ? v->document()->activeLayer() : nullptr;
        if (!l || !l->style || !l->style->any()) {
            statusBar()->showMessage("Give the layer some effects first (double-click it in the Layers panel).", 4000);
            return;
        }
        const QString name = QInputDialog::getText(this, "New Style", "Name:", QLineEdit::Normal, l->name + " Style");
        if (name.isEmpty())
            return;
        auto all = allStyles();
        std::vector<StylePreset> user(all.begin() + long(builtInStyles().size()), all.end());
        user.push_back({name, *l->style});
        saveUserStyles(user);
        styles->reload();
    });
    connect(styles, &PresetGridPanel::deleteRequested, this, [styles](int i) {
        const size_t builtIn = builtInStyles().size();
        auto all = allStyles();
        if (size_t(i) < builtIn)
            return;
        std::vector<StylePreset> user(all.begin() + long(builtIn), all.end());
        user.erase(user.begin() + long(size_t(i) - builtIn));
        saveUserStyles(user);
        styles->reload();
    });
    m_stylesPanel = styles;

    // Character and Paragraph Styles (QSettings "typeStyles/char", "typeStyles/para")
    for (int kind = 0; kind < 2; ++kind) {
        const bool para = kind == 1;
        const QString key = para ? "typeStyles/para" : "typeStyles/char";
        auto* panel = new PresetGridPanel(para ? "New paragraph style from the current settings" : "New character style from the current settings",
                                          para ? "No paragraph styles yet. Press + to save the current paragraph settings."
                                               : "No character styles yet. Press + to save the current character settings.",
                                          this);
        panel->items = [key, para] {
            std::vector<PresetGridPanel::Item> v;
            const QJsonArray arr = QJsonDocument::fromJson(QSettings().value(key).toByteArray()).array();
            for (const auto& x : arr) {
                const QString name = x.toObject().value("name").toString();
                v.push_back({name, textStyleThumb(name, para), true});
            }
            return v;
        };
        auto load = [key] { return QJsonDocument::fromJson(QSettings().value(key).toByteArray()).array(); };
        auto store = [key](const QJsonArray& a) { QSettings().setValue(key, QJsonDocument(a).toJson(QJsonDocument::Compact)); };
        connect(panel, &PresetGridPanel::newRequested, this, [this, panel, para, load, store] {
            const QString name = QInputDialog::getText(this, para ? "New Paragraph Style" : "New Character Style", "Name:",
                                                       QLineEdit::Normal, para ? "Paragraph Style" : "Character Style");
            if (name.isEmpty())
                return;
            QJsonArray a = load();
            a.append(QJsonObject{{"name", name}, {"style", para ? m_settings.typePara.toJson() : m_settings.typeStyle.toJson()}});
            store(a);
            panel->reload();
        });
        connect(panel, &PresetGridPanel::deleteRequested, this, [panel, load, store](int i) {
            QJsonArray a = load();
            if (i < a.size())
                a.removeAt(i);
            store(a);
            panel->reload();
        });
        connect(panel, &PresetGridPanel::chosen, this, [this, para, load](int i) {
            const QJsonArray a = load();
            if (i >= a.size())
                return;
            const QJsonObject st = a.at(i).toObject().value("style").toObject();
            if (para) {
                const ParaStyle ps = ParaStyle::fromJson(st);
                m_settings.typePara = ps;
                if (TextTool* t = editingTextTool())
                    t->modifyData([ps](TextData& d) { for (auto& p : d.paras) p = ps; });
                else if (Layer* l = activeTypeLayer())
                    TextTool::modifyLayer(currentView()->document(), l, [ps](TextData& d) { for (auto& p : d.paras) p = ps; }, "Paragraph Style");
            } else {
                const CharStyle cs = CharStyle::fromJson(st);
                m_settings.typeStyle = cs;
                if (TextTool* t = editingTextTool())
                    t->modifyData([cs](TextData& d) { d.applyChar(0, int(d.text.size()), [cs](CharStyle& s) { s = cs; }); d.typingStyle = cs; });
                else if (Layer* l = activeTypeLayer())
                    TextTool::modifyLayer(currentView()->document(), l, [cs](TextData& d) {
                        d.applyChar(0, int(d.text.size()), [cs](CharStyle& s) { s = cs; });
                        d.typingStyle = cs;
                    }, "Character Style");
            }
            refreshTypeUi();
        });
        (para ? m_paraStylesPanel : m_charStylesPanel) = panel;
    }

    // Tool Presets
    auto* presets = new QWidget(this);
    {
        auto* list = new QListWidget(presets);
        auto* onlyCurrent = new QCheckBox("Current Tool Only", presets);
        onlyCurrent->setChecked(true);
        auto fill = [this, list, onlyCurrent] {
            list->clear();
            const auto all = onlyCurrent->isChecked() ? ToolPresets::forTool(m_toolBox->currentTool()) : ToolPresets::all();
            for (const auto& p : all) {
                auto* it = new QListWidgetItem(QIcon(toolInfo(p.tool).iconPath), p.name, list);
                it->setData(Qt::UserRole, int(p.tool));
            }
        };
        connect(onlyCurrent, &QCheckBox::toggled, presets, fill);
        connect(m_toolBox, &ToolBox::toolChanged, presets, fill);
        connect(m_optionsBar, &OptionsBar::toolPresetsChanged, presets, fill);
        connect(list, &QListWidget::itemClicked, this, [this](QListWidgetItem* it) {
            const ToolId tool = ToolId(it->data(Qt::UserRole).toInt());
            m_toolBox->selectTool(tool);
            m_optionsBar->applyToolPreset(it->text(), tool);
        });
        auto* add = new QToolButton(presets);
        add->setIcon(QIcon(":/icons/layer-new.svg"));
        add->setToolTip("New tool preset from the current options");
        connect(add, &QToolButton::clicked, this, [this, fill] {
            const ToolId tool = m_toolBox->currentTool();
            const QString name = QInputDialog::getText(this, "New Tool Preset", "Name:", QLineEdit::Normal, toolInfo(tool).name + " 1");
            if (name.isEmpty())
                return;
            ToolPresets::save(name, tool, m_settings);
            fill();
        });
        auto* del = new QToolButton(presets);
        del->setIcon(QIcon(":/icons/trash.svg"));
        del->setToolTip("Delete tool preset");
        connect(del, &QToolButton::clicked, this, [list, fill] {
            if (auto* it = list->currentItem()) {
                ToolPresets::remove(it->text(), ToolId(it->data(Qt::UserRole).toInt()));
                fill();
            }
        });
        auto* foot = new QHBoxLayout;
        foot->addWidget(onlyCurrent);
        foot->addStretch();
        foot->addWidget(add);
        foot->addWidget(del);
        auto* lay = new QVBoxLayout(presets);
        lay->setContentsMargins(2, 2, 2, 2);
        lay->addWidget(list, 1);
        lay->addLayout(foot);
        fill();
    }

    // Glyphs
    auto* glyphs = new GlyphsPanel(this);
    connect(glyphs, &GlyphsPanel::glyphChosen, this, [this](const QString& text, const QString&) {
        if (TextTool* t = editingTextTool()) {
            t->insertText(text);
            currentView()->setFocus();
        } else {
            QApplication::clipboard()->setText(text);
            statusBar()->showMessage(QString("Copied %1. Click with the Type tool to type it, or paste it into text.").arg(text), 4000);
        }
    });

    m_notesPanel = new NotesPanel(this);
    m_measurePanel = new MeasurementLogPanel(this);
    m_cloneSourcePanel = new CloneSourcePanel(&m_settings, this);
    connect(m_cloneSourcePanel, &CloneSourcePanel::changed, this, [this] {
        if (auto* v = currentView())
            v->viewport()->update();
    });

    m_libraryDocks = {
        makeDock("Gradients", "GradientsDock", grads),
        makeDock("Patterns", "PatternsDock", pats),
        makeDock("Shapes", "ShapesDock", shapes),
        makeDock("Styles", "StylesDock", styles),
        makeDock("Glyphs", "GlyphsDock", glyphs),
        makeDock("Character Styles", "CharStylesDock", m_charStylesPanel),
        makeDock("Paragraph Styles", "ParaStylesDock", m_paraStylesPanel),
        makeDock("Tool Presets", "ToolPresetsDock", presets),
        makeDock("Clone Source", "CloneSourceDock", m_cloneSourcePanel),
        makeDock("Notes", "NotesDock", m_notesPanel),
        makeDock("Measurement Log", "MeasurementLogDock", m_measurePanel),
    };
    for (QDockWidget* d : m_libraryDocks)
        connect(d, &QDockWidget::visibilityChanged, this, [this](bool on) {
            if (on)
                reloadLibraryPanels();
        });
}

void MainWindow::reloadLibraryPanels()
{
    for (PresetGridPanel* p : {m_gradientsPanel, m_patternsPanel, m_shapesPanel, m_stylesPanel, m_charStylesPanel, m_paraStylesPanel})
        if (p && p->isVisible())
            p->reload();
    if (m_cloneSourcePanel)
        m_cloneSourcePanel->refresh();
}

QDockWidget* MainWindow::libraryDock(const QString& title) const
{
    for (QDockWidget* d : m_libraryDocks)
        if (d->windowTitle() == title)
            return d;
    return nullptr;
}

void MainWindow::showPanelByName(const QString& name)
{
    for (QDockWidget* d : allDocks())
        if (d->windowTitle() == name) {
            d->show();
            d->raise();
            return;
        }
}

void MainWindow::annotationsUpdated()
{
    CanvasView* v = currentView();
    Document* d = v ? v->document() : nullptr;
    if (m_notesPanel)
        m_notesPanel->setDocument(d);
    if (m_measurePanel)
        m_measurePanel->setDocument(d, d ? m_tabs->tabText(m_tabs->currentIndex()).remove('*') : QString());
    if (m_info) {
        // Colour samplers in the Info panel.
        QStringList lines;
        if (d) {
            const Annotations::Data a = Annotations::load(d);
            const int half = m_settings.samplerSize;
            for (size_t i = 0; i < a.samplers.size(); ++i) {
                const QPoint p = a.samplers[i].toPoint();
                long r = 0, g = 0, b = 0, n = 0;
                for (int y = p.y() - half; y <= p.y() + half; ++y)
                    for (int x = p.x() - half; x <= p.x() + half; ++x)
                        if (QRect(QPoint(), d->size()).contains(x, y)) {
                            const QRgb c = qUnpremultiply(d->image().pixel(x, y));
                            r += qRed(c); g += qGreen(c); b += qBlue(c); ++n;
                        }
                if (n)
                    lines << QString("#%1  R %2  G %3  B %4").arg(i + 1).arg(r / n).arg(g / n).arg(b / n);
            }
        }
        m_info->setSamplers(lines);
    }
    m_optionsBar->refresh();
}

void MainWindow::annotationAction(const QString& what)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    Annotations::Data a = Annotations::load(d);
    if (what == "clearSamplers") {
        a.samplers.clear();
    } else if (what == "clearRuler") {
        a.hasRuler = false;
        a.protractor = false;
    } else if (what == "clearNotes") {
        a.notes.clear();
        a.currentNote = -1;
    } else if (what == "showNotes") {
        showPanelByName("Notes");
        return;
    } else if (what == "straighten") {
        if (!a.hasRuler || Annotations::rulerLength(a) < 1) {
            statusBar()->showMessage("Drag the Ruler along something that should be level first.", 4000);
            return;
        }
        double ang = Annotations::rulerAngle(a);
        // Straighten to the nearest of horizontal or vertical.
        double target = std::round(ang / 90.0) * 90.0;
        const double turn = ang - target; // a line rising to the right needs a clockwise turn
        a.hasRuler = false;
        Annotations::save(d, a);
        ImageOps::rotateCanvasArbitrary(d, turn, true, m_settings.background);
        return;
    } else if (what == "recordRuler" || what == "recordCount") {
        MeasurementLogPanel::record(d, m_tabs->tabText(m_tabs->currentIndex()).remove('*'), what == "recordRuler" ? "Ruler" : "Count");
        showPanelByName("Measurement Log");
        return;
    }
    Annotations::save(d, a);
}
