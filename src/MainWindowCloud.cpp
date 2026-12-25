// Cloud storage in the main window: File > Open from Cloud, Save to Cloud, and what happens around uploads.
#include "MainWindow.h"

#include "Actions.h"
#include "CanvasView.h"
#include "DocArea.h"
#include "Document.h"
#include "ExportFiles.h"
#include "ExtraFormats.h"
#include "FileFormats.h"
#include "Video.h"
#include "cloud/CloudSync.h"
#include "dialogs/CloudDialog.h"
#include "formats/LayeredFiles.h"

#include <QApplication>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QImageReader>
#include <QLabel>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QStatusBar>
#include <QTimer>

namespace {
constexpr int kKeepCopiesDays = 30;

QStringList openableSuffixes()
{
    QStringList l{"psd", "psb", "xcf"};
    for (const QByteArray& f : QImageReader::supportedImageFormats())
        l << QString::fromLatin1(f);
    l << LayeredFiles::suffixes() << ExtraFormats::readableSuffixes() << ExtraFormats::rawSuffixes();
    if (VideoIO::supported())
        l << VideoIO::readableSuffixes();
    return l;
}

QString serviceName(const QString& path)
{
    CloudService* s = CloudService::byId(CloudSync::instance()->link(path).service);
    return s ? s->title() : QString("the cloud");
}
} // namespace

void MainWindow::setupCloud()
{
    m_cloudStatus = new QLabel(this);
    m_cloudStatus->setContentsMargins(6, 0, 6, 0);
    m_cloudStatus->hide();
    statusBar()->addPermanentWidget(m_cloudStatus);

    CloudSync* sync = CloudSync::instance();
    sync->setInUse([window = QPointer<MainWindow>(this)](const QString& path) {
        if (!window) // closed; uploads can still be finishing
            return false;
        DocArea* tabs = window->m_tabs;
        for (int i = 0; i < tabs->count(); ++i)
            if (static_cast<CanvasView*>(tabs->widget(i))->document()->filePath() == path)
                return true;
        return false;
    });
    // At rest the label only shows when something still has to go up.
    auto rest = [this, sync] {
        const int n = int(sync->pending().size());
        m_cloudStatus->setVisible(n > 0);
        m_cloudStatus->setText(n == 1 ? QString("1 file waiting to upload") : QString("%1 files waiting to upload").arg(n));
        m_cloudStatus->setToolTip("Saved on this PC. PhotoEditorPlus keeps trying to send it, also after a restart.");
    };
    connect(sync, &CloudSync::progress, this, [this, sync](const QString& path, int percent) {
        m_cloudStatus->setText(QString("Uploading %1 to %2: %3%").arg(sync->link(path).name, serviceName(path)).arg(percent));
        m_cloudStatus->show();
    });
    connect(sync, &CloudSync::sent, this, [this, sync, rest](const QString& path) {
        m_cloudTold.removeAll(path);
        rest();
        statusBar()->showMessage(QString("Uploaded %1 to %2").arg(sync->link(path).name, serviceName(path)), 4000);
    });
    connect(sync, &CloudSync::failed, this, [this, sync, rest](const QString& path, const QString& error) {
        rest();
        if (m_cloudTold.contains(path) || m_unattended > 0)
            return;
        m_cloudTold << path;
        auto* box = new QMessageBox(QMessageBox::Warning, "Upload",
            QString("\"%1\" is saved on this PC, but it couldn't be uploaded to %2 yet.\n\n%3\n\nPhotoEditorPlus keeps trying, "
                    "also after a restart.").arg(sync->link(path).name, serviceName(path), error), QMessageBox::Ok, this);
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->open();
    });
    connect(sync, &CloudSync::conflict, this, [this, rest](const QString& path, bool deleted) {
        rest();
        QTimer::singleShot(0, this, [this, path, deleted] { cloudConflict(path, deleted); });
    });
    QTimer::singleShot(3000, this, [sync] {
        sync->cleanUp(kKeepCopiesDays);
        sync->sendPending(); // left over from last time
    });
}

void MainWindow::cloudConflict(const QString& path, bool deletedThere)
{
    if (QApplication::activeModalWidget()) { // wait until the open window is done with
        QTimer::singleShot(1000, this, [this, path, deletedThere] { cloudConflict(path, deletedThere); });
        return;
    }
    CloudSync* sync = CloudSync::instance();
    const QString name = sync->link(path).name, where = serviceName(path);
    QMessageBox box(QMessageBox::Question, "Upload",
                    deletedThere ? QString("\"%1\" was deleted from %2 in the meantime. Your version is saved on this PC.").arg(name, where)
                                 : QString("\"%1\" was changed on %2 after you opened it here, on another device or by someone else.\n\n"
                                           "Your version is saved on this PC. What should happen on %2?").arg(name, where),
                    QMessageBox::NoButton, this);
    QPushButton* both = deletedThere ? nullptr : box.addButton("Keep Both", QMessageBox::AcceptRole);
    QPushButton* over = box.addButton(deletedThere ? "Upload Again" : "Replace It", deletedThere ? QMessageBox::AcceptRole : QMessageBox::DestructiveRole);
    QPushButton* later = box.addButton("Decide Later", QMessageBox::RejectRole);
    box.setDefaultButton(both ? both : over);
    box.setEscapeButton(later);
    box.exec();
    sync->resolve(path, box.clickedButton() == over ? CloudSync::Choice::Overwrite
                        : both && box.clickedButton() == both ? CloudSync::Choice::KeepBoth : CloudSync::Choice::Later);
}

void MainWindow::openFromCloud()
{
    CloudDialog dlg(CloudDialog::Open, openableSuffixes(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    if (!dlg.localFolder().isEmpty()) {
        QSettings().setValue("lastDir", dlg.localFolder());
        openDialog();
        return;
    }
    m_cloudFresh = true;
    openFiles(dlg.opened());
    m_cloudFresh = false;
}

bool MainWindow::saveToCloud(CanvasView* view)
{
    if (!view)
        return false;
    view->finishTool();
    Document* doc = view->document();
    CloudSync* sync = CloudSync::instance();
    CloudDialog dlg(CloudDialog::Save, openableSuffixes(), this);
    const QString suffix = QFileInfo(doc->filePath()).suffix().toLower();
    const bool flat = !FileFormats::keepsLayers(suffix);
    dlg.setSaveName(ExportFiles::docBase(doc), !doc->isUntitled() && FileFormats::canWrite(suffix) && (!flat || doc->layerCount() <= 1) && (!doc->hasPages() || doc->isPsd())
                                                   ? FileFormats::bySuffix(suffix)->ext
                                               : doc->layerCount() > 1 || doc->hasPages() ? QString("psd") : QString("png"));
    if (sync->isLinked(doc->filePath())) {
        const CloudSync::Link l = sync->link(doc->filePath());
        dlg.goTo(CloudService::byId(l.service), l.trail);
    }
    if (dlg.exec() != QDialog::Accepted)
        return false;
    if (!dlg.localFolder().isEmpty())
        return saveDocumentAs(view, false, dlg.localFolder());
    const QString path = sync->newPath(dlg.target().name);
    if (!writeDocumentAs(view, path, false)) {
        QFile::remove(path);
        QDir().rmdir(QFileInfo(path).absolutePath());
        return false;
    }
    sync->added(path, dlg.service(), dlg.target(), dlg.trail());
    m_tabs->setTabToolTip(m_tabs->indexOf(view), sync->label(path));
    rebuildRecentMenus();
    return true;
}

// Before a cloud file's copy on this PC is opened again (Open Recent): is there a newer version?
void MainWindow::freshenCloudCopy(const QString& path)
{
    CloudSync* sync = CloudSync::instance();
    if (m_cloudFresh || !sync->isLinked(path))
        return;
    QProgressDialog wait(QString("Looking for a newer version on %1…").arg(serviceName(path)), "Use the Copy on This PC", 0, 0, this);
    wait.setWindowTitle("Open");
    wait.setWindowModality(Qt::ApplicationModal);
    wait.setMinimumDuration(600);
    wait.setValue(0);
    auto job = std::make_shared<CloudJob>();
    auto loop = std::make_shared<QEventLoop>();
    auto finished = std::make_shared<bool>(false);
    connect(&wait, &QProgressDialog::canceled, loop.get(), [job, loop] {
        job->cancel();
        loop->quit();
    });
    sync->refresh(path, job, [this, loop, finished](const QString& note) {
        *finished = true;
        if (!note.isEmpty())
            statusBar()->showMessage(note, 8000);
        loop->quit();
    });
    if (!*finished)
        loop->exec();
}

void MainWindow::finishUploads()
{
    CloudSync* sync = CloudSync::instance();
    if (!sync->busy())
        return;
    QProgressDialog wait("Finishing the upload…", "Close Now", 0, 100, this);
    wait.setWindowTitle("PhotoEditorPlus");
    wait.setWindowModality(Qt::ApplicationModal);
    wait.setMinimumDuration(0);
    wait.setAutoClose(false);
    wait.setAutoReset(false);
    wait.setValue(0);
    wait.show();
    connect(sync, &CloudSync::progress, &wait, [&wait, sync](const QString& path, int percent) {
        wait.setLabelText(QString("Uploading %1 to %2…\n\n\"Close Now\" sends it the next time PhotoEditorPlus starts.")
                              .arg(sync->link(path).name, serviceName(path)));
        wait.setValue(percent);
    });
    QEventLoop loop;
    connect(sync, &CloudSync::idle, &loop, &QEventLoop::quit);
    connect(&wait, &QProgressDialog::canceled, &loop, &QEventLoop::quit);
    if (sync->busy())
        loop.exec();
}
