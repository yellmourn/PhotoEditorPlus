// Live filter layers, live masks and Frequency Separation.
#include "MainWindow.h"

#include "Actions.h"
#include "Adjustments.h"
#include "CanvasView.h"
#include "Compositor.h"
#include "Document.h"
#include "FrequencySplit.h"
#include "HighBit.h"
#include "Layer.h"
#include "LiveFilter.h"
#include "dialogs/PhotoLayerDialogs.h"
#include "tools/Tool.h"

#include <QApplication>
#include <QMenu>
#include <QMessageBox>
#include <QStatusBar>

void MainWindow::createLiveMenus(QMenu* layer, QAction* before)
{
    auto doc = [this](QAction* a) { m_docActions << a; return a; };
    auto* live = new QMenu("New Live Filter Layer", layer);
    live->setToolTipsVisible(true);
    // The favorites first, everything else by group.
    for (const char* id : {"gaussianBlur", "motionBlur", "smartSharpen", "unsharpMask", "highPass", "addNoise", "reduceNoise"})
        for (const LiveFilter::Choice& c : LiveFilter::choices())
            if (c.id == id)
                doc(live->addAction(c.name, this, [this, id = c.id] { newLiveFilter(id); }))
                    ->setToolTip("A filter over everything below, which can be changed, masked or hidden at any time");
    live->addSeparator();
    QMenu* sub = nullptr;
    QString group;
    for (const LiveFilter::Choice& c : LiveFilter::choices()) {
        if (c.menu != group) {
            group = c.menu;
            sub = live->addMenu(group);
        }
        doc(sub->addAction(c.name, this, [this, id = c.id] { newLiveFilter(id); }));
    }
    layer->insertMenu(before, live);

    auto* mask = new QMenu("Live Mask", layer);
    mask->setToolTipsVisible(true);
    doc(mask->addAction("Shadows…", this, [this] { const LiveMask m = LiveMask::shadows(); editLiveMask(&m); }))
        ->setToolTip("The layer shows only on the dark parts, and follows when they change");
    doc(mask->addAction("Midtones…", this, [this] { const LiveMask m = LiveMask::midtones(); editLiveMask(&m); }));
    doc(mask->addAction("Highlights…", this, [this] { const LiveMask m = LiveMask::highlights(); editLiveMask(&m); }));
    doc(mask->addAction("Color…", this, [this] {
        LiveMask m;
        m.lumOn = false;
        m.hueOn = true;
        float h = m_settings.foreground.hsvHueF();
        if (h >= 0)
            m.hue = h * 360;
        editLiveMask(&m);
    }));
    doc(mask->addAction("Fine Detail…", this, [this] {
        LiveMask m;
        m.lumOn = false;
        m.detailOn = true;
        editLiveMask(&m);
    }));
    mask->addSeparator();
    doc(mask->addAction("Edit Live Mask…", this, [this] { editLiveMask(nullptr); }));
    doc(mask->addAction("Disable / Enable", this, [this] { liveMaskQuick(0); }));
    doc(mask->addAction("Convert to Layer Mask", this, [this] { liveMaskQuick(1); }));
    doc(mask->addAction("Remove", this, [this] { liveMaskQuick(2); }));
    layer->insertMenu(before, mask);
}

void MainWindow::newLiveFilter(const QString& id)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    auto layer = std::make_shared<Layer>();
    layer->adjustment = LiveFilter::make(id, {}, m_settings.foreground, m_settings.background);
    layer->name = d->nextLayerName(LiveFilter::name(*layer->adjustment));
    if (d->hasSelection()) {
        layer->mask.image = d->selection().copy();
    } else {
        layer->mask.image = QImage(d->size(), QImage::Format_Grayscale8);
        layer->mask.image.fill(255);
    }
    d->insertLayer(layer);
    d->setMaskEditing(true);
    QApplication::setOverrideCursor(Qt::WaitCursor);
    d->commit("New Live Filter Layer");
    QApplication::restoreOverrideCursor();
    showPanel(m_propertiesDock);
}

void MainWindow::editLiveMask(const LiveMask* start)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    Layer* l = d->activeLayer();
    if (!l || l == d->root() || l->isBackground) {
        statusBar()->showMessage("The Background layer can't have a mask. Double-click it in the Layers panel to make it a normal layer first.", 5000);
        return;
    }
    if (d->refusesEdit(l))
        return;
    const LiveMaskPtr before = l->liveMask;
    LiveMask m = start ? *start : before ? *before : LiveMask::highlights();
    if (start && before)
        m.source = before->source;
    const quint64 id = l->id();
    LiveMaskDialog dlg(d, id, m, this);
    const bool ok = dlg.exec() == QDialog::Accepted;
    l = d->findLayer(id);
    if (!l)
        return;
    if (ok) {
        d->commit(before ? "Edit Live Mask" : "Add Live Mask");
    } else {
        l->liveMask = before;
        d->refresh();
    }
}

void MainWindow::liveMaskQuick(int what)
{
    CanvasView* v = currentView();
    Layer* l = v ? v->document()->activeLayer() : nullptr;
    if (!l || !l->liveMask) {
        statusBar()->showMessage("This layer has no live mask. Add one with Layer \u203A Live Mask.", 4000);
        return;
    }
    if (v->document()->refusesEdit(l))
        return;
    v->finishTool();
    Document* d = v->document();
    if (what == 0) {
        LiveMask m = *l->liveMask;
        m.enabled = !m.enabled;
        l->liveMask = std::make_shared<LiveMask>(m);
        d->commit(m.enabled ? "Enable Live Mask" : "Disable Live Mask");
    } else if (what == 1) {
        l->mask = LiveMasks::baked(*l, d->size());
        l->liveMask.reset();
        d->commit("Convert Live Mask");
    } else {
        l->liveMask.reset();
        d->commit("Remove Live Mask");
    }
}

void MainWindow::frequencySeparation()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    Layer* l = d->activeLayer();
    if (!l || l == d->root() || d->refusesEdit(l))
        return;
    // Anything but plain pixels is used as it looks (the original stays below, untouched).
    LayerPtr src;
    const bool plain = !l->isGroup && !l->isSpecial() && !l->text && !l->shape && !l->smart && !l->image.isNull();
    if (plain) {
        src = l->shallowClone();
    } else {
        src = Layer::createPixelLayer("Picture", d->composite8());
        if (HighBit::isDeep(d))
            HighBit::setHi(src.get(), Compositor::render32(*d->root(), d->size()), HighBit::depth(d));
    }
    FrequencyDialog dlg(src->image, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const int bits = HighBit::depth(d);
    const QImage deep = bits > 8 && HighBit::has(*src) ? HighBit::mergedFloat(*src, src->image) : QImage();
    const FrequencySplit::Result r = FrequencySplit::split(src->image, deep, dlg.radius(), dlg.method());
    LayerPtr group = Layer::createGroup("Frequency Separation");
    auto tones = Layer::createPixelLayer("Tone and Color", r.tones, src->offset);
    auto texture = Layer::createPixelLayer("Texture", r.texture, src->offset);
    texture->blend = BlendMode::LinearLight;
    texture->clipped = true; // keeps the shape of a cut-out layer
    if (!r.tonesDeep.isNull()) {
        HighBit::setHi(tones.get(), r.tonesDeep, bits);
        HighBit::setHi(texture.get(), r.textureDeep, bits);
    }
    group->blend = BlendMode::Normal;
    if (plain) {
        group->mask = src->mask;
        group->opacity = src->opacity;
        group->blend = src->blend;
        group->clipped = src->clipped;
        group->style = src->style;
    }
    group->addChild(tones);
    group->addChild(texture);
    Layer* parent = l->parent;
    parent->addChild(group, l->indexInParent() + 1);
    if (plain)
        l->visible = l->isBackground; // the original stays, out of the way
    d->setActiveLayer(texture.get());
    d->setMaskEditing(false);
    d->commit("Frequency Separation");
    QApplication::restoreOverrideCursor();
    statusBar()->showMessage("Heal or clone spots on the Texture layer. Even out blotches on Tone and Color, for example with a lasso and Gaussian Blur.", 12000);
}
