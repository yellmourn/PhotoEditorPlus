// More Type commands: type into shapes, paths and frames, find and replace, spelling, matching a font, and
// Define Custom Shape.
#include "MainWindow.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "OptionsBar.h"
#include "Spell.h"
#include "TextEngine.h"
#include "ToolBox.h"
#include "VectorPath.h"
#include "ai/AiCatalog.h"
#include "dialogs/MatchFontDialog.h"
#include "dialogs/TextSearchDialogs.h"
#include "panels/LibraryPanels.h"
#include "tools/AnnotateTools.h"
#include "tools/PathTools.h"
#include "tools/PhotoTextTool.h"
#include "tools/TextTool.h"

#include <QActionGroup>
#include <QInputDialog>
#include <QMenu>
#include <QStatusBar>

namespace {
// Selected type layers, else the active one.
std::vector<Layer*> typeLayers(Document* doc)
{
    std::vector<Layer*> out;
    for (Layer* l : doc->selectedTopLayers())
        if (l->text)
            out.push_back(l);
    if (out.empty() && doc->activeLayer() && doc->activeLayer()->text)
        out.push_back(doc->activeLayer());
    return out;
}

std::shared_ptr<const ShapeData> filled(const VectorPath& path, const QColor& color)
{
    auto d = std::make_shared<ShapeData>();
    d->path = path;
    d->fill.type = FillData::Solid;
    d->fill.color = color;
    return d;
}

VectorPath joined(const std::vector<std::pair<VectorPath, QColor>>& parts)
{
    VectorPath all;
    for (const auto& part : parts)
        all.subs.insert(all.subs.end(), part.first.subs.begin(), part.first.subs.end());
    return all;
}
} // namespace

void MainWindow::typeToOutlines(int kind)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* doc = v->document();
    const std::vector<Layer*> layers = typeLayers(doc);
    if (layers.empty()) {
        statusBar()->showMessage("Select a type layer first.", 4000);
        return;
    }
    VectorPath all; // for the Work Path
    int done = 0;
    bool noOutline = false;
    for (Layer* l : layers) {
        if (kind != 0 && l->isLocked(Layer::LockPixels))
            continue;
        const auto parts = TextEngine::letterPaths(TextTool::drawnData(doc, l), doc->dpi());
        const VectorPath whole = joined(parts);
        if (whole.isEmpty()) {
            noOutline = true;
            continue;
        }
        ++done;
        if (kind == 0) {
            all.subs.insert(all.subs.end(), whole.subs.begin(), whole.subs.end());
        } else if (kind == 1) {
            if (parts.size() == 1) {
                l->text.reset();
                Shapes::render(l, *filled(parts[0].first, parts[0].second), doc->size());
                continue;
            }
            // One shape layer for each colour, in a group that takes over the layer's look.
            LayerPtr group = Layer::createGroup(l->name);
            group->visible = l->visible;
            group->opacity = l->opacity;
            group->blend = l->blend;
            group->mask = l->mask;
            group->vmask = l->vmask;
            group->style = l->style;
            int n = 0;
            for (const auto& [path, color] : parts) {
                LayerPtr s = Layer::createPixelLayer(QString("%1 %2").arg(l->name).arg(++n), QImage());
                Shapes::render(s.get(), *filled(path, color), doc->size());
                group->addChild(s, int(group->children.size()));
            }
            Layer* parent = l->parent;
            const int at = l->indexInParent();
            parent->children.erase(parent->children.begin() + at);
            parent->addChild(group, at);
            doc->setActiveLayer(group.get());
        } else {
            FrameTool::makeFrame(l, whole);
        }
    }
    if (!done) {
        statusBar()->showMessage(noOutline ? "This text has no outlines (empty text or a picture font)." : "The type layer is locked.", 5000);
        return;
    }
    if (kind == 0) {
        PathList pl = PathEdit::paths(doc);
        if (pl.work < 0 || pl.work >= int(pl.paths.size())) {
            pl.paths.push_back({"Work Path", all});
            pl.work = int(pl.paths.size()) - 1;
        } else {
            pl.paths[size_t(pl.work)].path = all;
        }
        pl.selected = pl.work;
        PathEdit::setPaths(doc, pl);
        doc->commit("Create Work Path");
        statusBar()->showMessage("The letters are now the Work Path (Paths panel).", 4000);
    } else {
        doc->commit(kind == 1 ? "Convert to Shape" : "Convert to Frame");
        statusBar()->showMessage(kind == 1 ? "The text is now a shape: edit its points with the path tools."
                                           : "The text is now a frame. Paste (Ctrl+V) or File > Place > Place Embedded to put a picture inside it.", 5000);
    }
    refreshTypeUi();
    updateLayerActions();
}

TextSearch MainWindow::textSearch()
{
    TextSearch s;
    s.view = [this] { return currentView(); };
    s.pickTypeTool = [this] {
        if (m_toolBox->currentTool() != ToolId::Type)
            m_toolBox->selectTool(ToolId::Type);
    };
    return s;
}

void MainWindow::findReplaceText()
{
    if (!m_findText) {
        m_findText = new FindReplaceDialog(textSearch(), this);
    }
    m_findText->show();
    m_findText->raise();
    m_findText->activateWindow();
}

void MainWindow::checkSpelling()
{
    if (!currentView())
        return;
    if (!m_spelling)
        m_spelling = new SpellDialog(textSearch(), this);
    m_spelling->show();
    m_spelling->raise();
    m_spelling->activateWindow();
    m_spelling->start();
}

void MainWindow::matchFont()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    MatchFontDialog dlg(d->composite8(), d->hasSelection() ? d->selectionBounds() : QRect(), this);
    if (dlg.exec() != QDialog::Accepted || dlg.family().isEmpty())
        return;
    applyTypeChar(int(CharField::Family), dlg.family());
    applyTypeChar(int(CharField::Style), dlg.style());
    if (!activeTypeLayer())
        m_toolBox->selectTool(ToolId::Type);
    statusBar()->showMessage(QString("Font set to %1 %2.").arg(dlg.family(), dlg.style()), 5000);
}

void MainWindow::photoTextCommand(const QString& what)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    if (what == "type") { // the words are text now: ready to be typed over
        Layer* l = v->document()->activeLayer();
        if (!l || !l->text)
            return;
        m_toolBox->selectTool("Horizontal Type Tool");
        v->textTool()->startEditing(l);
        v->textTool()->selectRange(0, int(l->text->text.size()));
        v->setFocus();
        return;
    }
    if (!PhotoTextTool::ready() && !wantsAiPack(AiCatalog::kRead, "Edit Text in Photo", "Words in photos"))
        return;
    m_toolBox->selectTool(ToolId::PhotoText);
}

void MainWindow::setTextLanguage(const QString& code)
{
    Spell::setDefaultLanguage(code);
    if (TextTool* t = editingTextTool()) {
        t->modifyData([code](TextData& d) { d.language = code; });
    } else if (Layer* l = activeTypeLayer()) {
        TextTool::modifyLayer(currentView()->document(), l, [code](TextData& d) { d.language = code; }, "Text Language");
    }
    refreshTypeUi();
}

void MainWindow::fillLanguageMenu(QMenu* menu)
{
    menu->clear();
    QString now = Spell::defaultLanguage();
    if (TextTool* t = editingTextTool(); t && !t->data().language.isEmpty())
        now = t->data().language;
    else if (Layer* l = activeTypeLayer(); l && !l->text->language.isEmpty())
        now = l->text->language;
    for (const QString& code : Spell::languages()) {
        QAction* a = menu->addAction(Spell::languageName(code), this, [this, code] { setTextLanguage(code); });
        a->setCheckable(true);
        a->setChecked(code == now);
    }
}

void MainWindow::defineCustomShape()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    VectorPath path = PathEdit::current(d).path;
    QString name = "Shape";
    if (Layer* l = d->activeLayer(); path.isEmpty() && l && l->text) {
        path = joined(TextEngine::letterPaths(TextTool::drawnData(d, l), d->dpi()));
        name = l->name;
    }
    if (path.isEmpty()) {
        statusBar()->showMessage("Draw or select a path, a shape layer or a type layer first.", 5000);
        return;
    }
    bool ok = false;
    name = QInputDialog::getText(this, "Shape Name", "Name:", QLineEdit::Normal, name, &ok).trimmed();
    if (!ok || name.isEmpty())
        return;
    m_settings.customShape = Shapes::addCustom(name, path);
    refreshShapeLists();
    statusBar()->showMessage("Shape saved. Find it in the Shapes panel and the Custom Shape tool.", 5000);
}

void MainWindow::refreshShapeLists()
{
    m_settings.customShape = std::clamp(m_settings.customShape, 0, std::max(0, int(Shapes::customNames().size()) - 1));
    if (m_shapesPanel)
        m_shapesPanel->reload();
    m_optionsBar->refresh();
}
