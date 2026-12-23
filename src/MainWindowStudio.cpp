// Night sky stacking and 360-degree photos (dialogs in dialogs/SkyDialogs).
#include "MainWindow.h"

#include "CanvasView.h"
#include "Channels.h"
#include "DocArea.h"
#include "Document.h"
#include "HighBit.h"
#include "Layer.h"
#include "PhotoInfo.h"
#include "PsdKeep.h"
#include "dialogs/SkyDialogs.h"

#include <QApplication>
#include <QMessageBox>
#include <QStatusBar>

void MainWindow::stackNightSky(const QStringList& files)
{
    StarStackDialog dlg(this);
    dlg.addPhotos(files);
    if (dlg.exec() != QDialog::Accepted || dlg.sky().isNull())
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    auto* doc = new Document(HighBit::to8Image(dlg.sky()), this);
    HighBit::convert(doc, 16);
    Layer* sky = doc->root()->children.front().get();
    HighBit::setHi(sky, dlg.sky(), 16);
    if (!dlg.ground().isNull()) {
        auto ground = Layer::createPixelLayer("Landscape", HighBit::to8Image(dlg.ground()));
        HighBit::setHi(ground.get(), dlg.ground(), 16);
        ground->mask.image = dlg.groundMask();
        doc->root()->addChild(ground);
    }
    doc->setUntitledName(QString(dlg.trails() ? "Star Trails-%1" : "Night Sky-%1").arg(++m_untitledCounter));
    addDocument(doc, true);
    QApplication::restoreOverrideCursor();
}

// ------------------------------------------------------------------ 360-degree photos

void MainWindow::panorama360()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    // Called from a view that is being retouched: put it back first, then carry on looking around.
    if (const auto it = m_panoViews.constFind(d); it != m_panoViews.constEnd() && it->parent) {
        Document* parent = it->parent;
        if (d->isModified())
            putViewBack(d);
        for (int i = 0; i < m_tabs->count(); ++i)
            if (static_cast<CanvasView*>(m_tabs->widget(i))->document() == d) {
                closeTab(i);
                break;
            }
        for (int i = 0; i < m_tabs->count(); ++i)
            if (static_cast<CanvasView*>(m_tabs->widget(i))->document() == parent)
                m_tabs->setCurrentIndex(i);
        v = currentView();
        d = v ? v->document() : nullptr;
        if (d != parent)
            return;
    }
    if (!Panorama360::looksLikeOne(d->size()) &&
        QMessageBox::question(this, "360° Photo", "A full 360° photo is exactly twice as wide as it is high. This one isn't, so it will look stretched.\n\nLook around in it anyway?") != QMessageBox::Yes)
        return;
    const std::vector<PsdKeep::Resource> info = d->root()->psdKeep ? d->root()->psdKeep->resources : std::vector<PsdKeep::Resource>();
    const bool was = PhotoInfo::is360(info);
    Panorama360::View start;
    if (const QVariantList l = d->property("pepPanoView").toList(); l.size() == 3) {
        start.yaw = l[0].toDouble();
        start.pitch = l[1].toDouble();
        start.fov = l[2].toDouble();
    }
    const QImage picture = d->composite8();
    PanoramaDialog dlg(picture, start, was || Panorama360::looksLikeOne(d->size()), this);
    const bool ok = dlg.exec() == QDialog::Accepted;
    const Panorama360::View view = dlg.view();
    d->setProperty("pepPanoView", QVariantList{view.yaw, view.pitch, view.fov});
    if (!ok)
        return;
    if (dlg.marked() != was) {
        auto keep = d->root()->psdKeep ? std::make_shared<PsdKeep>(*d->root()->psdKeep) : std::make_shared<PsdKeep>();
        if (!d->root()->psdKeep)
            keep->docSize = d->size();
        keep->resources = PhotoInfo::with360(info, d->size(), dlg.marked());
        d->root()->psdKeep = keep;
        d->commit("360° Photo");
    }
    if (dlg.wish() == PanoramaDialog::Nothing)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    if (dlg.wish() == PanoramaDialog::Planet) {
        const int size = std::clamp(d->size().height(), 256, 6000);
        auto* doc = new Document(Panorama360::littlePlanet(picture, size, 1.0, view.yaw, dlg.tunnel()), this);
        doc->setUntitledName(QString(dlg.tunnel() ? "Tunnel-%1" : "Little Planet-%1").arg(++m_untitledCounter));
        addDocument(doc, true);
    } else {
        const QImage flat = Panorama360::look(picture, view, Panorama360::fullSize(d->size(), view, dlg.aspect()));
        auto* doc = new Document(flat, this);
        const bool retouch = dlg.wish() == PanoramaDialog::Retouch;
        doc->setUntitledName(retouch ? "View of " + d->displayName() : QString("360° View-%1").arg(++m_untitledCounter));
        addDocument(doc, true);
        if (retouch) {
            m_panoViews.insert(doc, {d, view, doc->composite8()});
            connect(doc, &QObject::destroyed, this, [this, doc] { m_panoViews.remove(doc); });
            doc->setModified(false);
        }
    }
    QApplication::restoreOverrideCursor();
    if (dlg.wish() == PanoramaDialog::Retouch)
        statusBar()->showMessage("Retouch this view, then press Save (Ctrl+S): the changes go into the 360° photo. View > 360° Photo looks somewhere else.", 15000);
}

// Save in a flat view of a 360-degree photo: what changed becomes a layer of the photo.
bool MainWindow::putViewBack(Document* flat)
{
    const auto it = m_panoViews.find(flat);
    if (it == m_panoViews.end())
        return false;
    if (!it->parent) { // the photo was closed: an ordinary picture from now on
        m_panoViews.erase(it);
        return false;
    }
    Document* d = it->parent;
    if (flat->size() != it->before.size()) {
        QMessageBox::information(this, "360° Photo", "The size of this view was changed, so it no longer fits into the 360° photo.\n\n"
                                                     "It can be saved as a picture of its own.");
        m_panoViews.erase(it);
        return false;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const QImage now = flat->composite8();
    QPoint at;
    const QImage patch = Panorama360::putBack(it->before, now, it->view, d->size(), &at);
    if (!patch.isNull()) {
        // Later changes are measured from here; they go on a layer above this one.
        it->before = now;
        auto l = Layer::createPixelLayer("360° Retouch", patch, at);
        d->root()->addChild(l);
        d->setActiveLayer(l.get());
        d->refresh(QRect(at, patch.size()));
        d->commit("360° Retouch");
    }
    flat->setModified(false);
    QApplication::restoreOverrideCursor();
    statusBar()->showMessage(patch.isNull() ? "Nothing was changed in this view." : "The changes are in the 360° photo now, on a new layer.", 8000);
    return true;
}
