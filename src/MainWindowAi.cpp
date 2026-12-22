// Offline AI commands in the menus: Edit > Remove Selected Area, Image > Upscale, Generative Fill/Expand.
// The AI-only ones are hidden when their models aren't installed (Core-Only installs never see them).
#include "MainWindow.h"

#include "CanvasView.h"
#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"
#include "Preferences.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "ai/AiEdit.h"

#include <QAction>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHash>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>

void MainWindow::updateAiActions()
{
    AiCatalog::reload();
    for (QAction* a : std::as_const(m_aiActions)) {
        const QString task = a->data().toString();
        a->setVisible(!task.isEmpty() && AiClient::hasTask(task));
    }
}

void MainWindow::aiRemoveSelection()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    if (!d->hasSelection()) {
        QMessageBox::information(this, "Remove", "Select what you want to remove first (a loose selection around it works best).");
        return;
    }
    QString why;
    if (!AiEdit::removeArea(d, d->selection(), this, &why) && why != "Cancelled.")
        QMessageBox::information(this, "Remove", why);
}

void MainWindow::aiUpscale()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    // The upscale models on this PC, by style.
    QList<const AiCatalog::Model*> photo, art;
    for (const AiCatalog::Model& m : AiCatalog::models())
        if (m.task == AiCatalog::kUpscale && AiCatalog::modelInstalled(m) && AiCatalog::findPack(m.pack)
            && AiCatalog::findPack(m.pack)->tier <= Preferences::get().aiMaxTier)
            (m.spec.value("style").toString() == "art" ? art : photo) << &m;
    auto best = [](const QList<const AiCatalog::Model*>& list) {
        const AiCatalog::Model* b = nullptr;
        for (const AiCatalog::Model* m : list)
            if (!b || m->quality > b->quality)
                b = m;
        return b;
    };
    QDialog dlg(this);
    dlg.setWindowTitle("Upscale");
    auto* form = new QFormLayout(&dlg);
    auto* scale = new QComboBox(&dlg);
    scale->addItems({"2x", "4x"});
    auto* style = new QComboBox(&dlg);
    if (best(photo))
        style->addItem("Photo (natural texture)", best(photo)->id);
    if (best(art))
        style->addItem("Art, pixels and screenshots (crisp edges)", best(art)->id);
    form->addRow("Scale:", scale);
    form->addRow("Kind of picture:", style);
    auto* size = new QLabel(&dlg);
    auto showSize = [d, scale, size] {
        const int k = scale->currentIndex() == 0 ? 2 : 4;
        size->setText(QString("%1 x %2 px").arg(d->width() * k).arg(d->height() * k));
    };
    connect(scale, &QComboBox::currentIndexChanged, &dlg, showSize);
    showSize();
    form->addRow("New size:", size);
    form->addRow(new QLabel("Pixel layers are upscaled with offline AI; type, shapes and smart objects are\n"
                            "resized as usual. This can take a while on big images.", &dlg));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (style->count() == 0 || dlg.exec() != QDialog::Accepted)
        return;
    const int k = scale->currentIndex() == 0 ? 2 : 4;
    const QString model = style->currentData().toString();
    // AI first (the document isn't touched until every layer is done, so Cancel leaves it as it was).
    QHash<quint64, QImage> done;
    std::function<bool(Layer*)> walk = [&](Layer* l) {
        for (const LayerPtr& c : l->children)
            if (!walk(c.get()))
                return false;
        if (l->isGroup || l->image.isNull() || l->text || l->shape || l->smart || l->fill || l->adjustment || l->cloneOf)
            return true;
        if (l->image.width() < 2 || l->image.height() < 2)
            return true;
        const AiResult r = AiClient::runWithProgress(this, QString("Upscaling \"%1\"").arg(l->name), AiCatalog::kUpscale,
                                                     l->image.convertToFormat(QImage::Format_RGBA8888), QImage(),
                                                     {{"scale", k}}, model);
        if (!r.ok) {
            if (r.error != "Cancelled.")
                QMessageBox::information(this, "Upscale", r.error);
            return false;
        }
        done.insert(l->id(), r.image.convertToFormat(QImage::Format_ARGB32_Premultiplied));
        return true;
    };
    if (!walk(d->root()))
        return;
    ImageOps::resizeImage(d, d->size() * k, true, [&done](Layer* l, const QSize&) { return done.value(l->id()); }, "Upscale");
}

void MainWindow::aiGenerate(bool expand)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    QMessageBox::information(this, expand ? "Generative Expand" : "Generative Fill",
                             "This needs a generative model pack (Tier 2 or 3).");
}
