#include "dialogs/HelpWindow.h"

#include "../Help.h"
#include "../Lessons.h"
#include "../Shortcuts.h"
#include "../Tools.h"
#include "looks/Icons.h"
#include "looks/Look.h"

#include <QAction>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTextBrowser>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace {

constexpr int kId = Qt::UserRole;

QString iconOfTool(const QString& name)
{
    for (const ToolGroup& g : defaultToolGroups())
        for (const ToolVariant& v : g.items)
            if (v.name == name)
                return v.iconPath;
    for (const ToolInfo& t : allTools())
        if (t.name == name)
            return t.iconPath;
    return {};
}

QString keysOf(const QAction* a)
{
    QStringList out;
    for (const QKeySequence& k : a->shortcuts())
        out << k.toString(QKeySequence::NativeText);
    return out.join(" or ");
}

QString link(const QString& to, const QString& html)
{
    return QString("<a href=\"%1\">%2</a>").arg(QString::fromLatin1(QUrl::toPercentEncoding(to)), html);
}

// In a lesson, "here" is where the ring is. On a page it needs a name.
QString onPaper(const LessonStep& s)
{
    static const QRegularExpression here("\\bhere\\b");
    QString t = s.text;
    if (!s.spot.startsWith("option:"))
        return t;
    if (t.contains("this check mark"))
        return t.replace("this check mark", "the check mark in the options bar");
    if (t.contains("Switch this on"))
        return t.replace("Switch this on", "Switch on **" + s.spot.section(':', 1) + "** in the options bar");
    return t.replace(here, "in the options bar");
}

// The icon of a tool, drawn into its page.
class Browser : public QTextBrowser
{
public:
    using QTextBrowser::QTextBrowser;

protected:
    QVariant loadResource(int type, const QUrl& name) override
    {
        if (name.scheme() == "toolicon")
            return Icons::get(iconOfTool(name.path(QUrl::FullyDecoded))).pixmap(QSize(28, 28), devicePixelRatioF());
        return QTextBrowser::loadResource(type, name);
    }
};

} // namespace

HelpWindow::HelpWindow(Host host, QWidget* parent)
    : QDialog(parent, Qt::Window | Qt::WindowTitleHint | Qt::WindowSystemMenuHint | Qt::WindowMaximizeButtonHint | Qt::WindowCloseButtonHint)
    , m_host(std::move(host))
{
    setWindowTitle("PhotoEditorPlus Help");
    resize(940, 660);
    setMinimumSize(560, 360);
    auto* all = new QVBoxLayout(this);
    all->setContentsMargins(12, 12, 12, 12);
    all->setSpacing(8);
    auto* top = new QHBoxLayout;
    top->setSpacing(4);
    auto button = [&](const QString& text, const QString& tip) {
        auto* b = new QToolButton(this);
        b->setText(text);
        b->setToolTip(tip);
        b->setAccessibleName(tip);
        b->setAutoRaise(true);
        b->setMinimumSize(30, 26);
        top->addWidget(b);
        return b;
    };
    m_back = button("←", "Back");
    m_forward = button("→", "Forward");
    auto* home = button("Start Page", "The first page of the help");
    top->addSpacing(8);
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText("What do you want to do? For example: remove background, crop, bigger text");
    m_search->setClearButtonEnabled(true);
    top->addWidget(m_search, 1);
    all->addLayout(top);

    auto* split = new QSplitter(this);
    m_tree = new QTreeWidget(split);
    m_tree->setHeaderHidden(true);
    m_tree->setIconSize(QSize(16, 16));
    m_tree->setAccessibleName("Help pages");
    m_tree->setStyleSheet("QTreeWidget::item { padding: 3px 0; }");
    m_text = new Browser(split);
    m_text->setOpenLinks(false);
    m_text->setAccessibleName("Help text");
    m_text->document()->setDocumentMargin(18);
    split->setStretchFactor(1, 1);
    split->setSizes({270, 650});
    split->setChildrenCollapsible(false);
    all->addWidget(split, 1);

    connect(m_back, &QToolButton::clicked, this, [this] { --m_at; showPage(); });
    connect(m_forward, &QToolButton::clicked, this, [this] { ++m_at; showPage(); });
    connect(home, &QToolButton::clicked, this, [this] { openHome(); });
    connect(m_search, &QLineEdit::textChanged, this, &HelpWindow::search);
    connect(m_text, &QTextBrowser::anchorClicked, this, [this](const QUrl& u) { follow(QUrl::fromPercentEncoding(u.toEncoded())); });
    connect(m_tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* i) {
        if (i && !i->data(0, kId).toString().isEmpty())
            openPage(i->data(0, kId).toString());
    });
    connect(m_tree, &QTreeWidget::itemClicked, this, [](QTreeWidgetItem* i) {
        if (i->childCount())
            i->setExpanded(!i->isExpanded());
    });
    // Another workspace style: other colors, other keys, menus in other places.
    connect(Look::notifier(), &Look::Notifier::changed, this, [this] {
        fillTree();
        showPage();
    });
    m_search->installEventFilter(this);
    openHome();
}

void HelpWindow::openHome()
{
    m_typed.clear();
    m_search->clear();
    fillTree();
    openPage("start");
    m_search->setFocus();
}

void HelpWindow::openPage(const QString& id)
{
    if (id == page()) {
        showPage(); // (the tool in use or the keys may have changed)
        return;
    }
    m_history = m_history.mid(0, m_at + 1);
    m_history << id;
    m_at = int(m_history.size()) - 1;
    showPage();
}

void HelpWindow::showPage()
{
    m_back->setEnabled(m_at > 0);
    m_forward->setEnabled(m_at + 1 < m_history.size());
    if (m_at < 0)
        return;
    m_text->document()->setDefaultStyleSheet(
        QString("body, p, li, td { color: %1; font-size: 14px; } h1 { font-size: 22px; font-weight: 600; } h2 { font-size: 16px; font-weight: 600; }"
                " a { color: %2; text-decoration: none; } p, li { margin-bottom: 7px; } td { padding: 3px 26px 3px 0; }")
            .arg(Look::text().name(), Look::light() ? "#0a5cad" : "#6cb0ff"));
    m_text->setHtml(html(page()));
    m_text->verticalScrollBar()->setValue(0);
    selectInTree(page());
}

void HelpWindow::selectInTree(const QString& id)
{
    const QSignalBlocker quiet(m_tree);
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        if ((*it)->data(0, kId).toString() == id) {
            m_tree->setCurrentItem(*it); // (opens its section too)
            m_tree->scrollToItem(*it);
            return;
        }
    m_tree->setCurrentItem(nullptr);
}

QString HelpWindow::title(const QString& id) const
{
    const QString what = id.section(':', 1);
    if (id.startsWith("keys:"))
        return what == "Tools" ? "Tool keys" : what == "Other" ? "More keys" : what + " menu";
    if (id.startsWith("tool:"))
        return what;
    if (id.startsWith("cmd:")) {
        const QAction* a = Shortcuts::findCommand(what);
        return a ? Shortcuts::cleanText(a->text()) : what.section('/', -1);
    }
    const Help::Topic* t = Help::find(id);
    return t ? t->title : id;
}

QStringList HelpWindow::shortcutGroups(const Host& host)
{
    QStringList out{"Tools"};
    bool other = false;
    for (const auto& c : Shortcuts::menuCommands()) {
        if (!c.action || c.action->shortcuts().isEmpty())
            continue;
        const QString path = host.word("menu", c.id);
        if (!path.contains(" > "))
            other = true;
        else if (!out.contains(path.section(" > ", 0, 0)))
            out << path.section(" > ", 0, 0);
    }
    if (other)
        out << "Other";
    return out;
}

void HelpWindow::fillTree()
{
    const QSignalBlocker quiet(m_tree);
    m_tree->clear();
    auto section = [this](const QString& name) {
        auto* s = new QTreeWidgetItem(m_tree, {name});
        QFont f = m_tree->font();
        f.setBold(true);
        s->setFont(0, f);
        s->setFlags(Qt::ItemIsEnabled);
        return s;
    };
    auto add = [this](QTreeWidgetItem* in, const QString& id, const QString& name) {
        auto* i = new QTreeWidgetItem(in, {name});
        i->setData(0, kId, id);
        if (id.startsWith("tool:"))
            i->setIcon(0, Icons::get(iconOfTool(id.mid(5))));
        i->setToolTip(0, name);
    };

    const QStringList want = m_search->text().simplified().split(' ', Qt::SkipEmptyParts);
    if (want.isEmpty()) {
        QTreeWidgetItem* s = nullptr;
        for (const Help::Topic& t : Help::topics()) {
            if (!s || s->text(0) != t.section) {
                s = section(t.section);
                s->setExpanded(m_tree->topLevelItemCount() <= 2);
            }
            add(s, t.id, t.title);
        }
        s = section("All the tools");
        for (const Lesson& l : Lessons::tools())
            add(s, l.id, l.title);
        s = section("Keyboard shortcuts");
        for (const QString& g : shortcutGroups(m_host))
            add(s, "keys:" + g, title("keys:" + g));
        return;
    }

    // Every word has to be there; the title counts most, then the extra words, then the text.
    auto rate = [&](const QString& name, const QString& keywords, const QString& body) {
        int sum = 0;
        for (const QString& w : want) {
            const QRegularExpression start("\\b" + QRegularExpression::escape(w), QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
            if (name.contains(start))
                sum += 100;
            else if (keywords.contains(start))
                sum += 60;
            else if (body.contains(start))
                sum += 10;
            else if ((name + ' ' + keywords).contains(w, Qt::CaseInsensitive))
                sum += 5;
            else
                return 0;
        }
        return sum;
    };
    struct Hit {
        int rate;
        QString id, name;
    };
    auto list = [&](const QString& name, QList<Hit> hits, int most) {
        if (hits.isEmpty())
            return;
        std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.rate > b.rate; });
        QTreeWidgetItem* s = section(name);
        for (const Hit& h : hits.mid(0, most))
            add(s, h.id, h.name);
        s->setExpanded(true);
    };
    QList<Hit> pages, tools, commands;
    for (const Help::Topic& t : Help::topics())
        if (const int r = rate(t.title, t.keywords, t.body))
            pages << Hit{r, t.id, t.title};
    for (const Lesson& l : Lessons::tools())
        if (const int r = rate(l.title, {}, l.about))
            tools << Hit{r, l.id, l.title};
    for (const auto& c : Shortcuts::menuCommands())
        if (c.action && c.action->isVisible() && !c.id.startsWith("Keys/"))
            if (const int r = rate(Shortcuts::cleanText(c.action->text()), c.id, {}))
                commands << Hit{r, "cmd:" + c.id, Shortcuts::cleanText(c.action->text()) + "   (" + m_host.word("menu", c.id).section(" > ", 0, -2) + ")"};
    list("Help pages", pages, 30);
    list("Tools", tools, 30);
    list("Menu commands", commands, 60);
}

void HelpWindow::search(const QString& words)
{
    if (m_search->text() != words) {
        m_search->setText(words); // (comes back here)
        return;
    }
    fillTree();
    if (words.trimmed().isEmpty()) {
        selectInTree(page());
        return;
    }
    const QStringList found = results();
    if (!found.isEmpty()) {
        // While typing, the first result takes the place of the one before instead of filling up "Back".
        if (m_at > 0 && !m_typed.isEmpty() && page() == m_typed && found.first() != m_typed)
            m_history = m_history.mid(0, m_at--);
        openPage(found.first());
        m_typed = page();
    } else {
        m_text->setHtml("<h1>Nothing found</h1><p>Try fewer or other words, for example <b>resize</b> instead of <b>make it larger</b>.</p>");
    }
}

QStringList HelpWindow::results() const
{
    QStringList out;
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        if (const QString id = (*it)->data(0, kId).toString(); !id.isEmpty())
            out << id;
    return out;
}

bool HelpWindow::eventFilter(QObject* o, QEvent* e)
{
    // Up and down walk through the list while the cursor stays in the search field; Enter must not close the window.
    if (o == m_search && e->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(e)->key();
        if (key == Qt::Key_Down || key == Qt::Key_Up) {
            QTreeWidgetItem* i = m_tree->currentItem();
            do
                i = !i ? nullptr : key == Qt::Key_Down ? m_tree->itemBelow(i) : m_tree->itemAbove(i);
            while (i && i->data(0, kId).toString().isEmpty());
            if (i)
                m_tree->setCurrentItem(i);
            return true;
        }
        if (key == Qt::Key_Return || key == Qt::Key_Enter)
            return true;
    }
    return QDialog::eventFilter(o, e);
}

void HelpWindow::follow(const QString& to)
{
    const QString kind = to.section(':', 0, 0), what = to.section(':', 1);
    if (kind == "show")
        m_host.show(what);
    else if (kind == "lesson")
        m_host.lesson(what);
    else
        openPage(kind == "topic" ? what : to);
}

// ------------------------------------------------------------------ the pages

QString HelpWindow::line(const QString& raw) const
{
    static const QRegularExpression re("\\{(menu|keys|tool|key|panel|topic|lesson):([^}]*)\\}|\\*\\*([^*]+)\\*\\*");
    QString out;
    qsizetype from = 0;
    for (auto it = re.globalMatch(raw); it.hasNext();) {
        const auto m = it.next();
        out += raw.mid(from, m.capturedStart() - from).toHtmlEscaped();
        from = m.capturedEnd();
        const QString kind = m.captured(1), what = m.captured(2);
        if (kind.isEmpty())
            out += "<b>" + m.captured(3).toHtmlEscaped() + "</b>";
        else if (kind == "topic")
            out += link("topic:" + what, title(what).toHtmlEscaped());
        else if (kind == "tool")
            out += link("tool:" + what, what.toHtmlEscaped());
        else if (kind == "panel")
            out += link("show:panel:" + what, what.toHtmlEscaped() + " panel");
        else if (kind == "lesson") {
            const Lesson* l = Lessons::find(what);
            out += link("lesson:" + what, (l ? l->title : what).toHtmlEscaped());
        } else {
            const QString word = m_host.word(kind, what).toHtmlEscaped();
            out += kind == "menu" ? link("show:menu:" + what, word) : kind == "keys" ? "<b>" + word + "</b>" : word;
        }
    }
    return out + raw.mid(from).toHtmlEscaped();
}

QString HelpWindow::rich(const QString& body) const
{
    static const QRegularExpression number("^\\d+\\. ");
    QString out, open; // the list we are in: "ul", "ol" or nothing
    auto list = [&](const QString& tag) {
        if (open == tag)
            return;
        if (!open.isEmpty())
            out += "</" + open + ">";
        if (!tag.isEmpty())
            out += "<" + tag + ">";
        open = tag;
    };
    for (const QString& raw : body.split('\n')) {
        const QString l = raw.trimmed();
        if (l.isEmpty())
            continue;
        const auto n = number.match(l);
        if (l.startsWith("### ")) {
            list({});
            out += "<h2>" + line(l.mid(4)) + "</h2>";
        } else if (l.startsWith("- ")) {
            list("ul");
            out += "<li>" + line(l.mid(2)) + "</li>";
        } else if (n.hasMatch()) {
            list("ol");
            out += "<li>" + line(l.mid(n.capturedLength())) + "</li>";
        } else {
            list({});
            out += "<p>" + line(l) + "</p>";
        }
    }
    list({});
    return out;
}

QString HelpWindow::html(const QString& id) const
{
    const QString what = id.section(':', 1);
    const QString head = "<h1>" + title(id).toHtmlEscaped() + "</h1>";
    if (id.startsWith("tool:")) {
        const Lesson* l = Lessons::forTool(what);
        if (!l)
            return head;
        const QString first = l->steps.first().spot;
        QString out = "<h1><img src=\"toolicon:" + QString::fromLatin1(QUrl::toPercentEncoding(what)) + "\"> " + title(id).toHtmlEscaped() + "</h1>"
                      + rich(l->about) + "<h2>How to use it</h2>";
        QString steps;
        int n = 0;
        for (const LessonStep& s : l->steps)
            steps += QString::number(++n) + ". " + onPaper(s) + "\n";
        out += rich(steps);
        return out + "<p>" + link("lesson:" + id, "Show me step by step, on a practice picture") + "</p><p>"
               + link("show:" + first, first.startsWith("menu:") ? "Show me where it is" : "Pick this tool now") + "</p>";
    }
    if (id.startsWith("keys:")) {
        QString rows;
        auto row = [&](const QString& name, const QString& keys) {
            rows += "<tr><td>" + name + "</td><td><b>" + keys.toHtmlEscaped() + "</b></td></tr>";
        };
        if (what == "Tools") {
            for (const Lesson& l : Lessons::tools())
                for (const ToolGroup& g : defaultToolGroups())
                    for (const ToolVariant& v : g.items)
                        if (v.name == l.tool && !Shortcuts::toolKey(v).isEmpty())
                            row(link("tool:" + v.name, v.name.toHtmlEscaped()), Shortcuts::toolKey(v));
        } else {
            for (const auto& c : Shortcuts::menuCommands()) {
                if (!c.action || c.action->shortcuts().isEmpty())
                    continue;
                const QString path = m_host.word("menu", c.id);
                if (path.contains(" > ") ? path.section(" > ", 0, 0) != what : what != "Other")
                    continue;
                const QString name = path.contains(" > ") ? path.section(" > ", 1) : path;
                row(path.contains(" > ") ? link("show:menu:" + c.id, name.toHtmlEscaped()) : name.toHtmlEscaped(), keysOf(c.action));
            }
        }
        const QString more = what == "Tools" && !Shortcuts::directToolKeys()
                                 ? "Tools that share a key: hold Shift and press it again to get the next one." : "";
        return head + rich(more + "\nYou can change every key in {menu:Edit/Keyboard Shortcuts}.") + "<table>" + rows + "</table>";
    }
    if (id.startsWith("cmd:")) {
        const QAction* a = Shortcuts::findCommand(what);
        if (!a)
            return head;
        QString out = head + rich("You find it in {menu:" + what + "}. Click the name to open the menu there.");
        if (!a->shortcuts().isEmpty())
            out += "<p>Shortcut: <b>" + keysOf(a).toHtmlEscaped() + "</b></p>";
        if (!a->isEnabled())
            out += "<p>It is gray right now, because it needs something that isn't there: usually an open picture, a selection, or another kind of layer.</p>";
        QString see;
        for (const Help::Topic& t : Help::topics())
            if (t.body.contains(":" + what + "}"))
                see += "- {topic:" + t.id + "}\n";
        return out + (see.isEmpty() ? QString() : "<h2>Pages about it</h2>" + rich(see));
    }
    const Help::Topic* t = Help::find(id);
    if (!t)
        return "<h1>This page doesn't exist</h1>";
    QString out = head + rich(t->body);
    if (id == "start") {
        const QString tool = m_host.tool();
        if (const Lesson* l = Lessons::forTool(tool))
            out += "<h2>The tool you have now</h2>" + rich("{tool:" + tool + "}: " + l->about);
    }
    return out;
}
