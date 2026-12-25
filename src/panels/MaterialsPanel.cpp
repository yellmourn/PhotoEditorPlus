#include "MaterialsPanel.h"

#include "CanvasView.h"
#include "Document.h"
#include "ScrubField.h"
#include "ToolSettings.h"
#include "dialogs/ColorPickerDialog.h"
#include "looks/Icons.h"
#include "looks/Look.h"
#include "model/MaterialLayers.h"
#include "model/MaterialLibrary.h"
#include "model/ModelDoc.h"
#include "model/ModelView.h"
#include "model/SurfaceLines.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDrag>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace {

constexpr int kThumb = 60, kId = Qt::UserRole, kLoaded = Qt::UserRole + 1;

class MaterialList : public QListWidget {
public:
    using QListWidget::QListWidget;

protected:
    QMimeData* mimeData(const QList<QListWidgetItem*>& items) const override
    {
        auto* data = new QMimeData;
        if (!items.isEmpty())
            data->setData("application/x-pep-material3d", items.first()->data(kId).toString().toUtf8());
        return data;
    }
    QStringList mimeTypes() const override { return {"application/x-pep-material3d"}; }
    void startDrag(Qt::DropActions) override
    {
        QListWidgetItem* i = currentItem();
        if (!i)
            return;
        auto* drag = new QDrag(this);
        drag->setMimeData(mimeData({i}));
        const QPixmap ball = i->icon().pixmap(kThumb, kThumb);
        drag->setPixmap(ball);
        drag->setHotSpot(QPoint(int(ball.width() / ball.devicePixelRatio()) / 2, int(ball.height() / ball.devicePixelRatio()) / 2));
        drag->exec(Qt::CopyAction);
    }
};

QPixmap chip(const QColor& c, int size = 18)
{
    QPixmap p(size, size);
    p.fill(c);
    QPainter paint(&p);
    paint.setPen(QColor(0, 0, 0, 120));
    paint.drawRect(0, 0, size - 1, size - 1);
    return p;
}

// Same looks: without the name of the library entry
QJsonObject plain(QJsonObject m)
{
    m.remove("id");
    m.remove("group");
    return m;
}

} // namespace

struct MaterialsPanel::Job {
    MaterialLayers::WorkPtr work;
    QPointer<CanvasView> view;
    QString uid;
    std::atomic<bool> stop{false};
    bool ok = false;
};

MaterialsPanel::MaterialsPanel(ToolSettings* settings, QWidget* parent) : QWidget(parent), m_settings(settings)
{
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(8, 8, 8, 8);
    lay->setSpacing(6);
    auto* row = new QHBoxLayout;
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText("Search materials");
    m_search->setClearButtonEnabled(true);
    m_group = new QComboBox(this);
    m_group->setObjectName("MaterialGroup");
    m_group->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_group->setMinimumContentsLength(6);
    row->addWidget(m_search, 3);
    row->addWidget(m_group, 3);
    lay->addLayout(row);

    m_list = new MaterialList(this);
    m_list->setObjectName("MaterialList");
    m_list->setViewMode(QListView::IconMode);
    m_list->setResizeMode(QListView::Adjust);
    m_list->setMovement(QListView::Static);
    m_list->setUniformItemSizes(true);
    m_list->setIconSize(QSize(kThumb, kThumb));
    m_list->setGridSize(QSize(kThumb + 16, kThumb + 24));
    m_list->setTextElideMode(Qt::ElideRight);
    m_list->setDragEnabled(true);
    m_list->setDragDropMode(QAbstractItemView::DragOnly);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->setMinimumHeight(kThumb + 30);
    lay->addWidget(m_list, 3);
    m_hint = new QLabel("Drag a material onto the model, click with the Paint Bucket, or paint with a brush.", this);
    m_hint->setWordWrap(true);
    lay->addWidget(m_hint);

    // What is chosen
    auto* head = new QHBoxLayout;
    head->setSpacing(4);
    auto* words = new QVBoxLayout;
    words->setSpacing(0);
    m_name = new QLabel(this);
    m_about = new QLabel(this);
    QFont bold = font();
    bold.setBold(true);
    m_name->setFont(bold);
    for (QLabel* l : {m_name, m_about}) {
        l->setTextFormat(Qt::PlainText);
        l->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        words->addWidget(l);
    }
    head->addLayout(words, 1);
    auto tool = [this](const QString& text, const QString& tip) {
        auto* b = new QToolButton(this);
        b->setText(text);
        b->setToolTip(tip);
        b->setAutoRaise(true);
        return b;
    };
    m_put = tool("Cover", "Puts the material on everything at once");
    m_put->setPopupMode(QToolButton::InstantPopup);
    auto* where = new QMenu(m_put);
    connect(where->addAction("This Material of the Model"), &QAction::triggered, this, [this] { put(false); });
    connect(where->addAction("The Whole Model"), &QAction::triggered, this, [this] { put(true); });
    m_put->setMenu(where);
    m_color = tool("Use Color", "Puts the material down: brushes paint with the foreground color again");
    connect(m_color, &QToolButton::clicked, this, [this] { take({}); });
    head->addWidget(m_put);
    head->addWidget(m_color);
    lay->addLayout(head);

    auto* scroll = new QScrollArea(this);
    scroll->setObjectName("MaterialSettings");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet("QScrollArea, QScrollArea > QWidget > QWidget#MaterialBox { background: transparent; }");
    m_box = new QWidget(scroll);
    m_box->setObjectName("MaterialBox");
    scroll->setWidget(m_box);
    lay->addWidget(scroll, 4);
    auto* box = new QVBoxLayout(m_box);
    box->setContentsMargins(0, 0, 0, 0);
    box->setSpacing(5);

    m_line = new QPushButton("Edit Line on the Model", m_box);
    connect(m_line, &QPushButton::clicked, this, &MaterialsPanel::editLine);
    box->addWidget(m_line);
    auto* coats = new QHBoxLayout;
    coats->setSpacing(3);
    m_coat = new QComboBox(m_box);
    m_coat->setObjectName("MaterialCoat");
    m_coat->setToolTip("The coats of this material, the lowest one first");
    m_coat->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_coat->setMinimumContentsLength(6);
    coats->addWidget(m_coat, 1);
    connect(m_coat, &QComboBox::activated, this, [this](int i) {
        m_index = i;
        showCoat();
    });
    m_addWear = tool("+ Wear", "Adds worn edges, dirt, dust, rust runs...");
    m_addWear->setObjectName("MaterialAddWear");
    m_addWear->setPopupMode(QToolButton::InstantPopup);
    auto* wears = new QMenu(m_addWear);
    for (const SurfaceMaterial::Kind& k : SurfaceMaterial::wearKinds())
        connect(wears->addAction(k.name), &QAction::triggered, this, [this, id = k.id] {
            QJsonObject m = m_material;
            QJsonArray all = m.value("coats").toArray();
            all.append(SurfaceMaterial::newWearCoat(id));
            m["coats"] = all;
            m_index = int(all.size()) - 1;
            change(m, "Add Wear");
        });
    m_addWear->setMenu(wears);
    coats->addWidget(m_addWear);
    m_remove = tool({}, "Removes this coat");
    m_remove->setIcon(Icons::get(":/icons/trash.svg"));
    connect(m_remove, &QToolButton::clicked, this, [this] {
        QJsonObject m = m_material;
        QJsonArray all = m.value("coats").toArray();
        if (all.size() < 2)
            return;
        all.removeAt(m_index);
        m["coats"] = all;
        m_index = std::max(0, m_index - 1);
        change(m, "Remove Coat");
    });
    coats->addWidget(m_remove);
    box->addLayout(coats);

    m_colors = new QWidget(m_box);
    auto* colors = new QHBoxLayout(m_colors);
    colors->setContentsMargins(0, 0, 0, 0);
    colors->setSpacing(4);
    box->addWidget(m_colors);

    auto number = [this](QVBoxLayout* to, const QString& label, int min, int max, int def, const char* key, bool wear, const QString& tip) {
        auto* f = new ScrubField(label, min, max, "%", true, m_box);
        f->setObjectName(QString("Material-") + key + (wear ? "-wear" : ""));
        f->setDefaultValue(def);
        f->setBarWidth(-1);
        f->setToolTip(tip);
        if (auto* l = f->findChild<QLabel*>()) // (all boxes under each other)
            l->setMinimumWidth(86);
        connect(f, &ScrubField::valueChanged, this, [this, key, wear](int v) { setNumber(key, v / 100.0, wear); });
        to->addWidget(f);
        return f;
    };
    m_size = number(box, "Pattern Size", 5, 1000, 100, "size", false, "How big the pattern is on the model");
    m_size->setSliderMax(400);
    m_rough = number(box, "Roughness", 0, 100, 50, "rough", false, "0% shines like a mirror, 100% is dull");
    m_metal = number(box, "Metal", 0, 100, 0, "metal", false, "How metallic it is");
    m_relief = number(box, "Bumps", 0, 300, 100, "relief", false, "How deep its dents and grooves are");
    m_wear = new QWidget(m_box);
    auto* wear = new QVBoxLayout(m_wear);
    wear->setContentsMargins(0, 4, 0, 0);
    wear->setSpacing(5);
    m_kind = new QComboBox(m_wear);
    m_kind->setObjectName("MaterialWearKind");
    m_kind->setToolTip("Where on the model this coat shows");
    for (const SurfaceMaterial::Kind& k : SurfaceMaterial::wearKinds())
        m_kind->addItem(k.name, k.id);
    connect(m_kind, &QComboBox::activated, this, [this](int i) {
        QJsonObject c = coat(), w = c.value("wear").toObject();
        const QJsonObject fresh = SurfaceMaterial::newWear(m_kind->itemData(i).toString());
        for (const QString& k : fresh.keys())
            if (k == "kind" || !w.contains(k))
                w[k] = fresh.value(k);
        c["wear"] = w;
        setCoat(c, "Change Wear");
    });
    wear->addWidget(m_kind);
    m_amount = number(wear, "Amount", 0, 100, 50, "amount", true, "How much of the model is covered");
    m_soft = number(wear, "Softness", 0, 100, 25, "soft", true, "Hard or soft borders");
    m_breakup = number(wear, "Break Up", 0, 100, 50, "breakup", true, "Even, or torn into patches");
    m_wearSize = number(wear, "Patch Size", 10, 500, 100, "size", true, "How big the patches are");
    m_reach = number(wear, "Length", 0, 100, 50, "reach", true, "How far the drips run");
    m_invert = new QCheckBox("The other way around", m_wear);
    m_invert->setToolTip("Covers everything else instead");
    connect(m_invert, &QCheckBox::clicked, this, [this](bool on) {
        QJsonObject c = coat(), w = c.value("wear").toObject();
        w["invert"] = on;
        c["wear"] = w;
        setCoat(c, "Change Wear");
    });
    wear->addWidget(m_invert);
    box->addWidget(m_wear);
    auto* foot = new QHBoxLayout;
    m_shuffle = tool("Shuffle", "The same material with its patterns and patches in other places");
    connect(m_shuffle, &QToolButton::clicked, this, [this] {
        QJsonObject m = m_material;
        m["seed"] = int(QRandomGenerator::global()->bounded(1, 100000));
        change(m, "Shuffle Material");
    });
    auto* save = tool("Save…", "Keeps this material in the library, under Mine");
    connect(save, &QToolButton::clicked, this, &MaterialsPanel::saveOwn);
    foot->addWidget(m_shuffle);
    foot->addWidget(save);
    foot->addStretch(1);
    box->addLayout(foot);
    box->addStretch(1);

    m_soon = new QTimer(this);
    m_soon->setSingleShot(true);
    m_soon->setInterval(90);
    connect(m_soon, &QTimer::timeout, this, &MaterialsPanel::start);
    m_refresh = new QTimer(this);
    m_refresh->setSingleShot(true);
    m_refresh->setInterval(0);
    connect(m_refresh, &QTimer::timeout, this, &MaterialsPanel::refresh);

    connect(m_search, &QLineEdit::textChanged, this, &MaterialsPanel::fill);
    connect(m_group, &QComboBox::activated, this, &MaterialsPanel::fill);
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem* i) { take(MaterialLibrary::get().find(i->data(kId).toString())); });
    connect(m_list, &QWidget::customContextMenuRequested, this, &MaterialsPanel::contextMenu);
    connect(m_list->verticalScrollBar(), &QScrollBar::valueChanged, this, &MaterialsPanel::loadThumbs);
    m_list->viewport()->installEventFilter(this);
    MaterialLibrary& library = MaterialLibrary::get();
    connect(&library, &MaterialLibrary::changed, this, [this] {
        const QString was = m_group->currentText();
        m_group->clear();
        fill();
        m_group->setCurrentIndex(std::max(0, m_group->findText(was)));
        fill();
    });
    connect(&library, &MaterialLibrary::thumbReady, this, [this](const QString& id) {
        for (int i = 0; i < m_list->count(); ++i)
            if (m_list->item(i)->data(kId).toString() == id) {
                m_list->item(i)->setIcon(QIcon(QPixmap::fromImage(MaterialLibrary::get().thumb(id))));
                m_list->item(i)->setData(kLoaded, true);
            }
    });
    refresh();
}

// ------------------------------------------------------------------ the library

void MaterialsPanel::showEvent(QShowEvent* e)
{
    QWidget::showEvent(e);
    if (!m_list->count())
        fill();
    m_refresh->start();
}

bool MaterialsPanel::eventFilter(QObject* o, QEvent* e)
{
    if (e->type() == QEvent::Resize)
        QTimer::singleShot(0, this, &MaterialsPanel::loadThumbs);
    return QWidget::eventFilter(o, e);
}

void MaterialsPanel::fill()
{
    const MaterialLibrary& library = MaterialLibrary::get();
    if (!m_group->count()) {
        m_group->addItem("All Materials");
        for (const QString& g : library.groups())
            m_group->addItem(g, g);
    }
    const QString group = m_group->currentData().toString();
    const QStringList words = m_search->text().split(' ', Qt::SkipEmptyParts);
    m_list->clear();
    QPixmap empty(kThumb, kThumb);
    empty.fill(Qt::transparent);
    for (const QJsonObject& m : library.all()) {
        const QString name = m.value("name").toString(), in = m.value("group").toString();
        if (!group.isEmpty() && in != group)
            continue;
        if (!std::all_of(words.begin(), words.end(), [&](const QString& w) { return name.contains(w, Qt::CaseInsensitive) || in.contains(w, Qt::CaseInsensitive); }))
            continue;
        auto* i = new QListWidgetItem(QIcon(empty), name, m_list);
        i->setData(kId, m.value("id").toString());
        i->setToolTip(name + "\n" + in);
        i->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
        if (m.value("id") == m_settings->paintMaterial.value("id") && m.contains("id"))
            m_list->setCurrentItem(i);
    }
    QTimer::singleShot(0, this, &MaterialsPanel::loadThumbs);
}

void MaterialsPanel::loadThumbs()
{
    if (!isVisible())
        return;
    const QRect seen = m_list->viewport()->rect().adjusted(0, -100, 0, 200);
    for (int i = 0; i < m_list->count(); ++i) {
        QListWidgetItem* item = m_list->item(i);
        if (item->data(kLoaded).toBool() || !m_list->visualItemRect(item).intersects(seen))
            continue;
        const QImage ball = MaterialLibrary::get().thumb(item->data(kId).toString());
        if (!ball.isNull()) {
            item->setIcon(QIcon(QPixmap::fromImage(ball)));
            item->setData(kLoaded, true);
        }
    }
}

void MaterialsPanel::contextMenu(const QPoint& at)
{
    QListWidgetItem* item = m_list->itemAt(at);
    QMenu menu(this);
    if (item) {
        const QString id = item->data(kId).toString();
        const QJsonObject material = MaterialLibrary::get().find(id);
        menu.addAction("Cover This Material of the Model", this, [this, material] {
            take(material);
            put(false);
        })->setEnabled(m_put->isEnabled());
        menu.addAction("Cover the Whole Model", this, [this, material] {
            take(material);
            put(true);
        })->setEnabled(m_put->isEnabled());
        menu.addAction("Use It for the Chosen Layer Instead", this, [this, material] {
            m_index = 0;
            change(material, "Replace Material");
        })->setEnabled(!m_layer.isEmpty());
        // Its wear on top of what the chosen material is
        QJsonArray wears;
        for (const QJsonValue& c : material.value("coats").toArray())
            if (c.toObject().contains("wear"))
                wears.append(c);
        menu.addAction("Add Its Wear to the Chosen One", this, [this, wears] {
            QJsonObject m = m_material;
            QJsonArray all = m.value("coats").toArray();
            for (const QJsonValue& w : wears)
                all.append(w);
            m["coats"] = all;
            m_index = int(all.size()) - 1;
            change(m, "Add Wear");
        })->setEnabled(!wears.isEmpty() && !m_material.isEmpty());
        if (MaterialLibrary::isOwn(id)) {
            menu.addSeparator();
            menu.addAction("Rename…", this, [this, id, material] {
                bool ok = false;
                const QString name = QInputDialog::getText(this, "Rename Material", "Name:", QLineEdit::Normal, material.value("name").toString(), &ok).trimmed();
                if (ok && !name.isEmpty() && name != material.value("name").toString() && !MaterialLibrary::get().save(material, name).isEmpty())
                    MaterialLibrary::get().remove(id);
            });
            menu.addAction("Delete…", this, [this, id, material] {
                if (QMessageBox::question(this, "Delete Material", QString("Delete \"%1\" from the library? Models that use it keep it.").arg(material.value("name").toString())) == QMessageBox::Yes)
                    MaterialLibrary::get().remove(id);
            });
        }
        menu.addSeparator();
    }
    fillPanelMenu(&menu);
    menu.exec(m_list->mapToGlobal(at));
}

void MaterialsPanel::fillPanelMenu(QMenu* menu)
{
    menu->addAction("New Material from Picture…", this, &MaterialsPanel::fromPicture);
    menu->addAction("Save Material…", this, &MaterialsPanel::saveOwn)->setEnabled(!m_material.isEmpty() && !SurfaceLines::isLine(m_material));
}

void MaterialsPanel::saveOwn()
{
    if (m_material.isEmpty())
        return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, "Save Material", "Name:", QLineEdit::Normal, m_material.value("name").toString(), &ok).trimmed();
    if (!ok || name.isEmpty())
        return;
    MaterialLibrary& library = MaterialLibrary::get();
    for (const QJsonObject& m : library.all())
        if (MaterialLibrary::isOwn(m.value("id").toString()) && m.value("name").toString() == name &&
            QMessageBox::question(this, "Save Material", QString("Replace your material \"%1\"?").arg(name)) != QMessageBox::Yes)
            return;
    if (library.save(m_material, name).isEmpty())
        QMessageBox::warning(this, "Save Material", "The material could not be saved.");
}

void MaterialsPanel::fromPicture()
{
    const QString path = QFileDialog::getOpenFileName(this, "New Material from Picture", {}, "Pictures (*.png *.jpg *.jpeg *.webp *.bmp *.tif *.tiff *.tga *.psd)");
    if (path.isEmpty())
        return;
    QString why;
    const std::unique_ptr<Document> pic(Document::load(path, &why));
    const QString name = QFileInfo(path).completeBaseName();
    if (!pic) {
        QMessageBox::warning(this, "New Material from Picture", QString("Could not open \"%1\".\n\n%2").arg(QFileInfo(path).fileName(), why));
        return;
    }
    const QString id = MaterialLibrary::get().save(MaterialLibrary::fromPicture(pic->composite8(), name), name);
    if (id.isEmpty()) {
        QMessageBox::warning(this, "New Material from Picture", "The material could not be saved.");
        return;
    }
    take(MaterialLibrary::get().find(id));
}

// ------------------------------------------------------------------ what is chosen

void MaterialsPanel::setView(CanvasView* view)
{
    if (view == m_view)
        return;
    if (m_view && m_view->document())
        disconnect(m_view->document(), nullptr, this, nullptr);
    m_view = view;
    if (Document* d = view ? view->document() : nullptr) {
        auto later = [this] { m_refresh->start(); };
        connect(d, &Document::activeLayerChanged, this, later);
        connect(d, &Document::layersChanged, this, later);
        connect(d, &Document::modelChanged, this, later);
    }
    m_refresh->start();
}

void MaterialsPanel::take(const QJsonObject& material)
{
    m_settings->paintMaterial = material;
    m_layer.clear();
    m_active = MaterialLayers::uid(MaterialLayers::active(m_view ? m_view->document() : nullptr));
    m_index = 0;
    if (material.isEmpty())
        m_list->setCurrentItem(nullptr);
    refresh();
    emit taken(material);
}

void MaterialsPanel::showSettings()
{
    const Document* d = m_view ? m_view->document() : nullptr;
    if (const Layer* root = MaterialLayers::active(d))
        if (MaterialLayers::uid(root) != m_layer && !SurfaceLines::isLine(MaterialLayers::material(root)))
            take(MaterialLayers::material(root));
    refresh();
}

// The layer that is chosen in the document goes with what is in the hand; otherwise the settings show what is in the hand.
void MaterialsPanel::refresh()
{
    Document* d = m_view ? m_view->document() : nullptr;
    const bool fits = d && d->model() && !d->model()->pixelated;
    const QString was = m_layer;
    const Layer* root = fits ? MaterialLayers::active(d) : nullptr;
    const QJsonObject lies = MaterialLayers::material(root);
    const QString uid = MaterialLayers::uid(root);
    if (m_haveNext || m_job) { // (a change is on its way: the layer is still the old one)
        if (uid == m_layer)
            return;
    }
    const bool line = SurfaceLines::isLine(lies);
    const bool clicked = uid != m_active;
    m_active = uid;
    if (root && clicked && !line && !m_settings->paintMaterial.isEmpty() && lies != m_settings->paintMaterial) {
        // Another layer was clicked: its material comes into the hand.
        m_settings->paintMaterial = lies;
        emit taken(lies);
    }
    const bool inHand = root && lies == m_settings->paintMaterial;
    m_layer = root && (inHand || m_settings->paintMaterial.isEmpty() || (uid == was && !line)) ? uid : QString();
    if (!m_layer.isEmpty() && !inHand && !m_settings->paintMaterial.isEmpty() && !line)
        m_settings->paintMaterial = lies; // (undo)
    m_material = m_layer.isEmpty() ? m_settings->paintMaterial : lies;
    if (m_layer != was)
        m_index = 0;
    const bool there = !m_material.isEmpty();
    const bool isLine = SurfaceLines::isLine(m_material);
    m_name->setText(there ? m_material.value("name").toString("Material") : "Painting with color");
    m_about->setText(!there ? "Choose a material above" : !m_layer.isEmpty() ? "Changes the chosen layer" : "Ready to paint with");
    m_color->setVisible(!m_settings->paintMaterial.isEmpty());
    m_put->setVisible(there && !isLine);
    m_put->setEnabled(fits);
    m_hint->setText(d && d->model() && d->model()->pixelated ? "Materials need roughness and bumps, which Minecraft models don't have."
                    : fits ? "Drag a material onto the model, click with the Paint Bucket, or paint with a brush." : "Materials go on 3D models: File > 3D Model > Open 3D Model.");
    m_hint->setVisible(!there || !fits);
    m_box->setVisible(there);
    m_line->setVisible(isLine);
    if (!there)
        return;
    const QJsonArray all = m_material.value("coats").toArray();
    m_index = std::clamp(m_index, 0, std::max(0, int(all.size()) - 1));
    m_filling = true;
    m_coat->clear();
    for (const QJsonValue& c : all)
        m_coat->addItem(c.toObject().value("name").toString("Coat"));
    m_coat->setCurrentIndex(m_index);
    m_coat->setEnabled(all.size() > 1);
    m_filling = false;
    m_addWear->setVisible(!isLine);
    m_remove->setVisible(all.size() > 1 && !isLine);
    m_shuffle->setVisible(!isLine);
    showCoat();
}

QJsonObject MaterialsPanel::coat() const { return m_material.value("coats").toArray().at(m_index).toObject(); }

void MaterialsPanel::showCoat()
{
    const QJsonObject c = coat(), w = c.value("wear").toObject();
    auto percent = [](const QJsonObject& o, const char* key, double def) { return int(std::lround(o.value(key).toDouble(def) * 100)); };
    m_size->setValue(percent(c, "size", 1));
    m_size->setVisible(!c.value("patterns").toArray().isEmpty());
    m_rough->setValue(percent(c, "rough", 0.5));
    m_metal->setValue(percent(c, "metal", 0));
    m_relief->setValue(percent(c, "relief", 1));
    const QString kind = w.value("kind").toString();
    m_wear->setVisible(!kind.isEmpty() && kind != "line");
    m_kind->setCurrentIndex(m_kind->findData(kind));
    m_amount->setValue(percent(w, "amount", 0.5));
    m_soft->setValue(percent(w, "soft", 0.25));
    m_breakup->setValue(percent(w, "breakup", 0.5));
    m_wearSize->setValue(percent(w, "size", 1));
    m_reach->setValue(percent(w, "reach", 0.5));
    m_reach->setVisible(kind == "drips");
    m_invert->setChecked(w.value("invert").toBool());
    // One button for every color it has
    auto* row = static_cast<QHBoxLayout*>(m_colors->layout());
    while (QLayoutItem* i = row->takeAt(0)) {
        if (i->widget())
            i->widget()->deleteLater();
        delete i;
    }
    auto add = [&](int which, const QString& color, const QString& tip) {
        auto* b = new QToolButton(m_colors);
        b->setObjectName(QString("MaterialColor%1").arg(which));
        b->setIcon(QIcon(chip(QColor(color))));
        b->setIconSize(QSize(18, 18));
        b->setToolTip(tip);
        b->setAutoRaise(true);
        connect(b, &QToolButton::clicked, this, [this, which] { pickColor(which); });
        row->addWidget(b);
    };
    const QJsonArray patterns = c.value("patterns").toArray();
    add(0, c.value("color").toString("#808080"), "Color");
    int number = 0;
    for (int i = 0; i < patterns.size() && number < 5; ++i)
        if (const QString p = patterns[i].toObject().value("color").toString(); !p.isEmpty()) {
            add(i + 1, p, "Color of the pattern");
            ++number;
        }
    for (int i = 0; i < patterns.size() && number < 5; ++i)
        if (const QString p = patterns[i].toObject().value("glow").toString(); !p.isEmpty()) {
            add(100 + i, p, "Glow");
            ++number;
        }
    if (c.value("glow").isString())
        add(99, c.value("glow").toString(), "Glow");
    row->addStretch(1);
}

void MaterialsPanel::setNumber(const char* key, double value, bool wear)
{
    if (m_filling || m_material.isEmpty())
        return;
    QJsonObject c = coat();
    if (wear) {
        QJsonObject w = c.value("wear").toObject();
        w[QLatin1String(key)] = value;
        c["wear"] = w;
    } else {
        c[QLatin1String(key)] = value;
    }
    setCoat(c, wear ? "Change Wear" : "Change Material");
}

void MaterialsPanel::setCoat(const QJsonObject& coat, const QString& step)
{
    QJsonObject m = m_material;
    QJsonArray all = m.value("coats").toArray();
    if (m_index >= all.size())
        return;
    all[m_index] = coat;
    m["coats"] = all;
    change(m, step);
}

void MaterialsPanel::pickColor(int which)
{
    QJsonObject c = coat();
    QJsonArray patterns = c.value("patterns").toArray();
    const int pattern = which >= 100 ? which - 100 : which - 1;
    const char* key = which >= 99 ? "glow" : "color";
    const bool own = which == 0 || which == 99;
    QJsonObject p = own ? c : patterns.at(pattern).toObject();
    const QColor now = ColorPickerDialog::getColor(QColor(p.value(QLatin1String(key)).toString("#808080")), this, "Color of the Material");
    if (!now.isValid())
        return;
    p[QLatin1String(key)] = now.name();
    if (own) {
        c = p;
    } else {
        patterns[pattern] = p;
        c["patterns"] = patterns;
    }
    setCoat(c, "Change Material");
}

void MaterialsPanel::put(bool everywhere)
{
    ModelView* side = ModelView::of(m_view);
    Document* d = m_view ? m_view->document() : nullptr;
    if (!side || !d || !d->model() || m_material.isEmpty())
        return;
    if (m_settings->paintMaterial.isEmpty())
        m_settings->paintMaterial = m_material;
    QVector<MaterialLayers::Area> areas;
    for (int m = 0; m < d->model()->materials.size(); ++m)
        if (everywhere || m == std::max(0, ModelDoc::current(d).material))
            areas.append(MaterialLayers::Area{m, QImage()});
    side->stage()->paint().work(MaterialLayers::planPut(d, m_settings->paintMaterial, areas, "Put On " + m_material.value("name").toString("Material")));
    m_refresh->start();
}

// ------------------------------------------------------------------ changes

void MaterialsPanel::change(const QJsonObject& material, const QString& step)
{
    QJsonObject next = plain(material);
    if (!next.contains("seed") && m_material.contains("seed"))
        next["seed"] = m_material.value("seed");
    m_material = next;
    m_filling = true;
    const QJsonArray all = next.value("coats").toArray();
    if (m_coat->count() != all.size()) {
        m_coat->clear();
        for (const QJsonValue& c : all)
            m_coat->addItem(c.toObject().value("name").toString("Coat"));
        m_coat->setEnabled(all.size() > 1);
        m_remove->setVisible(all.size() > 1);
    }
    m_index = std::clamp(m_index, 0, std::max(0, int(all.size()) - 1));
    m_coat->setCurrentIndex(m_index);
    m_filling = false;
    showCoat();
    if (m_layer.isEmpty()) { // only what is in the hand
        m_settings->paintMaterial = next;
        return;
    }
    if (!m_settings->paintMaterial.isEmpty() && !SurfaceLines::isLine(next))
        m_settings->paintMaterial = next;
    m_next = next;
    m_haveNext = true;
    m_step = step;
    if (m_job)
        m_job->stop = true;
    m_soon->start();
}

void MaterialsPanel::start()
{
    if (m_job || !m_haveNext)
        return; // (done() goes on)
    m_haveNext = false;
    Document* d = m_view ? m_view->document() : nullptr;
    const Layer* root = d ? MaterialLayers::find(d->root(), m_layer) : nullptr;
    if (!root || d->refusesEdit(root)) {
        m_refresh->start();
        return;
    }
    auto job = std::make_shared<Job>();
    job->view = m_view;
    job->uid = m_layer;
    job->work = MaterialLayers::planChange(d, root, m_next, m_step);
    m_job = job;
    auto* watch = new QFutureWatcher<void>(this);
    connect(watch, &QFutureWatcher<void>::finished, this, [this, watch] {
        watch->deleteLater();
        done();
    });
    watch->setFuture(QtConcurrent::run([job] { job->ok = MaterialLayers::run(*job->work, [job](int) { return !job->stop; }); }));
}

void MaterialsPanel::done()
{
    const std::shared_ptr<Job> job = m_job;
    ModelView* side = ModelView::of(job->view);
    if (job->ok && side && side->stage()->paint().busy()) { // (a stroke is being painted)
        QTimer::singleShot(50, this, &MaterialsPanel::done);
        return;
    }
    m_job = nullptr;
    Document* d = job->view ? job->view->document() : nullptr;
    const Layer* root = d ? MaterialLayers::find(d->root(), job->uid) : nullptr;
    if (job->ok && root && MaterialLayers::material(root) == job->work->before) {
        const int was = d->historyIndex();
        const bool more = m_joinLayer == job->uid && m_joinTo == was && m_joinStep == job->work->step && job->work->step.startsWith("Change");
        if (!more)
            m_joinFrom = was;
        if (MaterialLayers::finish(d, *job->work) && more && d->historyIndex() > m_joinFrom)
            d->joinHistorySince(m_joinFrom, job->work->step);
        m_joinLayer = job->uid;
        m_joinStep = job->work->step;
        m_joinTo = d->historyIndex();
    }
    if (m_haveNext)
        start();
    else
        m_refresh->start();
}
