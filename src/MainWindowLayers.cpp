// Layer features of the main window: adjustments, adjustment and fill layers, layer
// styles, masks, rasterizing, and the Properties panel.
#include "MainWindow.h"

#include "Adjustments.h"
#include "CanvasView.h"
#include "Compositor.h"
#include "Document.h"
#include "Layer.h"
#include "LayerStyle.h"
#include "Patterns.h"
#include "dialogs/AdjustmentDialogs.h"
#include "dialogs/ColorPickerDialog.h"
#include "dialogs/LayerStyleDialog.h"
#include "panels/LayersPanel.h"
#include "panels/PropertiesPanel.h"
#include "tools/Tool.h"

#include <QDockWidget>
#include <QMenu>
#include <QMessageBox>
#include <QStatusBar>

namespace {
// Adjustments in the order of the Image > Adjustments menu; -1 marks a separator.
const int kAdjustmentOrder[] = {
    int(AdjKind::BrightnessContrast), int(AdjKind::Levels), int(AdjKind::Curves), int(AdjKind::Exposure), -1,
    int(AdjKind::Vibrance), int(AdjKind::HueSaturation), int(AdjKind::ColorBalance), int(AdjKind::BlackWhite),
    int(AdjKind::PhotoFilter), int(AdjKind::ChannelMixer), -1,
    int(AdjKind::Invert), int(AdjKind::Posterize), int(AdjKind::Threshold), int(AdjKind::GradientMap),
    int(AdjKind::SelectiveColor), -1,
    int(AdjKind::ShadowsHighlights), -1,
    int(AdjKind::Desaturate), int(AdjKind::ReplaceColor), int(AdjKind::Equalize),
};

QImage selectionOrWhite(Document* d)
{
    if (d->hasSelection())
        return d->selection().copy();
    QImage m(d->size(), QImage::Format_Grayscale8);
    m.fill(255);
    return m;
}
} // namespace

void MainWindow::createLayerDocks(const std::function<QDockWidget*(const QString&, const QString&, QWidget*)>& makeDock)
{
    m_properties = new PropertiesPanel(this);
    m_propertiesDock = makeDock("Properties", "PropertiesDock", m_properties);
    connect(m_properties, &PropertiesPanel::layerStyleRequested, this, [this] { openLayerStyle(0); });
    connect(m_layers, &LayersPanel::layerStyleRequested, this, [this] { openLayerStyle(0); });
    connect(m_layers, &LayersPanel::addMaskRequested, this, [this] {
        CanvasView* v = currentView();
        if (v)
            addLayerMask(v->document()->hasSelection() ? 2 : 0);
    });
    connect(m_layers, &LayersPanel::propertiesRequested, this, [this] {
        m_propertiesDock->show();
        m_propertiesDock->raise();
    });
}

void MainWindow::setLayerPanelsDocument(Document* doc)
{
    if (m_properties)
        m_properties->setDocument(doc);
}

void MainWindow::createAdjustmentsMenu(QMenu* adj)
{
    for (int k : kAdjustmentOrder) {
        if (k < 0) {
            adj->addSeparator();
            continue;
        }
        const AdjKind kind = AdjKind(k);
        QString text = Adjustments::name(kind);
        text.replace("&", "&&");
        if (Adjustments::hasDialog(kind))
            text += "…";
        QAction* a = adj->addAction(text, this, [this, k] { runAdjustmentDialog(k); });
        a->setShortcut(QKeySequence(Adjustments::shortcut(kind)));
        m_docActions << a;
    }
}

void MainWindow::runAdjustmentDialog(int k)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    const AdjKind kind = AdjKind(k);
    // Ctrl+I on a mask inverts the mask.
    if (Layer* m = ToolUtil::maskTarget(d); m && kind == AdjKind::Invert) {
        m->mask.ensureCovers(QRect(QPoint(0, 0), d->size()));
        if (d->hasSelection()) {
            for (int y = 0; y < d->height(); ++y) {
                uchar* line = m->mask.image.scanLine(y - m->mask.offset.y());
                for (int x = 0; x < d->width(); ++x) {
                    const int s = d->selectionAt(x, y);
                    uchar& px = line[x - m->mask.offset.x()];
                    px = uchar((px * (255 - s) + (255 - px) * s) / 255);
                }
            }
        } else {
            m->mask.image.invertPixels();
            m->mask.defaultColor = uchar(255 - m->mask.defaultColor);
        }
        d->commit("Invert");
        return;
    }
    if (!AdjustmentDialog::canAdjust(d, this))
        return;
    if (!Adjustments::hasDialog(kind)) {
        Layer* l = d->activeLayer();
        l->image = Adjustments::apply(l->image, AdjustmentData{kind, Adjustments::defaults(kind)}, l, d);
        d->commit(Adjustments::name(kind));
        return;
    }
    AdjustmentEditDialog dlg(d, kind, this);
    dlg.exec();
}

void MainWindow::newAdjustmentLayer(int k)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    const AdjKind kind = AdjKind(k);
    auto layer = std::make_shared<Layer>();
    layer->name = d->nextLayerName(Adjustments::name(kind));
    layer->adjustment = std::make_shared<AdjustmentData>(AdjustmentData{kind, Adjustments::defaults(kind)});
    layer->mask.image = selectionOrWhite(d);
    d->insertLayer(layer);
    d->setMaskEditing(true);
    d->commit("New " + Adjustments::name(kind) + " Layer");
    m_propertiesDock->show();
    m_propertiesDock->raise();
}

void MainWindow::newFillLayer(int type)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    FillData f;
    f.type = FillData::Type(type);
    QString name;
    if (type == FillData::Solid) {
        const QColor c = ColorPickerDialog::getColor(m_settings.foreground, this, "Pick a Solid Color");
        if (!c.isValid())
            return;
        f.color = c;
        name = "Color Fill";
    } else if (type == FillData::Gradient) {
        f.stops = {{0.0, m_settings.foreground}, {1.0, m_settings.background}};
        name = "Gradient Fill";
    } else {
        f.pattern = Patterns::at(0).image;
        f.patternName = Patterns::at(0).name;
        name = "Pattern Fill";
    }
    auto layer = std::make_shared<Layer>();
    layer->name = d->nextLayerName(name);
    layer->fill = std::make_shared<FillData>(f);
    layer->mask.image = selectionOrWhite(d);
    d->insertLayer(layer);
    d->setMaskEditing(true);
    d->commit("New Fill Layer");
    m_propertiesDock->show();
    m_propertiesDock->raise();
}

void MainWindow::openLayerStyle(int page)
{
    CanvasView* v = currentView();
    if (!v || !v->document()->activeLayer())
        return;
    v->finishTool();
    Layer* l = v->document()->activeLayer();
    if (l->isAdjustment()) {
        QMessageBox::information(this, "Layer Style", "Layer styles can't be used on adjustment layers.");
        return;
    }
    if (l->isBackground) {
        // Effects need transparency around the layer, so it becomes a normal layer.
        l->isBackground = false;
        l->name = "Layer 0";
    }
    LayerStyleDialog dlg(v->document(), page, this);
    dlg.exec();
}

void MainWindow::addLayerMask(int how)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    Layer* l = d->activeLayer();
    if (!l || l->isBackground) {
        statusBar()->showMessage("The Background layer can't have a mask. Double-click it in the Layers panel to make it a normal layer first.", 5000);
        return;
    }
    if (!l->mask.isNull() && !l->isSpecial() && how < 4) {
        statusBar()->showMessage("This layer already has a mask.", 3000);
        return;
    }
    QImage m(d->size(), QImage::Format_Grayscale8);
    switch (how) {
    case 0: m.fill(255); break;
    case 1: m.fill(0); break;
    case 2:
    case 3:
        if (!d->hasSelection()) {
            m.fill(how == 2 ? 255 : 0);
        } else {
            m = d->selection().copy();
            if (how == 3)
                m.invertPixels();
        }
        break;
    }
    l->mask = LayerMask();
    l->mask.image = m;
    if (how == 2 || how == 3)
        d->deselect();
    d->setMaskEditing(true);
    d->commit("Add Layer Mask");
}

void MainWindow::rasterizeLayer(int what)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    Layer* l = d->activeLayer();
    if (!l || l->isGroup || l->isAdjustment())
        return;
    if ((what == 0 || what == 3) && l->fill) {
        QImage img(d->size(), QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < img.height(); ++y) {
            QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = 0; x < img.width(); ++x)
                line[x] = qPremultiply(l->fill->colorAt(x + 0.5, y + 0.5, d->size()));
        }
        l->image = img;
        l->offset = QPoint();
        l->fill.reset();
        d->setMaskEditing(false);
    }
    if ((what == 2 || what == 3) && l->smart) {
        l->smart.reset();
    }
    if (what == 3 && l->text) {
        l->text.reset();
    }
    if ((what == 1 || what == 3) && l->style && !l->image.isNull()) {
        // Bake the effects (and the mask) into pixels.
        Layer root;
        LayerPtr copy = l->shallowClone();
        copy->blend = BlendMode::Normal;
        copy->opacity = 255;
        copy->visible = true;
        copy->clipped = false;
        root.addChild(copy);
        const QImage flat = Compositor::render(root, d->size());
        l->image = flat;
        l->offset = QPoint();
        l->style.reset();
        l->fillOpacity = 255;
        l->mask = LayerMask();
    }
    static const char* names[4] = {"Rasterize Fill Content", "Rasterize Layer Style", "Rasterize Smart Object", "Rasterize Layer"};
    d->commit(names[std::clamp(what, 0, 3)]);
}

void MainWindow::createLayerExtrasMenus(QMenu* layer, QMenu* newMenu, QMenu* rasterize)
{
    auto doc = [this](QAction* a) { m_docActions << a; return a; };
    // New Fill / Adjustment Layer go right after New, like the familiar editor.
    QAction* anchor = newMenu->menuAction();
    QList<QAction*> all = layer->actions();
    const int idx = int(all.indexOf(anchor));
    QAction* before = idx >= 0 && idx + 1 < all.size() ? all[idx + 1] : nullptr;

    auto* fill = new QMenu("New Fill Layer", layer);
    doc(fill->addAction("Solid Color…", this, [this] { newFillLayer(0); }));
    doc(fill->addAction("Gradient…", this, [this] { newFillLayer(1); }));
    doc(fill->addAction("Pattern…", this, [this] { newFillLayer(2); }));
    auto* adjLayer = new QMenu("New Adjustment Layer", layer);
    for (int k : kAdjustmentOrder) {
        if (k < 0) {
            if (!adjLayer->actions().isEmpty() && !adjLayer->actions().last()->isSeparator())
                adjLayer->addSeparator();
            continue;
        }
        if (!Adjustments::canBeLayer(AdjKind(k)))
            continue;
        doc(adjLayer->addAction(QString(Adjustments::name(AdjKind(k))).replace("&", "&&") + "…", this, [this, k] { newAdjustmentLayer(k); }));
    }
    layer->insertMenu(before, fill);
    layer->insertMenu(before, adjLayer);
    m_layers->setAdjustmentMenus(fill, adjLayer);

    // Layer Style
    auto* style = new QMenu("Layer St&yle", layer);
    const QStringList pages = LayerStyleDialog::pageNames();
    for (int i = 0; i < pages.size(); ++i) {
        doc(style->addAction(QString(pages[i]).replace("&", "&&") + "…", this, [this, i] { openLayerStyle(i); }));
        if (i == 0)
            style->addSeparator();
    }
    style->addSeparator();
    doc(style->addAction("Copy Layer Style", this, [this] {
        CanvasView* v = currentView();
        Layer* l = v ? v->document()->activeLayer() : nullptr;
        if (l && l->style)
            m_styleClipboard = l->style->toJson();
    }));
    doc(style->addAction("Paste Layer Style", this, [this] {
        CanvasView* v = currentView();
        Layer* l = v ? v->document()->activeLayer() : nullptr;
        if (!l || m_styleClipboard.isEmpty() || l->isAdjustment())
            return;
        l->style = std::make_shared<LayerStyle>(LayerStyle::fromJson(m_styleClipboard));
        if (l->isBackground) {
            l->isBackground = false;
            l->name = "Layer 0";
        }
        v->document()->commit("Paste Layer Style");
    }));
    doc(style->addAction("Clear Layer Style", this, [this] {
        CanvasView* v = currentView();
        Layer* l = v ? v->document()->activeLayer() : nullptr;
        if (!l || !l->style)
            return;
        l->style.reset();
        v->document()->commit("Clear Layer Style");
    }));
    style->addSeparator();
    doc(style->addAction("Hide All Effects", this, [this] {
        CanvasView* v = currentView();
        Layer* l = v ? v->document()->activeLayer() : nullptr;
        if (!l || !l->style)
            return;
        LayerStyle s = *l->style;
        s.enabled = !s.enabled;
        l->style = std::make_shared<LayerStyle>(s);
        v->document()->commit(s.enabled ? "Show Effects" : "Hide Effects");
    }));
    layer->insertMenu(before, style);
    m_layers->setStyleMenu(style);

    // Layer Mask
    auto* mask = new QMenu("Layer &Mask", layer);
    doc(mask->addAction("Reveal All", this, [this] { addLayerMask(0); }));
    doc(mask->addAction("Hide All", this, [this] { addLayerMask(1); }));
    doc(mask->addAction("Reveal Selection", this, [this] { addLayerMask(2); }));
    doc(mask->addAction("Hide Selection", this, [this] { addLayerMask(3); }));
    mask->addSeparator();
    auto maskOp = [this](const QString& name, const std::function<void(Document*, Layer*)>& fn) {
        CanvasView* v = currentView();
        Layer* l = v ? v->document()->activeLayer() : nullptr;
        if (!l || (l->mask.isNull() && !l->isSpecial()))
            return;
        fn(v->document(), l);
        v->document()->commit(name);
    };
    doc(mask->addAction("Delete", this, [maskOp] {
        maskOp("Delete Layer Mask", [](Document* d, Layer* l) {
            l->mask = LayerMask();
            if (l->isSpecial()) {
                l->mask.image = QImage(d->size(), QImage::Format_Grayscale8);
                l->mask.image.fill(255);
            } else {
                d->setMaskEditing(false);
            }
        });
    }));
    doc(mask->addAction("Apply", this, [maskOp] {
        maskOp("Apply Layer Mask", [](Document* d, Layer* l) {
            if (l->isSpecial() || l->image.isNull())
                return;
            QImage img = l->image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            for (int y = 0; y < img.height(); ++y) {
                QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
                for (int x = 0; x < img.width(); ++x) {
                    const int m = l->mask.enabled ? l->mask.valueAt(x + l->offset.x(), y + l->offset.y()) : 255;
                    const QRgb p = line[x];
                    line[x] = qRgba(qRed(p) * m / 255, qGreen(p) * m / 255, qBlue(p) * m / 255, qAlpha(p) * m / 255);
                }
            }
            l->image = img;
            l->mask = LayerMask();
            d->setMaskEditing(false);
        });
    }));
    mask->addSeparator();
    doc(mask->addAction("Disable / Enable", QKeySequence(), this, [maskOp] {
        maskOp("Disable Layer Mask", [](Document*, Layer* l) { l->mask.enabled = !l->mask.enabled; });
    }));
    layer->insertMenu(before, mask);

    rasterize->addAction("Fill Content", this, [this] { rasterizeLayer(0); });
    rasterize->addAction("Layer Style", this, [this] { rasterizeLayer(1); });
    rasterize->addAction("Smart Object", this, [this] { rasterizeLayer(2); });
    rasterize->addSeparator();
    rasterize->addAction("Layer", this, [this] { rasterizeLayer(3); });
}
