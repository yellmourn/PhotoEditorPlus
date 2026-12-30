// Photo workflow: Auto-Align / Auto-Blend Layers, Photomerge, Merge to HDR, Load Files into Stack, Stack Modes.
#include "MainWindow.h"
#include "dialogs/CameraRawDialog.h"
#include "RawDecode.h"
#include "HighBit.h"
#include "ExtraFormats.h"
#include "CameraRawPresets.h"
#include "CameraRawPrep.h"
#include "CameraRaw.h"

#include "CanvasView.h"
#include "Document.h"
#include "ContentAware.h"
#include "Layer.h"
#include "PhotoMerge.h"

#include <memory>
#include <QFile>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QProgressDialog>
#include <QRadioButton>
#include <QSettings>
#include <QStatusBar>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace {

// A layer's pixels on a document-sized canvas.
QImage layerOnCanvas(const Layer* l, const QSize& size)
{
    QImage img(size, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.drawImage(l->offset, l->image);
    return img;
}

QImage flatImage(const QString& path, QString* error)
{
    std::unique_ptr<Document> d(Document::load(path, error, nullptr));
    if (!d)
        return {};
    return d->image().convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

QStringList pickImages(QWidget* parent, const QString& title)
{
    QSettings st;
    const QStringList files = QFileDialog::getOpenFileNames(parent, title, st.value("lastDir").toString(),
        "Images (*.psd *.psb *.png *.jpg *.jpeg *.tif *.tiff *.bmp *.webp *.tga *.dds *.heic *.avif "
        "*.cr2 *.cr3 *.nef *.arw *.dng *.orf *.rw2 *.raf *.pef);;All files (*)");
    if (!files.isEmpty())
        st.setValue("lastDir", QFileInfo(files.first()).absolutePath());
    return files;
}

// Rotates and shifts a layer's pixels (about the canvas centre for rotations).
void applyAlignment(Layer* l, const PhotoMerge::Alignment& a, const QSize& canvas)
{
    if (std::fabs(a.angle) < 1e-3) {
        l->offset += QPoint(int(std::lround(a.shift.x())), int(std::lround(a.shift.y())));
        return;
    }
    QImage out(canvas, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.translate(a.shift);
    p.translate(canvas.width() / 2.0, canvas.height() / 2.0);
    p.rotate(a.angle);
    p.translate(-canvas.width() / 2.0, -canvas.height() / 2.0);
    p.drawImage(l->offset, l->image);
    p.end();
    l->image = out;
    l->offset = QPoint();
}

// Merges the blended layers into a new top layer and fills its empty (transparent) corners to match.
void addFilledMerge(Document* d, const std::vector<Layer*>& layers, const std::vector<QImage>& imgs, const std::vector<QImage>& masks)
{
    QImage merged(d->size(), QImage::Format_ARGB32_Premultiplied);
    merged.fill(Qt::transparent);
    {
        QPainter p(&merged);
        for (size_t i = 0; i < layers.size(); ++i) {
            QImage masked = imgs[i];
            if (i < masks.size()) {
                QPainter mp(&masked);
                mp.setCompositionMode(QPainter::CompositionMode_DestinationIn);
                QImage alpha = masks[i].convertToFormat(QImage::Format_Alpha8);
                // Grayscale -> alpha: Qt keeps the grey value as alpha when converting.
                mp.drawImage(0, 0, alpha);
                mp.end();
            }
            p.drawImage(0, 0, masked);
        }
    }
    QImage hole(d->size(), QImage::Format_Grayscale8);
    for (int y = 0; y < hole.height(); ++y) {
        uchar* h = hole.scanLine(y);
        const QRgb* m = reinterpret_cast<const QRgb*>(merged.constScanLine(y));
        for (int x = 0; x < hole.width(); ++x)
            h[x] = qAlpha(m[x]) < 250 ? 255 : 0;
    }
    ContentAware::FillOptions o;
    o.wholeLayer = true;
    const QImage filled = ContentAware::fill(merged, hole, QImage(), o);
    if (filled.isNull())
        return;
    auto l = Layer::createPixelLayer("Blended (filled)", filled, QPoint());
    Layer* top = layers.back();
    top->parent->addChild(l, top->indexInParent() + 1);
    d->setActiveLayer(l.get());
}

} // namespace

void MainWindow::autoAlignLayers()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    std::vector<Layer*> layers;
    for (Layer* l : d->selectedLayers())
        if (!l->isGroup && !l->isSpecial() && !l->image.isNull() && !l->isBackground)
            layers.push_back(l);
    if (layers.size() < 2) {
        QMessageBox::information(this, "Auto-Align Layers", "Select two or more layers in the Layers panel (Ctrl+click), "
                                                            "and make sure none of them is the locked Background.");
        return;
    }
    QDialog dlg(this);
    dlg.setWindowTitle("Auto-Align Layers");
    auto* auto_ = new QRadioButton("Auto (shift and small rotation)", &dlg);
    auto* repo = new QRadioButton("Reposition (shift only)", &dlg);
    auto_->setChecked(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addWidget(new QLabel("Projection:", &dlg));
    lay->addWidget(auto_);
    lay->addWidget(repo);
    lay->addWidget(new QLabel("<small>The bottom selected layer stays put; the others move to line up with it.</small>", &dlg));
    lay->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    // Bottom-most selected layer is the reference.
    std::sort(layers.begin(), layers.end(), [](Layer* a, Layer* b) { return a->indexInParent() < b->indexInParent(); });
    const QImage ref = layerOnCanvas(layers.front(), d->size());
    for (size_t i = 1; i < layers.size(); ++i) {
        const PhotoMerge::Alignment a = PhotoMerge::alignStack(ref, layerOnCanvas(layers[i], d->size()), auto_->isChecked());
        applyAlignment(layers[i], a, d->size());
    }
    QApplication::restoreOverrideCursor();
    d->commit("Auto-Align Layers");
}

void MainWindow::autoBlendLayers()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    std::vector<Layer*> layers;
    for (Layer* l : d->selectedLayers())
        if (!l->isGroup && !l->isSpecial() && !l->image.isNull())
            layers.push_back(l);
    if (layers.size() < 2) {
        QMessageBox::information(this, "Auto-Blend Layers", "Select two or more pixel layers in the Layers panel first.");
        return;
    }
    QDialog dlg(this);
    dlg.setWindowTitle("Auto-Blend Layers");
    auto* pano = new QRadioButton("Panorama", &dlg);
    auto* stackImages = new QRadioButton("Stack Images (keep the sharpest parts: focus stacking)", &dlg);
    pano->setChecked(true);
    auto* tones = new QCheckBox("Seamless Tones and Colors", &dlg);
    tones->setChecked(true);
    auto* fill = new QCheckBox("Content-Aware Fill Transparent Areas", &dlg);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addWidget(new QLabel("Blend Method:", &dlg));
    lay->addWidget(pano);
    lay->addWidget(stackImages);
    lay->addWidget(tones);
    lay->addWidget(fill);
    lay->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    std::sort(layers.begin(), layers.end(), [](Layer* a, Layer* b) { return a->indexInParent() < b->indexInParent(); });
    std::vector<QImage> imgs;
    for (Layer* l : layers)
        imgs.push_back(layerOnCanvas(l, d->size()));
    if (tones->isChecked() && pano->isChecked()) {
        PhotoMerge::matchExposure(imgs);
        for (size_t i = 0; i < layers.size(); ++i) {
            layers[i]->image = imgs[i];
            layers[i]->offset = QPoint();
        }
    }
    const std::vector<QImage> masks = pano->isChecked() ? PhotoMerge::panoramaMasks(imgs) : PhotoMerge::focusMasks(imgs);
    for (size_t i = 0; i < layers.size(); ++i) {
        layers[i]->mask = LayerMask();
        layers[i]->mask.image = masks[i];
    }
    if (fill->isChecked())
        addFilledMerge(d, layers, imgs, masks);
    QApplication::restoreOverrideCursor();
    d->commit("Auto-Blend Layers");
}

void MainWindow::photomerge()
{
    const QStringList files = pickImages(this, "Photomerge: choose the photos of the panorama");
    if (files.size() < 2)
        return;
    QDialog dlg(this);
    dlg.setWindowTitle("Photomerge");
    auto* blend = new QCheckBox("Blend Images Together", &dlg);
    blend->setChecked(true);
    auto* tones = new QCheckBox("Seamless Tones and Colors", &dlg);
    tones->setChecked(true);
    auto* fill = new QCheckBox("Content-Aware Fill Transparent Areas", &dlg);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addWidget(new QLabel(QString("%1 photos. Layout: Reposition (photos are moved to overlap).").arg(files.size()), &dlg));
    lay->addWidget(blend);
    lay->addWidget(tones);
    lay->addWidget(fill);
    lay->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QProgressDialog progress("Merging photos…", "Cancel", 0, files.size() * 2, this);
    progress.setWindowModality(Qt::WindowModal);
    std::vector<QImage> imgs;
    for (const QString& f : files) {
        QString why;
        const QImage img = flatImage(f, &why);
        if (img.isNull()) {
            QMessageBox::warning(this, "Photomerge", QString("Could not open %1.\n\n%2").arg(QFileInfo(f).fileName(), why));
            return;
        }
        imgs.push_back(img);
        progress.setValue(progress.value() + 1);
        if (progress.wasCanceled())
            return;
    }
    // Place each photo next to the one it overlaps best (chain from the first).
    std::vector<QPoint> pos(imgs.size());
    std::vector<bool> placed(imgs.size(), false);
    placed[0] = true;
    struct Fit {
        QPoint at;
        double difference = 1e18;
    };
    std::vector<Fit> fits(imgs.size()); // the best place so far of each photo that waits
    progress.setMaximum(int(imgs.size() + imgs.size() * (imgs.size() - 1) / 2));
    for (size_t last = 0;;) {
        for (size_t i = 0; i < imgs.size(); ++i) {
            if (placed[i])
                continue;
            QPoint off;
            double difference = 0;
            if (PhotoMerge::findOverlap(imgs[last], imgs[i], &off, &difference) && difference < fits[i].difference)
                fits[i] = {pos[last] + off, difference};
            progress.setValue(progress.value() + 1);
            if (progress.wasCanceled())
                return;
        }
        const auto best = std::min_element(fits.begin(), fits.end(), [](const Fit& a, const Fit& b) { return a.difference < b.difference; });
        if (best->difference > 1e17)
            break;
        last = size_t(best - fits.begin());
        pos[last] = best->at;
        placed[last] = true;
        *best = Fit();
    }
    // Photos without a match go to the right of the others.
    QRect bounds;
    for (size_t i = 0; i < imgs.size(); ++i)
        if (placed[i])
            bounds |= QRect(pos[i], imgs[i].size());
    for (size_t i = 0; i < imgs.size(); ++i)
        if (!placed[i]) {
            pos[i] = QPoint(bounds.right() + 1, bounds.top());
            bounds |= QRect(pos[i], imgs[i].size());
        }
    auto* doc = new Document(bounds.size(), this);
    doc->root()->children.clear();
    std::vector<QImage> canvasImgs;
    std::vector<Layer*> layers;
    for (size_t i = 0; i < imgs.size(); ++i) {
        QImage c(bounds.size(), QImage::Format_ARGB32_Premultiplied);
        c.fill(Qt::transparent);
        QPainter p(&c);
        p.drawImage(pos[i] - bounds.topLeft(), imgs[i]);
        p.end();
        canvasImgs.push_back(c);
    }
    if (tones->isChecked())
        PhotoMerge::matchExposure(canvasImgs);
    const std::vector<QImage> masks = blend->isChecked() ? PhotoMerge::panoramaMasks(canvasImgs) : std::vector<QImage>();
    for (size_t i = 0; i < canvasImgs.size(); ++i) {
        auto l = Layer::createPixelLayer(QFileInfo(files[int(i)]).fileName(), canvasImgs[i], QPoint());
        if (!masks.empty()) {
            l->mask.image = masks[i];
        }
        doc->root()->addChild(l);
        layers.push_back(l.get());
    }
    doc->setActiveLayer(layers.back());
    doc->setUntitledName(QString("Untitled_Panorama%1").arg(++m_untitledCounter));
    addDocument(doc, true);
    if (fill->isChecked()) {
        QApplication::setOverrideCursor(Qt::WaitCursor);
        addFilledMerge(doc, layers, canvasImgs, masks);
        QApplication::restoreOverrideCursor();
    }
    doc->commit("Photomerge");
}

void MainWindow::mergeToHdr()
{
    const QStringList files = pickImages(this, "Merge to HDR: choose the bracketed photos (different exposures)");
    if (files.size() < 2)
        return;
    QDialog dlg(this);
    dlg.setWindowTitle("Merge to HDR");
    auto* align = new QCheckBox("Attempt to Automatically Align Source Images", &dlg);
    align->setChecked(true);
    auto* keepLayers = new QCheckBox("Also keep the source photos as hidden layers", &dlg);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addWidget(new QLabel("Combines the best-exposed parts of each photo into one picture with detail in both\n"
                              "the shadows and the highlights (exposure fusion), then opens it as a new document.", &dlg));
    lay->addWidget(align);
    lay->addWidget(keepLayers);
    lay->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    std::vector<QImage> imgs;
    for (const QString& f : files) {
        QString why;
        QImage img = flatImage(f, &why);
        if (img.isNull()) {
            QApplication::restoreOverrideCursor();
            QMessageBox::warning(this, "Merge to HDR", QString("Could not open %1.\n\n%2").arg(QFileInfo(f).fileName(), why));
            return;
        }
        if (!imgs.empty() && img.size() != imgs[0].size())
            img = img.scaled(imgs[0].size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        imgs.push_back(img);
    }
    if (align->isChecked()) {
        // Everything lines up with the photo of medium brightness: it has the most in common with the others.
        std::vector<std::pair<int, size_t>> light;
        for (size_t i = 0; i < imgs.size(); ++i)
            light.push_back({qGray(imgs[i].scaled(1, 1, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).pixel(0, 0)), i});
        std::sort(light.begin(), light.end());
        const size_t middle = light[light.size() / 2].second;
        const QImage steady = imgs[middle];
        for (size_t i = 0; i < imgs.size(); ++i) {
            if (i == middle)
                continue;
            const PhotoMerge::Alignment a = PhotoMerge::alignStack(steady, imgs[i], true, true);
            Layer tmp;
            tmp.image = imgs[i];
            applyAlignment(&tmp, a, imgs[0].size());
            QImage c(imgs[0].size(), QImage::Format_ARGB32_Premultiplied);
            c.fill(Qt::transparent);
            QPainter p(&c);
            p.drawImage(tmp.offset, tmp.image);
            p.end();
            // Fill uncovered edges from the reference so the merge doesn't darken them.
            QPainter q(&c);
            q.setCompositionMode(QPainter::CompositionMode_DestinationOver);
            q.drawImage(0, 0, steady);
            imgs[i] = c;
        }
    }
    const QImage fused = PhotoMerge::fuseExposures(imgs);
    QApplication::restoreOverrideCursor();
    auto* doc = new Document(fused, this);
    if (keepLayers->isChecked()) {
        for (size_t i = 0; i < imgs.size(); ++i) {
            auto l = Layer::createPixelLayer(QFileInfo(files[int(i)]).fileName(), imgs[i], QPoint());
            l->visible = false;
            doc->root()->addChild(l);
        }
    }
    doc->setUntitledName(QString("HDR-%1").arg(++m_untitledCounter));
    addDocument(doc, true);
}

void MainWindow::loadFilesIntoStack(bool focusStack)
{
    const QStringList files = pickImages(this, focusStack ? "Focus stack: choose the photos (same scene, different focus)"
                                                          : "Load Files into Stack");
    if (files.isEmpty())
        return;
    bool align = focusStack;
    if (!focusStack)
        align = QMessageBox::question(this, "Load Layers", "Attempt to automatically align the source images?",
                                      QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    std::vector<QImage> imgs;
    QSize size;
    for (const QString& f : files) {
        QString why;
        const QImage img = flatImage(f, &why);
        if (img.isNull())
            continue;
        imgs.push_back(img);
        size = size.expandedTo(img.size());
    }
    if (imgs.empty()) {
        QApplication::restoreOverrideCursor();
        return;
    }
    auto* doc = new Document(size, this);
    doc->root()->children.clear();
    std::vector<Layer*> layers;
    for (size_t i = 0; i < imgs.size(); ++i) {
        auto l = Layer::createPixelLayer(QFileInfo(files[int(i)]).fileName(), imgs[i],
                                         QPoint((size.width() - imgs[i].width()) / 2, (size.height() - imgs[i].height()) / 2));
        doc->root()->addChild(l);
        layers.push_back(l.get());
    }
    if (align && layers.size() > 1) {
        const QImage ref = layerOnCanvas(layers.front(), size);
        for (size_t i = 1; i < layers.size(); ++i)
            applyAlignment(layers[i], PhotoMerge::alignStack(ref, layerOnCanvas(layers[i], size), true), size);
    }
    if (focusStack && layers.size() > 1) {
        std::vector<QImage> canvas;
        for (Layer* l : layers)
            canvas.push_back(layerOnCanvas(l, size));
        const auto masks = PhotoMerge::focusMasks(canvas);
        for (size_t i = 0; i < layers.size(); ++i) {
            layers[i]->image = canvas[i];
            layers[i]->offset = QPoint();
            layers[i]->mask.image = masks[i];
        }
    }
    QApplication::restoreOverrideCursor();
    doc->setActiveLayer(layers.back());
    doc->setUntitledName(QString("Untitled-%1").arg(++m_untitledCounter));
    addDocument(doc, true);
    doc->commit(focusStack ? "Focus Stack" : "Load Layers");
}

void MainWindow::stackMode(int mode)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    std::vector<Layer*> layers;
    for (Layer* l : d->selectedLayers())
        if (!l->isGroup && !l->isSpecial() && !l->image.isNull())
            layers.push_back(l);
    if (layers.size() < 2) {
        QMessageBox::information(this, "Stack Mode", "Select two or more layers of the same scene first (Ctrl+click in the Layers panel). "
                                                     "Median removes people or things that move between shots; Mean smooths out noise.");
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    std::sort(layers.begin(), layers.end(), [](Layer* a, Layer* b) { return a->indexInParent() < b->indexInParent(); });
    std::vector<QImage> imgs;
    for (Layer* l : layers)
        imgs.push_back(layerOnCanvas(l, d->size()));
    const QImage out = PhotoMerge::stack(imgs, PhotoMerge::StackMode(mode));
    QApplication::restoreOverrideCursor();
    static const char* names[] = {"Mean", "Median", "Minimum", "Maximum", "Range", "Summation", "Variance",
                                  "Standard Deviation", "Midrange", "Entropy", "Skewness", "Kurtosis"};
    auto l = Layer::createPixelLayer(QString("Stack (%1)").arg(names[mode]), out, QPoint());
    Layer* top = layers.back();
    top->parent->addChild(l, top->indexInParent() + 1);
    for (Layer* s : layers)
        s->visible = false;
    d->setActiveLayer(l.get());
    d->commit(QString("Stack Mode: %1").arg(names[mode]));
}

void MainWindow::openInCameraRaw(const QStringList& paths)
{
    if (paths.isEmpty())
        return;
    const auto load = [this](const QString& path, QString* info, QString* why) {
        std::unique_ptr<Document> d(Document::load(path, why, this));
        if (!d)
            return QImage();
        if (ExtraFormats::isRaw(QFileInfo(path).suffix())) {
            QFile f(path);
            if (f.open(QIODevice::ReadOnly))
                if (const QString cam = RawDecode::cameraName(f.readAll()); !cam.isEmpty())
                    *info = QFileInfo(path).fileName() + "  (" + cam + ")";
        }
        // The same pixels the opened document will have, so that work done in the window can be used again.
        const Layer* l = d->activeLayer();
        if (l && l->image.size() == d->size())
            return HighBit::has(*l) ? HighBit::merged16(*l) : l->image;
        return d->composite8();
    };
    std::unique_ptr<CameraRawDialog> cr(CameraRawDialog::forFiles(paths, load, this));
    if (!cr || cr->exec() != QDialog::Accepted) {
        CameraRaw::clearPrepCache();
        return;
    }
    const QList<CameraRawDialog::Photo> open = cr->chosen();
    for (const CameraRawDialog::Photo& p : cr->photos())
        if (p.seen)
            CameraRawPresets::remember(p.path, p.params);
    cr.reset();
    for (const CameraRawDialog::Photo& p : open) {
        CameraRawPresets::remember(p.path, p.params);
        openFile(p.path, &p.params);
    }
}
