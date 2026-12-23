// Drawing and comics: Auto Color, Comic Panel and Drawing Guide commands.
#include "MainWindow.h"

#include "CanvasView.h"
#include "Comic.h"
#include "DocArea.h"
#include "Document.h"
#include "DrawGuides.h"
#include "ExportFiles.h"
#include "OptionsBar.h"
#include "TimeLapse.h"
#include "dialogs/TimeLapseDialog.h"
#include "tools/AutoColorTool.h"
#include "tools/ComicPanelTool.h"
#include "tools/DrawGuideTool.h"

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QProgressDialog>
#include <QStatusBar>

void MainWindow::drawCommand(const QString& what)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    if (what.startsWith("autoColor")) {
        if (auto* t = dynamic_cast<AutoColorTool*>(v->currentTool()))
            what == "autoColorClear" ? t->clearStrokes() : what == "autoColorFinish" ? t->finish() : t->update();
    } else if (what == "comicPage") {
        v->finishTool();
        if (!Comic::addPage(d, m_settings.comicLayout, ComicPanelTool::look(m_settings)))
            statusBar()->showMessage("The margin leaves no room for panels. Make it smaller.", 5000);
    } else if (what == "comicBorder") {
        v->finishTool();
        if (Comic::setBorder(d, m_settings.comicBorder))
            d->commit("Panel Borders");
    } else if (what == "guideRemove") {
        if (auto* t = dynamic_cast<DrawGuideTool*>(v->currentTool()))
            t->removeActive();
        m_optionsBar->refresh();
    } else if (what == "guideClear") {
        DrawGuides::Set s = DrawGuides::load(d);
        s.list.clear();
        DrawGuides::save(d, s);
        m_optionsBar->refresh();
    }
}

// ------------------------------------------------------------------ time-lapse

void MainWindow::createTimeLapseUi(QMenu* file)
{
    QMenu* m = file->addMenu("Time-Lapse");
    QAction* record = m->addAction("Record While I Paint");
    record->setCheckable(true);
    record->setToolTip("Keeps a small picture after every step, to make a film of how the painting came to be");
    QAction* save = m->addAction("Save as Video…", this, [this] { saveTimeLapse(); });
    QAction* discard = m->addAction("Delete Recording…", this, [this] {
        CanvasView* v = currentView();
        if (v && QMessageBox::question(this, "Delete Recording", "Delete the time-lapse recording of this document? The picture itself stays as it is.") == QMessageBox::Yes)
            TimeLapse::instance().discard(v->document());
    });
    m_docActions << record << save << discard;
    for (QAction* a : {record, save, discard})
        a->setProperty("pepSelfRecord", true);
    auto* light = new QLabel("<span style='color:#ff5a5a'>●</span> Recording", this);
    light->setToolTip("A time-lapse of this document is being recorded (File > Time-Lapse)");
    light->setContentsMargins(6, 0, 6, 0);
    light->hide();
    statusBar()->addPermanentWidget(light);
    auto sync = [this, record, light] {
        CanvasView* v = currentView();
        const bool on = v && TimeLapse::instance().recording(v->document());
        record->setChecked(on);
        light->setVisible(on);
    };
    connect(record, &QAction::triggered, this, [this, sync](bool on) {
        if (CanvasView* v = currentView()) {
            on ? TimeLapse::instance().start(v->document()) : TimeLapse::instance().stop(v->document());
            if (!on)
                statusBar()->showMessage("Recording stopped. File > Time-Lapse > Save as Video makes the film.", 6000);
        }
        sync();
    });
    connect(m, &QMenu::aboutToShow, this, [this, sync, save, discard] {
        sync();
        CanvasView* v = currentView();
        const bool any = v && !TimeLapse::folder(v->document()).isEmpty();
        save->setEnabled(any);
        discard->setEnabled(any);
    });
    connect(&TimeLapse::instance(), &TimeLapse::changed, this, sync);
    connect(m_tabs, &DocArea::currentChanged, this, sync);
}

void MainWindow::saveTimeLapse()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    TimeLapse::instance().finish();
    const QStringList files = TimeLapse::frames(v->document());
    if (files.size() < 2) {
        QMessageBox::information(this, "Time-Lapse", "There is nothing recorded for this document yet.\n\nTurn on File > Time-Lapse > Record While I Paint and paint a little first.");
        return;
    }
    TimeLapseDialog dlg(files, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QString suffix = dlg.suffix();
    QString path = QFileDialog::getSaveFileName(this, "Save Time-Lapse",
        QDir(ExportFiles::docDir(v->document())).filePath(ExportFiles::docBase(v->document()) + " time-lapse." + suffix), "*." + suffix);
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().compare(suffix, Qt::CaseInsensitive) != 0)
        path += "." + suffix;
    QProgressDialog wait("Making the film…", "Cancel", 0, 100, this);
    wait.setWindowModality(Qt::WindowModal);
    wait.setMinimumDuration(300);
    QString why;
    const bool ok = TimeLapse::save(files, path, dlg.options(), [&](int percent) {
        wait.setValue(percent);
        return !wait.wasCanceled();
    }, &why);
    wait.reset();
    if (ok)
        statusBar()->showMessage("Saved " + QFileInfo(path).fileName(), 6000);
    else if (!why.isEmpty())
        QMessageBox::warning(this, "Time-Lapse", "The film could not be saved.\n\n" + why);
}
