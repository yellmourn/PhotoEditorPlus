// Select > Sky / Focus Area / Select and Mask and Edit > Sky Replacement / Find Distractions.
#include "MainWindow.h"

#include "CanvasView.h"
#include "Cutout.h"
#include "Document.h"
#include "Layer.h"
#include "SkyReplace.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "ai/AiEdit.h"
#include "dialogs/PhotoSelectDialogs.h"
#include "dialogs/SelectAndMaskDialog.h"
#include "dialogs/SelectByTypingDialog.h"
#include "tools/Tool.h"

#include <QApplication>
#include <QMessageBox>
#include <QStatusBar>

void MainWindow::selectAndMask()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    SelectAndMaskDialog dlg(d, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    Document* fresh = Cutout::deliver(d, dlg.mask(), dlg.output(), dlg.decontaminate(), "Select and Mask");
    QApplication::restoreOverrideCursor();
    if (fresh) {
        addDocument(fresh, true);
        fresh->setModified(true);
    }
}

void MainWindow::selectSky()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    QString why;
    const QImage m = AiEdit::skyMask(d->composite8(), this, &why);
    if (m.isNull()) {
        if (why != "Cancelled.")
            QMessageBox::information(this, "Select Sky", why);
        return;
    }
    d->setSelection(m, "Select Sky");
}

void MainWindow::selectByTyping()
{
    CanvasView* v = currentView();
    if (!v || !wantsAiPack(AiCatalog::kFind, "Select by Typing", "Select by Typing"))
        return;
    v->finishTool();
    Document* d = v->document();
    SelectByTypingDialog dlg(d, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const QImage m = dlg.mask();
    QApplication::restoreOverrideCursor();
    if (!m.isNull())
        d->setSelection(ToolUtil::combineSelection(d->selection(), m, dlg.mode()), "Select by Typing");
}

void MainWindow::focusArea()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    QString why;
    AiEdit::Scene scene;
    if (AiClient::hasTask(AiCatalog::kScene) && !AiEdit::sceneThings(d->composite8(), "Focus Area", this, &scene, &why) && why == "Cancelled.")
        return;
    FocusAreaDialog dlg(d, scene, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    if (dlg.wantsRefine()) {
        d->setSelection(dlg.mask(), "Focus Area");
        selectAndMask();
        return;
    }
    if (Document* fresh = Cutout::deliver(d, dlg.mask(), dlg.output(), 0, "Focus Area")) {
        addDocument(fresh, true);
        fresh->setModified(true);
    }
}

void MainWindow::skyReplacement()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    QString why;
    QImage mask;
    if (d->hasSelection()) {
        // A selection says where the sky is.
        mask = d->selection().convertToFormat(QImage::Format_Grayscale8);
    } else {
        mask = AiEdit::skyMask(d->composite8(), this, &why);
        if (mask.isNull()) {
            if (why != "Cancelled.")
                QMessageBox::information(this, "Sky Replacement", why + "\nYou can also select the sky yourself first, then choose this command again.");
            return;
        }
    }
    SkyDialog dlg(d, mask, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const SkyReplace::Settings s = dlg.settings();
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const QImage sky = SkyReplace::skyImage(s.sky, std::min(6000, int(std::max(d->width(), d->height() * 16 / 9) * std::max(1.0, s.scale / 100.0))));
    if (d->hasSelection())
        d->deselect();
    const bool ok = SkyReplace::apply(d, dlg.mask(), sky, s);
    if (ok)
        d->commit("Sky Replacement");
    QApplication::restoreOverrideCursor();
    if (!ok)
        QMessageBox::information(this, "Sky Replacement", "This sky picture couldn't be opened.");
}

void MainWindow::findDistractions()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    QString why;
    AiEdit::Scene scene;
    if (AiClient::hasTask(AiCatalog::kScene) && !AiEdit::sceneThings(d->composite8(), "Find Distractions", this, &scene, &why)) {
        if (why == "Cancelled.")
            return;
        statusBar()->showMessage(why, 6000);
    }
    DistractionsDialog dlg(d, scene, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    why.clear();
    if (!AiEdit::removeAreas(d, dlg.holes(), "Find Distractions", this, &why) && why != "Cancelled.")
        QMessageBox::information(this, "Find Distractions", why);
}
