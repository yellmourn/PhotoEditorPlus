// Everyday commands: Revert, Fade, Duplicate Image, Scale Effects, locks, and finding layers.
#include "MainWindow.h"

#include "Actions.h"
#include "CanvasView.h"
#include "DocArea.h"
#include "Document.h"
#include "Fade.h"
#include "Layer.h"
#include "LayerStyle.h"
#include "panels/LayersPanel.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QSlider>
#include <QSpinBox>
#include <QStatusBar>
#include <QTimer>
#include <QVBoxLayout>

#include <memory>

void MainWindow::revertDocument()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    if (d->isUntitled() || !QFileInfo::exists(d->filePath())) {
        statusBar()->showMessage("There is no saved file to go back to yet.", 5000);
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString error;
    std::unique_ptr<Document> fresh(Document::load(d->filePath(), &error));
    QApplication::restoreOverrideCursor();
    if (!fresh) {
        QMessageBox::warning(this, "Revert", "Could not read the saved file, so nothing was changed.\n\n" + error);
        return;
    }
    d->replaceWith(fresh.get(), "Revert");
    statusBar()->showMessage("Back to the file as it was last saved. Undo brings your changes back.", 5000);
}

void MainWindow::duplicateImage()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    QString base = d->displayName();
    if (const QString suffix = QFileInfo(base).suffix(); !d->isUntitled() && !suffix.isEmpty())
        base.chop(suffix.size() + 1);
    QString name = base + " copy";
    bool merged = false;
    QJsonObject rec;
    if (ActionManager::get().takePlayback(&rec)) {
        merged = rec.value("merged").toBool();
    } else {
        QDialog dlg(this);
        dlg.setWindowTitle("Duplicate Image");
        auto* lay = new QVBoxLayout(&dlg);
        auto* form = new QFormLayout;
        auto* edit = new QLineEdit(name, &dlg);
        edit->setMinimumWidth(260);
        form->addRow("As:", edit);
        lay->addLayout(form);
        auto* flat = new QCheckBox("Duplicate merged layers only", &dlg);
        flat->setToolTip("The copy gets one layer with the picture as it looks now");
        flat->setEnabled(d->layerCount() > 1);
        lay->addWidget(flat);
        auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        lay->addWidget(box);
        if (dlg.exec() != QDialog::Accepted)
            return;
        if (!edit->text().trimmed().isEmpty())
            name = edit->text().trimmed();
        merged = flat->isChecked();
        ActionManager::get().setPendingParams({{"merged", merged}});
    }
    Document* copy = Document::fromState(d->currentState(), name, nullptr);
    copy->meta() = d->meta();
    copy->setGuides(d->guides());
    if (merged)
        copy->flatten();
    addDocument(copy, true);
    copy->setModified(true);
}

void MainWindow::fadeLastStep()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    QString why;
    const Fade::State s = Fade::find(d, &why);
    if (!s.ok) {
        statusBar()->showMessage(why, 6000);
        return;
    }
    QJsonObject rec;
    if (ActionManager::get().takePlayback(&rec)) {
        Fade::show(d, s, rec.value("opacity").toDouble(100) / 100.0, rec.value("mode").toInt(int(BlendMode::Normal)));
        d->commit("Fade " + s.step);
        return;
    }
    QDialog dlg(this);
    dlg.setWindowTitle("Fade " + s.step);
    auto* lay = new QVBoxLayout(&dlg);
    auto* form = new QFormLayout;
    auto* row = new QHBoxLayout;
    auto* slider = new QSlider(Qt::Horizontal, &dlg);
    slider->setRange(0, 100);
    slider->setValue(100);
    slider->setMinimumWidth(180);
    auto* spin = new QSpinBox(&dlg);
    spin->setRange(0, 100);
    spin->setValue(100);
    spin->setSuffix("%");
    row->addWidget(slider, 1);
    row->addWidget(spin);
    form->addRow("Opacity:", row);
    auto* mode = new QComboBox(&dlg);
    for (const auto& m : blendModes())
        if (m.mode != BlendMode::PassThrough && m.mode != BlendMode::Dissolve)
            mode->addItem(m.name, int(m.mode));
    form->addRow("Mode:", mode);
    lay->addLayout(form);
    auto* preview = new QCheckBox("Preview", &dlg);
    preview->setChecked(true);
    lay->addWidget(preview);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    lay->addWidget(box);
    QTimer timer; // big pictures: redraw once the slider rests for a moment
    timer.setSingleShot(true);
    timer.setInterval(30);
    connect(&timer, &QTimer::timeout, &dlg, [&] {
        const bool on = preview->isChecked();
        Fade::show(d, s, on ? slider->value() / 100.0 : 1.0, on ? mode->currentData().toInt() : int(BlendMode::Normal));
    });
    connect(slider, &QSlider::valueChanged, &dlg, [&](int x) {
        spin->setValue(x);
        timer.start();
    });
    connect(spin, &QSpinBox::valueChanged, slider, &QSlider::setValue);
    connect(mode, &QComboBox::currentIndexChanged, &dlg, [&] { timer.start(); });
    connect(preview, &QCheckBox::toggled, &dlg, [&] { timer.start(); });
    const bool modified = d->isModified();
    const bool ok = dlg.exec() == QDialog::Accepted;
    timer.stop();
    if (!ok) {
        d->revertToCurrentState();
        d->setModified(modified);
        return;
    }
    const int bm = mode->currentData().toInt();
    if (slider->value() == 100 && bm == int(BlendMode::Normal)) {
        d->revertToCurrentState(); // nothing to fade
        d->setModified(modified);
        return;
    }
    Fade::show(d, s, slider->value() / 100.0, bm);
    ActionManager::get().setPendingParams({{"opacity", slider->value()}, {"mode", bm}});
    d->commit("Fade " + s.step);
}

void MainWindow::scaleEffects()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    std::vector<std::pair<quint64, std::shared_ptr<const LayerStyle>>> styles;
    for (Layer* l : d->selectedLayers())
        if (l->style && !l->style->activeNames().isEmpty() && !l->isLocked(Layer::LockAll))
            styles.push_back({l->id(), l->style});
    if (styles.empty()) {
        statusBar()->showMessage("Select an unlocked layer that has a layer style to scale its effects.", 5000);
        return;
    }
    auto apply = [&](double percent) {
        for (const auto& [id, style] : styles)
            if (Layer* l = d->findLayer(id))
                l->style = std::make_shared<LayerStyle>(style->scaled(percent / 100.0));
        d->refresh();
    };
    QJsonObject rec;
    double percent = 100;
    if (ActionManager::get().takePlayback(&rec)) {
        percent = rec.value("scale").toDouble(100);
        apply(percent);
    } else {
        QDialog dlg(this);
        dlg.setWindowTitle("Scale Layer Effects");
        auto* lay = new QVBoxLayout(&dlg);
        auto* form = new QFormLayout;
        auto* spin = new QDoubleSpinBox(&dlg);
        spin->setRange(1, 1000);
        spin->setDecimals(0);
        spin->setSuffix("%");
        spin->setValue(100);
        form->addRow("Scale:", spin);
        lay->addLayout(form);
        auto* note = new QLabel("Sizes and distances of shadows, glows, strokes and bevels change. Colors stay.", &dlg);
        note->setStyleSheet("color: #9a9a9a;");
        lay->addWidget(note);
        auto* preview = new QCheckBox("Preview", &dlg);
        preview->setChecked(true);
        lay->addWidget(preview);
        auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        lay->addWidget(box);
        auto update = [&] { apply(preview->isChecked() ? spin->value() : 100); };
        connect(spin, &QDoubleSpinBox::valueChanged, &dlg, update);
        connect(preview, &QCheckBox::toggled, &dlg, update);
        const bool modified = d->isModified();
        const bool ok = dlg.exec() == QDialog::Accepted;
        percent = spin->value();
        if (!ok || percent == 100) {
            d->revertToCurrentState();
            d->setModified(modified);
            return;
        }
        apply(percent);
        ActionManager::get().setPendingParams({{"scale", percent}});
    }
    d->commit("Scale Effects");
}

void MainWindow::toggleLayerLocks()
{
    CanvasView* v = currentView();
    if (!v || !v->document()->activeLayer())
        return;
    v->finishTool();
    Document* d = v->document();
    // Any lock on: everything is unlocked; otherwise everything is locked.
    bool any = false;
    for (const Layer* l : d->selectedLayers())
        any = any || (l->isBackground ? l->locks & Layer::LockAll : l->locks) != 0;
    if (any)
        d->setSelectedLocks(Layer::LockTransparency | Layer::LockPixels | Layer::LockPosition | Layer::LockAll, false);
    else
        d->setSelectedLocks(Layer::LockAll, true);
}

void MainWindow::toggleLayerVisibility()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    bool shown = false;
    for (const Layer* l : v->document()->selectedLayers())
        shown = shown || l->visible;
    v->document()->setSelectedVisible(!shown);
}

void MainWindow::selectAllLayers()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    std::vector<Layer*> all;
    for (const auto& c : d->root()->children)
        if (!c->isBackground)
            all.push_back(c.get());
    if (all.empty())
        return;
    if (!d->activeLayer() || d->activeLayer()->isBackground || d->activeLayer()->parent != d->root())
        d->setActiveLayer(all.back());
    d->setSelectedLayers(all);
}

void MainWindow::findLayers(bool isolate)
{
    if (!currentView())
        return;
    showPanel(m_layersDock);
    isolate ? m_layers->toggleIsolate() : m_layers->findLayers();
}
