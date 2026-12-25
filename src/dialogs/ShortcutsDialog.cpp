#include "dialogs/ShortcutsDialog.h"

#include "Shortcuts.h"
#include "Tools.h"

#include <QAction>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTextStream>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace {
constexpr int kIdRole = Qt::UserRole + 1;

struct Entry {
    QString key;       // "menu:..." or "tool:..."
    QString section;   // top menu or "Tools"
    QString label;
    QList<QKeySequence> current;
    QList<QKeySequence> defaults;
};

QList<Entry> allEntries()
{
    QList<Entry> out;
    for (const auto& c : Shortcuts::menuCommands()) {
        // Where the command stands now; its id only says where it was made.
        QStringList path = Shortcuts::menusOf(c.action);
        path << Shortcuts::cleanText(c.action->text());
        if (path.size() < 2)
            path = {c.id.section('/', 0, 0), c.id.section('/', 1).replace("/", " > ")};
        const QString top = path.takeFirst();
        out.push_back({"menu:" + c.id, top, path.join(" > "), c.action->shortcuts(), c.defaults});
    }
    QStringList tops; // one menu after the other
    for (const Entry& e : std::as_const(out))
        if (!tops.contains(e.section))
            tops << e.section;
    std::stable_sort(out.begin(), out.end(), [&tops](const Entry& a, const Entry& b) { return tops.indexOf(a.section) < tops.indexOf(b.section); });
    for (const auto& g : toolGroups())
        for (const auto& v : g.items) {
            if (!v.implemented)
                continue;
            QList<QKeySequence> cur, def;
            const QString k = Shortcuts::toolKey(v);
            if (!k.isEmpty())
                cur << QKeySequence(k);
            const QString dk = Shortcuts::defaultToolKey(v);
            if (!dk.isEmpty())
                def << QKeySequence(dk);
            out.push_back({"tool:" + v.name, "Tools", v.name, cur, def});
        }
    return out;
}

QString keysText(const QList<QKeySequence>& keys)
{
    QStringList t;
    for (const auto& k : keys)
        t << k.toString(QKeySequence::NativeText);
    return t.join(", ");
}
} // namespace

ShortcutsDialog::ShortcutsDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle("Keyboard Shortcuts");
    resize(720, 600);
    m_mode = new QComboBox(this);
    m_mode->addItems({"Application Menus", "Tools"});
    m_filter = new QLineEdit(this);
    m_filter->setPlaceholderText("Search commands or keys");
    m_filter->setClearButtonEnabled(true);
    m_tree = new QTreeWidget(this);
    m_tree->setStyleSheet("QTreeView::item { min-height: 21px; }");
    m_tree->setColumnCount(2);
    m_tree->setHeaderLabels({"Command", "Shortcut"});
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->resizeSection(1, 200);
    m_edit = new QKeySequenceEdit(this);
    m_accept = new QPushButton("Accept", this);
    m_default = new QPushButton("Use Default", this);
    m_remove = new QPushButton("Remove Shortcut", this);
    m_info = new QLabel(this);
    m_info->setWordWrap(true);
    auto* summarize = new QPushButton("Summarize…", this);
    auto* resetAll = new QPushButton("Reset All", this);

    auto* top = new QHBoxLayout;
    top->addWidget(new QLabel("Shortcuts For:", this));
    top->addWidget(m_mode);
    top->addWidget(m_filter, 1);
    auto* editRow = new QHBoxLayout;
    editRow->addWidget(new QLabel("Shortcut:", this));
    editRow->addWidget(m_edit, 1);
    editRow->addWidget(m_accept);
    editRow->addWidget(m_default);
    editRow->addWidget(m_remove);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->addButton(summarize, QDialogButtonBox::ActionRole);
    buttons->addButton(resetAll, QDialogButtonBox::ResetRole);
    auto* lay = new QVBoxLayout(this);
    lay->addLayout(top);
    lay->addWidget(m_tree, 1);
    lay->addLayout(editRow);
    lay->addWidget(m_info);
    lay->addWidget(buttons);

    connect(m_mode, &QComboBox::currentIndexChanged, this, [this] { fill(); });
    connect(m_filter, &QLineEdit::textChanged, this, [this] { fill(); });
    connect(m_tree, &QTreeWidget::currentItemChanged, this, [this] { onSelected(); });
    connect(m_edit, &QKeySequenceEdit::keySequenceChanged, this, [this](const QKeySequence& k) {
        // Keep just the first key press (no multi-key chords).
        if (k.count() > 1) {
            QSignalBlocker b(m_edit);
            m_edit->setKeySequence(QKeySequence(k[0]));
        }
        const QString id = m_tree->currentItem() ? m_tree->currentItem()->data(0, kIdRole).toString() : QString();
        const QString c = conflictFor(id, m_edit->keySequence());
        m_info->setText(c.isEmpty() ? QString() : QString("<b>%1</b> is already used by %2. Accepting will take it "
                                                         "away from there.")
                                                      .arg(m_edit->keySequence().toString(QKeySequence::NativeText), c));
    });
    connect(m_accept, &QPushButton::clicked, this, &ShortcutsDialog::acceptKey);
    connect(m_remove, &QPushButton::clicked, this, [this] {
        if (auto* it = m_tree->currentItem()) {
            m_pending[it->data(0, kIdRole).toString()] = {};
            fill();
        }
    });
    connect(m_default, &QPushButton::clicked, this, [this] {
        auto* it = m_tree->currentItem();
        if (!it)
            return;
        const QString id = it->data(0, kIdRole).toString();
        for (const Entry& e : allEntries())
            if (e.key == id)
                m_pending[id] = e.defaults;
        fill();
    });
    connect(summarize, &QPushButton::clicked, this, &ShortcutsDialog::summarize);
    connect(resetAll, &QPushButton::clicked, this, [this] {
        for (const Entry& e : allEntries())
            m_pending[e.key] = e.defaults;
        fill();
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &ShortcutsDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    fill();
}

void ShortcutsDialog::fill()
{
    const QString selected = m_tree->currentItem() ? m_tree->currentItem()->data(0, kIdRole).toString() : QString();
    const bool tools = m_mode->currentIndex() == 1;
    const QString filter = m_filter->text().trimmed();
    m_tree->clear();
    QHash<QString, QTreeWidgetItem*> sections;
    QTreeWidgetItem* toSelect = nullptr;
    for (const Entry& e : allEntries()) {
        if (e.key.startsWith("tool:") != tools)
            continue;
        const QList<QKeySequence> keys = m_pending.value(e.key, e.current);
        const QString text = keysText(keys);
        if (!filter.isEmpty() && !e.label.contains(filter, Qt::CaseInsensitive) &&
            !text.contains(filter, Qt::CaseInsensitive))
            continue;
        QTreeWidgetItem* parent = nullptr;
        if (!tools) {
            parent = sections.value(e.section);
            if (!parent) {
                parent = new QTreeWidgetItem(m_tree, {e.section});
                parent->setFlags(Qt::ItemIsEnabled);
                parent->setExpanded(!filter.isEmpty());
                sections.insert(e.section, parent);
            }
        }
        auto* item = parent ? new QTreeWidgetItem(parent, {e.label, text}) : new QTreeWidgetItem(m_tree, {e.label, text});
        item->setData(0, kIdRole, e.key);
        if (keys != e.defaults) {
            QFont f = item->font(0);
            f.setBold(true);
            item->setFont(0, f);
            item->setToolTip(0, "Changed from the default (" + keysText(e.defaults) + ")");
        }
        if (e.key == selected)
            toSelect = item;
    }
    if (toSelect) {
        if (toSelect->parent())
            toSelect->parent()->setExpanded(true);
        m_tree->setCurrentItem(toSelect);
    }
    onSelected();
}

void ShortcutsDialog::onSelected()
{
    auto* it = m_tree->currentItem();
    const bool ok = it && !it->data(0, kIdRole).toString().isEmpty();
    m_edit->setEnabled(ok);
    m_accept->setEnabled(ok);
    m_default->setEnabled(ok);
    m_remove->setEnabled(ok);
    QSignalBlocker b(m_edit);
    m_edit->setKeySequence(ok ? QKeySequence(it->text(1).split(", ").value(0), QKeySequence::NativeText) : QKeySequence());
    m_info->setText(m_mode->currentIndex() == 1 ? "Tools use a single letter. Shift + the letter switches between "
                                                  "the tools that share it."
                                                : QString());
}

QString ShortcutsDialog::conflictFor(const QString& id, const QKeySequence& key) const
{
    if (key.isEmpty())
        return {};
    const bool tool = id.startsWith("tool:");
    for (const Entry& e : allEntries()) {
        if (e.key == id)
            continue;
        // Tools sharing a letter is normal (they form a group), so only menus clash with each other or with tools.
        if (tool && e.key.startsWith("tool:"))
            continue;
        if (m_pending.value(e.key, e.current).contains(key))
            return (e.key.startsWith("tool:") ? "the " : e.section + " > ") + e.label;
    }
    return {};
}

void ShortcutsDialog::acceptKey()
{
    auto* it = m_tree->currentItem();
    if (!it)
        return;
    const QString id = it->data(0, kIdRole).toString();
    QKeySequence key = m_edit->keySequence();
    if (id.startsWith("tool:") && !key.isEmpty()) {
        const QString t = key.toString(QKeySequence::PortableText);
        if (t.size() != 1 || !t[0].isLetter()) {
            m_info->setText("Tools need a single letter (A to Z) without Ctrl, Alt or Shift.");
            return;
        }
    }
    // Take the key away from whatever used it.
    if (!key.isEmpty())
        for (const Entry& e : allEntries()) {
            if (e.key == id || (id.startsWith("tool:") && e.key.startsWith("tool:")))
                continue;
            QList<QKeySequence> keys = m_pending.value(e.key, e.current);
            if (keys.removeAll(key) > 0)
                m_pending[e.key] = keys;
        }
    m_pending[id] = key.isEmpty() ? QList<QKeySequence>() : QList<QKeySequence>{key};
    fill();
}

void ShortcutsDialog::accept()
{
    for (const Entry& e : allEntries()) {
        if (!m_pending.contains(e.key))
            continue;
        const QList<QKeySequence> keys = m_pending.value(e.key);
        if (e.key.startsWith("menu:")) {
            Shortcuts::setMenuShortcuts(e.key.mid(5), keys);
        } else {
            const QString k = keys.isEmpty() ? QString() : keys.first().toString(QKeySequence::PortableText);
            const QString def = e.defaults.isEmpty() ? QString() : e.defaults.first().toString(QKeySequence::PortableText);
            Shortcuts::setToolKey(e.key.mid(5), k, def);
            m_toolsChanged = true;
        }
    }
    QDialog::accept();
}

void ShortcutsDialog::summarize()
{
    const QString path = QFileDialog::getSaveFileName(this, "Save Shortcut Summary", "Keyboard Shortcuts.html",
                                                      "Web Page (*.html)");
    if (path.isEmpty())
        return;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        QMessageBox::warning(this, "Summarize", "Couldn't write the file.");
        return;
    }
    QTextStream out(&f);
    out << "<html><head><meta charset='utf-8'><title>PhotoEditorPlus Keyboard Shortcuts</title>"
           "<style>body{font-family:Segoe UI,sans-serif}td{padding:2px 12px}h2{margin-top:20px}</style></head><body>"
           "<h1>PhotoEditorPlus Keyboard Shortcuts</h1>";
    QString section;
    for (const Entry& e : allEntries()) {
        if (e.section != section) {
            if (!section.isEmpty())
                out << "</table>";
            section = e.section;
            out << "<h2>" << section.toHtmlEscaped() << "</h2><table>";
        }
        out << "<tr><td>" << e.label.toHtmlEscaped() << "</td><td>"
            << keysText(m_pending.value(e.key, e.current)).toHtmlEscaped() << "</td></tr>";
    }
    out << "</table></body></html>";
}
