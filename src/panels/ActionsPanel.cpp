#include "panels/ActionsPanel.h"

#include "Actions.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QSettings>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

QIcon drawn(int kind) // 0 stop, 1 record, 2 play, 3 dialog toggle
{
    QPixmap pm(16, 16);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    switch (kind) {
    case 0: p.setBrush(QColor(210, 210, 210)); p.drawRect(QRectF(4, 4, 8, 8)); break;
    case 1: p.setBrush(QColor(230, 60, 60)); p.drawEllipse(QPointF(8, 8), 4.5, 4.5); break;
    case 2: p.setBrush(QColor(210, 210, 210)); p.drawPolygon(QPolygonF({QPointF(5, 3), QPointF(13, 8), QPointF(5, 13)})); break;
    default:
        p.setPen(QPen(QColor(200, 200, 200), 1));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(2.5, 3.5, 11, 9));
        p.fillRect(QRectF(3, 4, 10, 2), QColor(200, 200, 200));
        break;
    }
    return QIcon(pm);
}

} // namespace

ActionsPanel::ActionsPanel(QWidget* parent)
    : QWidget(parent)
{
    m_tree = new QTreeWidget(this);
    m_tree->setColumnCount(3);
    m_tree->setHeaderHidden(true);
    m_tree->header()->setStretchLastSection(true);
    m_tree->setColumnWidth(0, 26);
    m_tree->setColumnWidth(1, 24);
    m_tree->setIndentation(12);
    m_tree->setTreePosition(2);
    m_tree->setRootIsDecorated(true);

    m_search = new QLineEdit(this);
    m_search->setPlaceholderText("Search actions and steps");
    m_search->setClearButtonEnabled(true);
    connect(m_search, &QLineEdit::textChanged, this, &ActionsPanel::applyFilter);

    auto mk = [this](const QIcon& icon, const QString& tip) {
        auto* b = new QToolButton(this);
        b->setIcon(icon);
        b->setToolTip(tip);
        b->setAutoRaise(true);
        return b;
    };
    m_stop = mk(drawn(0), "Stop playing/recording");
    m_record = mk(drawn(1), "Begin recording into the selected action");
    m_record->setCheckable(true);
    m_play = mk(drawn(2), "Play selection");
    m_newSet = mk(QIcon(":/icons/folder.svg"), "Create new set");
    m_newAction = mk(QIcon(":/icons/layer-new.svg"), "Create new action");
    m_delete = mk(QIcon(":/icons/trash.svg"), "Delete");
    m_menu = mk(QIcon(), "Actions menu");
    m_menu->setText("☰");
    m_menu->setPopupMode(QToolButton::InstantPopup);
    auto* menu = new QMenu(m_menu);
    menu->addAction("Batch…", this, &ActionsPanel::batchRequested);
    menu->addSeparator();
    {
        QAction* tools = menu->addAction("Allow Tool Recording");
        tools->setCheckable(true);
        tools->setChecked(ActionManager::get().toolRecording());
        tools->setToolTip("Also record brush strokes, clicks and drags made with the tools");
        connect(tools, &QAction::toggled, this, [](bool on) { ActionManager::get().setToolRecording(on); });
        menu->addSeparator();
    }
    menu->addAction("Insert Conditional…", this, [this] {
        int s, a, st;
        selection(s, a, st);
        editConditional(s, a, -1);
    });
    menu->addAction("Insert Stop…", this, [this] {
        int s, a, st;
        selection(s, a, st);
        editStop(s, a, -1);
    });
    menu->addSeparator();
    menu->addAction("Load Actions…", this, [this] {
        QSettings st;
        const QString path = QFileDialog::getOpenFileName(this, "Load Actions", st.value("lastDir").toString(), "Actions (*.json *.atn)");
        if (path.isEmpty())
            return;
        QString why;
        if (!ActionManager::get().importFile(path, &why))
            QMessageBox::warning(this, "Load Actions", why);
        else if (!why.isEmpty())
            QMessageBox::information(this, "Load Actions", why);
    });
    menu->addAction("Save Actions…", this, [this] {
        int s, a, st;
        selection(s, a, st);
        if (s < 0) {
            QMessageBox::information(this, "Save Actions", "Select a set to save.");
            return;
        }
        QSettings set;
        const QString path = QFileDialog::getSaveFileName(this, "Save Actions",
            set.value("lastDir").toString() + "/" + ActionManager::get().sets[size_t(s)].name + ".json", "Actions (*.json)");
        QString why;
        if (!path.isEmpty() && !ActionManager::get().exportSet(s, path, &why))
            QMessageBox::warning(this, "Save Actions", why);
    });
    menu->addAction("Reset Actions", this, [this] {
        if (QMessageBox::question(this, "Reset Actions", "Replace all actions with the default set?") == QMessageBox::Yes)
            ActionManager::get().resetToDefaults();
    });
    m_menu->setMenu(menu);

    auto* bottom = new QHBoxLayout;
    bottom->setContentsMargins(2, 0, 2, 0);
    bottom->setSpacing(1);
    for (QToolButton* b : {m_stop, m_record, m_play})
        bottom->addWidget(b);
    bottom->addStretch();
    for (QToolButton* b : {m_newSet, m_newAction, m_delete, m_menu})
        bottom->addWidget(b);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 2);
    lay->setSpacing(2);
    lay->addWidget(m_search);
    lay->addWidget(m_tree, 1);
    lay->addLayout(bottom);

    ActionManager& am = ActionManager::get();
    connect(&am, &ActionManager::changed, this, &ActionsPanel::rebuild);
    connect(&am, &ActionManager::recordingChanged, this, [this](bool on) {
        const QSignalBlocker b(m_record);
        m_record->setChecked(on);
        rebuild();
    });
    connect(m_stop, &QToolButton::clicked, this, [] {
        if (ActionManager::get().recording())
            ActionManager::get().stopRecording();
    });
    connect(m_record, &QToolButton::clicked, this, [this](bool on) {
        ActionManager& m = ActionManager::get();
        if (!on) {
            m.stopRecording();
            return;
        }
        int s, a, st;
        selection(s, a, st);
        if (a < 0) {
            newAction();
            return;
        }
        m.startRecording(s, a);
    });
    connect(m_play, &QToolButton::clicked, this, [this] {
        int s, a, st;
        selection(s, a, st);
        if (a >= 0)
            emit playRequested(s, a, std::max(0, st));
    });
    connect(m_newSet, &QToolButton::clicked, this, [this] {
        bool ok;
        const QString name = QInputDialog::getText(this, "New Set", "Name:", QLineEdit::Normal,
                                                   QString("Set %1").arg(ActionManager::get().sets.size() + 1), &ok);
        if (!ok || name.isEmpty())
            return;
        ActionManager::get().sets.push_back({name, {}});
        ActionManager::get().notifyChanged();
    });
    connect(m_newAction, &QToolButton::clicked, this, &ActionsPanel::newAction);
    connect(m_delete, &QToolButton::clicked, this, [this] {
        int s, a, st;
        selection(s, a, st);
        ActionManager& m = ActionManager::get();
        if (s < 0 || m.recording())
            return;
        auto& set = m.sets[size_t(s)];
        if (a < 0) {
            if (QMessageBox::question(this, "Delete", QString("Delete the set \"%1\" and all its actions?").arg(set.name)) != QMessageBox::Yes)
                return;
            m.sets.erase(m.sets.begin() + s);
        } else if (st < 0) {
            if (QMessageBox::question(this, "Delete", QString("Delete the action \"%1\"?").arg(set.actions[size_t(a)].name)) != QMessageBox::Yes)
                return;
            set.actions.erase(set.actions.begin() + a);
        } else {
            auto& steps = set.actions[size_t(a)].steps;
            steps.erase(steps.begin() + st);
        }
        m.notifyChanged();
    });
    connect(m_tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* it, int col) {
        if (m_rebuilding || col != 0)
            return;
        const QList<QVariant> path = it->data(0, Qt::UserRole).toList();
        if (path.size() != 3)
            return;
        ActionManager::get().sets[size_t(path[0].toInt())].actions[size_t(path[1].toInt())].steps[size_t(path[2].toInt())].enabled =
            it->checkState(0) == Qt::Checked;
        ActionManager::get().save();
    });
    connect(m_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* it, int col) {
        if (col != 1)
            return;
        const QList<QVariant> path = it->data(0, Qt::UserRole).toList();
        if (path.size() != 3)
            return;
        ActionStep& st = ActionManager::get().sets[size_t(path[0].toInt())].actions[size_t(path[1].toInt())].steps[size_t(path[2].toInt())];
        if (st.type == "tool" || st.type == "unsupported" || st.type == "if" || st.type == "stop" || st.type == "script")
            return;
        st.dialog = !st.dialog;
        ActionManager::get().notifyChanged();
    });
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* it, int col) {
        if (col != 2)
            return;
        const QList<QVariant> path = it->data(0, Qt::UserRole).toList();
        ActionManager& m = ActionManager::get();
        bool ok;
        if (path.size() == 1) {
            const QString n = QInputDialog::getText(this, "Set Name", "Name:", QLineEdit::Normal, m.sets[size_t(path[0].toInt())].name, &ok);
            if (ok && !n.isEmpty())
                m.sets[size_t(path[0].toInt())].name = n;
        } else if (path.size() == 2) {
            auto& a = m.sets[size_t(path[0].toInt())].actions[size_t(path[1].toInt())];
            const QString n = QInputDialog::getText(this, "Action Name", "Name:", QLineEdit::Normal, a.name, &ok);
            if (ok && !n.isEmpty())
                for (ActionItem& other : m.sets[size_t(path[0].toInt())].actions) // conditional steps follow the new name
                    for (ActionStep& st : other.steps)
                        for (const char* k : {"then", "else"})
                            if (st.type == "if" && st.params[k].toString() == a.name)
                                st.params[k] = n;
            if (ok && !n.isEmpty())
                a.name = n;
        } else if (path.size() == 3) {
            const int s = path[0].toInt(), a = path[1].toInt(), i = path[2].toInt();
            const QString type = m.sets[size_t(s)].actions[size_t(a)].steps[size_t(i)].type;
            if (type == "if")
                editConditional(s, a, i);
            else if (type == "stop")
                editStop(s, a, i);
            return;
        } else
            return;
        m.notifyChanged();
    });
    rebuild();
}

void ActionsPanel::newAction()
{
    int s, a, st;
    selection(s, a, st);
    ActionManager& m = ActionManager::get();
    if (s < 0) {
        if (m.sets.empty())
            m.sets.push_back({"Set 1", {}});
        s = 0;
    }
    bool ok;
    const QString name = QInputDialog::getText(this, "New Action", "Name:", QLineEdit::Normal,
                                               QString("Action %1").arg(m.sets[size_t(s)].actions.size() + 1), &ok);
    if (!ok || name.isEmpty()) {
        const QSignalBlocker b(m_record);
        m_record->setChecked(false);
        return;
    }
    m.sets[size_t(s)].actions.push_back({name, {}});
    m.notifyChanged();
    m.startRecording(s, int(m.sets[size_t(s)].actions.size()) - 1);
}

void ActionsPanel::selection(int& set, int& action, int& step) const
{
    set = action = step = -1;
    const QTreeWidgetItem* it = m_tree->currentItem();
    if (!it)
        return;
    const QList<QVariant> path = it->data(0, Qt::UserRole).toList();
    if (path.size() > 0)
        set = path[0].toInt();
    if (path.size() > 1)
        action = path[1].toInt();
    if (path.size() > 2)
        step = path[2].toInt();
}

void ActionsPanel::rebuild()
{
    m_rebuilding = true;
    // Keep open sets/actions open.
    QSet<QString> open;
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        if ((*it)->isExpanded())
            open.insert((*it)->data(0, Qt::UserRole).toList().size() == 1 ? "s" + (*it)->text(2) : "a" + (*it)->text(2));
    int cs, ca, cst;
    selection(cs, ca, cst);
    m_tree->clear();
    const ActionManager& m = ActionManager::get();
    const QIcon folder(":/icons/folder.svg");
    for (size_t s = 0; s < m.sets.size(); ++s) {
        auto* si = new QTreeWidgetItem(m_tree);
        si->setText(2, m.sets[s].name);
        si->setIcon(2, folder);
        si->setData(0, Qt::UserRole, QVariantList{int(s)});
        si->setExpanded(open.contains("s" + m.sets[s].name) || (s == 0 && open.isEmpty()));
        for (size_t a = 0; a < m.sets[s].actions.size(); ++a) {
            const ActionItem& act = m.sets[s].actions[a];
            auto* ai = new QTreeWidgetItem(si);
            const bool rec = m.recording() && m.recordingSet() == int(s) && m.recordingAction() == int(a);
            ai->setText(2, act.name + (rec ? "  ● recording" : ""));
            ai->setData(0, Qt::UserRole, QVariantList{int(s), int(a)});
            ai->setExpanded(open.contains("a" + act.name) || rec);
            for (size_t i = 0; i < act.steps.size(); ++i) {
                const ActionStep& st = act.steps[i];
                auto* ti = new QTreeWidgetItem(ai);
                ti->setText(2, st.name);
                ti->setFlags(ti->flags() | Qt::ItemIsUserCheckable);
                ti->setCheckState(0, st.enabled ? Qt::Checked : Qt::Unchecked);
                if (st.dialog)
                    ti->setIcon(1, drawn(3));
                ti->setToolTip(1, st.type == "menu" && st.params.isEmpty()
                                      ? "This command shows its window (if it has one) when it plays"
                                      : "Click to show the settings window when this step plays");
                ti->setData(0, Qt::UserRole, QVariantList{int(s), int(a), int(i)});
                if (int(s) == cs && int(a) == ca && int(i) == cst)
                    m_tree->setCurrentItem(ti);
            }
            if (int(s) == cs && int(a) == ca && cst < 0)
                m_tree->setCurrentItem(ai);
        }
        if (int(s) == cs && ca < 0)
            m_tree->setCurrentItem(si);
    }
    m_rebuilding = false;
    applyFilter();
}

void ActionsPanel::applyFilter()
{
    const QString want = m_search->text().trimmed();
    for (int s = 0; s < m_tree->topLevelItemCount(); ++s) {
        QTreeWidgetItem* si = m_tree->topLevelItem(s);
        const bool setHit = si->text(2).contains(want, Qt::CaseInsensitive);
        bool any = setHit;
        for (int a = 0; a < si->childCount(); ++a) {
            QTreeWidgetItem* ai = si->child(a);
            const bool hit = ai->text(2).contains(want, Qt::CaseInsensitive);
            bool stepHit = false;
            for (int i = 0; i < ai->childCount(); ++i) {
                const bool h = ai->child(i)->text(2).contains(want, Qt::CaseInsensitive);
                QFont f = m_tree->font();
                f.setBold(h && !want.isEmpty());
                ai->child(i)->setFont(2, f);
                stepHit |= h;
            }
            ai->setHidden(!setHit && !hit && !stepHit);
            any |= !ai->isHidden();
            if (!want.isEmpty() && stepHit)
                ai->setExpanded(true);
        }
        si->setHidden(!any);
        if (!want.isEmpty() && any)
            si->setExpanded(true);
    }
}

void ActionsPanel::insertStep(const ActionStep& step)
{
    int s, a, st;
    selection(s, a, st);
    if (a < 0)
        return;
    auto& steps = ActionManager::get().sets[size_t(s)].actions[size_t(a)].steps;
    steps.insert(st < 0 ? steps.end() : steps.begin() + st + 1, step);
    ActionManager::get().notifyChanged();
}

void ActionsPanel::editConditional(int s, int a, int step)
{
    ActionManager& m = ActionManager::get();
    if (a < 0) {
        QMessageBox::information(this, "Conditional", "Select the action (or a step in it) that should get the condition.");
        return;
    }
    const QJsonObject now = step < 0 ? QJsonObject() : m.sets[size_t(s)].actions[size_t(a)].steps[size_t(step)].params;
    QDialog dlg(this);
    dlg.setWindowTitle(step < 0 ? "Insert Conditional" : "Conditional");
    auto* cond = new QComboBox(&dlg);
    for (const auto& c : ActionConditions::all())
        cond->addItem(c.text, c.id);
    cond->setCurrentIndex(std::max(0, cond->findData(now["cond"].toString())));
    auto pick = [&](const char* key) {
        auto* c = new QComboBox(&dlg);
        c->addItem("None");
        for (size_t i = 0; i < m.sets[size_t(s)].actions.size(); ++i)
            if (int(i) != a) // an action can't play itself
                c->addItem(m.sets[size_t(s)].actions[i].name);
        const int at = now[key].toString().isEmpty() ? 0 : c->findText(now[key].toString());
        c->setCurrentIndex(std::max(0, at));
        return c;
    };
    QComboBox *then = pick("then"), *other = pick("else");
    auto* form = new QFormLayout(&dlg);
    form->addRow("If:", cond);
    form->addRow("Then play action:", then);
    form->addRow("Else play action:", other);
    auto* tip = new QLabel("Both actions come from the same set. The steps after this one play in either case.", &dlg);
    tip->setWordWrap(true);
    form->addRow(tip);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(box);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QString t = then->currentIndex() ? then->currentText() : QString(), e = other->currentIndex() ? other->currentText() : QString();
    ActionStep st{"if", "", "If " + cond->currentText().toLower().replace("rgb", "RGB").replace("cmyk", "CMYK").replace(" lab", " Lab"),
                  {{"cond", cond->currentData().toString()}, {"then", t}, {"else", e}}, true, false};
    if (!t.isEmpty())
        st.name += ": " + t;
    if (!e.isEmpty())
        st.name += (t.isEmpty() ? ": nothing, else " : ", else ") + e;
    if (step < 0) {
        insertStep(st);
    } else {
        st.enabled = m.sets[size_t(s)].actions[size_t(a)].steps[size_t(step)].enabled;
        m.sets[size_t(s)].actions[size_t(a)].steps[size_t(step)] = st;
        m.notifyChanged();
    }
}

void ActionsPanel::editStop(int s, int a, int step)
{
    ActionManager& m = ActionManager::get();
    if (a < 0) {
        QMessageBox::information(this, "Stop", "Select the action (or a step in it) that should stop.");
        return;
    }
    const QJsonObject now = step < 0 ? QJsonObject() : m.sets[size_t(s)].actions[size_t(a)].steps[size_t(step)].params;
    QDialog dlg(this);
    dlg.setWindowTitle(step < 0 ? "Insert Stop" : "Stop");
    auto* text = new QPlainTextEdit(now["text"].toString(), &dlg);
    text->setPlaceholderText("The message to show when the action gets here");
    auto* go = new QCheckBox("Allow Continue", &dlg);
    go->setChecked(now["continue"].toBool());
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    auto* lay = new QVBoxLayout(&dlg);
    lay->addWidget(new QLabel("Message:", &dlg));
    lay->addWidget(text);
    lay->addWidget(go);
    lay->addWidget(box);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const ActionStep st{"stop", "", "Stop: " + text->toPlainText().simplified().left(40), {{"text", text->toPlainText()}, {"continue", go->isChecked()}}, true, false};
    if (step < 0) {
        insertStep(st);
    } else {
        m.sets[size_t(s)].actions[size_t(a)].steps[size_t(step)] = st;
        m.notifyChanged();
    }
}
