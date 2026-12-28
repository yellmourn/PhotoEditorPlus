// Offline AI commands (the AI menu): Upscale, Generative Fill/Expand. And Edit > Retouch > Remove Selected Area.
// The AI-only ones are hidden when their models aren't installed (Core-Only installs never see them).
#include "MainWindow.h"
#include "LensBlur.h"
#include "ai/AiEdit.h"

#include "CanvasView.h"
#include "Filters.h"
#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"
#include "Preferences.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "dialogs/AiModelBox.h"
#include "ai/AiEdit.h"

#include <QAction>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHash>
#include <QJsonObject>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSettings>
#include <QSpinBox>

void MainWindow::updateAiActions()
{
    AiCatalog::reload();
    for (QAction* a : std::as_const(m_aiActions)) {
        const QString task = a->data().toString();
        a->setVisible(task == "runtime" ? AiCatalog::runtimeInstalled() : !task.isEmpty() && AiClient::hasTask(task));
    }
    m_aiMenu->menuAction()->setVisible(AiCatalog::runtimeInstalled());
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

// Relight's depth map: made once per picture (the document and its look when asked), kept by Filters.
bool MainWindow::ensureDepthMap(Document* d)
{
    if (!d || !AiClient::hasTask(AiCatalog::kDepth))
        return false;
    static const Document* lastDoc = nullptr;
    static int lastState = -1;
    const QImage& have = Filters::depthMap();
    if (!have.isNull() && have.size() == d->size() && lastDoc == d && lastState == d->historyIndex())
        return true;
    const QImage comp = d->composite8();
    const AiResult r = AiClient::runWithProgress(this, "Finding depth", AiCatalog::kDepth, comp.convertToFormat(QImage::Format_RGBA8888));
    if (!r.ok) {
        if (r.error != "Cancelled.")
            QMessageBox::information(this, "Relight", r.error);
        return false;
    }
    Filters::setDepthMap(r.image.scaled(d->size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    lastDoc = d;
    lastState = d->historyIndex();
    return true;
}

QImage MainWindow::lensDepth(Document* d, const Layer* l, const QString& source, QWidget* parent, QString* why)
{
    const QImage comp = d->composite8();
    if (source == "ai") {
        if (!AiClient::hasTask(AiCatalog::kDepth)) {
            *why = "Finding depth needs an offline AI pack with a depth model (Preferences > Local Models, tier 2 or higher).";
            return {};
        }
        const AiResult r = AiClient::runWithProgress(parent, "Finding depth", AiCatalog::kDepth, comp.convertToFormat(QImage::Format_RGBA8888));
        if (!r.ok) {
            *why = r.error;
            return {};
        }
        return LensBlur::refineDepth(r.image, comp);
    }
    if (source == "subject")
        return AiEdit::subjectMask(comp, parent, why); // sharp in its outline already
    if (source == "brightness")
        return comp.convertToFormat(QImage::Format_Grayscale8);
    if (source == "mask" && l && !l->mask.isNull()) {
        QImage m(d->size(), QImage::Format_Grayscale8);
        m.fill(l->mask.defaultColor);
        QPainter p(&m);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.drawImage(l->mask.offset, l->mask.image);
        return m;
    }
    if (source == "selection" && d->hasSelection())
        return d->selection().convertToFormat(QImage::Format_Grayscale8);
    *why = source == "mask" ? "This layer has no mask." : "There is no selection.";
    return {};
}

// Generative Fill (selection) and Generative Expand (bigger canvas): a prompt window, then one layer per
// variation above the active layer (the first one shown). Nothing changes if it's cancelled.
void MainWindow::aiGenerate(bool expand)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    const QString title = expand ? "Generative Expand" : "Generative Fill";
    if (!AiClient::hasTask(AiCatalog::kGenerate)) {
        QMessageBox::information(this, title, "This needs an image model: FLUX.2, Z-Image or Qwen Image Edit. Add one or more in Edit > Preferences > Local Models.");
        return;
    }
    if (!expand && !d->hasSelection()) {
        QMessageBox::information(this, title, "Select the area to fill first. A loose selection around it works best.");
        return;
    }
    QSettings st;
    QDialog dlg(this);
    dlg.setWindowTitle(title);
    auto* form = new QFormLayout(&dlg);
    auto* prompt = new QLineEdit(&dlg); // always starts empty: what was typed is not kept
    prompt->setMinimumWidth(480);
    auto* negative = new QLineEdit(&dlg);
    negative->setPlaceholderText("Optional: what to avoid");
    form->addRow("Prompt:", prompt);
    form->addRow("Avoid:", negative);
    QSpinBox* sides[4] = {};
    if (expand) {
        const char* names[4] = {"Left:", "Top:", "Right:", "Bottom:"};
        const int def = std::max(64, std::min(d->width(), d->height()) / 4);
        for (int i = 0; i < 4; ++i) {
            sides[i] = new QSpinBox(&dlg);
            sides[i]->setRange(0, 4096);
            sides[i]->setSuffix(" px");
            sides[i]->setValue(i == 2 ? def : 0);
            form->addRow(QString("Add %1").arg(names[i]).toLower().replace(0, 1, "A"), sides[i]);
        }
    }
    auto* count = new QSpinBox(&dlg);
    count->setRange(1, 4);
    count->setValue(st.value("ai/variations", 1).toInt());
    form->addRow("Variations:", count);
    auto* model = new AiModelBox(AiCatalog::kGenerate, &dlg);
    form->insertRow(form->rowCount() - 1, "AI model:", model);
    auto* quality = new QComboBox(&dlg);
    // The newer models always take the same few steps; there the working size makes the difference.
    auto bySize = [model] {
        const AiCatalog::Model* m = model->model();
        return m && m->spec.contains("engine");
    };
    auto fillQuality = [=] {
        const int now = quality->count() ? quality->currentIndex() : std::clamp(QSettings().value("ai/quality", 1).toInt(), 0, 2);
        const bool s = bySize();
        quality->clear();
        quality->addItem(s ? "Fast (512 pixels)" : "Fast (15 steps)", s ? 512 : 15);
        quality->addItem(s ? "Balanced (768 pixels)" : "Balanced (25 steps)", s ? 768 : 25);
        quality->addItem(s ? "Best (1024 pixels)" : "Best (40 steps)", s ? 1024 : 40);
        quality->setCurrentIndex(now);
    };
    // Models that only make pictures (Z-Image) don't know what was there before: without a description they may add things.
    auto placeholder = [=] {
        const AiCatalog::Model* m = model->model();
        const bool describe = m && m->spec.value("fill").toString() == "picture";
        prompt->setPlaceholderText(describe ? "Describe it, e.g. \"a bench in a park\" (empty = it may add things)"
                                   : expand ? "Optional: what the new area shows (empty = continue the picture)"
                                            : "What to add, e.g. \"a wooden bench\" (empty = fill in the background)");
    };
    connect(model, &QComboBox::currentIndexChanged, &dlg, fillQuality);
    connect(model, &QComboBox::currentIndexChanged, &dlg, placeholder);
    fillQuality();
    placeholder();
    form->addRow("Quality:", quality);
    auto* note = new QLabel("Runs offline on this PC. Each variation goes on its own layer; only the first is shown.\n"
                            "Works best on areas up to about 1000 pixels across.", &dlg);
    form->addRow(note);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    buttons->button(QDialogButtonBox::Ok)->setText("Generate");
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return;
    model->remember();
    st.setValue("ai/variations", count->value());
    st.setValue("ai/quality", quality->currentIndex());

    // What the model sees: the picture (on a bigger transparent canvas for Expand) and the area to make.
    QImage image = d->composite8().convertToFormat(QImage::Format_RGBA8888);
    QImage hole;
    QRect newCanvas(QPoint(0, 0), d->size());
    if (expand) {
        const int l = sides[0]->value(), t = sides[1]->value(), r = sides[2]->value(), b = sides[3]->value();
        if (l + t + r + b == 0)
            return;
        newCanvas = QRect(-l, -t, d->width() + l + r, d->height() + t + b);
        QImage big(newCanvas.size(), QImage::Format_RGBA8888);
        big.fill(Qt::transparent);
        QPainter p(&big);
        p.drawImage(l, t, image);
        p.end();
        image = big;
        hole = QImage(newCanvas.size(), QImage::Format_Grayscale8);
        hole.fill(255);
        QPainter hp(&hole);
        // Keep the old picture, except a thin strip along the new edges so the join blends.
        hp.fillRect(QRect(l, t, d->width(), d->height()).adjusted(l ? 8 : 0, t ? 8 : 0, r ? -8 : 0, b ? -8 : 0), Qt::black);
        hp.end();
    } else {
        hole = d->selection().convertToFormat(QImage::Format_Grayscale8);
    }
    const QString text = prompt->text().trimmed();
    QList<AiResult> results;
    for (int i = 0; i < count->value(); ++i) {
        QJsonObject params{{"prompt", text}, {"negative", negative->text().trimmed()}, {bySize() ? "size" : "steps", quality->currentData().toInt()},
                           {"seed", double(QRandomGenerator::global()->bounded(1u << 30))}};
        const QString what = count->value() > 1 ? QString("%1 (%2 of %3)").arg(title).arg(i + 1).arg(count->value()) : title;
        const AiResult r = AiClient::runWithProgress(this, what, AiCatalog::kGenerate, image, hole, params);
        if (!r.ok) {
            if (r.error != "Cancelled.")
                QMessageBox::information(this, title, r.error);
            if (results.isEmpty() || r.error != "Cancelled.")
                return;
            break; // keep the variations already made
        }
        results << r;
    }
    if (expand)
        ImageOps::crop(d, newCanvas, false, Qt::transparent, title);
    const QString base = text.isEmpty() ? title : QString("%1: %2").arg(title, text.left(40));
    for (int i = results.size() - 1; i >= 0; --i) {
        const AiResult& r = results[i];
        LayerPtr layer = Layer::createPixelLayer(results.size() > 1 ? QString("%1 (%2)").arg(base).arg(i + 1) : base,
                                                 r.image.convertToFormat(QImage::Format_ARGB32_Premultiplied), r.rect.topLeft());
        layer->visible = i == 0;
        d->insertLayer(layer);
    }
    d->commit(title);
}
