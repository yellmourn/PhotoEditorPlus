// Drawing and motion: keyframes on the canvas, speech balloons, gradient meshes and pose figures.
#include "MainWindow.h"

#include "Balloon.h"
#include "CanvasView.h"
#include "Compositor.h"
#include "Document.h"
#include "ExportFiles.h"
#include "GradientMesh.h"
#include "Layer.h"
#include "OptionsBar.h"
#include "ToolBox.h"
#include "Video.h"
#include "dialogs/PoseDialog.h"
#include "panels/TimelinePanel.h"
#include "tools/AnimateTool.h"
#include "tools/BalloonTool.h"
#include "tools/MeshTool.h"

#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QLabel>
#include <QPlainTextEdit>
#include <QShortcut>
#include <QStatusBar>
#include <QVBoxLayout>

// ------------------------------------------------------------------ keyframes

void MainWindow::startAnimate()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    if (!Video::has(d)) {
        statusBar()->showMessage("Make a video timeline first: open the Timeline panel and choose Create Video Timeline.", 8000);
        return;
    }
    v->finishTool();
    v->setTool(ToolId::Animate);
    m_optionsBar->setTool(ToolId::Animate);
    if (auto* t = static_cast<AnimateTool*>(v->currentTool()))
        t->sync();
    m_optionsBar->refresh();
    statusBar()->showMessage("Move the playhead, then drag the layer, its corners or the round handle: that makes a keyframe there.", 10000);
}

void MainWindow::motionCommand(const QString& what)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    if (what == "done") {
        v->finishTool();
        v->setTool(m_toolBox->currentTool());
        onToolChanged(m_toolBox->currentTool());
        return;
    }
    if (v->tool() != ToolId::Animate)
        return;
    auto* t = static_cast<AnimateTool*>(v->currentTool());
    if (what == "change" || what == "set")
        t->numbersChanged(what == "set");
    else
        t->command(what);
}

// ------------------------------------------------------------------ speech balloons

void MainWindow::balloonCommand(const QString& what)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    Layer* s = Balloon::shapeOf(d->activeLayer());
    if (what != "text") {
        if (v->tool() == ToolId::Balloon)
            static_cast<BalloonTool*>(v->currentTool())->command(what);
        return;
    }
    if (!s) {
        statusBar()->showMessage("Click a speech balloon first, or drag to draw one.", 5000);
        return;
    }
    if (d->refusesEdit(s))
        return;
    QDialog dlg(this);
    dlg.setWindowTitle("Speech Balloon");
    auto* lay = new QVBoxLayout(&dlg);
    lay->addWidget(new QLabel("What does it say?", &dlg));
    auto* edit = new QPlainTextEdit(Balloon::text(s), &dlg);
    edit->setMinimumSize(380, 120);
    edit->selectAll();
    lay->addWidget(edit);
    auto* note = new QLabel("The balloon grows when the words need more room. Font and size: Character panel.", &dlg);
    note->setWordWrap(true);
    lay->addWidget(note);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    lay->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    connect(new QShortcut(QKeySequence("Ctrl+Return"), &dlg), &QShortcut::activated, &dlg, &QDialog::accept);
    edit->setFocus();
    const quint64 id = s->id();
    if (dlg.exec() != QDialog::Accepted)
        return;
    s = d->findLayer(id);
    const QString words = edit->toPlainText();
    if (!s || words == Balloon::text(s))
        return;
    Balloon::setText(d, s, words, BalloonTool::letters(m_settings, d));
    if (!Balloon::fits(d, s))
        Balloon::fitToText(d, s);
    d->commit("Balloon Text");
    v->viewport()->update();
}

// ------------------------------------------------------------------ gradient mesh

void MainWindow::meshCommand(const QString& what)
{
    CanvasView* v = currentView();
    if (v && v->tool() == ToolId::GradientMesh)
        static_cast<MeshTool*>(v->currentTool())->command(what);
}

// ------------------------------------------------------------------ pose figure

void MainWindow::poseFigure(Layer* old)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    v->finishTool();
    // The picture behind it, without the figure that is changed.
    double scale = 1;
    QImage behind;
    if (old) {
        const bool shown = old->visible;
        old->visible = false;
        behind = Compositor::render(*d->root(), d->size());
        old->visible = shown;
    } else {
        behind = d->composite8();
    }
    PoseDialog dlg(PreviewDialog::smaller(behind, 1200, &scale), d->size(),
                   old ? PoseFigure::followed(*old->recipe, QRect(old->offset, old->image.size()), d->size()) : QJsonObject(), this);
    const quint64 id = old ? old->id() : 0;
    if (dlg.exec() != QDialog::Accepted)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const QImage img = dlg.result();
    QApplication::restoreOverrideCursor();
    const QRect r = ExportFiles::visibleRect(img);
    if (r.isEmpty()) {
        statusBar()->showMessage("The figure is outside the picture, so there is nothing to place.", 6000);
        return;
    }
    placeRecipe(id ? d->findLayer(id) : nullptr, img.copy(r), r.topLeft(), PoseFigure::remember(dlg.recipe(), r, d->size()), "Pose Figure", "Pose Figure");
}
