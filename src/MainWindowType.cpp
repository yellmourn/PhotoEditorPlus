// Type (text) commands of the main window: options bar, Character/Paragraph panels and the Type menu.
#include "MainWindow.h"
#include "dialogs/FontBrowserDialog.h"
#include "dialogs/MissingFontsDialog.h"
#include "DocArea.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "OptionsBar.h"
#include "dialogs/WarpTextDialog.h"
#include "panels/PropertiesPanel.h"
#include "panels/TypePanels.h"
#include "tools/TextTool.h"
#include "ToolBox.h"
#include "ColorSwatches.h"
#include <QStackedWidget>
#include <QTabWidget>

#include <QActionGroup>
#include <QDockWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QStatusBar>

TextTool* MainWindow::editingTextTool() const
{
    CanvasView* v = currentView();
    if (!v || m_central->currentWidget() != m_tabs)
        return nullptr;
    TextTool* t = v->textTool();
    return t && t->isEditing() ? t : nullptr;
}

Layer* MainWindow::activeTypeLayer() const
{
    CanvasView* v = currentView();
    if (!v || m_central->currentWidget() != m_tabs)
        return nullptr;
    Layer* l = v->document()->activeLayer();
    return l && l->text ? l : nullptr;
}

void MainWindow::applyTypeChar(int field, const QVariant& value)
{
    const CharField f = CharField(field);
    applyCharField(m_settings.typeStyle, f, value);
    if (TextTool* t = editingTextTool()) {
        t->applyChar(f, value);
        if (f == CharField::Size || f == CharField::Family || f == CharField::Style)
            currentView()->setFocus(); // keep typing after picking a font or size
    } else if (Layer* l = activeTypeLayer()) {
        TextTool::modifyLayer(currentView()->document(), l, [f, value](TextData& d) {
            d.applyChar(0, int(d.text.size()), [f, value](CharStyle& s) { applyCharField(s, f, value); });
            applyCharField(d.typingStyle, f, value);
        }, "Character");
    } else if (f == CharField::Color) {
        m_toolBox->swatches()->setForeground(value.value<QColor>());
        m_settings.foreground = value.value<QColor>();
    }
    refreshTypeUi();
}

void MainWindow::applyTypePara(int field, const QVariant& value)
{
    const ParaField f = ParaField(field);
    applyParaField(m_settings.typePara, f, value);
    if (TextTool* t = editingTextTool()) {
        t->applyPara(f, value);
    } else if (Layer* l = activeTypeLayer()) {
        TextTool::modifyLayer(currentView()->document(), l, [f, value](TextData& d) {
            d.applyPara(0, int(d.text.size()), [f, value](ParaStyle& s) { applyParaField(s, f, value); });
        }, "Paragraph");
    }
    refreshTypeUi();
}

void MainWindow::applyTypeAntiAlias(int antiAlias)
{
    m_settings.typeAntiAlias = antiAlias;
    if (TextTool* t = editingTextTool())
        t->modifyData([antiAlias](TextData& d) { d.antiAlias = antiAlias; });
    else if (Layer* l = activeTypeLayer())
        TextTool::modifyLayer(currentView()->document(), l, [antiAlias](TextData& d) { d.antiAlias = antiAlias; },
                              "Anti-Alias");
    refreshTypeUi();
}

void MainWindow::applyTypeSoften(double px)
{
    if (TextTool* t = editingTextTool())
        t->modifyData([px](TextData& d) { d.soften = px; });
    else if (Layer* l = activeTypeLayer())
        TextTool::modifyLayer(currentView()->document(), l, [px](TextData& d) { d.soften = px; }, "Soften Text");
    refreshTypeUi();
}

void MainWindow::setTypeOrientation(bool vertical)
{
    if (TextTool* t = editingTextTool()) {
        t->modifyData([vertical](TextData& d) { d.vertical = vertical; });
    } else if (Layer* l = activeTypeLayer()) {
        TextTool::modifyLayer(currentView()->document(), l, [vertical](TextData& d) { d.vertical = vertical; },
                              "Change Text Orientation");
    } else {
        // No type selected: switch between the horizontal and vertical Type tools.
        const bool mask = m_settings.typeVariant >= 2;
        m_settings.typeVariant = vertical ? (mask ? 2 : 1) : (mask ? 3 : 0);
    }
    refreshTypeUi();
}

void MainWindow::toggleTypeOrientation()
{
    if (TextTool* t = editingTextTool())
        setTypeOrientation(!t->data().vertical);
    else if (Layer* l = activeTypeLayer())
        setTypeOrientation(!l->text->vertical);
    else
        setTypeOrientation(!(m_settings.typeVariant == 1 || m_settings.typeVariant == 2));
}

void MainWindow::convertTypeKind()
{
    if (TextTool* t = editingTextTool())
        t->commit();
    Layer* l = activeTypeLayer();
    if (!l)
        return;
    Document* doc = currentView()->document();
    const bool toBox = !l->text->boxText;
    TextTool::modifyLayer(doc, l, [toBox, doc](TextData& d) {
        TextLayout lay(d, doc->dpi());
        const QRectF f = lay.frame();
        if (toBox) {
            // The box goes around the current lines.
            d.boxText = true;
            d.box = f.size() + QSizeF(4, 4);
            d.transform = QTransform::fromTranslate(f.left() - 2, f.top() - 2 + TextLayout(d, doc->dpi()).boxLift()) * d.transform;
        } else {
            // Each wrapped line becomes its own line of point text.
            const double lift = lay.boxLift();
            d.boxText = false;
            const QPointF origin = TextLayout(d, doc->dpi()).frame().topLeft();
            d.transform = QTransform::fromTranslate(f.left() - origin.x(), f.top() - origin.y() - lift) * d.transform;
        }
    }, toBox ? "Convert to Paragraph Text" : "Convert to Point Text");
    refreshTypeUi();
}

void MainWindow::warpText()
{
    if (TextTool* t = editingTextTool())
        t->commit();
    Layer* l = activeTypeLayer();
    CanvasView* view = currentView();
    if (!l || !view) {
        statusBar()->showMessage("Select a type layer first (Warp Text bends type and keeps it editable).", 5000);
        return;
    }
    Document* doc = view->document();
    const quint64 id = l->id();
    TextData base = TextTool::currentData(l);
    WarpTextDialog dlg(base.warp, this);
    connect(&dlg, &WarpTextDialog::previewChanged, this, [doc, id, base](const TextWarp& w) {
        Layer* layer = doc->findLayer(id);
        if (!layer)
            return;
        TextData d = base;
        d.warp = w;
        TextTool::renderInto(doc, layer, d);
    });
    const bool ok = dlg.exec() == QDialog::Accepted;
    Layer* layer = doc->findLayer(id);
    if (!layer)
        return;
    if (ok && !(dlg.warp() == base.warp)) {
        const TextWarp w = dlg.warp();
        layer->text = std::make_shared<TextData>(base);
        TextTool::modifyLayer(doc, layer, [w](TextData& d) { d.warp = w; }, "Warp Text");
    } else {
        TextData d = base;
        TextTool::renderInto(doc, layer, d);
    }
}

void MainWindow::rasterizeType()
{
    if (TextTool* t = editingTextTool())
        t->commit();
    if (Layer* l = activeTypeLayer()) {
        l->text.reset();
        currentView()->document()->commit("Rasterize Type");
        refreshTypeUi();
        updateLayerActions();
    }
}

void MainWindow::showTypePanels()
{
    const bool show = !(isPanelShown(m_characterDock) && isPanelShown(m_paragraphDock));
    if (show) {
        showPanel(m_paragraphDock);
        showPanel(m_characterDock);
        refreshTypeUi();
    } else {
        hidePanel(m_characterDock);
        hidePanel(m_paragraphDock);
    }
}

void MainWindow::refreshTypeUi()
{
    if (!m_character || !m_optionsBar)
        return;
    CharStyle cs = m_settings.typeStyle;
    cs.color = m_settings.foreground;
    ParaStyle ps = m_settings.typePara;
    int aa = m_settings.typeAntiAlias;
    bool editing = false;
    bool vertical = m_settings.typeVariant == 1 || m_settings.typeVariant == 2;
    bool box = false;
    if (TextTool* t = editingTextTool()) {
        cs = t->currentCharStyle();
        ps = t->currentParaStyle();
        aa = t->data().antiAlias;
        vertical = t->data().vertical;
        box = t->data().boxText;
        editing = true;
    } else if (Layer* l = activeTypeLayer()) {
        cs = l->text->styleAt(1);
        ps = l->text->para(0);
        aa = l->text->antiAlias;
        vertical = l->text->vertical;
        box = l->text->boxText;
    }
    m_optionsBar->setTypeState(cs, ps, aa, editing);
    m_character->setState(cs, aa);
    m_paragraph->setState(ps);
    if (m_properties)
        m_properties->setTypeState(cs, ps, aa, vertical, box);
    if (m_typeConvertAction) {
        m_typeConvertAction->setText(box ? "Convert to Point Text" : "Convert to Paragraph Text");
        m_typeConvertAction->setEnabled(activeTypeLayer() != nullptr);
    }
}

void MainWindow::createTypeMenu(QMenuBar* mb)
{
    QMenu* type = mb->addMenu("&Type");
    QMenu* panels = type->addMenu("Panels");
    panels->addAction("Character Panel", this, [this] {
        showPanel(m_characterDock);
        refreshTypeUi();
    });
    panels->addAction("Paragraph Panel", this, [this] {
        showPanel(m_paragraphDock);
        refreshTypeUi();
    });
    QMenu* aa = type->addMenu("Anti-Alias");
    const QStringList names = TypeUi::antiAliasNames();
    for (int i = 0; i < names.size(); ++i)
        aa->addAction(names[i], this, [this, i] { applyTypeAntiAlias(i); });
    QMenu* orient = type->addMenu("Orientation");
    orient->addAction("Horizontal", this, [this] { setTypeOrientation(false); });
    orient->addAction("Vertical", this, [this] { setTypeOrientation(true); });
    QMenu* lang = type->addMenu("Language");
    connect(lang, &QMenu::aboutToShow, this, [this, lang] { fillLanguageMenu(lang); });
    fillLanguageMenu(lang);
    type->addSeparator();
    m_typeConvertAction = type->addAction("Convert to Paragraph Text", this, &MainWindow::convertTypeKind);
    type->addAction("Create Work Path", this, [this] { typeToOutlines(0); });
    type->addAction("Convert to Shape", this, [this] { typeToOutlines(1); });
    type->addAction("Convert to Frame", this, [this] { typeToOutlines(2); });
    type->addSeparator();
    type->addAction("Warp Text…", this, &MainWindow::warpText);
    type->addAction("Flip Type on Path", this, [this] {
        if (TextTool* t = editingTextTool())
            t->commit();
        Layer* l = activeTypeLayer();
        CanvasView* view = currentView();
        if (!l || !view || !l->text || !l->text->onPath) {
            statusBar()->showMessage("Select a type layer that runs along a path.", 4000);
            return;
        }
        TextTool::modifyLayer(view->document(), l, [](TextData& d) {
            d.pathFlip = !d.pathFlip;
            d.pathStart = d.path.length() - d.pathStart;
        }, "Flip Type on Path");
    });
    type->addAction("Edit Text in Photo", this, [this] { photoTextCommand("start"); });
    type->addAction("Match Font…", this, &MainWindow::matchFont);
    type->addAction("Font Browser…", this, [this] {
        const QString f = FontBrowserDialog::pick(m_settings.typeStyle.family, this);
        if (f.isEmpty())
            return;
        applyTypeChar(int(CharField::Family), f);
        refreshTypeUi();
    });
    QMenu* dyn = type->addMenu("Insert Dynamic Text");
    const QStringList codes = TextEngine::dynamicCodes();
    const QStringList labels = {"Date", "Time", "File Name", "Width (px)", "Height (px)", "Resolution", "Page Number", "Number of Pages"};
    for (int i = 0; i < codes.size(); ++i) {
        const QString code = codes[i];
        dyn->addAction(labels.value(i) + "   " + code, this, [this, code] {
            if (TextTool* t = editingTextTool()) {
                t->insertText(code);
                currentView()->setFocus();
            } else {
                statusBar()->showMessage("Click in text with the Type tool first, then insert " + code + ".", 4000);
            }
        });
    }
    dyn->addSeparator();
    dyn->addAction("Update All Dynamic Text", this, [this] { updateDynamicText(); });
    type->addAction("Replace Missing Fonts…", this, [this] {
        CanvasView* view = currentView();
        if (!view)
            return;
        if (TextTool* t = editingTextTool())
            t->commit();
        if (MissingFontsDialog::missing(view->document()).isEmpty())
            statusBar()->showMessage("Every font this document uses is installed.", 4000);
        else if (MissingFontsDialog::ask(view->document(), this))
            refreshTypeUi();
    });
    type->addSeparator();
    type->addAction("Rasterize Type Layer", this, &MainWindow::rasterizeType);
    connect(type, &QMenu::aboutToShow, this, [this] { refreshTypeUi(); });
}

void MainWindow::updateDynamicText()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    int n = 0;
    std::function<void(Layer*)> walk = [&](Layer* g) {
        for (const auto& c : g->children) {
            if (c->text && TextEngine::hasDynamic(*c->text)) {
                TextData data = TextTool::currentData(c.get());
                TextTool::renderInto(d, c.get(), data);
                c->text = std::make_shared<TextData>(data);
                ++n;
            }
            if (c->isGroup)
                walk(c.get());
        }
    };
    walk(d->root());
    if (n) {
        const Document::WholeDocument whole(d);
        d->commit("Update Dynamic Text");
    }
    statusBar()->showMessage(n ? QString("Updated %1 type layer(s).").arg(n) : QString("No dynamic text in this document."), 3000);
}
