#include "Shortcuts.h"

#include "Tools.h"

#include <QAction>
#include <QMenu>
#include <QMenuBar>
#include <QSettings>

namespace Shortcuts {

namespace {
QList<MenuCommand>& commands()
{
    static QList<MenuCommand> list;
    return list;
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
        commands().push_back({id, a, a->shortcuts()});
    }
}
} // namespace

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

void registerMenus(QMenuBar* bar)
{
    commands().clear();
    for (QAction* top : bar->actions())
        if (top->menu())
            walk(top->menu(), cleanText(top->text()));
    QSettings s;
    s.beginGroup("shortcuts/menu");
    for (MenuCommand& c : commands()) {
        if (!s.contains(c.id))
            continue;
        QList<QKeySequence> keys;
        for (const QString& k : s.value(c.id).toStringList())
            keys << QKeySequence(k, QKeySequence::PortableText);
        c.action->setShortcuts(keys);
    }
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
            s.remove("shortcuts/menu/" + id);
        else
            s.setValue("shortcuts/menu/" + id, toStrings(keys));
    }
}

void resetAll()
{
    QSettings().remove("shortcuts");
    for (MenuCommand& c : commands())
        c.action->setShortcuts(c.defaults);
}

QString toolKey(const ToolVariant& v)
{
    return QSettings().value("shortcuts/tool/" + v.name, v.key).toString();
}

void setToolKey(const QString& toolName, const QString& key, const QString& defaultKey)
{
    QSettings s;
    if (key == defaultKey)
        s.remove("shortcuts/tool/" + toolName);
    else
        s.setValue("shortcuts/tool/" + toolName, key);
}

} // namespace Shortcuts
