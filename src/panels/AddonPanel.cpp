#include "AddonPanel.h"

#include "looks/Look.h"

#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace {
constexpr int kThumb = 64;
constexpr int kEntry = Qt::UserRole, kLoaded = Qt::UserRole + 1;
} // namespace

AddonPanel::AddonPanel(QWidget* parent) : QWidget(parent)
{
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(8, 8, 8, 8);
    lay->setSpacing(6);
    auto* head = new QHBoxLayout;
    head->setSpacing(8);
    m_picture = new QLabel(this);
    m_picture->setFixedSize(40, 40);
    head->addWidget(m_picture);
    auto* words = new QVBoxLayout;
    words->setSpacing(1);
    m_name = new QLabel(this);
    m_name->setTextFormat(Qt::PlainText);
    QFont bold = font();
    bold.setBold(true);
    m_name->setFont(bold);
    m_about = new QLabel(this);
    m_about->setTextFormat(Qt::PlainText);
    for (QLabel* l : {m_name, m_about})
        l->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    words->addWidget(m_name);
    words->addWidget(m_about);
    head->addLayout(words, 1);
    lay->addLayout(head);

    auto* row = new QHBoxLayout;
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText("Search textures");
    m_search->setClearButtonEnabled(true);
    m_group = new QComboBox(this);
    m_group->setToolTip("Which textures are shown");
    m_group->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_group->setMinimumContentsLength(6);
    row->addWidget(m_search, 3);
    row->addWidget(m_group, 2);
    lay->addLayout(row);

    m_empty = new QLabel("Open a Minecraft addon, a resource pack or a mod to edit its textures.\n\n"
                         "Works with .mcaddon, .mcpack, .zip and .jar files.", this);
    m_empty->setWordWrap(true);
    m_empty->setAlignment(Qt::AlignCenter);
    lay->addWidget(m_empty, 1);
    m_list = new QListWidget(this);
    m_list->setObjectName("AddonTextures");
    m_list->setViewMode(QListView::IconMode);
    m_list->setResizeMode(QListView::Adjust);
    m_list->setMovement(QListView::Static);
    m_list->setUniformItemSizes(true);
    m_list->setIconSize(QSize(kThumb, kThumb));
    m_list->setGridSize(QSize(kThumb + 20, kThumb + 28));
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->setTextElideMode(Qt::ElideRight);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->installEventFilter(this);
    lay->addWidget(m_list, 1);

    auto* buttons = new QHBoxLayout;
    m_open = new QPushButton("Open Addon…", this);
    m_try = new QPushButton("Try in Minecraft", this);
    m_try->setToolTip("Hands the addon with your textures to the game");
    buttons->addWidget(m_open);
    buttons->addWidget(m_try);
    lay->addLayout(buttons);

    m_loader = new QTimer(this);
    m_loader->setInterval(0);
    connect(m_loader, &QTimer::timeout, this, &AddonPanel::loadSome);
    connect(m_open, &QPushButton::clicked, this, [this] { emit command("open", {}); });
    connect(m_try, &QPushButton::clicked, this, [this] { emit command("try", {}); });
    connect(m_search, &QLineEdit::textChanged, this, &AddonPanel::fill);
    connect(m_group, &QComboBox::activated, this, &AddonPanel::fill);
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* i) { emit command("edit", {i->data(kEntry).toString()}); });
    connect(m_list, &QWidget::customContextMenuRequested, this, &AddonPanel::contextMenu);
    connect(m_list->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] { m_loader->start(); });
    setAddon(nullptr);
}

void AddonPanel::setAddon(const std::shared_ptr<Addon>& addon)
{
    m_addon = addon;
    const bool there = bool(addon);
    for (QWidget* w : std::initializer_list<QWidget*>{m_picture, m_name, m_about, m_search, m_group, m_list, m_try})
        w->setVisible(there);
    m_empty->setVisible(!there);
    m_search->clear();
    m_group->clear();
    m_changed.clear();
    m_list->clear();
    if (!there)
        return;
    m_name->setText(addon->name());
    m_name->setToolTip(QDir::toNativeSeparators(addon->path()));
    const QString version = addon->version();
    m_about->setText(QString("%1%2, %3").arg(addon->edition(), version.isEmpty() ? QString() : " " + version,
                                             addon->textures().size() == 1 ? QString("1 texture") : QString("%1 textures").arg(addon->textures().size())));
    QPixmap icon;
    for (const Addon::Texture& t : addon->textures())
        if (t.group == "Pack Picture" && icon.isNull())
            icon = QPixmap::fromImage(addon->picture(t.entry).scaled(40, 40, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    m_picture->setPixmap(icon);
    m_picture->setVisible(!icon.isNull());
    m_group->addItem("All Textures");
    for (const QString& g : addon->groups())
        m_group->addItem(g, g);
    m_group->addItem("Changed", "*changed");
    const QStringList changed = addon->changed();
    m_changed = QSet<QString>(changed.begin(), changed.end());
    fill();
}

void AddonPanel::fill()
{
    if (!m_addon)
        return;
    const QStringList keep = selected();
    const QString group = m_group->currentData().toString();
    const QStringList words = m_search->text().toLower().split(' ', Qt::SkipEmptyParts);
    m_list->clear();
    QPixmap blank(kThumb, kThumb);
    blank.fill(Qt::transparent);
    const QIcon none(blank);
    for (const Addon::Texture& t : m_addon->textures()) {
        if (group == "*changed" ? !m_changed.contains(t.entry) : !group.isEmpty() && t.group != group)
            continue;
        const QString all = t.entry.toLower().replace('_', ' ') + ' ' + t.entry.toLower();
        if (!std::all_of(words.begin(), words.end(), [&](const QString& w) { return all.contains(w); }))
            continue;
        auto* item = new QListWidgetItem(none, t.name, m_list);
        item->setData(kEntry, t.entry);
        item->setToolTip(t.entry);
        item->setSelected(keep.contains(t.entry));
    }
    m_loader->start();
}

// Pictures come in while nothing else happens, those in sight first.
void AddonPanel::loadSome()
{
    QElapsedTimer clock;
    clock.start();
    const int n = m_list->count();
    const QModelIndex top = m_list->indexAt(QPoint(kThumb / 2, kThumb / 2));
    const int from = top.isValid() ? top.row() : 0;
    for (int k = 0; k < n; ++k) {
        QListWidgetItem* item = m_list->item((from + k) % n);
        if (item->data(kLoaded).toBool())
            continue;
        item->setData(kLoaded, true);
        item->setIcon(QIcon(thumb(item->data(kEntry).toString())));
        if (clock.elapsed() > 12)
            return;
    }
    m_loader->stop();
}

QPixmap AddonPanel::thumb(const QString& entry) const
{
    QPixmap out(kThumb, kThumb);
    out.fill(Qt::transparent);
    QImage img = m_addon->picture(entry);
    QPainter p(&out);
    if (img.isNull()) {
        p.setPen(Look::ui(QColor(150, 150, 150)));
        p.drawText(out.rect(), Qt::AlignCenter, "?");
        return out;
    }
    img = img.copy(QRect(QPoint(), m_addon->frame(entry, img.size())));
    const double k = double(kThumb - 4) / std::max(img.width(), img.height());
    // Small ones grow in whole steps, so that every pixel stays a square.
    const double by = k >= 1 ? std::floor(k) : k;
    const QSize size = (QSizeF(img.size()) * by).toSize().expandedTo(QSize(1, 1));
    const QRect at((kThumb - size.width()) / 2, (kThumb - size.height()) / 2, size.width(), size.height());
    for (int y = 0; y < size.height(); y += 8)
        for (int x = 0; x < size.width(); x += 8)
            p.fillRect(QRect(at.topLeft() + QPoint(x, y), QSize(8, 8)) & at, (x + y) / 8 % 2 ? QColor(112, 112, 112) : QColor(136, 136, 136));
    p.drawImage(at.topLeft(), img.scaled(size, Qt::IgnoreAspectRatio, by >= 1 ? Qt::FastTransformation : Qt::SmoothTransformation));
    if (m_changed.contains(entry)) {
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(30, 30, 30), 1));
        p.setBrush(QColor(80, 200, 120));
        p.drawEllipse(QPointF(kThumb - 7, 7), 4.5, 4.5);
    }
    return out;
}

void AddonPanel::refresh(const QStringList& entries)
{
    if (!m_addon)
        return;
    const QStringList changed = m_addon->changed();
    m_changed = QSet<QString>(changed.begin(), changed.end());
    if (m_group->currentData().toString() == "*changed") {
        fill();
        return;
    }
    for (int i = 0; i < m_list->count(); ++i)
        if (entries.isEmpty() || entries.contains(m_list->item(i)->data(kEntry).toString()))
            m_list->item(i)->setData(kLoaded, false);
    m_loader->start();
}

void AddonPanel::select(const QString& entry)
{
    for (int i = 0; i < m_list->count(); ++i)
        if (m_list->item(i)->data(kEntry).toString() == entry) {
            m_list->setCurrentRow(i);
            m_list->scrollToItem(m_list->item(i));
        }
}

QStringList AddonPanel::selected() const
{
    QStringList out;
    for (const QListWidgetItem* i : m_list->selectedItems())
        out << i->data(kEntry).toString();
    return out;
}

bool AddonPanel::eventFilter(QObject* o, QEvent* e)
{
    if (o == m_list && e->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(e)->key();
        if ((key == Qt::Key_Return || key == Qt::Key_Enter) && !selected().isEmpty()) {
            emit command("edit", selected());
            return true;
        }
    }
    return QWidget::eventFilter(o, e);
}

void AddonPanel::contextMenu(const QPoint& at)
{
    if (!m_list->itemAt(at) || !m_addon)
        return;
    const QStringList chosen = selected();
    QMenu m(this);
    m.addAction(chosen.size() > 1 ? QString("Edit %1 Textures").arg(chosen.size()) : QString("Edit"), this, [&] { emit command("edit", chosen); });
    if (chosen.size() == 1) {
        const QVector<Addon::Shape> shapes = m_addon->shapesFor(chosen.first());
        if (!shapes.isEmpty()) {
            if (shapes.size() > 1) {
                QMenu* on = m.addMenu("Edit on Model");
                for (int i = 0; i < shapes.size(); ++i)
                    on->addAction(QString(shapes[i].label).replace('&', "&&"), this, [this, chosen, i] { emit command(QString("edit:%1").arg(i), chosen); });
            }
            m.addAction("Edit without Model", this, [&] { emit command("edit:flat", chosen); });
        }
        m.addSeparator();
        m.addAction("Replace with Picture…", this, [&] { emit command("replace", chosen); });
        m.addAction("Save Picture As…", this, [&] { emit command("export", chosen); });
    }
    m.addSeparator();
    QAction* back = m.addAction(chosen.size() > 1 ? "Bring Back the Originals" : "Bring Back the Original", this, [&] { emit command("restore", chosen); });
    back->setEnabled(std::any_of(chosen.begin(), chosen.end(), [this](const QString& e) { return m_changed.contains(e); }));
    m.exec(m_list->viewport()->mapToGlobal(at));
}

void AddonPanel::fillPanelMenu(QMenu* menu)
{
    menu->addAction("Open Addon, Resource Pack or Mod…", this, [this] { emit command("open", {}); });
    menu->addAction("Open Addon Folder…", this, [this] { emit command("folder", {}); });
    menu->addAction("Open Player Skin…", this, [this] { emit command("skin", {}); });
    if (!m_addon)
        return;
    menu->addSeparator();
    menu->addAction("Save a Copy of the Addon…", this, [this] { emit command("copy", {}); });
    if (m_addon->java())
        menu->addAction("Make Resource Pack from Changes…", this, [this] { emit command("pack", {}); });
    menu->addAction("Bring Back All Originals…", this, [this] { emit command("restoreAll", {}); })->setEnabled(!m_changed.isEmpty());
    menu->addAction("Show in Folder", this, [this] { emit command("show", {}); });
}
