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
#include "Theme.h"
#include "HomePage.h"
#include "Updates.h"
#include "dialogs/UpdateDialog.h"
#include "Pages.h"
#include "dialogs/PdfDialog.h"
#include "ai/AiCatalog.h"
#include "dialogs/PhotoBrowser.h"
#include "dialogs/SkyDialogs.h"

#include <QApplication>
#include <QDir>
#include <QMenu>
#include <QMessageBox>
#include <QFileInfo>
#include <QProgressDialog>
#include <QPushButton>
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

// ------------------------------------------------------------------ photo browser

void MainWindow::browsePhotos(const QString& folder)
{
    auto* b = static_cast<PhotoBrowser*>(m_browser.data());
    if (!b) {
        // Not owned by this window: an owned one would always stay in front of the editor.
        b = new PhotoBrowser;
        b->setWindowIcon(windowIcon());
        m_browser = b;
        Theme::darkTitleBar(b);
        // The editor comes to the front with what was opened; the browser stays open behind it.
        auto front = [this] {
            raise();
            activateWindow();
        };
        connect(b, &PhotoBrowser::openRequested, this, [this, front](const QStringList& paths) {
            if (paths.size() > 12 && QMessageBox::question(m_browser, "Open", QString("Open %1 photos at once?").arg(paths.size())) != QMessageBox::Yes)
                return;
            front();
            openFiles(paths);
        });
        connect(b, &PhotoBrowser::cameraRawRequested, this, [this, front](const QStringList& paths) {
            front();
            openInCameraRaw(paths);
        });
        connect(b, &PhotoBrowser::sortRequested, this, [this](const QStringList& paths) { sortShoot(paths); });
        connect(b, &PhotoBrowser::groupRequested, this, [this, front](const QStringList& paths) {
            front();
            groupPhoto(paths);
        });
        connect(b, &PhotoBrowser::contentPackRequested, this, [this, front] {
            front();
            wantsAiPack(AiCatalog::kSearch, "Search by Content", "Photo search");
        });
        connect(b, &PhotoBrowser::stackRequested, this, [this, front](const QStringList& paths) {
            front();
            stackNightSky(paths);
        });
    }
    if (!folder.isEmpty())
        b->showFolder(folder);
    b->show();
    if (b->isMinimized())
        b->showNormal();
    b->raise();
    b->activateWindow();
}

// ------------------------------------------------------------------ PDF files

bool MainWindow::openPdf(const QString& path)
{
    QString why;
    const std::shared_ptr<Pdf> pdf = PdfDialog::load(path, this, &why);
    if (!pdf) {
        if (!why.isEmpty())
            QMessageBox::warning(this, "Open", QString("Could not open \"%1\".\n\n%2").arg(QFileInfo(path).fileName(), why));
        return false;
    }
    PdfDialog dlg(pdf, QFileInfo(path).fileName(), this);
    if (dlg.exec() != QDialog::Accepted)
        return true;
    addRecentFile(path);
    const QList<int> pages = dlg.pages();
    const QString base = QFileInfo(path).completeBaseName();
    const QColor paper = dlg.transparent() ? QColor(Qt::transparent) : QColor(Qt::white);
    QProgressDialog wait("Drawing the pages…", "Cancel", 0, int(pages.size()), this);
    wait.setWindowModality(Qt::WindowModal);
    // Documents of their own: saving one must never replace the PDF, which has more in it than a picture.
    auto finish = [&](Document* doc, const QString& name) {
        doc->setDpi(dlg.dpi());
        doc->setUntitledName(name);
        addDocument(doc, true);
        currentView()->fitOnScreen();
    };
    std::vector<LayerPtr> layers;
    std::vector<std::unique_ptr<Document>> own; // the pages of one document
    const bool together = dlg.asPages() && pages.size() > 1;
    QSize size;
    for (int i = 0; i < pages.size() && !wait.wasCanceled(); ++i) {
        wait.setValue(i);
        const QImage img = pdf->render(pages[i], dlg.dpi(), paper);
        if (img.isNull()) {
            QMessageBox::warning(this, "Open", QString("Page %1 is too large at this resolution. Choose a lower one.").arg(pages[i] + 1));
            break;
        }
        const QString page = QString("Page %1").arg(pages[i] + 1);
        if (dlg.asLayers() || dlg.transparent())
            layers.push_back(Layer::createPixelLayer(page, img));
        size = size.expandedTo(img.size());
        if (dlg.asLayers())
            continue;
        const QString name = pdf->pages() > 1 ? base + ", " + page : base;
        auto doc = dlg.transparent() ? std::make_unique<Document>(img.size()) : std::make_unique<Document>(img);
        if (dlg.transparent()) {
            doc->root()->children.clear();
            doc->root()->addChild(layers.back());
            doc->setActiveLayer(layers.back().get());
        }
        if (together) {
            doc->setDpi(dlg.dpi());
            own.push_back(std::move(doc));
            continue;
        }
        doc->setParent(this);
        finish(doc.release(), name);
    }
    wait.reset();
    if (!own.empty()) {
        // The first page opens as a document, the others join it.
        std::vector<Document*> rest;
        for (size_t i = 1; i < own.size(); ++i)
            rest.push_back(own[i].get());
        Document* doc = own.front().release();
        doc->setParent(this);
        doc->setDpi(dlg.dpi());
        Pages::insert(doc, 1, rest, "Open");
        doc->showPage(Pages::idAt(doc, 0));
        doc->resetHistory("Open");
        finish(doc, base);
        showPanel(libraryDock("Pages"));
    }
    if (dlg.asLayers() && !layers.empty()) {
        auto* doc = new Document(size, this);
        doc->root()->children.clear();
        // The first page on top, as in a stack of paper.
        for (auto it = layers.rbegin(); it != layers.rend(); ++it)
            doc->root()->addChild(*it);
        doc->setActiveLayer(layers.front().get());
        finish(doc, base);
    }
    return true;
}

// ------------------------------------------------------------------ new versions

void MainWindow::createUpdateUi(QMenu* help)
{
    help->addAction("Check for Updates…", this, [this] { checkForUpdates(); })->setProperty("pepSelfRecord", true);
    auto* button = new QPushButton(this);
    button->setCursor(Qt::PointingHandCursor);
    button->setFlat(true);
    button->setStyleSheet("QPushButton { color: #6cb0ff; border: none; padding: 0 8px; } QPushButton:hover { color: white; }");
    button->hide();
    statusBar()->addPermanentWidget(button);
    connect(button, &QPushButton::clicked, this, [this] { checkForUpdates(); });
    connect(&Updates::get(), &Updates::changed, this, [this, button] {
        const Updates& u = Updates::get();
        const QString v = u.release().version;
        const QString text = u.state() == Updates::Available     ? "New version " + v
                             : u.state() == Updates::Downloading ? QString("Downloading %1: %2 %").arg(v).arg(int(u.progress() * 100))
                             : u.state() == Updates::Ready       ? "Install version " + v
                                                                 : QString();
        button->setText(text);
        button->setVisible(!text.isEmpty());
        m_home->setUpdate(text);
    });
}

void MainWindow::checkForUpdates()
{
    Updates& u = Updates::get();
    if (u.state() != Updates::Available && u.state() != Updates::Downloading && u.state() != Updates::Ready)
        u.check();
    UpdateDialog dlg(this);
    bool install = false;
    connect(&dlg, &UpdateDialog::installRequested, &dlg, [&] {
        install = true;
        dlg.accept();
    });
    dlg.exec();
    if (!install || !close()) // (asks about unsaved pictures; Cancel there keeps everything open)
        return;
    if (!Updates::get().startInstaller())
        QMessageBox::warning(nullptr, "Updates", "The installer could not be started. You can start it yourself:\n\n" + QDir::toNativeSeparators(Updates::get().installer()));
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
