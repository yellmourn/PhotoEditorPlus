// Batch D panels: Gradients, Patterns, Shapes, Styles, Glyphs, Character/Paragraph Styles, Tool Presets,
// Clone Source, Notes and Measurement Log, plus the measuring tools' options-bar buttons.
#include "MainWindow.h"
#include "looks/Icons.h"
#include "DocArea.h"
#include "StyleLibrary.h"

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
#include "PsPresets.h"
#include "TextEngine.h"
#include "ToolBox.h"
#include "ToolPresets.h"
#include "VectorPath.h"
#include "panels/PagesPanel.h"
#include "panels/AddonPanel.h"
#include "panels/MaterialsPanel.h"
#include "panels/PixelArtPanel.h"
#include "panels/SpritePanel.h"
#include "panels/ScopePanels.h"
#include "panels/LibraryPanels.h"
#include "panels/InfoPanel.h"
#include "tools/TextTool.h"

#include <QApplication>
#include <QClipboard>
#include <QDockWidget>
#include <QInputDialog>
#include <QFileDialog>
#include <QMenu>
#include <QMessageBox>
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
    auto* grads = new PresetGridPanel("New gradient from the current colors", "", this);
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
        m_settings.gradientIndex = GradientLibrary::add(
            name, GradientLibrary::definition(m_settings.gradientIndex).fixedTo(m_settings.foreground, m_settings.background));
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
    connect(grads, &PresetGridPanel::activated, this, [this](int i) {
        m_settings.gradientIndex = i;
        m_optionsBar->editToolGradient();
    });
    auto importer = [this](int kind) {
        return [this, kind](QMenu* m) { m->addAction("Import from Photoshop…", this, [this, kind] { importPresets({}, kind); }); };
    };
    grads->menuExtras = importer(PsPresets::Gradients);
    m_gradientsPanel = grads;

    // Patterns
    auto* pats = new PresetGridPanel("New pattern from the selection (Edit > Define Preset > Define Pattern)", "", this);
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
    pats->menuExtras = importer(PsPresets::PatternTiles);
    m_patternsPanel = pats;

    // Shapes
    auto* shapes = new PresetGridPanel("New shape from the current path, shape or type layer", "", this);
    shapes->items = [] {
        std::vector<PresetGridPanel::Item> v;
        const QStringList names = Shapes::customNames();
        for (int i = 0; i < names.size(); ++i)
            v.push_back({names[i], shapeThumb(i), Shapes::isUserCustom(i)});
        return v;
    };
    connect(shapes, &PresetGridPanel::chosen, this, [this](int i) {
        m_settings.customShape = i;
        m_settings.shapeKind = 6;
        m_toolBox->selectTool(ToolId::Shape);
        m_optionsBar->refresh();
        statusBar()->showMessage("Custom Shape tool: drag on the picture to draw the shape.", 3000);
    });
    connect(shapes, &PresetGridPanel::newRequested, this, &MainWindow::defineCustomShape);
    connect(shapes, &PresetGridPanel::deleteRequested, this, [this](int i) {
        if (Shapes::isUserCustom(i))
            Shapes::removeCustom(i);
        refreshShapeLists();
    });
    connect(shapes, &PresetGridPanel::renameRequested, this, [this](int i) {
        const QString n = QInputDialog::getText(this, "Rename Shape", "Name:", QLineEdit::Normal, Shapes::customNames().value(i)).trimmed();
        if (!n.isEmpty()) {
            Shapes::renameCustom(i, n);
            refreshShapeLists();
        }
    });
    shapes->menuExtras = [this](QMenu* m) {
        m->addAction("Import Shapes…", this, [this] {
            const QStringList files = QFileDialog::getOpenFileNames(this, "Import Shapes", QString(), "Custom shapes (*.csh)");
            int n = 0;
            QString why;
            for (const QString& f : files)
                n += Shapes::importCsh(f, &why);
            if (files.isEmpty())
                return;
            refreshShapeLists();
            if (n)
                statusBar()->showMessage(QString("%1 shape%2 added.").arg(n).arg(n == 1 ? "" : "s"), 4000);
            else
                QMessageBox::information(this, "Import Shapes", "No shapes could be read from the file. " + why);
        });
    };
    m_shapesPanel = shapes;

    // Styles
    auto* styles = new PresetGridPanel("New style from the current layer's effects", "", this);
    styles->items = [] {
        std::vector<PresetGridPanel::Item> v;
        const auto all = StyleLibrary::all();
        const size_t builtIn = StyleLibrary::builtIn().size();
        for (size_t i = 0; i < all.size(); ++i)
            v.push_back({all[i].name, StyleLibrary::thumb(all[i].style), i >= builtIn});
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
        const auto all = StyleLibrary::all();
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
        auto all = StyleLibrary::all();
        std::vector<StylePreset> user(all.begin() + long(StyleLibrary::builtIn().size()), all.end());
        user.push_back({name, *l->style});
        StyleLibrary::saveUser(user);
        styles->reload();
    });
    connect(styles, &PresetGridPanel::deleteRequested, this, [styles](int i) {
        const size_t builtIn = StyleLibrary::builtIn().size();
        auto all = StyleLibrary::all();
        if (size_t(i) < builtIn)
            return;
        std::vector<StylePreset> user(all.begin() + long(builtIn), all.end());
        user.erase(user.begin() + long(size_t(i) - builtIn));
        StyleLibrary::saveUser(user);
        styles->reload();
    });
    styles->menuExtras = importer(PsPresets::Styles);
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
                auto* it = new QListWidgetItem(Icons::get(toolInfo(p.tool).iconPath), p.name, list);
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
        add->setIcon(Icons::get(":/icons/layer-new.svg"));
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
        del->setIcon(Icons::get(":/icons/trash.svg"));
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

    m_histogram = new HistogramPanel(this);
    m_colorWheel = new ColorWheelPanel(this);
    m_pagesPanel = new PagesPanel(this);
    m_pixelPanel = new PixelArtPanel(&m_settings, this);
    connect(m_pixelPanel, &PixelArtPanel::command, this, &MainWindow::pixelCommand);
    connect(m_pixelPanel, &PixelArtPanel::tilesPicked, this, [this] { m_toolBox->selectTool(ToolId::TileMap); });
    m_spritePanel = new SpritePanel(this);
    connect(m_spritePanel, &SpritePanel::command, this, &MainWindow::spriteCommand);
    connectPagesPanel();
    m_addonPanel = new AddonPanel(this);
    connect(m_addonPanel, &AddonPanel::command, this, &MainWindow::addonCommand);
    m_materialsPanel = new MaterialsPanel(&m_settings, this);
    connectMaterialsPanel();
    m_libraryDocks = {
        makeDock("Histogram", "HistogramDock", m_histogram),
        makeDock("Pages", "PagesDock", m_pagesPanel),
        makeDock("Pixel Art", "PixelArtDock", m_pixelPanel),
        makeDock("Sprite Animation", "SpriteDock", m_spritePanel),
        makeDock("Minecraft Addon", "AddonDock", m_addonPanel),
        makeDock("Materials", "MaterialsDock", m_materialsPanel),
        makeDock("Color Wheel", "ColorWheelDock", m_colorWheel),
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
            showPanel(d);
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
    if (what.startsWith("web:")) {
        webCommand(what.mid(4));
        return;
    }
    if (what == "pixel:show") {
        showPanel(libraryDock("Pixel Art"));
        return;
    }
    if (what.startsWith("pixel:")) {
        if (what == "pixel:redraw" && currentView())
            currentView()->viewport()->update();
        else
            pixelCommand(what.mid(6));
        return;
    }
    if (what.startsWith("motion:")) {
        motionCommand(what.mid(7));
        return;
    }
    if (what.startsWith("phototext:")) {
        photoTextCommand(what.mid(10));
        return;
    }
    if (what.startsWith("balloon:")) {
        balloonCommand(what.mid(8));
        return;
    }
    if (what.startsWith("mesh:")) {
        meshCommand(what.mid(5));
        return;
    }
    if (what.startsWith("draw:")) {
        drawCommand(what.mid(5));
        return;
    }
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
