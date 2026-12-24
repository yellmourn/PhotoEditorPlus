#include "HistoryPanel.h"
#include "looks/Look.h"
#include "looks/Icons.h"

#include "Compositor.h"
#include "Document.h"
#include "Preferences.h"
#include "QuickThumb.h"

#include <QSettings>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QLabel>
#include <QListWidget>
#include <QSlider>
#include "UiStyle.h"
#include <QMenu>
#include <QPainter>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
// A state of a document with several pages brings the notes and guides of all of them.
Document* withPages(Document* copy, const Document* from)
{
    if (copy && copy->hasPages())
        copy->takeExtras(*from);
    return copy;
}

enum Role { KindRole = Qt::UserRole + 1, IndexRole };
enum Kind { SnapshotItem = 0, StepItem = 1, SeparatorItem = 2 };

QIcon stateThumb(const Document::HistoryEntry& packedState)
{
    const Document::HistoryEntry e = Document::unpacked(packedState);
    const int px = 28;
    QImage img = Compositor::render(*e.root, e.size);
    QPixmap pm(px, px);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    QSize s = e.size.scaled(px - 2, px - 2, Qt::KeepAspectRatio);
    s = s.expandedTo(QSize(1, 1));
    const QRect r((px - s.width()) / 2, (px - s.height()) / 2, s.width(), s.height());
    p.fillRect(r, QColor(255, 255, 255));
    p.drawImage(r, quickThumb(img, s));
    p.setPen(Look::ui(QColor(0x18, 0x18, 0x18)));
    p.drawRect(r.adjusted(0, 0, -1, -1));
    return QIcon(pm);
}

QToolButton* footButton(const QString& icon, const QString& tip, QWidget* parent)
{
    auto* b = new QToolButton(parent);
    b->setIcon(Icons::get(icon));
    b->setIconSize(QSize(16, 16));
    b->setAutoRaise(true);
    b->setToolTip(tip);
    return b;
}
} // namespace

HistoryPanel::HistoryPanel(QWidget* parent)
    : QWidget(parent)
{
    m_list = new QListWidget(this);
    m_thumbTimer = new QTimer(this);
    m_thumbTimer->setSingleShot(true);
    m_thumbTimer->setInterval(150);
    connect(m_thumbTimer, &QTimer::timeout, this, &HistoryPanel::fillThumbs);
    m_list->setStyleSheet("QListWidget { background: #262626; border: none; }"
                          "QListWidget::item { padding: 3px; }"
                          "QListWidget::item:selected { background: #4a4a4a; color: white; }");
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->setIconSize(QSize(28, 28));
    connect(m_list, &QListWidget::customContextMenuRequested, this, &HistoryPanel::contextMenu);
    connect(m_list, &QListWidget::itemClicked, this, &HistoryPanel::activate);
    connect(m_list, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* item) {
        if (!m_updating)
            activate(item);
    });
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        if (item && item->data(KindRole).toInt() == SnapshotItem)
            renameSnapshot(item->data(IndexRole).toInt());
    });

    auto* foot = new QWidget(this);
    foot->setStyleSheet("background: #2b2b2b;");
    auto* fl = new QHBoxLayout(foot);
    fl->setContentsMargins(4, 2, 4, 2);
    fl->setSpacing(2);
    fl->addStretch();
    m_newDocBtn = footButton(":/icons/doc-from-state.svg", "Create new document from current state", foot);
    m_snapBtn = footButton(":/icons/camera.svg", "Create new snapshot (Alt-click to name it)", foot);
    m_deleteBtn = footButton(":/icons/trash.svg", "Delete current state", foot);
    fl->addWidget(m_newDocBtn);
    fl->addWidget(m_snapBtn);
    fl->addWidget(m_deleteBtn);
    connect(m_newDocBtn, &QToolButton::clicked, this, &HistoryPanel::newDocumentFromState);
    connect(m_snapBtn, &QToolButton::clicked, this, [this] {
        newSnapshot(Preferences::get().historyNewSnapshotDialog
                    || (QApplication::keyboardModifiers() & Qt::AltModifier));
    });
    connect(m_deleteBtn, &QToolButton::clicked, this, &HistoryPanel::deleteCurrent);

    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    m_foot = foot;
    m_position = new QWidget(this);
    auto* pos = new QHBoxLayout(m_position);
    pos->setContentsMargins(10, 8, 9, 6);
    pos->setSpacing(10);
    pos->addWidget(new QLabel("Position:", m_position));
    m_slider = new QSlider(Qt::Horizontal, m_position);
    pos->addWidget(m_slider, 1);
    connect(m_slider, &QSlider::valueChanged, this, [this](int v) {
        if (!m_updating && m_doc && v != m_doc->historyIndex())
            m_doc->jumpToHistory(v);
    });
    m_undoRow = new QWidget(this);
    auto* ur = new QHBoxLayout(m_undoRow);
    ur->setContentsMargins(2, 2, 2, 2);
    ur->setSpacing(1);
    m_undoBtn = footButton(":/icons/cmd-undo.svg", "Undo", m_undoRow);
    m_redoBtn = footButton(":/icons/cmd-redo.svg", "Redo", m_undoRow);
    ur->addWidget(m_undoBtn);
    ur->addWidget(m_redoBtn);
    ur->addStretch();
    connect(m_undoBtn, &QToolButton::clicked, this, [this] { if (m_doc) m_doc->undo(); });
    connect(m_redoBtn, &QToolButton::clicked, this, [this] { if (m_doc) m_doc->redo(); });
    lay->addWidget(m_position);
    lay->addWidget(m_list, 1);
    lay->addWidget(foot);
    lay->addWidget(m_undoRow);
    connect(Look::notifier(), &Look::Notifier::changed, this, &HistoryPanel::applyLook);
    applyLook();
}

void HistoryPanel::applyLook()
{
    const bool paintNet = Look::style() == UiStyle::PaintNet;
    m_foot->setVisible(!paintNet);
    m_undoRow->setVisible(paintNet);
    m_position->setVisible(Look::style() == UiStyle::Affinity);
    m_list->setStyleSheet(paintNet ? QString("QListWidget { background: #262626; border: none; } QListWidget::item { padding: 1px; color: black; }"
                                             "QListWidget::item:selected { background: #d2d7e3; border: 1px solid #409ae1; color: black; }")
                                   : QString("QListWidget { background: #262626; border: none; }"
                                             "QListWidget::item { padding: 3px; }"
                                             "QListWidget::item:selected { background: #4a4a4a; color: white; }"));
    if (m_doc)
        rebuild();
}

void HistoryPanel::setDocument(Document* doc)
{
    disconnect(m_conn);
    m_doc = doc;
    if (doc)
        m_conn = connect(doc, &Document::historyChanged, this, &HistoryPanel::rebuild);
    rebuild();
}

void HistoryPanel::activate(QListWidgetItem* item)
{
    if (!item || !m_doc || m_updating)
        return;
    const int idx = item->data(IndexRole).toInt();
    switch (item->data(KindRole).toInt()) {
    case SnapshotItem:
        if (m_doc->activeSnapshot() != idx)
            m_doc->restoreSnapshot(idx);
        break;
    case StepItem:
        if (m_doc->activeSnapshot() >= 0 || m_doc->historyIndex() != idx)
            m_doc->jumpToHistory(idx);
        break;
    default:
        break;
    }
}

void HistoryPanel::rebuild()
{
    m_updating = true;
    m_list->clear();
    const bool on = m_doc != nullptr;
    m_newDocBtn->setEnabled(on);
    m_snapBtn->setEnabled(on);
    m_deleteBtn->setEnabled(on);
    m_undoBtn->setEnabled(on && m_doc->canUndo());
    m_redoBtn->setEnabled(on && m_doc->canRedo());
    m_slider->setEnabled(on);
    m_slider->setRange(0, on ? std::max(0, int(m_doc->history().size()) - 1) : 0);
    m_slider->setValue(on ? m_doc->historyIndex() : 0);
    if (m_doc) {
        QListWidgetItem* current = nullptr;
        const QIcon brush = Icons::get(":/icons/history-brush.svg");
        const auto& all = m_doc->snapshots();
        // The other styles leave out the snapshot made on opening, until there are more.
        const bool plain = !Look::standard() && all.size() == 1 && m_doc->activeSnapshot() < 0;
        const std::decay_t<decltype(all)> none;
        const auto& snaps = plain ? none : all;
        for (auto it = m_snapThumbs.begin(); it != m_snapThumbs.end();)
            it = it->second.first.expired() ? m_snapThumbs.erase(it) : std::next(it);
        for (size_t i = 0; i < snaps.size(); ++i) {
            // Snapshots never change: make each preview once (it renders the whole picture).
            const LayerPtr& sroot = snaps[i].state.root;
            auto sit = m_snapThumbs.find(sroot.get());
            if (sit == m_snapThumbs.end() || sit->second.first.lock() != sroot)
                sit = m_snapThumbs.insert_or_assign(sroot.get(), std::make_pair(std::weak_ptr<Layer>(sroot), stateThumb(snaps[i].state))).first;
            auto* item = new QListWidgetItem(sit->second.second, snaps[i].name, m_list);
            item->setData(KindRole, SnapshotItem);
            item->setData(IndexRole, int(i));
            QString tip = "Snapshot. Double-click to rename.";
            if (int(i) == m_doc->historySourceSnapshot()) {
                QFont f = item->font();
                f.setUnderline(true);
                item->setFont(f);
                tip += "\nHistory Brush source";
            }
            item->setToolTip(tip);
            if (int(i) == m_doc->activeSnapshot())
                current = item;
        }
        if (!snaps.empty()) {
            auto* sep = new QListWidgetItem(m_list);
            sep->setData(KindRole, SeparatorItem);
            sep->setFlags(Qt::NoItemFlags);
            sep->setSizeHint(QSize(10, 5));
            sep->setBackground(Look::ui(QColor(0x3a, 0x3a, 0x3a)));
        }
        const auto& h = m_doc->history();
        const bool nonLinear = Preferences::get().historyNonLinear;
        const bool thumbs = QSettings().value("history/thumbs", false).toBool();
        const bool compact = QSettings().value("history/compact", false).toBool();
        for (size_t i = 0; i < h.size(); ++i) {
            auto* item = new QListWidgetItem(h[i].name, m_list);
            item->setData(KindRole, StepItem);
            item->setData(IndexRole, int(i));
            const bool source = m_doc->historySourceSnapshot() < 0 && int(i) == m_doc->historySource();
            if (thumbs) {
                auto it = m_thumbs.find(h[i].root.get());
                item->setIcon(it != m_thumbs.end() ? it->second : QIcon());
                if (source) {
                    QFont f = item->font();
                    f.setUnderline(true);
                    item->setFont(f);
                }
            } else {
                item->setIcon(source ? brush : QIcon());
            }
            if (compact) {
                QFont f = item->font();
                f.setPointSizeF(f.pointSizeF() * 0.9);
                item->setFont(f);
                item->setSizeHint(QSize(10, thumbs ? 24 : 17));
            }
            if (source)
                item->setToolTip("History Brush source");
            if (!nonLinear && int(i) > m_doc->historyIndex() && m_doc->activeSnapshot() < 0)
                item->setForeground(Look::ui(QColor(0x70, 0x70, 0x70))); // steps you can redo
            if (m_doc->activeSnapshot() >= 0 && !nonLinear)
                item->setForeground(Look::ui(QColor(0x70, 0x70, 0x70)));
            if (m_doc->activeSnapshot() < 0 && int(i) == m_doc->historyIndex())
                current = item;
        }
        const int icon = thumbs ? (compact ? 22 : 28) : (snaps.empty() ? 16 : 28);
        m_list->setIconSize(QSize(icon, icon));
        m_list->setSpacing(compact ? 0 : 1);
        if (thumbs)
            m_thumbTimer->start();
        if (current) {
            m_list->setCurrentItem(current);
            m_list->scrollToItem(current);
        }
    }
    m_updating = false;
}

void HistoryPanel::contextMenu(const QPoint& pos)
{
    if (!m_doc)
        return;
    QListWidgetItem* item = m_list->itemAt(pos);
    QMenu menu(this);
    if (item && item->data(KindRole).toInt() == StepItem) {
        const int row = item->data(IndexRole).toInt();
        menu.addAction(Icons::get(":/icons/history-brush.svg"), "Set Source for History Brush",
                       [this, row] { m_doc->setHistorySource(row); });
        menu.addAction("New Snapshot from This Step", [this, row] {
            m_doc->newSnapshot(m_doc->nextSnapshotName(), row);
        });
        menu.addAction("New Document from This Step", [this, row] {
            if (const auto* e = m_doc->stateAt(row, -1))
                emit newDocumentRequested(withPages(Document::fromState(*e, e->name, nullptr), m_doc));
        });
        QAction* del = menu.addAction("Delete", [this, row] { m_doc->deleteHistoryStep(row); });
        del->setEnabled(row > 0);
    } else if (item && item->data(KindRole).toInt() == SnapshotItem) {
        const int idx = item->data(IndexRole).toInt();
        menu.addAction(Icons::get(":/icons/history-brush.svg"), "Set Source for History Brush",
                       [this, idx] { m_doc->setHistorySourceSnapshot(idx); });
        menu.addAction("Rename Snapshot...", [this, idx] { renameSnapshot(idx); });
        menu.addAction("New Document from Snapshot", [this, idx] {
            if (const auto* e = m_doc->stateAt(-1, idx))
                emit newDocumentRequested(withPages(Document::fromState(*e, m_doc->snapshots()[size_t(idx)].name, nullptr), m_doc));
        });
        menu.addAction("Delete Snapshot", [this, idx] { m_doc->deleteSnapshot(idx); });
    } else {
        fillPanelMenu(&menu);
    }
    menu.exec(m_list->viewport()->mapToGlobal(pos));
}

void HistoryPanel::fillPanelMenu(QMenu* menu)
{
    Document* d = m_doc;
    QAction* a = menu->addAction("Step Forward", [this] {
        if (m_doc)
            m_doc->redo();
    });
    a->setEnabled(d && d->canRedo());
    a = menu->addAction("Step Backward", [this] {
        if (m_doc)
            m_doc->undo();
    });
    a->setEnabled(d && (d->canUndo() || d->activeSnapshot() >= 0));
    menu->addSeparator();
    a = menu->addAction("New Snapshot...", [this] { newSnapshot(true); });
    a->setEnabled(d);
    a = menu->addAction("Delete", [this] { deleteCurrent(); });
    a->setEnabled(d);
    a = menu->addAction("Clear History", [this] {
        if (m_doc)
            m_doc->clearHistory();
    });
    a->setEnabled(d && d->history().size() > 1);
    menu->addSeparator();
    a = menu->addAction("New Document", [this] { newDocumentFromState(); });
    a->setEnabled(d);
    menu->addSeparator();
    menu->addAction("History Options...", [this] { historyOptions(); });
    a = menu->addAction("Show Step Thumbnails", [this](bool on) {
        QSettings().setValue("history/thumbs", on);
        rebuild();
    });
    a->setCheckable(true);
    a->setChecked(QSettings().value("history/thumbs", false).toBool());
    a = menu->addAction("Compact View", [this](bool on) {
        QSettings().setValue("history/compact", on);
        rebuild();
    });
    a->setCheckable(true);
    a->setChecked(QSettings().value("history/compact", false).toBool());
    menu->addSeparator();
}

void HistoryPanel::newSnapshot(bool askName)
{
    if (!m_doc)
        return;
    QString name = m_doc->nextSnapshotName();
    int from = 0; // 0 full document, 1 merged layers
    if (askName) {
        QDialog dlg(this);
        dlg.setWindowTitle("New Snapshot");
        auto* form = new QFormLayout(&dlg);
        auto* nameEdit = new QLineEdit(name, &dlg);
        auto* fromBox = new QComboBox(&dlg);
        fromBox->addItems({"Full Document", "Merged Layers"});
        form->addRow("Name:", nameEdit);
        form->addRow("From:", fromBox);
        auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        form->addRow(bb);
        connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        nameEdit->selectAll();
        if (dlg.exec() != QDialog::Accepted)
            return;
        if (!nameEdit->text().trimmed().isEmpty())
            name = nameEdit->text().trimmed();
        from = fromBox->currentIndex();
    }
    m_doc->newSnapshot(name, -1, from == 1);
}

void HistoryPanel::deleteCurrent()
{
    if (!m_doc)
        return;
    QListWidgetItem* item = m_list->currentItem();
    if (!item)
        return;
    const int idx = item->data(IndexRole).toInt();
    if (item->data(KindRole).toInt() == SnapshotItem)
        m_doc->deleteSnapshot(idx);
    else if (item->data(KindRole).toInt() == StepItem)
        m_doc->deleteHistoryStep(idx);
}

void HistoryPanel::newDocumentFromState()
{
    if (!m_doc)
        return;
    const int snap = m_doc->activeSnapshot();
    const auto* e = m_doc->stateAt(m_doc->historyIndex(), snap);
    if (!e)
        return;
    const QString name = snap >= 0 ? m_doc->snapshots()[size_t(snap)].name : e->name;
    emit newDocumentRequested(withPages(Document::fromState(*e, name, nullptr), m_doc));
}

void HistoryPanel::renameSnapshot(int index)
{
    if (!m_doc || index < 0 || index >= int(m_doc->snapshots().size()))
        return;
    bool ok = false;
    const QString n = QInputDialog::getText(this, "Rename Snapshot", "Name:", QLineEdit::Normal,
                                            m_doc->snapshots()[size_t(index)].name, &ok);
    if (ok)
        m_doc->renameSnapshot(index, n);
}

void HistoryPanel::historyOptions()
{
    Prefs p = Preferences::get();
    QDialog dlg(this);
    dlg.setWindowTitle("History Options");
    auto* v = new QVBoxLayout(&dlg);
    auto* first = new QCheckBox("Automatically Create First Snapshot", &dlg);
    auto* onSave = new QCheckBox("Automatically Create New Snapshot When Saving", &dlg);
    auto* nonLinear = new QCheckBox("Allow Non-Linear History", &dlg);
    auto* dialog = new QCheckBox("Show New Snapshot Dialog by Default", &dlg);
    first->setChecked(p.historyFirstSnapshot);
    onSave->setChecked(p.historySnapshotOnSave);
    nonLinear->setChecked(p.historyNonLinear);
    dialog->setChecked(p.historyNewSnapshotDialog);
    nonLinear->setToolTip("When on, going back to an earlier step and making a change keeps the later steps "
                          "instead of throwing them away.");
    for (QWidget* w : {static_cast<QWidget*>(first), static_cast<QWidget*>(onSave),
                       static_cast<QWidget*>(nonLinear), static_cast<QWidget*>(dialog)})
        v->addWidget(w);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    v->addWidget(bb);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return;
    p.historyFirstSnapshot = first->isChecked();
    p.historySnapshotOnSave = onSave->isChecked();
    p.historyNonLinear = nonLinear->isChecked();
    p.historyNewSnapshotDialog = dialog->isChecked();
    Preferences::instance()->set(p);
    rebuild();
}

void HistoryPanel::fillThumbs()
{
    if (!m_doc)
        return;
    // Drop thumbnails of states that are gone, then make a few missing ones.
    const auto& h = m_doc->history();
    std::map<const void*, QIcon> keep;
    for (const auto& e : h) {
        auto it = m_thumbs.find(e.root.get());
        if (it != m_thumbs.end())
            keep.insert(*it);
    }
    m_thumbs.swap(keep);
    int made = 0;
    for (int row = 0; row < m_list->count() && made < 3; ++row) {
        QListWidgetItem* item = m_list->item(row);
        if (item->data(KindRole).toInt() != StepItem)
            continue;
        const int i = item->data(IndexRole).toInt();
        if (i < 0 || i >= int(h.size()))
            continue;
        const void* key = h[size_t(i)].root.get();
        auto it = m_thumbs.find(key);
        if (it == m_thumbs.end()) {
            it = m_thumbs.emplace(key, stateThumb(h[size_t(i)])).first;
            ++made;
        }
        item->setIcon(it->second);
    }
    if (made > 0)
        m_thumbTimer->start();
}
