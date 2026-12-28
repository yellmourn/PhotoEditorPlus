// The second round of offline AI commands: AI > Describe a Change, Harmonize, Remove Reflections and Rotate Object,
// Filter > Neural Filters, Layer > Clean Up Layers. The pixel work is in ai/AiMake; results go on new layers.
#include "MainWindow.h"

#include "CanvasView.h"
#include "Compositor.h"
#include "Document.h"
#include "Layer.h"
#include "LayerCleanup.h"
#include "Matting.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "ai/AiEdit.h"
#include "ai/AiMake.h"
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
#include <QHBoxLayout>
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
#include <QSpinBox>
#include <QStatusBar>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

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

// AI > Describe a Change, and Remove Reflections (the same model with a fixed sentence).
void MainWindow::aiDescribeChange(bool reflections)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    const QString title = reflections ? "Remove Reflections" : "Describe a Change";
    if (!wantsAiPack(AiCatalog::kEdit, title, "Generative (tier 2 or 3)"))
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
        glass = new QLineEdit(st.value("ai/lastGlass").toString(), &dlg);
        glass->setPlaceholderText("Optional: where they are, e.g. \"the shop window\" or \"her glasses\"");
        glass->setMinimumWidth(420);
        form->addRow("Reflections on:", glass);
    } else {
        wish = new QPlainTextEdit(st.value("ai/lastChange").toString(), &dlg);
        wish->setPlaceholderText("Say what should change, e.g.\n\"Make the car dark green\", \"Turn the summer scene into winter\",\n\"Give the man a red scarf\"");
        wish->setFixedHeight(84);
        wish->setMinimumWidth(420);
        wish->setTabChangesFocus(true);
        wish->selectAll();
        form->addRow("Change:", wish);
    }
    // Another layer the sentence can speak of.
    QComboBox* from = nullptr;
    QCheckBox* leaveOut = nullptr;
    QImage reference;
    if (wish) {
        from = new QComboBox(&dlg);
        from->setObjectName("aiReference");
        from->setToolTip("A layer the AI looks at while it makes the change: a thing to add, a pattern, a face, a style.\nHidden layers work too.");
        from->addItem("None", QVariant::fromValue<quint64>(0));
        std::function<void(const Layer*, int)> list = [&](const Layer* g, int depth) {
            for (auto it = g->children.rbegin(); it != g->children.rend(); ++it) {
                const Layer* l = it->get();
                if (!l->isAdjustment())
                    from->addItem(QString(depth * 4, ' ') + l->name, QVariant::fromValue<quint64>(l->id()));
                list(l, depth + 1);
            }
        };
        list(d->root(), 0);
        from->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        from->setMinimumContentsLength(24);
        form->addRow("Reference layer:", from);
        auto* row = new QWidget(&dlg);
        auto* cols = new QHBoxLayout(row);
        cols->setContentsMargins(0, 0, 0, 0);
        auto* thumb = new QLabel(row);
        thumb->setFixedSize(96, 96);
        thumb->setAlignment(Qt::AlignCenter);
        cols->addWidget(thumb);
        auto* side = new QVBoxLayout;
        auto* hint = new QLabel(row);
        hint->setWordWrap(true);
        side->addWidget(hint);
        leaveOut = new QCheckBox("Hide this layer and leave it out of the picture", row);
        leaveOut->setObjectName("aiLeaveOut");
        leaveOut->setToolTip("On: the layer is only something to look at, and is hidden when the change is made.\nOff: it is also a part of the picture that is changed.");
        side->addWidget(leaveOut);
        cols->addLayout(side, 1);
        form->addRow(QString(), row);
        row->hide();
        connect(from, &QComboBox::currentIndexChanged, &dlg, [=, &dlg, &reference] {
            const Layer* l = d->findLayer(from->currentData().toULongLong());
            reference = l ? AiMake::referenceOf(d, l) : QImage();
            row->setVisible(l);
            if (l) {
                thumb->setPixmap(reference.isNull() ? QPixmap() : QPixmap::fromImage(reference.scaled(thumb->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation)));
                hint->setText(reference.isNull() ? "This layer is empty."
                                                 : "Call it \"the reference\" in your sentence, e.g. \"Give the man the hat from the reference\".");
                bool shown = true;
                for (const Layer* g = l; g && g != d->root(); g = g->parent)
                    shown = shown && g->visible;
                leaveOut->setVisible(shown && !reference.isNull());
                // The bottom layer usually is the picture itself.
                leaveOut->setChecked(shown && l != d->root()->children.front().get());
            }
            dlg.adjustSize();
        });
    }
    QCheckBox* inside = nullptr;
    if (d->hasSelection()) {
        inside = new QCheckBox("Only inside the selection", &dlg);
        inside->setChecked(true);
        form->addRow(QString(), inside);
    }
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
        auto check = [wish, from, buttons, &reference] {
            buttons->button(QDialogButtonBox::Ok)->setEnabled(!wish->toPlainText().trimmed().isEmpty() && (from->currentIndex() < 1 || !reference.isNull()));
        };
        connect(wish, &QPlainTextEdit::textChanged, &dlg, check);
        connect(from, &QComboBox::currentIndexChanged, &dlg, check); // (after the one above, which gets the picture)
        check();
    }
    if (dlg.exec() != QDialog::Accepted)
        return;
    st.setValue("ai/quality", quality->currentIndex());
    if (wish) {
        st.setValue("ai/lastChange", wish->toPlainText().trimmed());
        st.setValue("ai/variations", count->value());
    } else {
        st.setValue("ai/lastGlass", glass->text().trimmed());
    }

    AiMake::Wish w;
    w.prompt = wish ? wish->toPlainText().simplified() : AiMake::reflectionPrompt(glass->text());
    w.size = quality->currentData().toInt();
    if (inside && inside->isChecked())
        w.limit = d->selection().convertToFormat(QImage::Format_Grayscale8);
    w.reference = reference;
    Layer* only = !reference.isNull() && leaveOut->isChecked() ? d->findLayer(from->currentData().toULongLong()) : nullptr; // only to look at
    const QImage picture = only ? AiMake::pictureWithout(d, only) : d->composite8();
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
    // Not into a group that is about to be hidden: right above it.
    const bool open = only && only->expanded;
    if (only) {
        for (const Layer* a = d->activeLayer(); a; a = a->parent)
            if (a == only) {
                d->setActiveLayer(only);
                break;
            }
        only->expanded = false;
        only->visible = false;
    }
    const QString base = reflections ? QString("No Reflections") : "Change: " + w.prompt.left(40);
    for (int i = int(made.size()) - 1; i >= 0; --i) {
        LayerPtr layer = Layer::createPixelLayer(made.size() > 1 ? QString("%1 (%2)").arg(base).arg(i + 1) : base, made[i].image, made[i].rect.topLeft());
        layer->visible = i == 0;
        d->insertLayer(layer);
    }
    if (only)
        only->expanded = open;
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
