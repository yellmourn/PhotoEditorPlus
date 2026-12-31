#include "DocArea.h"
#include "tools/PathTools.h"
#include "VectorPath.h"
#include "panels/PathsPanel.h"
#include "panels/ChannelsPanel.h"
#include "ToolBox.h"
#include "ColorSwatches.h"
#include <QVBoxLayout>
#include <QLabel>
#include <QSpinBox>
#include <QComboBox>
#include <QLineEdit>
#include <QFormLayout>
#include <QDialogButtonBox>
#include <QDialog>
#include "panels/LayerCompsPanel.h"
#include "panels/TimelinePanel.h"
#include "panels/AdjustmentsPanel.h"
#include "Pdf.h"
#include "LayerAlign.h"
#include <QSettings>
#include <QFileInfo>
#include <QFile>
#include <QApplication>
#include <QDir>
#include <QUuid>
#include <QFileDialog>
#include "ImageOps.h"
#include "tools/TransformTool.h"
#include "SmartObject.h"
// Layer features of the main window: adjustments, adjustment and fill layers, layer
// styles, masks, rasterizing, and the Properties panel.
#include "MainWindow.h"
#include "tools/AnnotateTools.h"
#include "HighBit.h"
#include "LiveFilter.h"
#include "Actions.h"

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
#include "SafeFile.h"
#include "formats/LayeredFiles.h"

#include <QDockWidget>
#include <QMenu>
#include <QMessageBox>
#include <QStatusBar>

namespace {
// Adjustments in the order of the Image > Adjustments menu; -1 marks a separator.
const int kAdjustmentOrder[] = {
    int(AdjKind::BrightnessContrast), int(AdjKind::Levels), int(AdjKind::Curves), int(AdjKind::Exposure), -1,
    int(AdjKind::Light), int(AdjKind::ColorVibrance), int(AdjKind::ClarityDehaze), int(AdjKind::Grain), -1,
    int(AdjKind::Vibrance), int(AdjKind::HueSaturation), int(AdjKind::ColorBalance), int(AdjKind::BlackWhite),
    int(AdjKind::PhotoFilter), int(AdjKind::ChannelMixer), int(AdjKind::ColorLookup), -1,
    int(AdjKind::Invert), int(AdjKind::Posterize), int(AdjKind::Threshold), int(AdjKind::GradientMap),
    int(AdjKind::SelectiveColor), -1,
    int(AdjKind::ShadowsHighlights), int(AdjKind::HDRToning), -1,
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
    m_comps = new LayerCompsPanel(this);
    m_compsDock = makeDock("Layer Comps", "LayerCompsDock", m_comps);
    m_paths = new PathsPanel(&m_settings, this);
    m_pathsDock = makeDock("Paths", "PathsDock", m_paths);
    createChannelsDock(makeDock);
    createActionsDock(makeDock);
    connect(m_properties, &PropertiesPanel::layerStyleRequested, this, [this] { openLayerStyle(0); });
    connect(m_layers, &LayersPanel::layerStyleRequested, this, [this] { openLayerStyle(0); });
    connect(m_layers, &LayersPanel::addMaskRequested, this, [this] {
        CanvasView* v = currentView();
        if (v)
            addLayerMask(v->document()->hasSelection() ? 2 : 0);
    });
    connect(m_properties, &PropertiesPanel::smartObjectEditRequested, this, [this] { editSmartContents(); });
    m_properties->setActionFinder([this](const QString& path) { return findMenuAction(path); });
    connect(m_properties, &PropertiesPanel::canvasSizeRequested, this, [this](const QSize& size, const QColor& fill) {
        CanvasView* v = currentView();
        if (!v || size.isEmpty())
            return;
        v->finishTool();
        ImageOps::resizeCanvas(v->document(), size, QPoint(0, 0), fill);
    });
    connect(m_properties, &PropertiesPanel::cropToolRequested, this, [this] {
        m_toolBox->selectTool(ToolId::Crop);
    });
    connect(m_properties, &PropertiesPanel::charEdited, this, &MainWindow::applyTypeChar);
    connect(m_properties, &PropertiesPanel::paraEdited, this, &MainWindow::applyTypePara);
    connect(m_properties, &PropertiesPanel::softenEdited, this, &MainWindow::applyTypeSoften);
    connect(m_properties, &PropertiesPanel::antiAliasEdited, this, &MainWindow::applyTypeAntiAlias);
    connect(m_properties, &PropertiesPanel::typeOrientationRequested, this, &MainWindow::setTypeOrientation);
    connect(m_properties, &PropertiesPanel::typeKindToggleRequested, this, &MainWindow::convertTypeKind);
    connect(m_properties, &PropertiesPanel::aboutToEdit, this, [this] {
        if (CanvasView* v = currentView())
            v->finishTool();
    });
    connect(m_layers, &LayersPanel::emptyAreaClicked, this, [this] { m_properties->showDocumentPage(); });
    connect(m_layers, &LayersPanel::propertiesRequested, this, [this] {
        showPanel(m_propertiesDock);
    });
}

void MainWindow::setLayerPanelsDocument(Document* doc)
{
    if (m_properties)
        m_properties->setDocument(doc);
    if (m_comps)
        m_comps->setDocument(doc);
    if (m_paths)
        m_paths->setDocument(doc);
    if (m_channels)
        m_channels->setDocument(doc);
    if (m_timeline)
        m_timeline->setDocument(doc);
    if (m_adjustments)
        m_adjustments->setDocument(doc);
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
        a->setProperty("pepSelfRecord", true);
        a->setShortcut(QKeySequence(Adjustments::shortcut(kind)));
        m_docActions << a;
    }
    adj->addSeparator();
    m_docActions << adj->addAction("Film Negative…", this, [this] { runFilter("filmNegative", true); });
    m_docActions.last()->setToolTip("Turns a scanned or photographed negative into a positive picture");
    m_docActions.last()->setProperty("pepSelfRecord", true);
    m_docActions << adj->addAction("Match Color…", this, [this] { matchColorDialog(); });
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
        const AdjustmentData a{kind, Adjustments::defaults(kind)};
        if (const LayerPtr grey = ToolUtil::greyTarget(d)) { // a mask or an alpha channel
            ToolUtil::setGreyTarget(d, Adjustments::apply(grey->image, a, grey.get(), d));
        } else {
            Layer* l = d->activeLayer();
            l->image = Adjustments::apply(l->image, a, l, d);
            HighBit::adopt(l);
        }
        d->commit(Adjustments::name(kind));
        ActionManager::get().record({"adjust", QString::number(k), Adjustments::name(kind), Adjustments::defaults(kind), true, false});
        return;
    }
    AdjustmentEditDialog dlg(d, kind, this);
    if (dlg.exec() == QDialog::Accepted)
        ActionManager::get().record({"adjust", QString::number(k), Adjustments::name(kind), dlg.result().params, true, false});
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
    if (kind == AdjKind::LiveFilter) {
        layer->adjustment = LiveFilter::make(LiveFilter::id(*layer->adjustment), {}, m_settings.foreground, m_settings.background);
        layer->name = d->nextLayerName(LiveFilter::name(*layer->adjustment));
    }
    layer->mask.image = selectionOrWhite(d);
    d->insertLayer(layer);
    d->setMaskEditing(true);
    d->commit("New " + Adjustments::name(kind) + " Layer");
    showPanel(m_propertiesDock);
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
    showPanel(m_propertiesDock);
}

void MainWindow::openLayerStyle(int page)
{
    CanvasView* v = currentView();
    if (!v || !v->document()->activeLayer())
        return;
    v->finishTool();
    Layer* l = v->document()->activeLayer();
    if (v->document()->refusesEdit(l))
        return;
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
    if (d->refusesEdit(l))
        return;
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
        const QRectF area = l->fillArea(d->size());
        for (int y = 0; y < img.height(); ++y) {
            QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = 0; x < img.width(); ++x)
                line[x] = qPremultiply(l->fill->colorAt(x + 0.5, y + 0.5, area));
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
    if ((what == 3 || what == 4) && l->shape) {
        l->shape.reset();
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
    static const char* names[5] = {"Rasterize Fill Content", "Rasterize Layer Style", "Rasterize Smart Object",
                                   "Rasterize Layer", "Rasterize Shape"};
    d->commit(names[std::clamp(what, 0, 4)]);
}

void MainWindow::createLayerExtrasMenus(QMenu* layer, QMenu* newMenu, QMenu* rasterize)
{
    auto doc = [this](QAction* a) { m_docActions << a; return a; };
    // New Fill / Adjustment Layer go right after New, like the familiar editor.
    QAction* anchor = newMenu->menuAction();
    QList<QAction*> all = layer->actions();
    const int idx = int(all.indexOf(anchor));
    QAction* before = idx >= 0 && idx + 1 < all.size() ? all[idx + 1] : nullptr;

    doc(newMenu->addAction("Pose Figure…", this, [this] { poseFigure(); }))->setToolTip("A 3D figure or hand in any pose, to draw from");
    doc(newMenu->addAction("Tile Map", this, [this] { pixelCommand("tileMap"); }))->setToolTip("A layer put together from small squares, for games and patterns");
    createSpriteMenu(layer);
    doc(newMenu->addAction("QR Code…", this, [this] { makerCommand("qr"); }));
    doc(newMenu->addAction("Artboard…", this, [this] { newArtboard(false); }));
    doc(newMenu->addAction("Artboard from Layers…", this, [this] { newArtboard(true); }));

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
    createLiveMenus(layer, before);
    auto* slice = new QAction("New Layer Based Slice", layer);
    connect(slice, &QAction::triggered, this, [this] { webCommand("layerSlice"); });
    layer->insertAction(before, doc(slice));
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
    doc(style->addAction("Scale Effects…", this, [this] { scaleEffects(); }));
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
            const LayerMask baked = l->mask.baked(); // with its density and feather
            for (int y = 0; y < img.height(); ++y) {
                QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
                for (int x = 0; x < img.width(); ++x) {
                    const int m = l->mask.enabled ? baked.valueAt(x + l->offset.x(), y + l->offset.y()) : 255;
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

    // Vector Mask
    auto* vmaskMenu = new QMenu("&Vector Mask", layer);
    auto vmaskOp = [this](const QString& name, bool needMask, const std::function<bool(Document*, Layer*)>& fn) {
        CanvasView* v = currentView();
        if (!v)
            return;
        v->finishTool();
        Layer* l = v->document()->activeLayer();
        if (!l || l == v->document()->root() || (l->isBackground && !needMask)) {
            statusBar()->showMessage(l && l->isBackground ? "The Background layer can't have a vector mask: double-click it in the Layers panel to make it a normal layer first."
                                                          : "Select a layer first.", 5000);
            return;
        }
        if (needMask && !l->vmask)
            return;
        if (fn(v->document(), l)) {
            v->document()->refresh();
            v->document()->commit(name);
        }
    };
    doc(vmaskMenu->addAction("Reveal All", this, [vmaskOp] {
        vmaskOp("Add Vector Mask", false, [](Document*, Layer* l) { l->vmask = VectorMask::make(VectorPath(), true); return true; });
    }));
    doc(vmaskMenu->addAction("Hide All", this, [vmaskOp] {
        vmaskOp("Add Vector Mask", false, [](Document*, Layer* l) { l->vmask = VectorMask::make(VectorPath(), false); return true; });
    }));
    doc(vmaskMenu->addAction("Current Path", this, [this, vmaskOp] {
        vmaskOp("Add Vector Mask", false, [this](Document* d, Layer* l) {
            const PathEdit::Target t = PathEdit::selectedPath(d);
            if (!t.valid() || t.path.isEmpty()) {
                QMessageBox::information(this, "Vector Mask", "Select a path in the Paths panel first (draw one with the Pen tool in Path mode).");
                return false;
            }
            l->vmask = VectorMask::make(t.path, false);
            return true;
        });
    }));
    vmaskMenu->addSeparator();
    doc(vmaskMenu->addAction("Delete", this, [vmaskOp] {
        vmaskOp("Delete Vector Mask", true, [](Document*, Layer* l) { l->vmask.reset(); return true; });
    }));
    doc(vmaskMenu->addAction("Disable / Enable", this, [vmaskOp] {
        vmaskOp("Disable Vector Mask", true, [](Document*, Layer* l) {
            l->vmask = VectorMask::make(l->vmask->path, l->vmask->invert, !l->vmask->enabled, l->vmask->density, l->vmask->feather);
            return true;
        });
    }));
    doc(vmaskMenu->addAction("Rasterize", this, [vmaskOp] {
        vmaskOp("Rasterize Vector Mask", true, [](Document* d, Layer* l) {
            // Into the layer mask (combined with one that is already there).
            const QRect area(QPoint(0, 0), d->size());
            l->mask.ensureCovers(area);
            for (int y = l->mask.offset.y(); y < l->mask.offset.y() + l->mask.image.height(); ++y) {
                uchar* m = l->mask.image.scanLine(y - l->mask.offset.y());
                for (int x = l->mask.offset.x(); x < l->mask.offset.x() + l->mask.image.width(); ++x)
                    m[x - l->mask.offset.x()] = uchar(std::lround(m[x - l->mask.offset.x()] * l->vmask->at(x, y)));
            }
            l->mask.defaultColor = l->vmask->invert ? l->mask.defaultColor : 0;
            l->vmask.reset();
            return true;
        });
    }));
    layer->insertMenu(before, vmaskMenu);

    // Smart Objects
    auto* smart = new QMenu("Smart Objects", layer);
    doc(smart->addAction("Convert to Smart Object", this, [this] { smartObjectAction(0); }));
    smart->addSeparator();
    doc(smart->addAction("New Smart Object via Copy", this, [this] { smartObjectAction(1); }));
    doc(smart->addAction("Edit Contents", this, [this] { editSmartContents(); }));
    doc(smart->addAction("Replace Contents…", this, [this] { smartObjectAction(2); }));
    doc(smart->addAction("Export Contents…", this, [this] { smartObjectAction(3); }));
    doc(smart->addAction("Reset Transform", this, [this] { smartObjectAction(4); }));
    smart->addSeparator();
    doc(smart->addAction("Update Modified Content", this, [this] { linkedAction(0); }));
    doc(smart->addAction("Update All Modified Content", this, [this] { linkedAction(1); }));
    doc(smart->addAction("Relink to File…", this, [this] { linkedAction(2); }));
    doc(smart->addAction("Embed Linked", this, [this] { linkedAction(3); }));
    doc(smart->addAction("Convert to Linked…", this, [this] { linkedAction(4); }));
    smart->addSeparator();
    {
        // Stack Mode: combines the selected layers pixel by pixel into a new layer.
        QMenu* modes = smart->addMenu("Stack Mode");
        const QStringList names = {"Mean", "Median", "Minimum", "Maximum", "Range", "Summation", "Variance",
                                   "Standard Deviation", "Midrange", "Entropy", "Skewness", "Kurtosis"};
        for (int i = 0; i < names.size(); ++i)
            doc(modes->addAction(names[i], this, [this, i] { stackMode(i); }));
    }
    smart->addSeparator();
    doc(smart->addAction("Rasterize", this, [this] { rasterizeLayer(2); }));
    layer->insertMenu(rasterize->menuAction(), smart);
    auto* trace = new QAction("Image Trace…", layer);
    trace->setToolTip("Turns a logo, a drawing or a photo into shapes that stay sharp at any size");
    connect(trace, &QAction::triggered, this, [this] { imageTrace(); });
    layer->insertAction(rasterize->menuAction(), doc(trace));

    rasterize->addAction("Fill Content", this, [this] { rasterizeLayer(0); });
    rasterize->addAction("Layer Style", this, [this] { rasterizeLayer(1); });
    rasterize->addAction("Smart Object", this, [this] { rasterizeLayer(2); });
    rasterize->addAction("Shape", this, [this] { rasterizeLayer(4); });
    rasterize->addSeparator();
    rasterize->addAction("Layer", this, [this] { rasterizeLayer(3); });
}

// ------------------------------------------------------------------ smart objects

void MainWindow::placeEmbedded(bool linked)
{
    const QString title = linked ? "Place Linked" : "Place Embedded";
    CanvasView* v = currentView();
    if (!v)
        return;
    QSettings st;
    const QString path = QFileDialog::getOpenFileName(this, title, st.value("lastDir").toString(),
        QString("Images (*.psd *.psb *.png *.jpg *.jpeg *.bmp *.gif *.tif *.tiff *.webp *.jp2%1%2);;All files (*)").arg(Pdf::available() ? " *.pdf *.ai" : "", " *." + LayeredFiles::suffixes().join(" *.")));
    if (path.isEmpty())
        return;
    v->finishTool();
    if (Layer* f = v->document()->activeLayer(); !linked && f && f->frameShape) {
        // Placing into a selected frame fills it.
        fillFrameWith(f->id(), path);
        return;
    }
    QString why;
    if (!SmartObjects::placeFile(v->document(), path, &why, linked)) {
        QMessageBox::warning(this, title, "Could not place the file.\n\n" + why);
        return;
    }
    // Like the familiar editor, a placed file starts in Free Transform.
    startTransform(0, false);
}

void MainWindow::checkLinkedFiles()
{
    if (QApplication::activeModalWidget() || QApplication::mouseButtons() != Qt::NoButton)
        return; // not while a dialog is open or something is being dragged
    for (int i = 0; i < m_tabs->count(); ++i) {
        auto* cv = static_cast<CanvasView*>(m_tabs->widget(i));
        Document* d = cv->document();
        bool anyLinked = false;
        ImageOps::forEachLayer(d->root(), [&](Layer* o) {
            if (o->smart && SmartObjects::linkStatus(*o->smart) == 1)
                anyLinked = true;
        });
        if (!anyLinked)
            continue;
        cv->finishTool();
        if (const int n = SmartObjects::updateLinked(d)) {
            const Document::WholeDocument whole(d); // the file changed, also for locked layers
            d->commit("Update Modified Content");
            statusBar()->showMessage(QString("Updated %1 linked smart object%2 from changed files.")
                                         .arg(n).arg(n == 1 ? "" : "s"), 5000);
        }
    }
}

void MainWindow::linkedAction(int what)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    Layer* l = d->activeLayer();
    if (what == 1) {
        const int n = SmartObjects::updateLinked(d, true);
        if (n) {
            const Document::WholeDocument whole(d);
            d->commit("Update All Modified Content");
        }
        statusBar()->showMessage(n ? QString("Updated %1 linked smart object(s).").arg(n)
                                   : QString("There are no linked smart objects to update."), 4000);
        return;
    }
    if (!l || !l->smart) {
        statusBar()->showMessage("Select a smart object layer first.", 4000);
        return;
    }
    switch (what) {
    case 0: {
        const int st = SmartObjects::linkStatus(*l->smart);
        if (st < 0) {
            statusBar()->showMessage("This smart object is embedded, not linked.", 4000);
            return;
        }
        if (st == 2) {
            QMessageBox::warning(this, "Update Modified Content",
                                 "The linked file is missing:\n" + l->smart->linkedPath + "\n\nUse Relink to File… to find it.");
            return;
        }
        if (SmartObjects::updateLinked(d, true, l)) {
            const Document::WholeDocument whole(d);
            d->commit("Update Modified Content");
        }
        return;
    }
    case 2: {
        QString start = l->smart->linkedPath;
        if (start.isEmpty())
            start = QSettings().value("lastDir").toString();
        const QString path = QFileDialog::getOpenFileName(this, "Relink to File", start,
            "Images (*.psd *.psb *.png *.jpg *.jpeg *.bmp *.gif *.tif *.tiff *.webp *.jp2 *." + LayeredFiles::suffixes().join(" *.") + ");;All files (*)");
        if (path.isEmpty())
            return;
        QString why;
        if (!SmartObjects::relink(d, l, path, &why)) {
            QMessageBox::warning(this, "Relink to File", "Could not use that file.\n\n" + why);
            return;
        }
        d->commit("Relink to File");
        return;
    }
    case 3: {
        if (l->smart->linkedPath.isEmpty()) {
            statusBar()->showMessage("This smart object is already embedded.", 4000);
            return;
        }
        const QString uid = l->smart->uid;
        ImageOps::forEachLayer(d->root(), [&](Layer* o) {
            if (o->smart && o->smart->uid == uid) {
                auto nd = std::make_shared<SmartObjectData>(*o->smart);
                nd->linkedPath.clear();
                nd->linkedTime = 0;
                o->smart = nd;
            }
        });
        d->commit("Embed Linked");
        statusBar()->showMessage("The smart object now keeps its own copy of the file.", 4000);
        return;
    }
    case 4: {
        QString name = l->smart->fileName;
        if (l->smart->contents.startsWith("8BPS"))
            name = QFileInfo(name).completeBaseName() + ".psb";
        const QString path = QFileDialog::getSaveFileName(this, "Convert to Linked",
            QDir(QSettings().value("lastSaveDir").toString()).filePath(name));
        if (path.isEmpty())
            return;
        QString error;
        if (!SafeFile::write(path, l->smart->contents, &error)) {
            QMessageBox::warning(this, "Convert to Linked", "Could not write the file.\n\n" + error);
            return;
        }
        QString why;
        if (!SmartObjects::relink(d, l, path, &why)) {
            QMessageBox::warning(this, "Convert to Linked", why);
            return;
        }
        d->commit("Convert to Linked");
        return;
    }
    }
}

void MainWindow::smartObjectAction(int what)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    Layer* l = d->activeLayer();
    if (!l)
        return;
    if ((what == 0 || what == 2 || what == 4) && d->refusesEdit(l))
        return;
    QString why;
    switch (what) {
    case 0:
        if (!SmartObjects::convert(d, l, &why)) {
            statusBar()->showMessage(why, 5000);
            return;
        }
        d->commit("Convert to Smart Object");
        break;
    case 1: {
        if (!l->smart) {
            statusBar()->showMessage("Select a smart object first.", 4000);
            return;
        }
        LayerPtr copy = l->clone();
        auto data = std::make_shared<SmartObjectData>(*l->smart);
        data->uid = QUuid::createUuid().toString(QUuid::WithoutBraces);
        copy->smart = data;
        copy->name = l->name + " copy";
        d->insertLayer(copy);
        d->commit("New Smart Object via Copy");
        break;
    }
    case 2: {
        if (!l->smart) {
            statusBar()->showMessage("Select a smart object first.", 4000);
            return;
        }
        QSettings st;
        const QString path = QFileDialog::getOpenFileName(this, "Replace Contents", st.value("lastDir").toString(),
            "Images (*.psd *.psb *.png *.jpg *.jpeg *.bmp *.gif *.tif *.tiff *.webp *.jp2 *." + LayeredFiles::suffixes().join(" *.") + ");;All files (*)");
        if (path.isEmpty())
            return;
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            return;
        const QString uid = l->smart->uid;
        auto base = SmartObjects::withContents(*l->smart, f.readAll(), QFileInfo(path).fileName(), false);
        if (!base) {
            QMessageBox::warning(this, "Replace Contents", "That file could not be read as an image.");
            return;
        }
        ImageOps::forEachLayer(d->root(), [&](Layer* o) {
            if (o->smart && o->smart->uid == uid) {
                auto nd = SmartObjects::withContents(*o->smart, base->contents, base->fileName, false);
                if (nd) {
                    nd->quad = o == l ? base->quad : nd->quad;
                    SmartObjects::apply(o, nd, d->size());
                }
            }
        });
        d->commit("Replace Contents");
        break;
    }
    case 3: {
        if (!l->smart) {
            statusBar()->showMessage("Select a smart object first.", 4000);
            return;
        }
        QString name = l->smart->fileName;
        if (l->smart->contents.startsWith("8BPS"))
            name = QFileInfo(name).completeBaseName() + ".psd";
        const QString path = QFileDialog::getSaveFileName(this, "Export Contents",
            QDir(QSettings().value("lastSaveDir").toString()).filePath(name));
        if (path.isEmpty())
            return;
        QString error;
        if (!SafeFile::write(path, l->smart->contents, &error))
            QMessageBox::warning(this, "Export Contents", "Could not write the file.\n\n" + error);
        return;
    }
    case 4: {
        if (!l->smart)
            return;
        auto nd = std::make_shared<SmartObjectData>(*l->smart);
        const QPolygonF q = l->smart->currentQuad(*l);
        const QPointF c = (q[0] + q[1] + q[2] + q[3]) / 4.0;
        const QSizeF s = nd->source.size();
        const QPointF tl = c - QPointF(s.width() / 2, s.height() / 2);
        nd->quad = QPolygonF({tl, tl + QPointF(s.width(), 0), tl + QPointF(s.width(), s.height()), tl + QPointF(0, s.height())});
        nd->mesh.clear();
        SmartObjects::apply(l, nd, d->size());
        d->commit("Reset Transform");
        break;
    }
    }
}

void MainWindow::editSmartContents()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    Layer* l = d->activeLayer();
    if (!l || !l->smart) {
        statusBar()->showMessage("Select a smart object layer to edit its contents.", 4000);
        return;
    }
    const QString path = SmartObjects::writeContentsFile(*l->smart);
    if (path.isEmpty()) {
        QMessageBox::warning(this, "Edit Contents", "Could not open the contents.");
        return;
    }
    m_smartLinks.insert(QFileInfo(path).absoluteFilePath(), {d, l->smart->uid});
    if (openFile(path))
        statusBar()->showMessage("Edit the contents, then Save (Ctrl+S) to update the smart object.", 8000);
}

void MainWindow::smartContentsSaved(Document* saved)
{
    const QString key = QFileInfo(saved->filePath()).absoluteFilePath();
    auto it = m_smartLinks.find(key);
    if (it == m_smartLinks.end())
        return;
    Document* parent = it->parent;
    if (!parent) {
        m_smartLinks.erase(it);
        return;
    }
    QFile f(key);
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QByteArray bytes = f.readAll();
    const QString uid = it->uid;
    bool any = false;
    ImageOps::forEachLayer(parent->root(), [&](Layer* o) {
        if (o->smart && o->smart->uid == uid) {
            auto nd = SmartObjects::withContents(*o->smart, bytes, QString(), false);
            if (nd) {
                nd->quad = SmartObjects::withContents(*o->smart, bytes, QString(), false)->quad;
                // Moves since the last render are kept.
                const QPoint delta = o->offset - o->smart->renderedOffset;
                nd->quad.translate(delta);
                SmartObjects::apply(o, nd, parent->size());
                any = true;
            }
        }
    });
    if (any) {
        parent->refresh(QRect(QPoint(0, 0), parent->size()));
        const Document::WholeDocument whole(parent); // every copy of the smart object shows the new contents
        parent->commit("Edit Contents");
        statusBar()->showMessage("The smart object was updated.", 4000);
    }
}

void MainWindow::alignLayers(int what)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    bool ok;
    if (what < 6)
        ok = LayerAlign::align(d, LayerAlign::Edge(what));
    else
        ok = LayerAlign::distribute(d, LayerAlign::Spread(what - 6));
    if (!ok)
        statusBar()->showMessage(what < 6 ? "Nothing to align: select layers in the Layers panel (Ctrl-click for several), "
                                            "or make a selection to align one layer to it."
                                          : "Select three or more layers (Ctrl-click in the Layers panel) to distribute them.", 6000);
}

// ------------------------------------------------------------------ artboards

void MainWindow::newArtboard(bool fromLayers)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();

    // Where existing artboards end, so a new one goes to their right.
    QRect used;
    ImageOps::forEachLayer(d->root(), [&](Layer* l) {
        if (l->isArtboard())
            used |= l->artboard;
    });
    std::vector<Layer*> sel;
    QRect content;
    if (fromLayers) {
        for (Layer* l : d->selectedLayers()) {
            if (l->isBackground || l->isArtboard())
                continue;
            bool inside = false;
            for (Layer* o : d->selectedLayers())
                if (o != l && o->isAncestorOf(l))
                    inside = true;
            if (!inside) {
                sel.push_back(l);
                content |= l->contentBounds();
            }
        }
        if (sel.empty() || content.isEmpty()) {
            statusBar()->showMessage("Select the layers to put on the artboard first (not the Background).", 5000);
            return;
        }
    }

    QDialog dlg(this);
    dlg.setWindowTitle(fromLayers ? "Artboard from Layers" : "New Artboard");
    auto* name = new QLineEdit(d->nextLayerName("Artboard"), &dlg);
    auto* preset = new QComboBox(&dlg);
    struct P { const char* n; int w, h; };
    const P presets[] = {{"Custom", 0, 0}, {"Web 1366 x 768", 1366, 768}, {"Web 1920 x 1080", 1920, 1080},
                         {"Phone 1080 x 1920", 1080, 1920}, {"Phone 1170 x 2532", 1170, 2532},
                         {"Tablet 1620 x 2160", 1620, 2160}, {"Square 1080 x 1080", 1080, 1080},
                         {"Icon 1024 x 1024", 1024, 1024}, {"A4 at 300 ppi", 2480, 3508}};
    for (const P& p : presets)
        preset->addItem(p.n, QSize(p.w, p.h));
    auto* w = new QSpinBox(&dlg);
    auto* h = new QSpinBox(&dlg);
    for (QSpinBox* sb : {w, h}) {
        sb->setRange(1, 30000);
        sb->setSuffix(" px");
    }
    const QSize start = fromLayers ? content.size() : (used.isEmpty() ? d->size() : used.size());
    w->setValue(start.width());
    h->setValue(start.height());
    auto* bg = new QComboBox(&dlg);
    bg->addItems({"White", "Black", "Transparent", "Background Color"});
    connect(preset, &QComboBox::currentIndexChanged, &dlg, [preset, w, h](int) {
        const QSize s = preset->currentData().toSize();
        if (!s.isEmpty()) {
            w->setValue(s.width());
            h->setValue(s.height());
        }
    });
    auto* form = new QFormLayout;
    form->addRow("Name:", name);
    if (!fromLayers) {
        form->addRow("Preset:", preset);
        form->addRow("Width:", w);
        form->addRow("Height:", h);
    } else {
        for (QWidget* unused : {static_cast<QWidget*>(preset), static_cast<QWidget*>(w), static_cast<QWidget*>(h)})
            unused->hide();
    }
    form->addRow("Background:", bg);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addLayout(form);
    lay->addWidget(new QLabel(fromLayers ? "The artboard fits around the selected layers."
                                         : "The artboard is placed to the right of the existing ones. "
                                           "The canvas grows to make room if needed.", &dlg));
    lay->addWidget(box);
    if (dlg.exec() != QDialog::Accepted)
        return;

    QRect frame;
    if (fromLayers)
        frame = content;
    else if (used.isEmpty())
        frame = QRect(QPoint(0, 0), QSize(w->value(), h->value()));
    else
        frame = QRect(QPoint(used.right() + 1 + 100, used.top()), QSize(w->value(), h->value()));
    // Grow the canvas to fit.
    const QRect canvas(QPoint(0, 0), d->size());
    if (!canvas.contains(frame)) {
        const QRect need = canvas.united(frame);
        ImageOps::crop(d, need, false, m_toolBox->swatches()->background(), "Canvas Size");
        frame.translate(-need.topLeft());
        sel.clear();
        if (fromLayers)
            for (Layer* l : d->selectedLayers())
                if (!l->isBackground && !l->isArtboard())
                    sel.push_back(l);
    }
    auto ab = Layer::createGroup(name->text().trimmed().isEmpty() ? d->nextLayerName("Artboard") : name->text().trimmed());
    ab->artboard = frame;
    ab->blend = BlendMode::PassThrough;
    const int b = bg->currentIndex();
    ab->artboardColor = b == 0 ? QColor(Qt::white) : b == 1 ? QColor(Qt::black) : b == 2 ? QColor(0, 0, 0, 0)
                                                                     : m_toolBox->swatches()->background();
    Layer* group = ab.get();
    if (fromLayers && !sel.empty()) {
        Layer* top = sel.back();
        top->parent->addChild(ab, top->indexInParent() + 1);
        for (Layer* l : sel) {
            LayerPtr taken = l->parent->takeChild(l);
            group->addChild(taken);
        }
    } else {
        d->root()->addChild(ab);
    }
    d->setActiveLayer(group);
    d->commit(fromLayers ? "Artboard from Layers" : "New Artboard");
}

// ------------------------------------------------------------------ shapes

void MainWindow::applyShapeOptions()
{
    CanvasView* v = currentView();
    Layer* l = v ? v->document()->activeLayer() : nullptr;
    if (!l || !l->shape)
        return;
    ShapeData d = Shapes::current(*l);
    d.fillEnabled = m_settings.shapeFillEnabled;
    if (m_settings.shapeFill.isValid()) {
        d.fill.type = FillData::Solid;
        d.fill.color = m_settings.shapeFill;
    }
    d.stroke.enabled = m_settings.shapeStrokeEnabled;
    d.stroke.color = m_settings.shapeStroke;
    d.stroke.width = m_settings.shapeStrokeWidth;
    d.stroke.align = m_settings.shapeStrokeAlign;
    Shapes::render(l, d, v->document()->size());
    v->document()->refresh();
    v->document()->commit("Modify Shape");
}

void MainWindow::combineShapes()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    PathEdit::Target t = PathEdit::current(d);
    if (!t.valid() || t.path.subs.size() < 2) {
        statusBar()->showMessage("Select a shape or path made of several parts to combine them.", 4000);
        return;
    }
    VectorPath merged = VectorPath::fromPainterPath(t.path.toPainterPath().simplified());
    PathEdit::store(d, t, merged, "Combine Shapes");
}
