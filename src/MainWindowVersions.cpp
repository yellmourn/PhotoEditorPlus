// File > Version History: keeping a copy at every save, and going back to one.

#include "MainWindow.h"

#include "CanvasView.h"
#include "DocArea.h"
#include "Document.h"
#include "Versions.h"
#include "dialogs/VersionsDialog.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>

#include <memory>

bool MainWindow::keepEarlierVersion(const QString& path)
{
    if (Versions::instance()->beforeSave(path) || m_unattended > 0)
        return true;
    QApplication::setOverrideCursor(Qt::ArrowCursor); // (a save shows the waiting one)
    QMessageBox box(QMessageBox::Warning, "Save",
                    QString("The earlier version of \"%1\" could not be kept, probably because the disk with your user folder is full.\n\n"
                            "If you save now, File > Version History can't bring back what is in the file at the moment.")
                        .arg(QFileInfo(path).fileName()),
                    QMessageBox::Cancel, this);
    QPushButton* anyway = box.addButton("Save Anyway", QMessageBox::AcceptRole);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    QApplication::restoreOverrideCursor();
    return box.clickedButton() == anyway;
}

bool MainWindow::saveFile(Document* doc, const QString& path, int quality, QString* error)
{
    // Contents of smart objects are edited in throw-away files.
    const bool keep = !m_smartLinks.contains(QFileInfo(path).absoluteFilePath());
    if (keep && !keepEarlierVersion(path)) {
        if (error)
            error->clear();
        return false;
    }
    if (!doc->save(path, quality, error))
        return false;
    if (keep)
        Versions::instance()->afterSave(doc, path);
    return true;
}

void MainWindow::versionHistory(const QString& path)
{
    CanvasView* view = currentView();
    QString file = path;
    if (file.isEmpty() && view && !view->document()->isUntitled())
        file = view->document()->filePath();
    auto openAs = [this](const QString& f) -> CanvasView* {
        for (int i = 0; i < m_tabs->count(); ++i) {
            auto* v = static_cast<CanvasView*>(m_tabs->widget(i));
            if (v && !v->document()->isUntitled() && QFileInfo(v->document()->filePath()) == QFileInfo(f))
                return v;
        }
        return nullptr;
    };
    if (view)
        view->finishTool();
    CanvasView* shown = file.isEmpty() ? nullptr : openAs(file);
    VersionsDialog dlg(file, shown ? shown->document()->image() : QImage(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const Versions::Version v = dlg.version();
    file = dlg.path();
    const QString when = QLocale().toString(v.when, QLocale::ShortFormat);

    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString error;
    std::unique_ptr<Document> old(Document::load(v.file, &error));
    QApplication::restoreOverrideCursor();
    if (!old) {
        QMessageBox::warning(this, "Version History", "This version could not be opened, so nothing was changed.\n\n" + error);
        return;
    }
    if (dlg.choice() == VersionsDialog::OpenCopy) {
        old->setFilePath(QString());
        old->setUntitledName(QFileInfo(file).completeBaseName() + " (" + QLocale().toString(v.when, "MMM d, h.mm AP") + ")");
        old->setModified(false);
        showHome(false);
        addDocument(old.release(), true);
        return;
    }
    CanvasView* target = openAs(file);
    if (!target) {
        if (!QFileInfo::exists(file)) { // deleted or moved away: the version takes its place
            QDir().mkpath(QFileInfo(file).path());
            if (!QFile::copy(v.file, file)) {
                QMessageBox::warning(this, "Version History", "The file could not be put back in its folder:\n\n" + QDir::toNativeSeparators(file));
                return;
            }
        }
        openFile(file);
        target = openAs(file);
        if (!target)
            return;
    }
    m_tabs->setCurrentWidget(target);
    showHome(false);
    target->document()->replaceWith(old.get(), "Version of " + when);
    target->document()->setModified(true); // the file on disk is still the newer one: closing must ask
    statusBar()->showMessage("Back to the version of " + when + ". Save to keep it, or Undo to return.", 8000);
}
