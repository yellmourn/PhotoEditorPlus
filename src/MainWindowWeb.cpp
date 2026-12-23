// Web and small helper commands: slices, Image Assets, artboard options, Crop and Straighten Photos, Fit Image
// and New Guides From Shape.
#include "MainWindow.h"

#include "Actions.h"
#include "CanvasView.h"
#include "ColorSwatches.h"
#include "Document.h"
#include "ExportFiles.h"
#include "ImageAssets.h"
#include "ImageOps.h"
#include "Layer.h"
#include "LayerTransform.h"
#include "OptionsBar.h"
#include "PhotoSplit.h"
#include "Slices.h"
#include "ToolBox.h"
#include "dialogs/SliceDialogs.h"
#include "tools/ArtboardTool.h"

#include <QApplication>
#include <QCheckBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFormLayout>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QSettings>
#include <QSpinBox>
#include <QStatusBar>
#include <QUrl>
#include <QVBoxLayout>

#include <cmath>

void MainWindow::createGenerateMenu(QMenu* file)
{
    QMenu* gen = file->addMenu("&Generate");
    QAction* on = gen->addAction("Image Assets");
    on->setCheckable(true);
    on->setToolTip("Layers named like files (logo.png, 200% logo@2x.png) are saved as pictures next to the document, again after every change");
    m_docActions << on;
    connect(on, &QAction::triggered, this, [this](bool checked) {
        CanvasView* v = currentView();
        if (!v)
            return;
        Document* d = v->document();
        ImageAssets::setEnabled(d, checked);
        if (!checked) {
            statusBar()->showMessage("Image assets are off for this document. The pictures made so far stay.", 5000);
            return;
        }
        int names = 0;
        ImageOps::forEachLayer(d->root(), [&](Layer* l) { names += l != d->root() && !ImageAssets::parse(l->name).empty(); });
        if (names)
            statusBar()->showMessage("Image assets go to " + QDir::toNativeSeparators(ImageAssets::folderFor(d)), 8000);
        else
            QMessageBox::information(this, "Image Assets",
                                     "Image Assets is on for this document. Give a layer or group a file name to have it saved as a "
                                     "picture, and again after every change:\n\n"
                                     "logo.png\nphoto.jpg80%\n200% logo@2x.png + logo.png\n64x64 icons/app.png\nbadge.svg\n\n"
                                     "The pictures go to:\n" + QDir::toNativeSeparators(ImageAssets::folderFor(d)));
    });
    m_docActions << gen->addAction("Update Image Assets Now", this, [this] {
        if (CanvasView* v = currentView()) {
            v->finishTool();
            const int n = ImageAssets::Watcher::of(v->document())->runNow();
            statusBar()->showMessage(n ? QString("%1 picture%2 written.").arg(n).arg(n == 1 ? "" : "s") : QString("The pictures are up to date."), 5000);
        }
    });
    m_docActions << gen->addAction("Open Assets Folder", this, [this] {
        if (CanvasView* v = currentView()) {
            const QString dir = ImageAssets::folderFor(v->document());
            if (QDir(dir).exists())
                QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
            else
                statusBar()->showMessage("There are no image assets yet. Turn on File › Generate › Image Assets and name a layer like \"logo.png\".", 6000);
        }
    });
    connect(gen, &QMenu::aboutToShow, this, [this, on] { on->setChecked(currentView() && ImageAssets::enabled(currentView()->document())); });
}

void MainWindow::createSliceActions(QMenu* view)
{
    QAction* lock = view->addAction("Lock Slices");
    lock->setCheckable(true);
    connect(lock, &QAction::toggled, this, [](bool on) { CanvasView::viewOptions().lockSlices = on; });
    m_docActions << view->addAction("Clear Slices", this, [this] { webCommand("clearSlices"); });
}

void MainWindow::webCommand(const QString& what)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    if (what == "artboardAdd" || what == "artboardSize" || what == "artboardColor") {
        v->finishTool();
        const QSize size(std::max(1, m_settings.artboardW), std::max(1, m_settings.artboardH));
        Layer* a = ArtboardTool::active(d);
        if (what == "artboardAdd") {
            QRect from;
            ImageOps::forEachLayer(d->root(), [&](Layer* l) {
                if (l->isArtboard())
                    from |= l->artboard;
            });
            if (a)
                from = a->artboard;
            const QRect at = from.isEmpty() ? QRect(QPoint(0, 0), size) : ArtboardTool::beside(d, from, {1, 0}, size);
            ArtboardTool::add(d, at, ArtboardTool::color(m_settings.artboardColor), m_toolBox->swatches()->background());
        } else if (!a) {
            statusBar()->showMessage("The size is used for the next artboard. Click an artboard to change it instead.", 4000);
        } else if (what == "artboardSize") {
            ArtboardTool::resize(d, a, QRect(a->artboard.topLeft(), size), m_toolBox->swatches()->background());
        } else {
            a->artboardColor = ArtboardTool::color(m_settings.artboardColor);
            d->commit("Artboard Color");
        }
        return;
    }

    SliceList l = Slices::list(d);
    if (what == "clearSlices") {
        if (!l.items.empty()) {
            v->setSelectedSlices({});
            Slices::set(d, {}, "Clear Slices");
        }
    } else if (what == "slicesFromGuides") {
        if (d->guides().empty()) {
            statusBar()->showMessage("There are no guides. Drag some out of the rulers first (Ctrl+R).", 5000);
            return;
        }
        if (!l.items.empty() && QMessageBox::question(this, "Slices From Guides", "Replace the slices you have made?") != QMessageBox::Yes)
            return;
        v->setSelectedSlices({});
        Slices::set(d, Slices::fromGuides(d), "Slices From Guides");
    } else if (what == "layerSlice") {
        int n = 0;
        QVector<int> sel;
        for (Layer* layer : d->selectedTopLayers()) {
            if (layer->contentBounds().isEmpty())
                continue;
            Slice s;
            s.id = l.nextId();
            s.layer = layer->id();
            s.rect = layer->contentBounds();
            l.items.push_back(s);
            sel << s.id;
            ++n;
        }
        if (!n) {
            statusBar()->showMessage("Select a layer with something on it first.", 4000);
            return;
        }
        v->setSelectedSlices(sel);
        Slices::set(d, l, "New Layer Based Slice");
    } else if (what == "promoteSlice") {
        QVector<int> sel = SliceDialogs::promote(v, &l);
        for (int id : sel) {
            Slice& s = l.items[size_t(l.indexOf(id))];
            s.rect = Slices::rect(d, s);
            s.layer = 0;
        }
        if (sel.isEmpty()) {
            statusBar()->showMessage("Click a slice with the Slice Select tool first.", 4000);
            return;
        }
        v->setSelectedSlices(sel);
        Slices::set(d, l, "Promote Slice");
    } else if (what == "divideSlice" || what == "sliceOptions") {
        if (v->selectedSlices().isEmpty())
            statusBar()->showMessage("Click a slice with the Slice Select tool first.", 4000);
        else if (what == "divideSlice")
            SliceDialogs::divide(v);
        else
            SliceDialogs::options(v, v->selectedSlices().first());
    } else if (what == "deleteSlice") {
        const QVector<int> sel = v->selectedSlices();
        const size_t before = l.items.size();
        l.items.erase(std::remove_if(l.items.begin(), l.items.end(), [&](const Slice& s) { return sel.contains(s.id); }), l.items.end());
        if (l.items.size() != before) {
            v->setSelectedSlices({});
            Slices::set(d, l, "Delete Slice");
        }
    } else if (what == "sliceFront" || what == "sliceBack") {
        const QVector<int> sel = v->selectedSlices();
        std::stable_partition(l.items.begin(), l.items.end(), [&](const Slice& s) { return sel.contains(s.id) != (what == "sliceFront"); });
        Slices::set(d, l, what == "sliceFront" ? "Bring Slice to Front" : "Send Slice to Back");
    } else if (what == "autoSlices") {
        CanvasView::viewOptions().autoSlices = !CanvasView::viewOptions().autoSlices;
        v->viewport()->update();
    } else if (what == "exportSlices") {
        exportSlices();
    }
}

void MainWindow::exportSlices()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    Slices::WebOptions o;
    o.base = ExportFiles::safeName(ExportFiles::docBase(d)).replace(' ', '-');
    o.folder = QDir(ExportFiles::docDir(d)).filePath(o.base + "-web");
    o.title = ExportFiles::docBase(d);
    for (int id : v->selectedSlices())
        o.selected << id;
    bool open = false;
    if (!SliceDialogs::exportOptions(this, d, !o.selected.isEmpty(), &o, &open))
        return;
    if (o.which == 2) { // chosen automatic slices count too
        SliceList l = Slices::list(d);
        const size_t before = l.items.size();
        o.selected = SliceDialogs::promote(v, &l);
        if (l.items.size() != before) {
            v->setSelectedSlices(o.selected);
            Slices::set(d, l, "Promote Slice");
        }
    }
    const QDir dir(o.folder);
    const QString page = dir.filePath(o.base + ".html");
    if (o.html && QFile::exists(page) &&
        QMessageBox::question(this, "Export Slices", "Replace the page that is already in this folder?\n" + QDir::toNativeSeparators(page)) != QMessageBox::Yes)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString why;
    const double dpi = d->dpi();
    const QStringList files = Slices::exportWeb(d, d->composite8(), o,
                                                [dpi](const QImage& img, const QString& path, int quality, QString* w) {
                                                    return ExportFiles::writeImage(img, path, quality, dpi, w);
                                                }, &why);
    QApplication::restoreOverrideCursor();
    if (!why.isEmpty()) {
        QMessageBox::warning(this, "Export Slices", "Not everything could be saved.\n" + why);
        return;
    }
    statusBar()->showMessage(QString("%1 files saved in %2").arg(files.size()).arg(QDir::toNativeSeparators(o.folder)), 8000);
    if (open)
        QDesktopServices::openUrl(QUrl::fromLocalFile(page));
}

// ------------------------------------------------------------------ small helpers

void MainWindow::cropAndStraighten()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    QImage scan = d->composite8();
    // With a selection only the photos inside it.
    QPoint shift;
    if (d->hasSelection()) {
        const QRect r = d->selectionBounds();
        shift = r.topLeft();
        scan = scan.copy(r);
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const std::vector<QPolygonF> photos = PhotoSplit::find(scan);
    std::vector<QImage> cut;
    for (const QPolygonF& q : photos)
        cut.push_back(PhotoSplit::cut(scan, q));
    QApplication::restoreOverrideCursor();
    if (cut.empty()) {
        QMessageBox::information(this, "Crop and Straighten Photos",
                                 "No separate photos were found. This works best when the photos lie on a plain background with a gap between them.");
        return;
    }
    const QString base = ExportFiles::docBase(d);
    const double dpi = d->dpi();
    int n = 0;
    for (const QImage& img : cut) {
        auto* doc = new Document(img, this);
        doc->setUntitledName(QString("%1 photo %2").arg(base).arg(++n));
        doc->setDpi(dpi);
        doc->resetHistory("Crop and Straighten");
        doc->setModified(true);
        addDocument(doc, true);
    }
    statusBar()->showMessage(QString("%1 photo%2 opened, each in its own tab. The scan itself is unchanged.").arg(n).arg(n == 1 ? "" : "s"), 6000);
}

void MainWindow::fitImage()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    QSettings st;
    int w = st.value("fitImage/w", 1920).toInt(), h = st.value("fitImage/h", 1080).toInt();
    bool enlarge = st.value("fitImage/enlarge", false).toBool();
    QJsonObject played;
    if (ActionManager::get().takePlayback(&played)) {
        w = played["w"].toInt(w);
        h = played["h"].toInt(h);
        enlarge = played["enlarge"].toBool();
    } else {
        QDialog dlg(this);
        dlg.setWindowTitle("Fit Image");
        auto* ws = new QSpinBox(&dlg);
        auto* hs = new QSpinBox(&dlg);
        for (QSpinBox* b : {ws, hs}) {
            b->setRange(1, 30000);
            b->setSuffix(" px");
        }
        ws->setValue(w);
        hs->setValue(h);
        auto* bigger = new QCheckBox("Also enlarge smaller images", &dlg);
        bigger->setChecked(enlarge);
        auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        auto* form = new QFormLayout;
        form->addRow("Fit inside, width:", ws);
        form->addRow("Height:", hs);
        form->addRow("", bigger);
        auto* lay = new QVBoxLayout(&dlg);
        lay->addLayout(form);
        lay->addWidget(new QLabel("The image keeps its shape and becomes as large as fits.", &dlg));
        lay->addWidget(box);
        if (dlg.exec() != QDialog::Accepted)
            return;
        w = ws->value();
        h = hs->value();
        enlarge = bigger->isChecked();
        st.setValue("fitImage/w", w);
        st.setValue("fitImage/h", h);
        st.setValue("fitImage/enlarge", enlarge);
    }
    ActionManager::get().setPendingParams({{"w", w}, {"h", h}, {"enlarge", enlarge}});
    const double k = std::min(double(w) / d->width(), double(h) / d->height());
    if (std::fabs(k - 1) < 1e-9 || (k > 1 && !enlarge)) {
        statusBar()->showMessage("The image already fits.", 4000);
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    ImageOps::resizeImage(d, QSize(std::max(1, int(std::lround(d->width() * k))), std::max(1, int(std::lround(d->height() * k)))), true, {}, "Fit Image");
    QApplication::restoreOverrideCursor();
}

void MainWindow::guidesFromShape()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    std::vector<Guide> guides = d->guides();
    const size_t before = guides.size();
    auto add = [&](bool vertical, double pos) {
        for (const Guide& g : guides)
            if (g.vertical == vertical && std::fabs(g.pos - pos) < 0.01)
                return;
        guides.push_back({vertical, pos});
    };
    std::vector<Layer*> layers = d->selectedTopLayers();
    if (layers.empty() && d->activeLayer())
        layers.push_back(d->activeLayer());
    bool any = false;
    for (Layer* l : layers) {
        QRect r = l->isBackground ? QRect(QPoint(0, 0), d->size()) : LayerTransform::contentRect(l);
        if (!l->isGroup && !l->isSpecial() && !l->image.isNull() && !l->isBackground) // the drawn part, not the layer's whole box
            r = ExportFiles::visibleRect(l->image.convertToFormat(QImage::Format_ARGB32_Premultiplied)).translated(l->offset);
        if (r.isEmpty())
            continue;
        any = true;
        add(true, r.left());
        add(true, r.left() + r.width());
        add(false, r.top());
        add(false, r.top() + r.height());
    }
    if (!any) {
        statusBar()->showMessage("Select a layer with something on it first.", 4000);
        return;
    }
    if (guides.size() == before) {
        statusBar()->showMessage("The guides are already there.", 4000);
        return;
    }
    CanvasView::viewOptions().guides = CanvasView::viewOptions().extras = true;
    d->setGuides(guides);
}
