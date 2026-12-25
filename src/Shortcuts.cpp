#include "Shortcuts.h"

#include "Tools.h"
#include "UiStyle.h"

#include <QAction>
#include <QMenu>
#include <QMenuBar>
#include <QSettings>

#include <algorithm>

namespace Shortcuts {

namespace {
QList<MenuCommand>& commands()
{
    static QList<MenuCommand> list;
    return list;
}

// Remembers a command for as long as its menu entry exists.
void remember(const QString& id, QAction* action)
{
    commands().push_back({id, action, action->shortcuts(), action->shortcuts()});
    QObject::connect(action, &QObject::destroyed, [action] {
        commands().removeIf([action](const MenuCommand& c) { return c.action == action; });
    });
}

QStringList toStrings(const QList<QKeySequence>& keys)
{
    QStringList out;
    for (const QKeySequence& k : keys)
        if (!k.isEmpty())
            out << k.toString(QKeySequence::PortableText);
    return out;
}

void walk(QMenu* menu, const QString& path)
{
    for (QAction* a : menu->actions()) {
        if (a->isSeparator())
            continue;
        const QString name = cleanText(a->text());
        if (name.isEmpty())
            continue;
        const QString id = path + "/" + name;
        if (a->menu()) {
            if (id == "File/Open Recent" || id == "Window/Workspace" || id == "View/Proof Setup")
                continue; // changes all the time
            walk(a->menu(), id);
            continue;
        }
        remember(id, a);
    }
}
int s_style = 0;

QString group() { return s_style == 0 ? QString("shortcuts") : QString("shortcuts-style%1").arg(s_style); }

// The current style's default keys for every command, then the owner's changes on top.
void applyKeys()
{
    const QHash<QString, QStringList> map = UiStyle::menuKeys(s_style);
    QList<QKeySequence> claimed;
    for (auto it = map.begin(); it != map.end(); ++it)
        for (const QString& k : it.value())
            claimed << QKeySequence(k, QKeySequence::PortableText);
    if (s_style != 0) {
        const QHash<QString, QString> tools = UiStyle::toolKeys(s_style);
        for (const QString& k : tools)
            claimed << QKeySequence(k, QKeySequence::PortableText);
    }
    for (MenuCommand& c : commands()) {
        QList<QKeySequence> keys;
        if (map.contains(c.id)) {
            for (const QString& k : map.value(c.id))
                keys << QKeySequence(k, QKeySequence::PortableText);
        } else {
            for (const QKeySequence& k : c.standard)
                if (!claimed.contains(k))
                    keys << k;
        }
        c.defaults = keys;
    }
    QSettings s;
    s.beginGroup(group() + "/menu");
    for (MenuCommand& c : commands()) {
        if (!s.contains(c.id)) {
            c.action->setShortcuts(c.defaults);
            continue;
        }
        QList<QKeySequence> keys;
        for (const QString& k : s.value(c.id).toStringList())
            keys << QKeySequence(k, QKeySequence::PortableText);
        c.action->setShortcuts(keys);
    }
}
} // namespace

void setStyle(int style)
{
    s_style = std::clamp(style, 0, UiStyle::kCount - 1);
    applyKeys();
}

int style() { return s_style; }
bool directToolKeys() { return s_style != 0; }

QString defaultToolKey(const ToolVariant& v)
{
    if (s_style == 0)
        return v.key;
    return UiStyle::toolKeys(s_style).value(v.name);
}

void registerExtra(const QString& id, QAction* action)
{
    for (const MenuCommand& c : commands())
        if (c.id == id)
            return;
    remember(id, action);
    applyKeys();
}

QAction* findCommand(const QString& id)
{
    for (const MenuCommand& c : commands())
        if (c.id.compare(id, Qt::CaseInsensitive) == 0)
            return c.action;
    return nullptr;
}

QList<QAction*> commandsUnder(const QString& prefix)
{
    QList<QAction*> out;
    for (const MenuCommand& c : commands())
        if (c.id.startsWith(prefix, Qt::CaseInsensitive))
            out << c.action;
    return out;
}

QString cleanText(QString t)
{
    t.remove(QChar('&'));
    t.remove(QChar(0x2026)); // …
    if (t.endsWith("..."))
        t.chop(3);
    const int tab = t.indexOf('\t');
    if (tab >= 0)
        t.truncate(tab);
    return t.trimmed();
}

QStringList menusOf(const QAction* a)
{
    QStringList out;
    for (int depth = 0; a && depth < 6; ++depth) {
        const QMenu* in = nullptr;
        bool top = false; // (a menu bar without room for all its menus puts some into a menu of its own)
        for (QObject* o : a->associatedObjects()) {
            top |= qobject_cast<QMenuBar*>(o) != nullptr;
            if (!in)
                in = qobject_cast<QMenu*>(o);
        }
        if (!in || top)
            break;
        out.prepend(cleanText(in->title()));
        a = in->menuAction();
    }
    return out;
}

void registerMenus(QMenuBar* bar)
{
    QList<MenuCommand> extras;
    for (const MenuCommand& c : commands())
        if (c.id.startsWith("Keys/"))
            extras << c;
    commands().clear();
    for (QAction* top : bar->actions())
        if (top->menu())
            walk(top->menu(), cleanText(top->text()));
    commands() << extras;
    applyKeys();
}

const QList<MenuCommand>& menuCommands() { return commands(); }

void setMenuShortcuts(const QString& id, const QList<QKeySequence>& keys)
{
    for (MenuCommand& c : commands()) {
        if (c.id != id)
            continue;
        c.action->setShortcuts(keys);
        QSettings s;
        if (toStrings(keys) == toStrings(c.defaults))
            s.remove(group() + "/menu/" + id);
        else
            s.setValue(group() + "/menu/" + id, toStrings(keys));
    }
}

void resetAll()
{
    QSettings().remove(group());
    applyKeys();
}

QString toolKey(const ToolVariant& v)
{
    return QSettings().value(group() + "/tool/" + v.name, defaultToolKey(v)).toString();
}

void setToolKey(const QString& toolName, const QString& key, const QString& defaultKey)
{
    QSettings s;
    if (key == defaultKey)
        s.remove(group() + "/tool/" + toolName);
    else
        s.setValue(group() + "/tool/" + toolName, key);
}

} // namespace Shortcuts
