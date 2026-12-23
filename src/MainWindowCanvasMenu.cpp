// Right-click (or pen side button) menu on the canvas, and the pen's eraser end, like the 2023 editor:
// brush tools show the brush picker, selection tools a selection menu, the Move tool the layers
// under the pointer, other tools the common commands.
#include "MainWindow.h"
#include "UiStyle.h"
#include <QApplication>
#include "BrushPicker.h"
#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "OptionsBar.h"
#include "Shortcuts.h"
#include "ToolBox.h"
#include "ToolSettings.h"
#include "tools/PaintTool.h"

#include <QMenu>
#include <QStatusBar>
#include <QTimer>
#include <functional>

namespace {
QAction* command(const QString& top, const QString& name)
{
    for (const Shortcuts::MenuCommand& c : Shortcuts::menuCommands())
        if (c.id.startsWith(top + "/") && (c.id.endsWith("/" + name)))
            return c.action;
    return nullptr;
}

bool isBrushTool(ToolId t)
{
    switch (t) {
    case ToolId::Brush: case ToolId::Pencil: case ToolId::Eraser: case ToolId::MixerBrush:
    case ToolId::ColorReplace: case ToolId::BgEraser: case ToolId::CloneStamp: case ToolId::Heal:
    case ToolId::PatternStamp: case ToolId::SpotHeal: case ToolId::HistoryBrush: case ToolId::Blur:
    case ToolId::Sharpen: case ToolId::Smudge: case ToolId::Dodge: case ToolId::Burn: case ToolId::Sponge:
        return true;
    default:
        return false;
    }
}

bool isSelectionTool(ToolId t)
{
    switch (t) {
    case ToolId::RectMarquee: case ToolId::Lasso: case ToolId::PolyLasso: case ToolId::MagneticLasso:
    case ToolId::MagicWand: case ToolId::QuickSelect:
        return true;
    default:
        return false;
    }
}

void layersAt(Layer* group, const QPoint& p, std::vector<Layer*>& out)
{
    // Top-most first.
    for (auto it = group->children.rbegin(); it != group->children.rend(); ++it) {
        Layer* l = it->get();
        if (!l->visible)
            continue;
        if (l->isGroup) {
            layersAt(l, p, out);
            continue;
        }
        const QPoint lp = p - l->offset;
        if (QRect(QPoint(0, 0), l->image.size()).contains(lp) && qAlpha(l->image.pixel(lp)) > 8)
            out.push_back(l);
    }
}
} // namespace

void MainWindow::showCanvasMenu(CanvasView* view, const QPoint& global, const QPointF& imagePos)
{
    if (!view || view != currentView())
        return;
    const ToolId tool = m_toolBox->currentTool();
    Document* d = view->document();
    if (Shortcuts::style() == UiStyle::Krita && !(QApplication::keyboardModifiers() & Qt::ShiftModifier)) {
        showPopupPalette(global); // Krita style: the pop-up palette (Shift+right-click = the usual menu)
        return;
    }

    if (tool == ToolId::Slice || tool == ToolId::SliceSelect) {
        QMenu menu(this);
        const bool chosen = !view->selectedSlices().isEmpty();
        auto add = [&](const QString& text, const QString& what, bool on) {
            menu.addAction(text, this, [this, what] { webCommand(what); })->setEnabled(on);
        };
        add("Slice Options…", "sliceOptions", chosen);
        add("Divide Slice…", "divideSlice", chosen);
        add("Promote to User Slice", "promoteSlice", chosen);
        add("Delete Slice", "deleteSlice", chosen);
        menu.addSeparator();
        add("Bring to Front", "sliceFront", chosen);
        add("Send to Back", "sliceBack", chosen);
        menu.addSeparator();
        add("Slices From Guides", "slicesFromGuides", !d->guides().empty());
        add("Clear Slices", "clearSlices", true);
        add("Export Slices as Web Page…", "exportSlices", true);
        menu.exec(global);
        return;
    }

    if (isBrushTool(tool)) {
        // The brush picker (size, hardness, tips) at the pointer.
        BrushParams& bp = PaintTool::paramsFor(&m_settings, tool);
        auto* picker = new BrushPicker(&bp, &m_settings, this);
        picker->hide();
        connect(picker, &BrushPicker::changed, m_optionsBar, &OptionsBar::brushPicked);
        picker->openPanelAt(global);
        // The picker lives as long as its popup.
        QTimer* reaper = new QTimer(picker);
        reaper->setInterval(500);
        connect(reaper, &QTimer::timeout, picker, [picker] {
            if (!picker->panelVisible())
                picker->deleteLater();
        });
        reaper->start();
        return;
    }

    QMenu menu(this);
    auto add = [&menu](QAction* a) {
        if (a)
            menu.addAction(a);
    };
    if (tool == ToolId::Move) {
        std::vector<Layer*> hits;
        layersAt(d->root(), QPoint(int(std::floor(imagePos.x())), int(std::floor(imagePos.y()))), hits);
        if (hits.empty())
            menu.addAction("No layer here")->setEnabled(false);
        for (Layer* l : hits) {
            QAction* a = menu.addAction(l->name);
            a->setCheckable(true);
            a->setChecked(l == d->activeLayer());
            const quint64 id = l->id();
            connect(a, &QAction::triggered, this, [this, id] {
                CanvasView* v = currentView();
                if (!v)
                    return;
                std::function<Layer*(Layer*)> find = [&find, id](Layer* g) -> Layer* {
                    for (auto& c : g->children) {
                        if (c->id() == id)
                            return c.get();
                        if (Layer* f = find(c.get()))
                            return f;
                    }
                    return nullptr;
                };
                if (Layer* l = find(v->document()->root()))
                    v->document()->setActiveLayer(l);
            });
        }
    } else if (isSelectionTool(tool) && d->hasSelection()) {
        add(command("Select", "Deselect"));
        add(command("Select", "Inverse"));
        menu.addSeparator();
        add(command("Select", "Feather"));
        add(command("Select", "Select and Mask"));
        menu.addSeparator();
        add(command("Select", "Save Selection"));
        menu.addSeparator();
        add(command("Layer", "Layer via Copy"));
        add(command("Layer", "Layer via Cut"));
        menu.addSeparator();
        add(command("Edit", "Free Transform"));
        add(command("Select", "Transform Selection"));
        menu.addSeparator();
        add(command("Edit", "Fill"));
        add(command("Edit", "Stroke"));
        add(command("Edit", "Content-Aware Fill"));
    } else if (isSelectionTool(tool)) {
        add(command("Select", "All"));
        add(command("Select", "Reselect"));
        add(command("Select", "Color Range"));
        menu.addSeparator();
        add(command("Edit", "Fill"));
    } else {
        add(command("Edit", "Undo"));
        add(command("Edit", "Redo"));
        menu.addSeparator();
        add(command("Edit", "Free Transform"));
        add(command("Select", "Deselect"));
        add(command("Select", "All"));
    }
    if (menu.isEmpty())
        return;
    menu.exec(global);
}

void MainWindow::penEraserSwitched(bool eraserEnd)
{
    if (eraserEnd) {
        const ToolId cur = m_toolBox->currentTool();
        if (cur == ToolId::Eraser || cur == ToolId::BgEraser || cur == ToolId::MagicEraser)
            return;
        m_penToolBeforeEraser = int(cur);
        m_toolBox->selectTool(ToolId::Eraser);
    } else if (m_penToolBeforeEraser >= 0) {
        m_toolBox->selectTool(ToolId(m_penToolBeforeEraser));
        m_penToolBeforeEraser = -1;
    }
}

// Layer > New > Layer via Copy / Layer via Cut: the selected pixels of the active layer on a new layer.
bool MainWindow::layerViaSelection(Document* d, bool cut)
{
    Layer* src = d ? d->activeLayer() : nullptr;
    if (!src || src->isGroup || src->image.isNull() || !d->hasSelection()) {
        statusBar()->showMessage("Select an area of a pixel layer first.", 3000);
        return false;
    }
    if (src->text || src->shape || src->smart || src->adjustment || src->fill) {
        statusBar()->showMessage("Rasterize this layer first (Layer > Rasterize).", 4000);
        return false;
    }
    const QRect layerRect(src->offset, src->image.size());
    const QRect r = d->selectionBounds() & layerRect;
    if (r.isEmpty()) {
        statusBar()->showMessage("The selection doesn't cover any pixels of this layer.", 3000);
        return false;
    }
    const QImage& sel = d->selection();
    QImage srcImg = src->image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage out(r.size(), QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    const QColor bg = m_settings.background;
    bool any = false;
    for (int y = r.top(); y <= r.bottom(); ++y) {
        const uchar* s = sel.constScanLine(y);
        QRgb* sp = reinterpret_cast<QRgb*>(srcImg.scanLine(y - src->offset.y()));
        QRgb* op = reinterpret_cast<QRgb*>(out.scanLine(y - r.top()));
        for (int x = r.left(); x <= r.right(); ++x) {
            const int k = s[x];
            if (!k)
                continue;
            QRgb& p = sp[x - src->offset.x()];
            op[x - r.left()] = qRgba(qRed(p) * k / 255, qGreen(p) * k / 255, qBlue(p) * k / 255, qAlpha(p) * k / 255);
            any = any || qAlpha(p) > 0;
            if (cut) {
                const int keep = 255 - k;
                if (src->isBackground) // the Background stays opaque: the hole shows the background colour
                    p = qRgba((qRed(p) * keep + bg.red() * k) / 255, (qGreen(p) * keep + bg.green() * k) / 255,
                              (qBlue(p) * keep + bg.blue() * k) / 255, 255);
                else
                    p = qRgba(qRed(p) * keep / 255, qGreen(p) * keep / 255, qBlue(p) * keep / 255, qAlpha(p) * keep / 255);
            }
        }
    }
    if (!any) {
        statusBar()->showMessage("The selected area is empty.", 3000);
        return false;
    }
    if (cut) {
        src->image = srcImg;
        src->hi = QImage(); // 16-bit copy no longer matches
    }
    d->insertLayer(Layer::createPixelLayer(d->nextLayerName(), out, r.topLeft()));
    d->commit(cut ? "Layer via Cut" : "Layer via Copy");
    return true;
}
