// The second round of offline AI commands: AI > Describe a Change, Harmonize, Remove Reflections and Rotate Object,
// AI > Split into Layers, Filter > Neural Filters, Layer > Clean Up Layers. The pixel work is in ai/AiMake; results go on new layers.
#include "MainWindow.h"

#include "CanvasView.h"
#include "Compositor.h"
#include "Document.h"
#include "Layer.h"
#include "LayerCleanup.h"
#include "Matting.h"
#include "QuickThumb.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "ai/AiDraw.h"
#include "ai/AiEdit.h"
#include "ai/AiMake.h"
#include "dialogs/AiModelBox.h"
#include "dialogs/DrawChangeDialog.h"
#include "dialogs/NeuralDialog.h"
#include "dialogs/PreferencesDialog.h"
#include "dialogs/RotateObjectDialog.h"
#include "SelectOps.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHash>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStatusBar>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

// Asks to add the pack a command needs. True when it is there already.
bool MainWindow::wantsAiPack(const QString& task, const QString& title, const QString& pack)
{
    if (AiClient::hasTask(task))
        return true;
    QMessageBox box(QMessageBox::Information, title, QString("%1 needs the \"%2\" model pack, which isn't on this PC yet.").arg(title, pack), QMessageBox::Cancel, this);
    QPushButton* open = box.addButton("Open Local Models…", QMessageBox::AcceptRole);
    box.exec();
    if (box.clickedButton() == open)
        showPreferences(PreferencesDialog::pageNames().indexOf("Local Models"));
    return false;
}

static void sayWhy(QWidget* parent, const QString& title, const QString& why)
{
    if (!why.isEmpty() && why != "Cancelled.")
        QMessageBox::information(parent, title, why);
}

// The quality choices of the generative tools: the number is the working size in pixels.
static QComboBox* qualityBox(QWidget* parent)
{
    auto* q = new QComboBox(parent);
    q->addItem("Fast (512 pixels)", 512);
    q->addItem("Balanced (768 pixels)", 768);
    q->addItem("Best (1024 pixels)", 1024);
    q->setCurrentIndex(std::clamp(QSettings().value("ai/quality", 1).toInt(), 0, 2));
    q->setToolTip("How big the picture is that the AI works on. Bigger shows finer detail and takes longer.");
    return q;
}

static QDialogButtonBox* okCancel(QDialog* d, const QString& ok)
{
    auto* b = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, d);
    b->button(QDialogButtonBox::Ok)->setText(ok);
    QObject::connect(b, &QDialogButtonBox::accepted, d, &QDialog::accept);
    QObject::connect(b, &QDialogButtonBox::rejected, d, &QDialog::reject);
    return b;
}

// The layers Describe a Change can take as a reference, the topmost first, with a small picture of each.
static void addReferenceLayers(QComboBox* box, const Layer* group, int depth)
{
    for (auto it = group->children.rbegin(); it != group->children.rend(); ++it) {
        const Layer* l = it->get();
        if (l->isSpecial() || (l->isGroup ? l->children.empty() : l->image.isNull()))
            continue;
        QPixmap icon(24, 24);
        icon.fill(Qt::transparent);
        if (!l->isGroup) {
            const QSize s = l->image.size().scaled(24, 24, Qt::KeepAspectRatio).expandedTo({1, 1});
            QPainter p(&icon);
            p.drawImage((24 - s.width()) / 2, (24 - s.height()) / 2, quickThumb(l->image, s));
        }
        box->addItem(icon, QString(depth * 4, ' ') + l->name, l->id());
        if (l->isGroup)
            addReferenceLayers(box, l, depth + 1);
    }
}

static bool emptyPicture(const QImage& img)
{
    if (!img.hasAlphaChannel())
        return false;
    const QImage a = img.convertToFormat(QImage::Format_Alpha8);
    for (int y = 0; y < a.height(); ++y) {
        const uchar* p = a.constScanLine(y);
        if (std::any_of(p, p + a.width(), [](uchar v) { return v > 0; }))
            return false;
    }
    return true;
}

static bool shownInPicture(const Layer* l)
{
    for (; l; l = l->parent)
        if (!l->visible)
            return false;
    return true;
}

// AI > Describe a Change, and Remove Reflections (the same model with a fixed sentence).
void MainWindow::aiDescribeChange(bool reflections)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    const QString title = reflections ? "Remove Reflections" : "Describe a Change";
    if (!wantsAiPack(AiCatalog::kEdit, title, "FLUX.2 or Qwen Image Edit"))
        return;
    v->finishTool();
    Document* d = v->document();
    QSettings st;
    QDialog dlg(this);
    dlg.setWindowTitle(title);
    auto* form = new QFormLayout(&dlg);
    QPlainTextEdit* wish = nullptr;
    QLineEdit* glass = nullptr;
    if (reflections) {
        glass = new QLineEdit(&dlg);
        glass->setPlaceholderText("Optional: where they are, e.g. \"the shop window\" or \"her glasses\"");
        glass->setMinimumWidth(420);
        form->addRow("Reflections on:", glass);
    } else {
        wish = new QPlainTextEdit(&dlg); // always starts empty: what was typed is not kept
        wish->setFixedHeight(84);
        wish->setMinimumWidth(420);
        wish->setTabChangesFocus(true);
        form->addRow("Change:", wish);
    }
    QList<QComboBox*> references; // the next one shows once the one before it has a layer
    QCheckBox* hideReference = nullptr;
    if (wish) {
        for (int i = 0; i < AiMake::kMostReferences; ++i) {
            auto* box = new QComboBox(&dlg);
            box->setObjectName(i ? QString("reference%1").arg(i + 1) : QString("reference"));
            box->setIconSize({24, 24});
            box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            box->setMinimumContentsLength(20);
            box->addItem("None", 0);
            addReferenceLayers(box, d->root(), 0);
            box->setToolTip("A layer with something the AI should use, such as a jacket, a pattern or a person. A group counts as one picture.\n"
                            "Speak of it as \"the reference\", or with several as \"reference 1\", \"reference 2\" and \"reference 3\". Each one takes extra time.");
            form->addRow("Reference layer:", box);
            references << box;
        }
        hideReference = new QCheckBox(&dlg);
        hideReference->setObjectName("hideReference");
        hideReference->setChecked(true);
        form->addRow(QString(), hideReference);
        // (tried with the real model: with only "the pattern of reference 1" it swapped two patterns)
        auto* tip = new QLabel("Say what is in each one, so the AI doesn't mix them up:\n\"the polka dots of reference 1\", \"the cat from reference 2\".", &dlg);
        tip->setObjectName("referenceTip");
        tip->setStyleSheet("color: #9a9a9a;");
        form->addRow(QString(), tip);
        auto chosen = [=, &dlg] {
            // No gaps and no layer twice, so that the numbers are the ones the AI gets.
            QList<int> rows;
            for (QComboBox* box : references)
                if (box->currentIndex() > 0 && !rows.contains(box->currentIndex()))
                    rows << box->currentIndex();
            const int n = int(rows.size());
            int shown = 0;
            for (int i = 0; i < references.size(); ++i) {
                QComboBox* box = references[i];
                {
                    const QSignalBlocker quiet(box);
                    box->setCurrentIndex(rows.value(i, 0));
                }
                form->setRowVisible(box, i <= n && i < box->count() - 1);
                qobject_cast<QLabel*>(form->labelForField(box))->setText(n > 1 || i > 0 ? QString("Reference %1:").arg(i + 1) : QString("Reference layer:"));
                const Layer* l = d->findLayer(box->currentData().toULongLong());
                shown += l && shownInPicture(l);
            }
            hideReference->setText(shown > 1 ? "Hide the reference layers" : "Hide the reference layer");
            hideReference->setToolTip(QString("%1 left out of the picture that is changed, and hidden afterwards.\nTurn this off when %2 part of the picture.")
                                          .arg(shown > 1 ? "The layers are" : "The layer is", shown > 1 ? "they are" : "it is"));
            form->setRowVisible(hideReference, shown > 0);
            form->setRowVisible(tip, n > 1);
            wish->setPlaceholderText(n > 1    ? "Say what to do with the references, e.g.\n\"Give the man the leather jacket from reference 1\nand the straw hat from reference 2\""
                                     : n == 1 ? "Say what to do with the reference, e.g.\n\"Give the man the jacket from the reference\",\n\"Put the pattern of the reference on the sofa\""
                                              : "Say what should change, e.g.\n\"Make the car dark green\", \"Turn the summer scene into winter\",\n\"Give the man a red scarf\"");
            dlg.adjustSize();
        };
        for (QComboBox* box : references)
            connect(box, &QComboBox::currentIndexChanged, &dlg, chosen);
        chosen();
    }
    QCheckBox* inside = nullptr;
    if (d->hasSelection()) {
        inside = new QCheckBox("Only inside the selection", &dlg);
        inside->setChecked(true);
        form->addRow(QString(), inside);
    }
    auto* model = new AiModelBox(AiCatalog::kEdit, &dlg);
    form->addRow("AI model:", model);
    auto* count = new QSpinBox(&dlg);
    count->setRange(1, 4);
    count->setValue(reflections ? 1 : std::clamp(st.value("ai/variations", 1).toInt(), 1, 4));
    form->addRow("Variations:", count);
    QComboBox* quality = qualityBox(&dlg);
    form->addRow("Quality:", quality);
    auto* note = new QLabel(reflections ? "Works offline on this PC. Light reflections go well; where a strong one hides the scene completely,\nthe AI has to guess what was behind it. "
                                          "Try another variation if a bit is left."
                                        : "Works offline on this PC. The result goes on a new layer that holds only what changed;\neverything else keeps its original pixels.",
                            &dlg);
    note->setStyleSheet("color: #9a9a9a;");
    form->addRow(note);
    auto* buttons = okCancel(&dlg, reflections ? "Remove" : "Make the Change");
    form->addRow(buttons);
    if (wish) {
        auto check = [wish, buttons] { buttons->button(QDialogButtonBox::Ok)->setEnabled(!wish->toPlainText().trimmed().isEmpty()); };
        connect(wish, &QPlainTextEdit::textChanged, &dlg, check);
        check();
    }
    if (dlg.exec() != QDialog::Accepted)
        return;
    model->remember();
    st.setValue("ai/quality", quality->currentIndex());
    if (wish)
        st.setValue("ai/variations", count->value());

    AiMake::Wish w;
    w.prompt = wish ? wish->toPlainText().simplified() : AiMake::reflectionPrompt(glass->text());
    w.size = quality->currentData().toInt();
    if (inside && inside->isChecked())
        w.limit = d->selection().convertToFormat(QImage::Format_Grayscale8);
    QImage picture = d->composite8();
    QList<quint64> hide; // the references that show in the picture now
    for (const QComboBox* box : std::as_const(references)) {
        const Layer* l = box->currentIndex() > 0 ? d->findLayer(box->currentData().toULongLong()) : nullptr;
        if (!l)
            continue;
        w.references << AiMake::wholeLayer(d, l);
        if (w.references.last().isNull()) {
            sayWhy(this, title, QString("The reference layer \"%1\" is empty. Choose another one.").arg(l->name));
            return;
        }
        if (hideReference->isChecked() && shownInPicture(l))
            hide << l->id();
    }
    if (!hide.isEmpty()) {
        picture = AiMake::pictureWithout(d, hide);
        if (emptyPicture(picture)) {
            sayWhy(this, title, QString("Without the reference there's no picture left to change. Turn off \"%1\", or choose another layer.").arg(hideReference->text()));
            return;
        }
    }
    QList<AiEdit::Patch> made;
    QString why;
    for (int i = 0; i < count->value(); ++i) {
        w.seed = QRandomGenerator::global()->bounded(1u << 30);
        const QString what = count->value() > 1 ? QString("%1 (%2 of %3)").arg(title).arg(i + 1).arg(count->value()) : title;
        const AiEdit::Patch p = AiMake::describeChange(picture, w, AiMake::withProgress(this, what), &why);
        if (p.image.isNull()) {
            if (made.isEmpty() || why != "Cancelled.")
                sayWhy(this, title, why);
            break;
        }
        made << p;
    }
    if (made.isEmpty())
        return;
    for (const quint64 id : std::as_const(hide))
        d->findLayer(id)->visible = false;
    const QString base = reflections ? QString("No Reflections") : "Change: " + w.prompt.left(40);
    for (int i = int(made.size()) - 1; i >= 0; --i) {
        LayerPtr layer = Layer::createPixelLayer(made.size() > 1 ? QString("%1 (%2)").arg(base).arg(i + 1) : base, made[i].image, made[i].rect.topLeft());
        layer->visible = i == 0;
        Layer* unseen = nullptr; // the outermost hidden layer around the active one, such as the reference's group
        for (Layer* a = w.references.isEmpty() ? nullptr : d->activeLayer(); a; a = a->parent)
            if (!a->visible)
                unseen = a;
        if (unseen && unseen->parent) { // above it: inside, nobody would see the result
            size_t at = size_t(unseen->indexInParent()) + 1;
            while (at < unseen->parent->children.size() && unseen->parent->children[at]->clipped) // these stay with it
                ++at;
            unseen->parent->addChild(layer, int(at));
            d->setActiveLayer(layer.get());
        } else {
            d->insertLayer(layer);
        }
    }
    if (!w.references.isEmpty())
        d->refresh();
    d->commit(title);
}

// AI > Draw a Change: arrows, scribbles and rough shapes on the picture say what should change.
void MainWindow::aiDrawChange()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    const QString title = "Draw a Change";
    if (!wantsAiPack(AiCatalog::kObject, title, "Tier 0 - Essentials") || !wantsAiPack(AiCatalog::kInpaint, title, "Tier 0 - Essentials"))
        return;
    v->finishTool();
    Document* d = v->document();
    const QImage picture = d->composite8();
    DrawChangeDialog dlg(picture, AiClient::hasTask(AiCatalog::kEdit), this);
    if (dlg.exec() != QDialog::Accepted || dlg.marks().isEmpty())
        return;
    dlg.remember();
    QString why;
    const AiDraw::Draft draft = AiDraw::draft(picture, dlg.marks(), AiMake::withProgress(this, title), &why);
    if (draft.picture.isNull()) {
        sayWhy(this, title, why);
        return;
    }
    QList<AiEdit::Patch> made;
    const int count = dlg.variations();
    if (!dlg.finish())
        made << AiDraw::asPatch(draft);
    for (int i = 0; dlg.finish() && i < count; ++i) {
        const AiDraw::Finish f{dlg.drawing(), dlg.quality(), QRandomGenerator::global()->bounded(1u << 30), dlg.finishGaps()};
        const QString what = count > 1 ? QString("%1 (%2 of %3)").arg(title).arg(i + 1).arg(count) : title;
        const AiEdit::Patch p = AiDraw::finish(draft, f, AiMake::withProgress(this, what), &why);
        if (p.image.isNull()) {
            if (made.isEmpty() || why != "Cancelled.")
                sayWhy(this, title, why);
            break;
        }
        made << p;
    }
    if (made.isEmpty())
        return;
    for (int i = int(made.size()) - 1; i >= 0; --i) {
        LayerPtr layer = Layer::createPixelLayer(made.size() > 1 ? QString("Drawn Change (%1)").arg(i + 1) : QString("Drawn Change"), made[i].image, made[i].rect.topLeft());
        layer->visible = i == 0;
        d->insertLayer(layer);
    }
    d->commit(title);
}

// AI > Harmonize: colours for the active layer that fit its surroundings, clipped onto it.
void MainWindow::aiHarmonize()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    Layer* l = d->activeLayer();
    // Again on the result: that means the layer under it.
    if (l && l->clipped && l->name.startsWith("Harmonize: ") && l->indexInParent() > 0)
        l = l->parent->children[size_t(l->indexInParent() - 1)].get();
    if (!l || l->isSpecial()) {
        QMessageBox::information(this, "Harmonize", "Choose the layer with the object you pasted in, then use this command.");
        return;
    }
    QString why;
    // An earlier result makes room for the new one.
    LayerPtr old;
    const int at = l->indexInParent();
    if (at + 1 < int(l->parent->children.size())) {
        const LayerPtr& above = l->parent->children[size_t(at + 1)];
        if (above->clipped && above->name.startsWith("Harmonize: ")) {
            old = above;
            old->visible = false;
        }
    }
    const AiEdit::Patch p = AiMake::harmonize(d, l, AiMake::withProgress(this, "Harmonize"), &why);
    if (p.image.isNull()) {
        if (old)
            old->visible = true;
        sayWhy(this, "Harmonize", why);
        return;
    }
    LayerPtr layer = Layer::createPixelLayer("Harmonize: " + l->name.left(40), p.image, p.rect.topLeft());
    layer->clipped = true;
    if (l->isGroup || l->clipped) {
        // Nothing can be clipped to these: the colours get the layer's own outline instead.
        const QImage alpha = AiMake::layerAlone(d, l).copy(p.rect);
        QPainter q(&layer->image);
        q.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        q.drawImage(0, 0, alpha);
        q.end();
        layer->clipped = l->clipped;
        if (l->clipped)
            layer->name = "Harmonize " + l->name.left(40); // stands by itself
    }
    Layer* parent = l->parent;
    if (old) {
        d->setActiveLayer(l);
        parent->takeChild(old.get());
    }
    parent->addChild(layer, l->indexInParent() + 1);
    d->setActiveLayer(layer.get());
    d->refresh();
    d->commit("Harmonize");
    statusBar()->showMessage("The matched colors are on their own layer. Lower its opacity for a weaker effect.", 7000);
}

// AI > Rotate Object: the active layer's object, or the selected one in a flat picture.
void MainWindow::aiRotateObject()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    const QString title = "Rotate Object";
    if (!wantsAiPack(AiCatalog::kObject3d, title, "Rotate Object"))
        return;
    v->finishTool();
    Document* d = v->document();
    Layer* l = d->activeLayer();
    if (!l || l->isSpecial()) {
        QMessageBox::information(this, title, "Choose the layer with the object first, or select the object in the picture.");
        return;
    }
    const bool selected = d->hasSelection();
    QImage alone = selected ? d->composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied) : AiMake::layerAlone(d, l);
    QImage hole;
    if (selected) {
        hole = d->selection().convertToFormat(QImage::Format_Grayscale8);
        QImage a = hole;
        a.reinterpretAsFormat(QImage::Format_Alpha8);
        QPainter p(&alone);
        p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        p.drawImage(0, 0, a);
    }
    AiMake::Solid solid = AiMake::cutSquare(alone);
    if (solid.box.isEmpty()) {
        QMessageBox::information(this, title, "There's nothing on this layer.");
        return;
    }
    if (!selected) {
        // A photo with its background still on isn't an object.
        const QImage a = alone.copy(solid.box).convertToFormat(QImage::Format_Alpha8);
        qint64 solidPixels = 0;
        for (int y = 0; y < a.height(); ++y)
            solidPixels += std::count_if(a.constScanLine(y), a.constScanLine(y) + a.width(), [](uchar c) { return c > 200; });
        if (solidPixels > qint64(a.width()) * a.height() * 97 / 100
            && QMessageBox::question(this, title, "This layer looks like a whole picture, not one object cut out. It works better when you select the object first "
                                                  "(Select > Subject, or the Object Selection tool). Go on anyway?") != QMessageBox::Yes)
            return;
    }
    QString why;
    if (!AiMake::prepare(&solid, AiMake::withProgress(this, "Building the 3D shape"), &why)) {
        sayWhy(this, title, why);
        return;
    }
    // The picture without the object.
    AiEdit::Patch behind;
    QImage below;
    if (selected) {
        behind = AiEdit::removalPatch(d->composite8(), SelectOps::expand(hole, std::max(2, std::max(solid.box.width(), solid.box.height()) / 80)), this, &why);
        if (behind.image.isNull() && why == "Cancelled.")
            return;
        below = d->composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (!behind.image.isNull()) {
            QPainter p(&below);
            p.drawImage(behind.rect.topLeft(), behind.image);
        }
    } else {
        const bool was = l->visible;
        l->visible = false;
        below = Compositor::render(*d->root(), d->size());
        l->visible = was;
    }
    RotateObjectDialog dlg(solid, below, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const AiMake::Turn t = dlg.turn();
    if (std::abs(t.turn) + std::abs(t.tilt) + std::abs(t.lean) < 0.5)
        return;
    const AiMake::Runner run = AiMake::withProgress(this, title);
    QRectF place;
    const int size = std::clamp(int(solid.place.width() * 1.3), 256, 2048);
    QImage made = AiMake::turned(solid, t, size, run, &place, &why);
    if (made.isNull()) {
        sayWhy(this, title, why);
        return;
    }
    if (dlg.redraw()) {
        const QImage clean = AiMake::redrawn(solid, made, 768, QRandomGenerator::global()->bounded(1u << 30), run, &why);
        if (!clean.isNull())
            made = AiMake::cutLike(clean, made, this);
        else if (why == "Cancelled.")
            return;
        else
            statusBar()->showMessage("The clean redraw didn't work out, so this is the 3D view itself.", 7000);
    }
    const QRect to = place.toAlignedRect();
    made = made.scaled(to.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    if (selected && !behind.image.isNull())
        d->insertLayer(Layer::createPixelLayer("Behind the Object", behind.image, behind.rect.topLeft()));
    LayerPtr layer = Layer::createPixelLayer(selected ? QString("Turned Object") : l->name + " turned", made, to.topLeft());
    if (!selected) {
        layer->opacity = l->opacity;
        layer->blend = l->blend;
        layer->style = l->style;
        l->visible = false;
        d->setActiveLayer(l);
    }
    d->insertLayer(layer);
    if (selected)
        d->setSelection(QImage(), QString(), false);
    d->refresh();
    d->commit(title);
}

// Filter > Neural Filters: on the active pixel layer, or on the whole picture as it looks.
void MainWindow::neuralFilters()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    Layer* l = d->activeLayer();
    const bool own = l && !l->isGroup && !l->isSpecial() && !l->image.isNull();
    const QImage picture = own ? l->image : d->composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (picture.width() < 16 || picture.height() < 16) {
        QMessageBox::information(this, "Neural Filters", "This layer is too small.");
        return;
    }
    NeuralDialog dlg(picture, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const AiMake::Neural s = dlg.settings();
    if (s.idle())
        return;
    QString why;
    QImage out = AiMake::neural(picture, s, dlg.faces(), AiMake::withProgress(this, dlg.filterName()), &why);
    if (out.isNull()) {
        sayWhy(this, "Neural Filters", why);
        return;
    }
    const QPoint at = own ? l->offset : QPoint();
    if (d->hasSelection()) {
        QPainter p(&out);
        p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        QImage sel(out.size(), QImage::Format_ARGB32_Premultiplied);
        sel.fill(Qt::transparent);
        QImage a = d->selection().convertToFormat(QImage::Format_Grayscale8);
        a.reinterpretAsFormat(QImage::Format_Alpha8);
        QPainter q(&sel);
        q.drawImage(-at, a);
        q.end();
        p.drawImage(0, 0, sel);
    }
    LayerPtr layer = Layer::createPixelLayer(dlg.filterName(), out, at);
    if (own) {
        layer->mask = l->mask;
        layer->clipped = l->clipped;
    }
    d->insertLayer(layer);
    d->commit(dlg.filterName());
}

// AI > Split into Layers: the picture as it looks now, taken apart into a group of layers above everything else.
void MainWindow::splitIntoLayers()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    const QString title = "Split into Layers";
    if (!wantsAiPack(AiCatalog::kLayers, title, "Split into Layers"))
        return;
    v->finishTool();
    Document* d = v->document();
    const QImage picture = d->composite8();
    if (emptyPicture(picture)) {
        sayWhy(this, title, "There's nothing in this picture yet.");
        return;
    }
    QSettings st;
    QDialog dlg(this);
    dlg.setWindowTitle(title);
    auto* form = new QFormLayout(&dlg);
    auto* count = new QSpinBox(&dlg);
    count->setObjectName("splitCount");
    count->setRange(2, 8);
    count->setValue(std::clamp(st.value("ai/splitLayers", 4).toInt(), 2, 8));
    count->setToolTip("How many layers the AI divides the picture into. More layers take longer.");
    form->addRow("Layers:", count);
    auto* quality = new QComboBox(&dlg);
    quality->setObjectName("splitQuality");
    quality->addItem("Best (2 to 4 minutes)", false);
    quality->addItem("Quick (about a minute, rougher)", true);
    quality->setCurrentIndex(st.value("ai/splitQuick", false).toBool() ? 1 : 0);
    quality->setToolTip("The times are for a graphics card with 12 GB of memory. Best tells things apart more cleanly.\nIt takes twice as long when you say what the picture shows.");
    form->addRow("Quality:", quality);
    auto* apart = new QCheckBox("Things that don't touch get their own layers", &dlg);
    apart->setObjectName("splitApart");
    apart->setChecked(st.value("ai/splitApart", true).toBool());
    form->addRow(QString(), apart);
    auto* about = new QLineEdit(&dlg); // (never kept, like all texts for the AI)
    about->setObjectName("splitAbout");
    about->setPlaceholderText("Optional: what the picture shows, e.g. \"a poster with a title, a cat and a moon\"");
    about->setMinimumWidth(460);
    form->addRow("Picture:", about);
    auto* note = new QLabel("Works offline on this PC. Good for posters, cards, drawings and pictures with clear objects.\n"
                            "The layers go into a new group. What was hidden behind something is the AI's guess.", &dlg);
    note->setStyleSheet("color: #9a9a9a;");
    form->addRow(note);
    form->addRow(okCancel(&dlg, "Split"));
    if (dlg.exec() != QDialog::Accepted)
        return;
    st.setValue("ai/splitLayers", count->value());
    st.setValue("ai/splitApart", apart->isChecked());
    st.setValue("ai/splitQuick", quality->currentData().toBool());

    AiMake::Split s;
    s.layers = count->value();
    s.about = about->text().simplified();
    s.separate = apart->isChecked();
    s.quick = quality->currentData().toBool();
    s.seed = QRandomGenerator::global()->bounded(1u << 30);
    QString why;
    const QList<LayerSplit::Piece> pieces = AiMake::splitLayers(picture, s, AiMake::withProgress(this, title), this, &why);
    if (pieces.isEmpty()) {
        sayWhy(this, title, why);
        return;
    }
    // Names from what each layer shows, without a window for every one of them.
    AiMake::Quiet quiet;
    LayerPtr group = Layer::createGroup("Split Layers");
    QStringList used;
    statusBar()->showMessage("Naming the layers…");
    QApplication::setOverrideCursor(Qt::WaitCursor);
    setEnabled(false);
    for (int i = 0; i < pieces.size(); ++i) {
        const LayerSplit::Piece& p = pieces[i];
        const QString shows = i == 0 ? QString("Background") : AiMake::nameOf(p.image, quiet.runner());
        const QString base = shows.isEmpty() ? QString("Part") : shows;
        QString name = base;
        for (int k = 2; used.contains(name); ++k)
            name = QString("%1 %2").arg(base).arg(k);
        used << name;
        group->addChild(Layer::createPixelLayer(name, p.image, p.at));
    }
    setEnabled(true);
    QApplication::restoreOverrideCursor();
    // On top of everything, so the picture looks the same as before.
    d->root()->addChild(group);
    d->setActiveLayer(group.get());
    d->refresh();
    d->commit(title);
    statusBar()->showMessage(QString("%1 layers made. They are in the group \"Split Layers\".").arg(pieces.size()), 8000);
}

// Layer > Clean Up Layers.
void MainWindow::cleanUpLayers()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    const bool ai = AiClient::hasTask(AiCatalog::kNames);
    QHash<qint64, QString> known; // a picture is looked at once, also when the options change
    bool stopped = false;
    const LayerCleanup::Namer namer = [&](const QImage& picture) -> QString {
        if (stopped)
            return QString();
        const qint64 key = qint64(qHashBits(picture.constBits(), size_t(picture.sizeInBytes()), size_t(picture.width())));
        if (known.contains(key))
            return known.value(key);
        const AiResult r = AiClient::runWithProgress(this, "Looking at the layers", AiCatalog::kNames, picture.convertToFormat(QImage::Format_RGBA8888));
        if (!r.ok) {
            stopped = true;
            return QString();
        }
        const QJsonObject best = r.info.value("names").toArray().at(0).toObject();
        return known.insert(key, best.value("score").toDouble() >= 0.24 ? best.value("name").toString() : QString()).value();
    };

    QDialog dlg(this);
    dlg.setWindowTitle("Clean Up Layers");
    dlg.resize(640, 520);
    auto* lay = new QVBoxLayout(&dlg);
    auto* names = new QCheckBox("Give better names to layers with automatic names (\"Layer 12\")", &dlg);
    names->setChecked(true);
    auto* all = new QCheckBox("Also rename layers that already have a real name", &dlg);
    auto* empty = new QCheckBox("Remove empty layers and groups", &dlg);
    empty->setChecked(true);
    lay->addWidget(names);
    lay->addWidget(all);
    lay->addWidget(empty);
    auto* tree = new QTreeWidget(&dlg);
    tree->setRootIsDecorated(false);
    tree->setHeaderLabels({"Now", "New Name", "Why"});
    tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    tree->setStyleSheet("QTreeWidget::indicator { width: 13px; height: 13px; border: 1px solid #9a9a9a; border-radius: 3px; "
                        "background: transparent; } QTreeWidget::indicator:checked { background: #3d8bfd; border-color: #3d8bfd; }");
    tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tree->setToolTip("Double-click a new name to change it");
    connect(tree, &QTreeWidget::itemDoubleClicked, tree, [tree](QTreeWidgetItem* it, int column) {
        if (column == 1 && it->data(0, Qt::UserRole + 1).toInt() == LayerCleanup::Item::Rename)
            tree->editItem(it, 1);
    });
    lay->addWidget(tree, 1);
    auto* note = new QLabel(&dlg);
    note->setWordWrap(true);
    note->setStyleSheet("color: #9a9a9a;");
    lay->addWidget(note);
    auto* buttons = okCancel(&dlg, "Clean Up");
    lay->addWidget(buttons);
    QList<LayerCleanup::Item> items;
    auto fill = [&] {
        LayerCleanup::Options o;
        o.rename = names->isChecked();
        o.allNames = all->isChecked();
        o.removeEmpty = empty->isChecked();
        all->setEnabled(o.rename);
        QApplication::setOverrideCursor(Qt::WaitCursor);
        items = LayerCleanup::plan(d, o, ai ? namer : LayerCleanup::Namer());
        QApplication::restoreOverrideCursor();
        tree->clear();
        for (const LayerCleanup::Item& i : std::as_const(items)) {
            const bool rename = i.kind == LayerCleanup::Item::Rename;
            auto* it = new QTreeWidgetItem(tree, {i.was, rename ? i.now : QString("(remove)"), i.reason});
            it->setCheckState(0, Qt::Checked);
            it->setData(0, Qt::UserRole + 1, int(i.kind));
            if (rename)
                it->setFlags(it->flags() | Qt::ItemIsEditable);
            else
                it->setForeground(1, QColor(230, 120, 110));
        }
        buttons->button(QDialogButtonBox::Ok)->setEnabled(!items.isEmpty());
        note->setText(items.isEmpty() ? QString("Nothing to tidy up: every layer has a name and something on it.")
                      : ai            ? QString("Untick what should stay as it is. Names are the AI's guess; double-click one to change it.")
                                      : QString("Untick what should stay as it is. With the Neural Filters pack (Preferences > Local Models) pictures get names from what they show."));
    };
    for (QCheckBox* c : {names, all, empty})
        connect(c, &QCheckBox::toggled, &dlg, fill);
    fill();
    if (dlg.exec() != QDialog::Accepted)
        return;
    QList<LayerCleanup::Item> todo;
    for (int i = 0; i < items.size() && i < tree->topLevelItemCount(); ++i)
        if (tree->topLevelItem(i)->checkState(0) == Qt::Checked) {
            LayerCleanup::Item it = items[i];
            if (it.kind == LayerCleanup::Item::Rename)
                it.now = tree->topLevelItem(i)->text(1);
            todo << it;
        }
    const int n = LayerCleanup::apply(d, todo);
    statusBar()->showMessage(n == 1 ? QString("1 layer tidied up.") : QString("%1 layers tidied up.").arg(n), 5000);
}
