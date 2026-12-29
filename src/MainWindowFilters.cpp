// Filter menu: running filters on pixel layers, layer masks and smart objects (smart filters).
#include "MainWindow.h"

#include "dialogs/PhotoHelpers.h"
#include <map>
#include <QPixmap>
#include <QComboBox>
#include "HighBit.h"
#include "dialogs/CameraRawDialog.h"
#include "dialogs/LensBlurDialog.h"
#include "LensProfiles.h"
#include "CameraRaw.h"
#include "CameraRawPrep.h"
#include "CameraRawPresets.h"
#include "ai/AiEdit.h"
#include "CrashLog.h"
#include "Actions.h"
#include "CanvasView.h"
#include "Channels.h"
#include "Document.h"
#include "Filters.h"
#include "ImageOps.h"
#include "Layer.h"
#include "SmartObject.h"
#include "BlurGallery.h"
#include "OptionsBar.h"
#include "tools/BlurGalleryTool.h"
#include "Gmic.h"
#include "Plugins.h"
#include "PyPlugins.h"
#include "dialogs/FilterDialog.h"
#include "dialogs/FilterGalleryDialog.h"
#include "dialogs/GmicDialog.h"
#include "dialogs/LiquifyDialog.h"
#include "dialogs/PuppetWarpDialog.h"
#include "dialogs/StopWindow.h"
#include "dialogs/VanishingPointDialog.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QJsonDocument>
#include <QSpinBox>
#include <QLabel>
#include <QStatusBar>
#include <QThread>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <atomic>

namespace {

// Runs a filter over `area` (document coordinates) of an image that sits at `origin`, and blends
// the result in through the selection (soft edges are respected).
QImage filterArea(const QImage& img, const QPoint& origin, const QRect& area, const Filters::Def& def,
                  const QJsonObject& params, Filters::Context ctx, const Document* doc, QImage* deep = nullptr)
{
    QImage out = img.copy();
    if (area.isEmpty())
        return out;
    QImage work = img.copy(area.translated(-origin));
    ctx.offset = area.topLeft();
    QImage deepWork;
    {
        // 16/32-bit layers: the filter reads and writes the deep pixels where it can (see HighBit).
        const QImage deepIn = deep && !deep->isNull() ? deep->copy(area.translated(-origin)) : QImage();
        HighBit::FilterScope scope(work, deepIn);
        Filters::run(def.id, work, params, ctx);
        if (!deepIn.isNull())
            deepWork = scope.result(work, 32);
    }
    if (deep && deepWork.isNull() && !deep->isNull()) {
        // The filter only worked at 8 bits: its 8-bit result is used inside the area.
        deepWork = work.convertToFormat(QImage::Format_RGBA32FPx4_Premultiplied);
    }
    const bool sel = doc->hasSelection();
    const QRect docRect(QPoint(), doc->size());
    for (int y = 0; y < work.height(); ++y) {
        const int dy = y + area.top();
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(dy - origin.y())) + (area.left() - origin.x());
        const QRgb* w = reinterpret_cast<const QRgb*>(work.constScanLine(y));
        float* od = deep && !deep->isNull() ? reinterpret_cast<float*>(deep->scanLine(dy - origin.y())) + size_t(area.left() - origin.x()) * 4
                                             : nullptr;
        const float* wd = od ? reinterpret_cast<const float*>(deepWork.constScanLine(y)) : nullptr;
        for (int x = 0; x < work.width(); ++x) {
            const int dx = x + area.left();
            int m = 255;
            if (sel)
                m = docRect.contains(dx, dy) ? doc->selectionAt(dx, dy) : 0;
            if (m == 255) {
                o[x] = w[x];
                if (od)
                    std::copy(wd + size_t(x) * 4, wd + size_t(x) * 4 + 4, od + size_t(x) * 4);
            } else if (m > 0) {
                const int im = 255 - m;
                o[x] = qRgba((qRed(w[x]) * m + qRed(o[x]) * im) / 255, (qGreen(w[x]) * m + qGreen(o[x]) * im) / 255,
                             (qBlue(w[x]) * m + qBlue(o[x]) * im) / 255, (qAlpha(w[x]) * m + qAlpha(o[x]) * im) / 255);
                if (od) {
                    const float fm = m / 255.f;
                    for (int c = 0; c < 4; ++c)
                        od[x * 4 + c] = wd[x * 4 + c] * fm + od[x * 4 + c] * (1.f - fm);
                }
            }
        }
    }
    return out;
}

// The part of the document a filter works on: the whole canvas (so render filters fill it and
// blurs spread) cut down to the selection, with a margin for filters that look at neighbours.
QRect filterRect(const Document* d, const QRect& layerBounds, const Filters::Def& def)
{
    QRect area = layerBounds.united(QRect(QPoint(), d->size()));
    if (d->hasSelection()) {
        const int m = def.menu == "Distort" ? 0 : 48;
        area &= d->selectionBounds().adjusted(-m, -m, m, m);
        area &= QRect(QPoint(), d->size()).adjusted(-m, -m, m, m);
    }
    return area;
}

// Live state for one filter run (preview and final).
struct FilterJob {
    Document* doc = nullptr;
    Layer* layer = nullptr;
    enum { Pixels, Mask, Smart } kind = Pixels;
    QImage baseImage;
    QPoint baseOffset;
    QImage baseHi;          // 16/32-bit layers: deep pixels before the filter
    QPoint baseHiOffset;
    int bits = 8;
    LayerMask baseMask;
    int alpha = -1;         // Mask: the alpha channel worked on instead of the layer mask
    std::shared_ptr<const SmartObjectData> baseSmart;
    Filters::Context ctx;

    void restore()
    {
        if (kind == Pixels) {
            layer->image = baseImage;
            layer->offset = baseOffset;
            layer->hi = baseHi;
            layer->hiOffset = baseHiOffset;
        } else if (kind == Mask) {
            setMask(baseMask);
        } else {
            SmartObjects::apply(layer, std::make_shared<SmartObjectData>(*baseSmart), doc->size());
        }
    }

    void setMask(const LayerMask& m)
    {
        if (alpha < 0) {
            layer->mask = m;
            return;
        }
        ChannelList list = Channels::list(doc);
        list.list[size_t(alpha)].image = m.image.copy(QRect(-m.offset, doc->size()));
        Channels::setList(doc, list);
    }

    // The pixels of an ordinary layer as the filter gets them: `area` of `img`, which covers `full`.
    struct Input {
        QRect area, full;
        QImage img, deep;
    };
    Input input(const Filters::Def& def) const
    {
        Input in;
        in.area = filterRect(doc, QRect(baseOffset, baseImage.size()), def);
        in.full = QRect(baseOffset, baseImage.size()).united(in.area);
        QImage& img = in.img;
        img = baseImage;
        if (in.full != QRect(baseOffset, baseImage.size())) {
            img = QImage(in.full.size(), QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            if (!baseImage.isNull()) {
                QPainter p(&img);
                p.setCompositionMode(QPainter::CompositionMode_Source);
                p.drawImage(baseOffset - in.full.topLeft(), baseImage);
            }
        }
        QImage& deep = in.deep;
        if (!baseHi.isNull() && bits >= 16) {
            // The layer's deep pixels laid out like `img`.
            const QImage f = HighBit::mergedFloat(*layer, baseImage);
            if (in.full == QRect(baseOffset, baseImage.size())) {
                deep = f;
            } else {
                deep = QImage(in.full.size(), QImage::Format_RGBA32FPx4_Premultiplied);
                deep.fill(Qt::transparent);
                const QPoint o = baseOffset - in.full.topLeft(); // copied by hand: values above 1.0 stay
                for (int y = 0; y < f.height(); ++y) {
                    const float* sl = reinterpret_cast<const float*>(f.constScanLine(y));
                    std::copy(sl, sl + size_t(f.width()) * 4, reinterpret_cast<float*>(deep.scanLine(y + o.y())) + size_t(o.x()) * 4);
                }
            }
        }
        return in;
    }

    // Applies the filter to the layer; returns the area that changed.
    QRect apply(const Filters::Def& def, const QJsonObject& params)
    {
        const QRect before = kind == Mask ? baseMask.bounds() : layer->bounds();
        if (kind == Smart) {
            auto nd = std::make_shared<SmartObjectData>(*baseSmart);
            nd->filters.append(Filters::smartEntry(def, params, ctx));
            nd->filtersEnabled = true;
            SmartObjects::apply(layer, nd, doc->size());
            return before.united(layer->bounds());
        }
        if (kind == Mask) {
            const QRect area = filterRect(doc, baseMask.bounds(), def);
            LayerMask m = baseMask;
            m.ensureCovers(area);
            // Grey mask -> opaque grey colour image -> filter -> back to grey.
            QImage rgb(m.image.size(), QImage::Format_ARGB32_Premultiplied);
            for (int y = 0; y < rgb.height(); ++y) {
                const uchar* s = m.image.constScanLine(y);
                QRgb* o = reinterpret_cast<QRgb*>(rgb.scanLine(y));
                for (int x = 0; x < rgb.width(); ++x)
                    o[x] = qRgb(s[x], s[x], s[x]);
            }
            const QImage res = filterArea(rgb, m.offset, area, def, params, ctx, doc);
            for (int y = 0; y < res.height(); ++y) {
                uchar* o = m.image.scanLine(y);
                const QRgb* s = reinterpret_cast<const QRgb*>(res.constScanLine(y));
                for (int x = 0; x < res.width(); ++x)
                    o[x] = uchar(qGray(s[x]));
            }
            setMask(m);
            return area.united(before);
        }
        Input in = input(def);
        const QRect area = in.area, full = in.full;
        QImage& deep = in.deep;
        layer->image = filterArea(in.img, full.topLeft(), area, def, params, ctx, doc, deep.isNull() ? nullptr : &deep);
        layer->offset = full.topLeft();
        if (!layer->isBackground && layer->isLocked(Layer::LockTransparency))
            ImageOps::restoreTransparency(layer->image, layer->offset, baseImage, baseOffset);
        if (!deep.isNull())
            HighBit::setHi(layer, deep, bits);
        return full.united(before);
    }
};

} // namespace


namespace {
// A plug-in failed: say what happened in plain words, keep a note in the session log.
void showPluginError(QWidget* parent, const QString& name)
{
    QString why = Plugins::lastError().trimmed();
    if (why.isEmpty())
        why = "The plug-in stopped without saying why.";
    CrashLog::note("Plug-in failed: " + name + ": " + why);
    QMessageBox box(QMessageBox::Warning, "Plug-in Problem", QString("\u201C%1\u201D could not finish.").arg(QString(name).remove("\u2026")),
                    QMessageBox::Ok, parent);
    QString info = why;
    if (!info.contains("not changed"))
        info += "\n\nYour image was not changed.";
    info += "\n\nPlug-ins run separately, so a broken plug-in can't close PhotoEditorPlus. Help > Save Diagnostic Report "
            "includes this message if you need to report it.";
    box.setInformativeText(info);
    box.exec();
}

void showGmicProblem(QWidget* parent, const QString& name, const QString& why)
{
    QMessageBox box(QMessageBox::Information, "G'MIC", QString("\u201C%1\u201D could not finish.").arg(name), QMessageBox::Ok, parent);
    box.setInformativeText(why.contains("not changed") ? why : why + "\n\nYour picture was not changed.");
    box.exec();
}

// The layers with pixels a filter can work on, topmost first.
std::vector<Layer*> gmicLayers(Document* d, Layer* active, int input)
{
    std::vector<Layer*> all;
    const std::function<void(Layer*, bool)> walk = [&](Layer* parent, bool shown) {
        for (auto it = parent->children.rbegin(); it != parent->children.rend(); ++it) {
            Layer* x = it->get();
            const bool on = shown && x->visible;
            if (x->isGroup)
                walk(x, on);
            else if (x == active || (on && !x->isSpecial() && !x->image.isNull()))
                all.push_back(x);
        }
    };
    walk(d->root(), true);
    if (input == GmicDialog::AllVisible)
        return all;
    const auto at = std::find(all.begin(), all.end(), active);
    if (at == all.end())
        return {active};
    if (input == GmicDialog::ThisAndBelow && at + 1 != all.end())
        return {active, *(at + 1)};
    if (input == GmicDialog::ThisAndAbove && at != all.begin())
        return {*(at - 1), active};
    return {active};
}

bool seeThrough(const QImage& img)
{
    for (int y = 0; y < img.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < img.width(); ++x)
            if (qAlpha(s[x]) != 255)
                return true;
    }
    return false;
}

// The Background can't be see-through or lie elsewhere: it becomes an ordinary layer.
void freeBackground(Layer* l)
{
    l->isBackground = false;
    if (l->name == "Background")
        l->name = "Layer 0";
}

// Several pictures came back, or one of another size: they become layers. One history step.
bool placeGmicLayers(Document* d, Layer* active, int input, int output, const std::vector<Gmic::Picture>& pictures, const QSize& had,
                     const QPoint& origin, const QString& name)
{
    const std::vector<Layer*> from = gmicLayers(d, active, input);
    const QPoint start = input == GmicDialog::OnlyThis ? origin : QPoint();
    const auto where = [&](const Gmic::Picture& p) {
        // Another size: around the same middle, unless the filter put it somewhere.
        const QSize s = p.image.size();
        return start + (p.pos.isNull() && s != had ? QPoint((had.width() - s.width()) / 2, (had.height() - s.height()) / 2) : p.pos);
    };
    const auto fill = [&](Layer* l, const Gmic::Picture& p) {
        const QImage img = Gmic::premultiplied(p.image);
        l->image = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        l->offset = where(p);
        l->hi = QImage();
        if (HighBit::depth(d) >= 16)
            HighBit::setHi(l, img.convertToFormat(QImage::Format_RGBA32FPx4_Premultiplied), HighBit::depth(d));
    };
    if (output == GmicDialog::Replace)
        for (Layer* l : from)
            if (d->refusesEdit(l))
                return false;
    // Everything on the canvas was enlarged: the canvas goes along.
    const bool whole = output == GmicDialog::Replace && !d->hasSelection() && start.isNull() && had == d->size()
        && (input == GmicDialog::AllVisible || (d->root()->children.size() == 1 && d->root()->children.front().get() == active));
    QSize grown;
    for (const Gmic::Picture& p : pictures)
        grown = grown.expandedTo(p.image.size());
    size_t next = 0;
    Layer* last = active;
    if (output == GmicDialog::Replace) {
        for (Layer* l : from) {
            if (next < pictures.size()) {
                l->text.reset();
                l->shape.reset();
                l->smart.reset();
                fill(l, pictures[next++]);
                last = l;
            } else if (l->parent) {
                if (l == last || l == d->activeLayer())
                    d->setActiveLayer(from.front());
                l->parent->takeChild(l);
            }
        }
    }
    // The rest goes in below the last one that was replaced, or above the layer when all are new.
    Layer* parent = last->parent ? last->parent : d->root();
    int at = 0;
    for (size_t i = 0; i < parent->children.size(); ++i)
        if (parent->children[i].get() == last)
            at = int(i) + (output == GmicDialog::Replace ? 0 : 1);
    if (output == GmicDialog::Replace && last->isBackground
        && (next < pictures.size() || last->offset != QPoint() || (last->image.size() != d->size() && !whole) || seeThrough(last->image)))
        freeBackground(last);
    Layer* top = nullptr;
    for (size_t i = next; i < pictures.size(); ++i) {
        const QString its = pictures[i].name;
        LayerPtr l = Layer::createPixelLayer(its.isEmpty() || its == active->name ? name : its, QImage());
        fill(l.get(), pictures[i]);
        l->opacity = qRound(pictures[i].opacity * 255);
        parent->addChild(l, at);
        if (!top)
            top = l.get();
    }
    if (output == GmicDialog::NewLayers && top)
        d->setActiveLayer(top);
    if (whole && grown != d->size() && pictures.size() >= 1) {
        for (const auto& c : d->root()->children)
            c->offset += QPoint((grown.width() - had.width()) / 2, (grown.height() - had.height()) / 2);
        d->setCanvasSize(grown);
    }
    d->refresh();
    d->commit(name);
    return true;
}
} // namespace

void MainWindow::createFilterMenu(QMenu* filter)
{
    Plugins::scan();
    Gmic::addFilters();
    m_lastFilterAction = filter->addAction("Last Filter", QKeySequence("Alt+Ctrl+F"), this, [this] {
        if (!m_lastFilterId.isEmpty())
            runFilter(m_lastFilterId, false, m_lastFilterParams);
    });
    m_lastFilterAction->setEnabled(false);
    m_lastFilterAction->setProperty("pepSelfRecord", true);
    m_docActions << m_lastFilterAction;
    filter->addSeparator();
    m_docActions << filter->addAction("Convert for Smart Filters", this, [this] {
        CanvasView* v = currentView();
        if (!v || !v->document()->activeLayer())
            return;
        if (v->document()->activeLayer()->smart) {
            statusBar()->showMessage("This layer is already a smart object: filters you run on it stay editable.", 5000);
            return;
        }
        smartObjectAction(0);
    });
    m_docActions << filter->addAction("Neural Filters…", this, [this] { neuralFilters(); });
    m_docActions.last()->setData("runtime");
    m_docActions.last()->setToolTip("Skin smoothing, face changes, colorizing, style transfer and photo repair");
    m_aiActions << m_docActions.last();
    m_docActions << filter->addAction("Portrait Touch-Up…", this, [this] { makerCommand("portrait"); });
    m_docActions.last()->setToolTip("Whiter teeth, brighter eyes, less shine, softer dark circles, no blemishes");
    m_docActions << filter->addAction("Repair Old Photo…", this, [this] { makerCommand("repair"); });
    m_docActions.last()->setToolTip("Finds and fills scratches, dust, cracks and tears, and brings back faded colors");
    m_docActions << filter->addAction("Filter &Gallery…", this, [this] { runFilter("filterGallery", true); });
    m_docActions.last()->setProperty("pepSelfRecord", true);
    for (const Filters::Def& d : Filters::all())
        if (d.menu == "Top") {
            const QString id = d.id;
            m_docActions << filter->addAction(d.name, QKeySequence(d.shortcut), this, [this, id] { runFilter(id, true); });
            m_docActions.last()->setProperty("pepSelfRecord", true);
        }
    m_docActions << filter->addAction("&Liquify…", QKeySequence("Shift+Ctrl+X"), this, [this] { runFilter("liquify", true); });
    m_docActions.last()->setProperty("pepSelfRecord", true);
    m_docActions << filter->addAction("&Vanishing Point…", QKeySequence("Alt+Ctrl+V"), this, [this] { vanishingPoint(); });
    QMenu* smart = filter->addMenu("Smart Filters");
    m_docActions << smart->addAction("Smart Filter Inspector…", this, [this] { manageSmartFilters(); });
    m_docActions << smart->addAction("Disable / Enable Smart Filters", this, [this] { smartFilterQuick(0); });
    m_docActions << smart->addAction("Clear Smart Filters", this, [this] { smartFilterQuick(1); });
    filter->addSeparator();
    // Filter Gallery effects also have their own submenus (they open the gallery).
    QStringList groups = Filters::menus();
    for (const QString& g : {QString("Artistic"), QString("Brush Strokes"), QString("Sketch"), QString("Texture")})
        groups << g;
    std::sort(groups.begin(), groups.end(), [](const QString& a, const QString& b) {
        return (a == "Other") < (b == "Other") || ((a == "Other") == (b == "Other") && a < b);
    });
    for (const QString& menu : groups) {
        QMenu* sub = filter->addMenu(menu);
        for (const Filters::Def& d : Filters::all()) {
            if (d.menu != menu && d.menu != "Gallery/" + menu)
                continue;
            const QString id = d.id;
            const bool gallery = d.menu.startsWith("Gallery/");
            QAction* a = sub->addAction(gallery ? d.name + "…" : d.name, this, [this, id] { runFilter(id, true); });
            a->setProperty("pepSelfRecord", true);
            m_docActions << a;
        }
        if (menu == "Render") {
            m_docActions << sub->addAction("Fog with Depth…", this, [this] { makerCommand("fog"); });
            m_docActions.last()->setToolTip("Fog that gets thicker with the distance");
        }
        if (menu == "3D") {
            m_docActions << sub->addAction("Texture Set…", this, [this] { textureSet(); });
            m_docActions.last()->setToolTip("One photo of a surface becomes color, height, normal, roughness, metal and ambient occlusion maps");
        }
        if (menu == "Other") {
            QAction* a = sub->addAction("Frequency Separation…", this, [this] { frequencySeparation(); });
            a->setToolTip("Splits a portrait into skin texture and skin tone, so that each can be retouched alone");
            m_docActions << a;
        }
    }
    if (Gmic::available()) {
        QMenu* sub = filter->addMenu("G'MIC");
        QAction* all = sub->addAction("All G'MIC Filters…", this, [this] { runFilter("gmic", true); });
        all->setProperty("pepSelfRecord", true);
        all->setToolTip("Hundreds of free filters with a search field and a preview");
        m_docActions << all;
        sub->addSeparator();
        for (const QString& c : Gmic::categories()) {
            QMenu* group = sub->addMenu(QString(c).replace("&", "&&"));
            for (const Gmic::Filter& f : Gmic::filters()) {
                if (f.category != c)
                    continue;
                const QString id = f.id;
                QAction* a = group->addAction(QString(f.name).replace("&", "&&") + "…", this, [this, id] { runFilter(id, true); });
                a->setProperty("pepSelfRecord", true);
                m_docActions << a;
            }
        }
    }
    // .8bf plug-ins, grouped by the category each plug-in names.
    QStringList pluginMenus;
    for (const Filters::Def& d : Filters::external())
        if (d.id.startsWith("8bf:") && !pluginMenus.contains(d.menu))
            pluginMenus << d.menu;
    std::sort(pluginMenus.begin(), pluginMenus.end());
    if (!pluginMenus.isEmpty())
        filter->addSeparator();
    for (const QString& menu : pluginMenus) {
        QMenu* sub = filter->addMenu(menu.mid(7));
        for (const Filters::Def& d : Filters::external()) {
            if (d.menu != menu)
                continue;
            const QString id = d.id;
            QAction* a = sub->addAction(d.name, this, [this, id] { runFilter(id, true); });
            a->setProperty("pepSelfRecord", true);
            m_docActions << a;
        }
    }
}

void MainWindow::runFilter(const QString& id, bool showDialog, const QJsonObject& given)
{
    m_filterAccepted = false;
    CanvasView* v = currentView();
    const Filters::Def* def = Filters::find(id);
    if (!def && id == "gmic" && !Gmic::filters().empty()) // the window with all of them
        def = Filters::find(Gmic::filters().front().id);
    if (!v || !def)
        return;
    // Blur Gallery from the menu: on the canvas when the layer allows it.
    if (showDialog && given.isEmpty()) {
        static const QStringList gallery = {"fieldBlur", "irisBlur", "tiltShift", "pathBlur", "spinBlur"};
        const int kind = int(gallery.indexOf(id));
        if (kind >= 0 && startBlurGallery(kind))
            return;
        if (id == "relight" && startRelight())
            return;
    }
    v->finishTool();
    Document* d = v->document();
    if (id == "relight")
        ensureDepthMap(d); // used only when the "depth" option is on
    Layer* l = d->activeLayer();
    const int alpha = d->editingAlpha();
    const bool onMask = alpha >= 0 || (d->maskEditing() && l && !l->mask.isNull());
    if (!l || (alpha < 0 && (l->isGroup || (l->isSpecial() && !onMask)))) {
        QMessageBox::information(this, "Filter", "Select a pixel layer, a layer mask or a smart object to filter.");
        return;
    }
    FilterJob job;
    job.doc = d;
    job.ctx.docSize = d->size();
    job.ctx.foreground = m_settings.foreground;
    job.ctx.background = m_settings.background;
    if (!onMask && (l->text || l->shape) && !l->smart) {
        QMessageBox box(QMessageBox::Question, "Filter",
                        QString("This %1 layer must be rasterized or converted to a smart object before the filter "
                                "can run. A smart object keeps it editable and the filter can be changed later.")
                            .arg(l->text ? "type" : "shape"),
                        QMessageBox::Cancel, this);
        QPushButton* smartBtn = box.addButton("Convert to Smart Object", QMessageBox::AcceptRole);
        QPushButton* rasterBtn = box.addButton("Rasterize", QMessageBox::AcceptRole);
        box.setDefaultButton(smartBtn);
        box.exec();
        if (box.clickedButton() == smartBtn)
            smartObjectAction(0);
        else if (box.clickedButton() == rasterBtn)
            rasterizeLayer(3);
        else
            return;
        l = d->activeLayer();
        if (!l || l->text || l->shape)
            return;
    }
    job.layer = l;
    if (onMask) {
        job.kind = FilterJob::Mask;
        job.alpha = alpha;
        job.baseMask = l->mask;
        if (alpha >= 0) {
            job.baseMask = LayerMask();
            job.baseMask.image = Channels::list(d).list[size_t(alpha)].image;
        }
    } else if (l->smart) {
        job.kind = FilterJob::Smart;
        job.baseSmart = l->smart;
    } else {
        job.kind = FilterJob::Pixels;
        job.baseImage = l->image;
        job.baseOffset = l->offset;
        job.baseHi = l->hi;
        job.baseHiOffset = l->hiOffset;
        job.bits = HighBit::depth(d);
    }

    QSettings s;
    if (FilterGalleryDialog::isGalleryEffect(id) || id == "filterGallery") {
        def = Filters::find("filterGallery");
        if (!showDialog && given.isEmpty())
            return;
    }
    const QString key = "filters/" + def->id;
    QJsonObject params = given;
    if (params.isEmpty() && def->id != "liquify" && def->id != "puppetWarp")
        params = QJsonDocument::fromJson(s.value(key).toByteArray()).object();
    if (given.isEmpty() && showDialog && def->id == "cameraRaw")
        params = CameraRawPresets::withoutPictureSettings(params); // the last picture's spots don't fit this one

    // The pixels the big filter windows (gallery, liquify) show.
    auto sourcePixels = [&](QPoint* off) {
        QImage src;
        if (job.kind == FilterJob::Mask) {
            src = QImage(job.baseMask.image.size(), QImage::Format_ARGB32_Premultiplied);
            for (int y = 0; y < src.height(); ++y) {
                const uchar* m = job.baseMask.image.constScanLine(y);
                QRgb* o = reinterpret_cast<QRgb*>(src.scanLine(y));
                for (int x = 0; x < src.width(); ++x)
                    o[x] = qRgb(m[x], m[x], m[x]);
            }
            *off = job.baseMask.offset;
        } else {
            src = l->image;
            *off = l->offset;
        }
        if (src.isNull()) {
            src = QImage(d->size(), QImage::Format_ARGB32_Premultiplied);
            src.fill(Qt::transparent);
            *off = QPoint();
        }
        return src;
    };
    if (showDialog && def->id == "liquify") {
        QPoint off;
        const QImage src = sourcePixels(&off);
        LiquifyDialog lq(src, off, given, this);
        if (lq.exec() != QDialog::Accepted)
            return;
        params = lq.params();
        showDialog = false;
    }
    if (showDialog && def->id == "puppetWarp") {
        QPoint off;
        const QImage src = sourcePixels(&off);
        PuppetWarpDialog pw(src, off, given, this);
        if (pw.exec() != QDialog::Accepted)
            return;
        params = pw.params();
        showDialog = false;
    }
    bool deepCameraRaw = false;
    if (showDialog && def->id == "cameraRaw") {
        // The Camera Raw window works on the layer's 16-bit pixels when it has them.
        QPoint off;
        QImage src = sourcePixels(&off);
        const bool deep = job.kind == FilterJob::Pixels && HighBit::has(*l) && !d->hasSelection();
        if (deep)
            src = HighBit::merged16(*l);
        QString info = d->displayName();
        if (!m_rawInfo.isEmpty() && d == m_rawInfoDoc)
            info = m_rawInfo;
        CameraRawDialog cr(src, off, d->size(), params, info, this);
        if (d == m_rawInfoDoc) {
            cr.setOkText("Open");
            cr.setCropAllowed(true);
        }
        cr.setShot(LensProfiles::fromFile(d->filePath()));
        cr.setAiDenoiseAllowed(job.kind == FilterJob::Pixels);
        if (cr.exec() != QDialog::Accepted)
            return;
        params = cr.params();
        if (d == m_rawInfoDoc) {
            // The crop sizes the new document after the develop (see openFile); the filter itself has none.
            m_rawCrop = QJsonObject();
            for (const char* k : {"cropL", "cropT", "cropR", "cropB", "cropAngle"})
                if (params.contains(k)) {
                    m_rawCrop[k] = params.value(k);
                    params.remove(k);
                }
        }
        showDialog = false;
        deepCameraRaw = deep;
    }
    if (showDialog && def->id == "lensBlur") {
        QPoint off;
        const QImage src = sourcePixels(&off);
        const Layer* masked = job.kind == FilterJob::Mask ? nullptr : l;
        const auto depthFor = [&](const QString& source, QWidget* parent, QString* why) { return lensDepth(d, masked, source, parent, why); };
        LensBlurDialog lb(src, off, d->size(), params, depthFor, this);
        if (lb.exec() != QDialog::Accepted)
            return;
        params = lb.params();
        showDialog = false;
    }
    if (showDialog && def->id == "filmNegative") {
        QPoint off;
        NegativeDialog neg(sourcePixels(&off), params, this);
        if (neg.exec() != QDialog::Accepted)
            return;
        params = neg.params();
        showDialog = false;
    }
    if (showDialog && def->id == "filterGallery") {
        QPoint off;
        const QImage src = sourcePixels(&off);
        FilterGalleryDialog g(src, off, job.ctx, params.value("stack").toArray(), id, this);
        if (g.exec() != QDialog::Accepted)
            return;
        params = QJsonObject{{"stack", g.stack()}};
        showDialog = false;
    }

    const bool plugin = def->id.startsWith("8bf:");
    if (showDialog && plugin) {
        // The plug-in shows its own settings window; it runs again below with what was chosen.
        QPoint off;
        QImage src = sourcePixels(&off);
        Filters::Context c = job.ctx;
        c.offset = off;
        const int res = Plugins::run(def->id, src, params, c, true);
        if (res == 1)
            return;
        if (res == 2) {
            showPluginError(this, def->name);
            return;
        }
        showDialog = false;
    }

    const bool gmic = def->id.startsWith("gmic:");
    if (gmic) {
        const bool alone = job.kind != FilterJob::Pixels; // masks and smart objects have only themselves
        // What the filter gets, topmost first. Everything but "this layer" is as large as the canvas.
        const auto sources = [&](int input) {
            std::vector<Gmic::Picture> out;
            if (alone) {
                QPoint off;
                out.push_back(Gmic::picture(sourcePixels(&off), l->name));
                return out;
            }
            if (input == GmicDialog::OnlyThis) {
                const FilterJob::Input in = job.input(*def);
                const QImage& img = in.deep.isNull() ? in.img : in.deep;
                out.push_back(Gmic::picture(img.copy(in.area.translated(-in.full.topLeft())), l->name));
                return out;
            }
            for (Layer* x : gmicLayers(d, l, input)) {
                QImage page(d->size(), QImage::Format_ARGB32_Premultiplied);
                page.fill(Qt::transparent);
                QPainter p(&page);
                p.drawImage(x->offset, x->image);
                p.end();
                out.push_back(Gmic::picture(page, x->name, {}, x->opacity / 255.0));
            }
            return out;
        };
        if (showDialog) {
            GmicDialog dlg(id == "gmic" ? QString() : def->id, given, sources, !alone, false, this);
            if (dlg.exec() != QDialog::Accepted)
                return;
            params = dlg.params();
            def = Filters::find(dlg.filterId());
            showDialog = false;
        }
        const int input = alone ? int(GmicDialog::OnlyThis) : params.value("input").toInt(GmicDialog::OnlyThis);
        const int output = alone ? int(GmicDialog::Replace) : params.value("output").toInt();
        const QString name = def->name;
        StopWindow wait(this, "G'MIC", name);
        if (!alone) {
            // Run here first: what comes back decides whether the layer changes or new ones are made.
            const std::vector<Gmic::Param> ps = Gmic::params(*Gmic::find(def->id));
            Gmic::Request r;
            r.command = Gmic::commandLine(*Gmic::find(def->id), ps, Gmic::valuesOf(params), false);
            r.variables = QString("_input_layers=%1 _output_mode=%2 _output_messages=0").arg(input).arg(output);
            r.seed = quint32(params.value("seed").toDouble(1));
            r.pictures = sources(input);
            const Gmic::Outcome o = Gmic::run(r, wait.asker());
            wait.finish();
            if (!o.ok || o.pictures.empty()) {
                if (!o.aborted)
                    showGmicProblem(this, name, o.ok ? QString("The filter gave no picture back.") : o.error);
                return;
            }
            const QSize had = r.pictures.front().image.size();
            if (input == GmicDialog::OnlyThis && output == GmicDialog::Replace && o.pictures.size() == 1 && o.pictures[0].image.size() == had) {
                // The usual case: like every other filter, with selection, locks and 16 bits.
                const FilterJob::Input in = job.input(*def);
                const QImage result = Gmic::flatten(o.pictures, had);
                if (l->isBackground && seeThrough(result.convertToFormat(QImage::Format_ARGB32_Premultiplied))) {
                    if (d->refusesEdit(l))
                        return;
                    freeBackground(l);
                }
                Gmic::remember(def->id, params, in.img.copy(in.area.translated(-in.full.topLeft())), result);
            } else {
                if (!placeGmicLayers(d, l, input, output, o.pictures, had, job.input(*def).area.topLeft(), name))
                    return;
                s.setValue("filters/" + def->id, QJsonDocument(params).toJson(QJsonDocument::Compact));
                m_lastFilterId = def->id;
                m_lastFilterParams = params;
                m_lastFilterAction->setText("Last Filter (" + name + ")");
                m_lastFilterAction->setEnabled(true);
                ActionManager::get().record({"filter", def->id, name, params, true, false});
                m_filterAccepted = true;
                return;
            }
        }
    }

    const QString historyName = QString(def->name).remove("…");
    const bool python = def->id.startsWith("py:");
    if (showDialog && python && job.kind == FilterJob::Pixels && !def->params.empty()) {
        // The preview is worked out in the background: a slow plug-in never holds up its own window.
        const PyPlugins::Item* found = PyPlugins::Catalog::get().item(def->id);
        if (!found)
            return;
        const PyPlugins::Item item = *found;
        const FilterJob::Input in = job.input(*def);
        const QRect part = in.area.translated(-in.full.topLeft());
        const QImage bytes = in.img.copy(part).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        const QImage source = in.deep.isNull() ? bytes : in.deep.copy(part);
        Filters::Context ctx = job.ctx;
        ctx.offset = in.area.topLeft();
        struct Result {
            QJsonObject params;
            QImage image;
            QVariantMap problem;
        };
        FilterDialog dlg(*def, params, this);
        Result last;                       // the newest one that is done
        QJsonObject running;               // the settings being worked on
        std::atomic<bool> outdated{false}, closing{false};
        QFutureWatcher<Result> work;
        QRect shown;
        const auto show = [&] {
            job.restore();
            QRect r = shown;
            if (dlg.previewOn() && !last.image.isNull()) {
                PyPlugins::remember(def->id, last.params, bytes, last.image);
                r = r.united(job.apply(*def, last.params));
            }
            shown = r;
            d->refresh(r.isEmpty() ? QRect(QPoint(), d->size()) : r);
        };
        const auto start = [&] {
            outdated = false;
            running = dlg.params();
            dlg.setBusy(true);
            work.setFuture(QtConcurrent::run([&outdated, &closing, item, source, ctx, p = running] {
                Result r;
                r.params = p;
                QElapsedTimer time;
                time.start();
                // One that is nearly done may finish: starting Python again takes a moment too.
                r.image = PyPlugins::runFilter(item, source, p, ctx, &r.problem, [&](float) { return !closing && (!outdated || time.elapsed() < 600); });
                return r;
            }));
        };
        connect(&work, &QFutureWatcher<Result>::finished, &dlg, [&] {
            const Result r = work.result();
            const bool current = r.params == dlg.params();
            if (!r.image.isNull() || current) {
                last = r;
                show();
            }
            if (!current && dlg.previewOn())
                return start();
            dlg.setBusy(false);
            dlg.setProblem(r.image.isNull() && !r.problem.value("stopped").toBool() ? PyPlugins::problemText(r.problem) : QString());
        });
        connect(&dlg, &FilterDialog::changed, this, [&] {
            if (work.isRunning())
                outdated = true;
            else if (dlg.previewOn() && last.params != dlg.params())
                start();
            else
                show();
        });
        start();
        const int res = dlg.exec();
        params = dlg.params();
        closing = res != QDialog::Accepted || params != running;
        work.disconnect();
        StopWindow wait(this, "Plug-in", historyName);
        for (const auto ask = wait.asker(); !work.isFinished(); QThread::msleep(5))
            if (!closing && !ask(-1))
                closing = true;
        wait.finish();
        if (const Result r = work.result(); r.params == params && !r.image.isNull())
            last = r;
        job.restore();
        if (res != QDialog::Accepted || wait.stopped()) {
            d->refresh(shown.isEmpty() ? QRect(QPoint(), d->size()) : shown);
            return;
        }
        if (last.params == params && !last.image.isNull())
            PyPlugins::remember(def->id, params, bytes, last.image);
        showDialog = false;
    }
    if (showDialog && !def->params.empty()) {
        FilterDialog dlg(*def, params, this);
        QRect shown;
        auto preview = [&] {
            QApplication::setOverrideCursor(Qt::WaitCursor);
            job.restore();
            QRect r = shown;
            StopWindow wait(&dlg, "Plug-in", historyName);
            if (python)
                PyPlugins::setProgress(wait.asker());
            if (dlg.previewOn())
                r = r.united(job.apply(*def, dlg.params()));
            PyPlugins::setProgress({});
            wait.finish();
            shown = r;
            d->refresh(r.isEmpty() ? QRect(QPoint(), d->size()) : r);
            QApplication::restoreOverrideCursor();
            if (python)
                dlg.setProblem(PyPlugins::lastProblem().isEmpty() ? QString() : PyPlugins::problemText(PyPlugins::lastProblem()));
        };
        connect(&dlg, &FilterDialog::changed, this, preview);
        preview();
        const int res = dlg.exec();
        job.restore();
        if (res != QDialog::Accepted) {
            d->refresh(shown.isEmpty() ? QRect(QPoint(), d->size()) : shown);
            return;
        }
        params = dlg.params();
    }
    if (def->id == "cameraRaw" && job.kind == FilterJob::Pixels && params.value("denoiseAi").toBool() && params.value("denoise").toDouble() > 0) {
        // The AI's clean version belongs to exactly these pixels; make it now when the window didn't.
        const QImage src = HighBit::has(*l) && !d->hasSelection() ? HighBit::merged16(*l) : l->image;
        if (!CameraRaw::hasDenoised(src)) {
            QString why;
            const QImage clean = AiEdit::denoise(src, this, &why);
            if (!clean.isNull())
                CameraRaw::setDenoised(src, clean);
            else
                statusBar()->showMessage("Noise was removed with the quick method: " + why, 8000);
        }
    }
    std::unique_ptr<StopWindow> stopWindow;
    if (gmic) {
        stopWindow = std::make_unique<StopWindow>(this, "G'MIC", historyName);
        Gmic::setProgress(stopWindow->asker());
    }
    if (python) {
        stopWindow = std::make_unique<StopWindow>(this, "Plug-in", historyName);
        PyPlugins::setProgress(stopWindow->asker());
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    if (deepCameraRaw || (def->id == "cameraRaw" && job.kind == FilterJob::Pixels && HighBit::has(*l) && !d->hasSelection())) {
        // 16-bit layers keep 16 bits through Camera Raw.
        HighBit::set16(l, CameraRaw::develop(HighBit::merged16(*l), params, 1.0, l->offset, d->size()));
        d->refresh(l->bounds());
    } else {
        job.apply(*def, params);
    }
    QApplication::restoreOverrideCursor();
    if (def->id == "cameraRaw")
        CameraRaw::clearPrepCache();
    if (gmic) {
        Gmic::setProgress({});
        const bool stopped = stopWindow->stopped();
        stopWindow.reset();
        if (!Gmic::lastError().isEmpty()) {
            job.restore();
            d->refresh(QRect(QPoint(), d->size()));
            if (!stopped)
                showGmicProblem(this, historyName, Gmic::lastError());
            return;
        }
    }
    if (python) {
        PyPlugins::setProgress({});
        const bool stopped = stopWindow->stopped();
        stopWindow.reset();
        if (const QVariantMap problem = PyPlugins::lastProblem(); !problem.isEmpty()) {
            job.restore();
            d->refresh(QRect(QPoint(), d->size()));
            if (const PyPlugins::Item* i = PyPlugins::Catalog::get().item(def->id); i && !stopped)
                pluginProblem(*i, problem);
            return;
        }
        if (job.kind == FilterJob::Pixels && l->isBackground && seeThrough(l->image))
            freeBackground(l);
    }
    if (plugin && !Plugins::lastError().isEmpty()) {
        job.restore();
        d->refresh(QRect(QPoint(), d->size()));
        showPluginError(this, def->name);
        return;
    }
    d->commit(job.kind == FilterJob::Smart ? "Smart Filter: " + historyName : historyName);
    if (def->id != "liquify" && def->id != "puppetWarp")
        s.setValue("filters/" + def->id, QJsonDocument(params).toJson(QJsonDocument::Compact));
    m_lastFilterId = def->id;
    m_lastFilterParams = params;
    m_lastFilterAction->setText("Last Filter (" + historyName + ")");
    ActionManager::get().record({"filter", def->id, historyName, params, true, false});
    m_lastFilterAction->setEnabled(true);
    m_filterAccepted = true;
}

void MainWindow::smartFilterQuick(int what)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    Layer* l = d->activeLayer();
    if (!l || !l->smart || l->smart->filters.isEmpty()) {
        statusBar()->showMessage("The selected layer has no smart filters.", 4000);
        return;
    }
    auto nd = std::make_shared<SmartObjectData>(*l->smart);
    if (what == 0)
        nd->filtersEnabled = !nd->filtersEnabled;
    else {
        nd->filters = QJsonArray();
        nd->filterMask = QImage();
    }
    SmartObjects::apply(l, nd, d->size());
    d->commit(what == 0 ? (nd->filtersEnabled ? "Enable Smart Filters" : "Disable Smart Filters") : "Clear Smart Filters");
}

void MainWindow::manageSmartFilters()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    Layer* l = d->activeLayer();
    if (!l || !l->smart) {
        QMessageBox::information(this, "Smart Filters",
                                 "Select a smart object. Use Filter › Convert for Smart Filters to turn a layer into one; "
                                 "filters you then run on it stay editable here.");
        return;
    }
    const auto original = l->smart;
    auto work = std::make_shared<SmartObjectData>(*original);
    int reeditIndex = -1; // a Blur Gallery filter to edit on the canvas after the inspector closes

    QDialog dlg(this);
    dlg.setWindowTitle("Smart Filter Inspector – " + l->name);
    // What each filter did and how long it took, collected while the layer is drawn.
    std::map<int, qint64> times;
    std::map<int, QImage> thumbs;
    auto* blend = new QComboBox(&dlg);
    blend->addItems(SmartObjects::filterBlendModes());
    blend->setToolTip("How this filter's result mixes with the picture before it");
    auto* settings = new QLabel(&dlg);
    settings->setWordWrap(true);
    settings->setTextFormat(Qt::PlainText);
    settings->setStyleSheet("color: #bbb;");
    settings->setMinimumWidth(200);
    auto* thumb = new QLabel(&dlg);
    thumb->setFixedSize(220, 160);
    thumb->setAlignment(Qt::AlignCenter);
    thumb->setStyleSheet("background: #1e1e1e; border: 1px solid #444;");
    thumb->setToolTip("The picture right after this filter");
    auto* all = new QCheckBox("Smart filters on", &dlg);
    all->setChecked(work->filtersEnabled);
    auto* list = new QListWidget(&dlg);
    list->setMinimumSize(320, 200);
    auto* opacity = new QSpinBox(&dlg);
    opacity->setRange(0, 100);
    opacity->setSuffix(" %");
    auto* edit = new QPushButton("Edit Settings…", &dlg);
    auto* up = new QPushButton("Move Up", &dlg);
    auto* down = new QPushButton("Move Down", &dlg);
    auto* del = new QPushButton("Delete", &dlg);
    auto* note = new QLabel("<small>Filters run from the bottom of the list to the top, like the Layers panel. "
                            "Untick a filter to hide it.</small>", &dlg);
    note->setWordWrap(true);

    // The list shows the last filter at the top.
    auto rowToIndex = [&work](int row) { return int(work->filters.size()) - 1 - row; };
    auto rebuild = [&](int selectRow) {
        const QSignalBlocker b(list);
        list->clear();
        for (int i = int(work->filters.size()) - 1; i >= 0; --i) {
            const QJsonObject f = work->filters.at(i).toObject();
            QString label = f.value("name").toString();
            if (f.value("blend").toString("Normal") != "Normal")
                label += "  [" + f.value("blend").toString() + "]";
            if (times.count(i))
                label += QString("   %1 ms").arg(times.at(i));
            auto* it = new QListWidgetItem(label, list);
            it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
            it->setCheckState(f.value("enabled").toBool(true) ? Qt::Checked : Qt::Unchecked);
        }
        if (list->count())
            list->setCurrentRow(std::clamp(selectRow, 0, list->count() - 1));
    };
    auto refreshLayer = [&] {
        const QRect before = l->bounds();
        times.clear();
        thumbs.clear();
        SmartObjects::setStepHook([&times, &thumbs](int i, const QImage& img, qint64 ms) {
            times[i] = ms;
            thumbs[i] = img.scaled(220, 160, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        });
        SmartObjects::apply(l, std::make_shared<SmartObjectData>(*work), d->size());
        SmartObjects::setStepHook({});
        d->refresh(before.united(l->bounds()).united(QRect(QPoint(), d->size())));
        // Update the times shown in the list.
        const QSignalBlocker b(list);
        for (int row = 0; row < list->count(); ++row) {
            const int i = int(work->filters.size()) - 1 - row;
            const QJsonObject f = work->filters.at(i).toObject();
            QString label = f.value("name").toString();
            if (f.value("blend").toString("Normal") != "Normal")
                label += "  [" + f.value("blend").toString() + "]";
            if (times.count(i))
                label += QString("   %1 ms").arg(times.at(i));
            list->item(row)->setText(label);
        }
    };
    auto syncButtons = [&] {
        const int row = list->currentRow();
        const bool has = row >= 0;
        edit->setEnabled(has);
        del->setEnabled(has);
        opacity->setEnabled(has);
        up->setEnabled(has && row > 0);
        down->setEnabled(has && row < list->count() - 1);
        blend->setEnabled(has);
        if (has) {
            const int i = rowToIndex(row);
            const QJsonObject f = work->filters.at(i).toObject();
            const QSignalBlocker b(opacity);
            opacity->setValue(int(f.value("opacity").toDouble(100)));
            const QSignalBlocker bb(blend);
            blend->setCurrentText(f.value("blend").toString("Normal"));
            // Settings, in the filter's own words where it has them.
            QStringList lines;
            const Filters::Def* def = Filters::find(f.value("id").toString());
            const QJsonObject params = f.value("params").toObject();
            if (def)
                for (const auto& prm : def->params)
                    if (params.contains(prm.key)) {
                        const QJsonValue v = params.value(prm.key);
                        QString text = v.toVariant().toString();
                        if (prm.type == Filters::Param::Choice && v.toInt() >= 0 && v.toInt() < prm.choices.size())
                            text = prm.choices[v.toInt()];
                        else if (prm.type == Filters::Param::Bool)
                            text = v.toBool() ? "on" : "off";
                        lines << prm.label + ": " + text + (prm.type == Filters::Param::Choice ? QString() : prm.suffix);
                    }
            for (auto it = params.begin(); it != params.end() && lines.size() < 14; ++it)
                if (!it.key().startsWith('_') && (!def || std::none_of(def->params.begin(), def->params.end(),
                                                                         [&](const auto& prm) { return prm.key == it.key(); })))
                    if (!it.value().isArray() && !it.value().isObject())
                        lines << it.key() + ": " + it.value().toVariant().toString();
            if (def && def->id.startsWith("gmic:"))
                lines = Gmic::describe(def->id, params).mid(0, 14);
            settings->setText(lines.isEmpty() ? QString("No settings.") : lines.join('\n'));
            if (thumbs.count(i))
                thumb->setPixmap(QPixmap::fromImage(thumbs.at(i)));
            else
                thumb->setText(f.value("enabled").toBool(true) ? "" : "Hidden");
        } else {
            settings->clear();
            thumb->clear();
        }
    };
    auto changeFilter = [&](int row, const std::function<void(QJsonObject&)>& fn) {
        const int i = rowToIndex(row);
        QJsonObject f = work->filters.at(i).toObject();
        fn(f);
        work->filters[i] = f;
    };
    refreshLayer(); // measures every filter once
    rebuild(0);
    syncButtons();

    connect(list, &QListWidget::currentRowChanged, &dlg, [&] { syncButtons(); });
    connect(blend, &QComboBox::currentTextChanged, &dlg, [&](const QString& mode) {
        if (list->currentRow() < 0)
            return;
        changeFilter(list->currentRow(), [&mode](QJsonObject& f) { f["blend"] = mode; });
        refreshLayer();
        syncButtons();
    });
    connect(list, &QListWidget::itemChanged, &dlg, [&](QListWidgetItem* it) {
        const bool on = it->checkState() == Qt::Checked;
        changeFilter(list->row(it), [on](QJsonObject& f) { f["enabled"] = on; });
        refreshLayer();
    });
    connect(all, &QCheckBox::toggled, &dlg, [&](bool on) {
        work->filtersEnabled = on;
        refreshLayer();
    });
    connect(opacity, qOverload<int>(&QSpinBox::valueChanged), &dlg, [&](int val) {
        if (list->currentRow() < 0)
            return;
        changeFilter(list->currentRow(), [val](QJsonObject& f) { f["opacity"] = val; });
        refreshLayer();
    });
    auto move = [&](int dir) {
        const int row = list->currentRow();
        const int i = rowToIndex(row), j = i - dir; // up in the list = later in the run order
        if (row < 0 || j < 0 || j >= work->filters.size())
            return;
        const QJsonValue a = work->filters.at(i);
        work->filters[i] = work->filters.at(j);
        work->filters[j] = a;
        rebuild(row + dir);
        syncButtons();
        refreshLayer();
    };
    connect(up, &QPushButton::clicked, &dlg, [&] { move(-1); });
    connect(down, &QPushButton::clicked, &dlg, [&] { move(1); });
    connect(del, &QPushButton::clicked, &dlg, [&] {
        const int row = list->currentRow();
        if (row < 0)
            return;
        work->filters.removeAt(rowToIndex(row));
        rebuild(row);
        syncButtons();
        refreshLayer();
    });
    auto editRow = [&] {
        const int row = list->currentRow();
        if (row < 0)
            return;
        const int i = rowToIndex(row);
        const QJsonObject f = work->filters.at(i).toObject();
        const Filters::Def* def = Filters::find(f.value("id").toString());
        if (!def) {
            QMessageBox::information(&dlg, "Smart Filters", "This filter isn't available in PhotoEditorPlus, so its settings "
                                                            "can't be edited. It is kept in the file.");
            return;
        }
        const QJsonObject oldParams = f.value("params").toObject();
        if (def->id == "blurGallery") {
            // Pins are edited on the canvas: close the inspector (keeping its other changes) and go there.
            reeditIndex = i;
            dlg.accept();
            return;
        }
        if (def->id == "puppetWarp") {
            auto plain = std::make_shared<SmartObjectData>(*work);
            plain->filtersEnabled = false;
            Layer tmp;
            tmp.offset = l->offset;
            SmartObjects::renderInto(&tmp, *plain, d->size());
            PuppetWarpDialog pw(tmp.image, tmp.offset, oldParams, &dlg);
            if (pw.exec() == QDialog::Accepted) {
                QJsonObject np = pw.params();
                changeFilter(row, [&np](QJsonObject& ff) { ff["params"] = np; });
                refreshLayer();
            }
            return;
        }
        if (def->id == "liquify") {
            auto plain = std::make_shared<SmartObjectData>(*work);
            plain->filtersEnabled = false;
            Layer tmp;
            tmp.offset = l->offset;
            SmartObjects::renderInto(&tmp, *plain, d->size());
            LiquifyDialog lq(tmp.image, tmp.offset, oldParams, &dlg);
            if (lq.exec() == QDialog::Accepted) {
                QJsonObject np = lq.params();
                changeFilter(row, [&np](QJsonObject& ff) { ff["params"] = np; });
                refreshLayer();
            }
            return;
        }
        if (def->id == "filterGallery") {
            Filters::Context gc;
            gc.docSize = d->size();
            gc.foreground = QColor(oldParams.value("_fg").toString("#000000"));
            gc.background = QColor(oldParams.value("_bg").toString("#ffffff"));
            // The gallery previews the object without its smart filters.
            auto plain = std::make_shared<SmartObjectData>(*work);
            plain->filtersEnabled = false;
            Layer tmp;
            tmp.offset = l->offset;
            SmartObjects::renderInto(&tmp, *plain, d->size());
            FilterGalleryDialog g(tmp.image, tmp.offset, gc, oldParams.value("stack").toArray(), QString(), &dlg);
            if (g.exec() == QDialog::Accepted) {
                QJsonObject np = oldParams;
                np["stack"] = g.stack();
                changeFilter(row, [&np](QJsonObject& ff) { ff["params"] = np; });
                refreshLayer();
            }
            return;
        }
        if (def->id == "cameraRaw") {
            // Its own window (the plain one knows neither masks nor curves and would drop them), with the picture as it
            // comes out of the filters below this one.
            auto below = std::make_shared<SmartObjectData>(*work);
            while (below->filters.size() > i)
                below->filters.removeLast();
            Layer tmp;
            tmp.smart = below;
            SmartObjects::apply(&tmp, below, d->size());
            CameraRawDialog cr(tmp.image, tmp.offset, d->size(), oldParams, d->displayName(), &dlg);
            cr.setShot(LensProfiles::fromFile(d->filePath()));
            cr.setAiDenoiseAllowed(false);
            if (cr.exec() == QDialog::Accepted) {
                const QJsonObject np = cr.params();
                changeFilter(row, [&np](QJsonObject& ff) { ff["params"] = np; });
                refreshLayer();
            }
            return;
        }
        if (def->id.startsWith("gmic:")) {
            GmicDialog gd(def->id, oldParams, [&](int) {
                // The picture as it comes out of the filters below this one.
                std::vector<Gmic::Picture> out;
                auto below = std::make_shared<SmartObjectData>(*work);
                while (below->filters.size() > rowToIndex(row))
                    below->filters.removeLast();
                Layer tmp;
                tmp.smart = below;
                SmartObjects::apply(&tmp, below, d->size());
                out.push_back(Gmic::picture(tmp.image, l->name));
                return out;
            }, false, true, &dlg);
            if (gd.exec() == QDialog::Accepted) {
                const QJsonObject np = gd.params();
                changeFilter(row, [&np](QJsonObject& ff) { ff["params"] = np; });
                refreshLayer();
            }
            return;
        }
        if (def->params.empty())
            return;
        FilterDialog fd(*def, oldParams, &dlg);
        auto setParams = [&](const QJsonObject& p) {
            QJsonObject merged = p;
            for (auto it = oldParams.begin(); it != oldParams.end(); ++it)
                if (it.key().startsWith('_'))
                    merged[it.key()] = it.value();
            changeFilter(row, [&merged](QJsonObject& ff) { ff["params"] = merged; });
            refreshLayer();
        };
        connect(&fd, &FilterDialog::changed, &dlg, [&] { setParams(fd.previewOn() ? fd.params() : oldParams); });
        if (fd.exec() == QDialog::Accepted)
            setParams(fd.params());
        else
            setParams(oldParams);
    };
    connect(edit, &QPushButton::clicked, &dlg, editRow);
    connect(list, &QListWidget::itemDoubleClicked, &dlg, [&] { editRow(); });

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* side = new QVBoxLayout;
    side->addWidget(edit);
    side->addWidget(up);
    side->addWidget(down);
    side->addWidget(del);
    side->addSpacing(8);
    side->addWidget(new QLabel("Opacity:", &dlg));
    side->addWidget(opacity);
    side->addWidget(new QLabel("Blend mode:", &dlg));
    side->addWidget(blend);
    side->addStretch();
    auto* info = new QVBoxLayout;
    info->addWidget(new QLabel("<b>After this filter</b>", &dlg));
    info->addWidget(thumb);
    info->addWidget(new QLabel("<b>Settings</b>", &dlg));
    info->addWidget(settings);
    info->addStretch();
    auto* mid = new QHBoxLayout;
    mid->addWidget(list, 1);
    mid->addLayout(side);
    mid->addLayout(info);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addWidget(all);
    lay->addLayout(mid);
    lay->addWidget(note);
    lay->addWidget(buttons);

    const int result = dlg.exec();
    if (result == QDialog::Accepted && reeditIndex >= 0) {
        reeditBlurGallery(l, work, reeditIndex);
    } else if (result == QDialog::Accepted) {
        SmartObjects::apply(l, work, d->size());
        d->commit("Edit Smart Filters");
    } else {
        SmartObjects::apply(l, std::make_shared<SmartObjectData>(*original), d->size());
        d->refresh(QRect(QPoint(), d->size()).united(l->bounds()));
    }
}

// Edit Settings on a Blur Gallery smart filter: the picture is shown as it is just before that filter,
// and the Blur Gallery starts on the canvas with the filter's pins. Apply puts the new pins in its
// place; Cancel leaves the smart object as it was before the inspector opened.
void MainWindow::reeditBlurGallery(Layer* l, std::shared_ptr<SmartObjectData> work, int index)
{
    CanvasView* v = currentView();
    if (!v || !l || index < 0 || index >= work->filters.size())
        return;
    Document* d = v->document();
    const QJsonObject start = work->filters.at(index).toObject().value("params").toObject();
    auto before = std::make_shared<SmartObjectData>(*work);
    before->filters = QJsonArray();
    for (int k = 0; k < index; ++k)
        before->filters.append(work->filters.at(k));
    before->filtersEnabled = true;
    m_blurReedit.original = l->smart;
    m_blurReedit.edited = work;
    m_blurReedit.index = index;
    m_blurReedit.layerId = l->id();
    m_blurReedit.view = v;
    SmartObjects::apply(l, before, d->size());
    d->refresh();
    BlurGalleryTool* t = v->blurGalleryTool();
    v->finishTool();
    if (!t->begin(BlurGallery::Kind::Field, start)) {
        SmartObjects::apply(l, std::make_shared<SmartObjectData>(*m_blurReedit.original), d->size());
        d->refresh();
        m_blurReedit = {};
        return;
    }
    v->setTool(ToolId::BlurGallery);
    m_optionsBar->setTool(ToolId::BlurGallery);
    m_optionsBar->refresh();
}

void MainWindow::vanishingPoint()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    Layer* l = d->activeLayer();
    if (!l || l->isGroup || l->isSpecial() || l->smart || l->text || l->shape) {
        QMessageBox::information(this, "Vanishing Point", "Select a pixel layer. Tip: add a new empty layer first to keep "
                                                          "the original untouched (Stamp then copies from the layer itself).");
        return;
    }
    // Work on the whole canvas area of the layer.
    const QRect area = l->bounds().united(QRect(QPoint(), d->size()));
    QImage img(area.size(), QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    {
        QPainter p(&img);
        p.drawImage(l->offset - area.topLeft(), l->image);
    }
    VanishingPointDialog dlg(img, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QImage out = dlg.result();
    if (d->hasSelection()) {
        // Keep changes inside the selection only.
        for (int y = 0; y < out.height(); ++y) {
            QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
            const QRgb* b = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < out.width(); ++x) {
                const int dx = x + area.left(), dy = y + area.top();
                const int m = (dx >= 0 && dy >= 0 && dx < d->size().width() && dy < d->size().height()) ? d->selectionAt(dx, dy) : 0;
                if (m == 255)
                    continue;
                const int im = 255 - m;
                o[x] = qRgba((qRed(o[x]) * m + qRed(b[x]) * im) / 255, (qGreen(o[x]) * m + qGreen(b[x]) * im) / 255,
                             (qBlue(o[x]) * m + qBlue(b[x]) * im) / 255, (qAlpha(o[x]) * m + qAlpha(b[x]) * im) / 255);
            }
        }
    }
    l->image = out;
    l->offset = area.topLeft();
    d->commit("Vanishing Point");
}
