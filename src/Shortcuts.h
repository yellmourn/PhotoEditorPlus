#pragma once

#include <QKeySequence>
#include <QList>
#include <QString>

class QAction;
class QMenuBar;
struct ToolVariant;

// Keyboard shortcuts that the owner can change (Edit > Keyboard Shortcuts).
// Menu commands are identified by their menu path, e.g. "Edit/Transform/Scale";
// tools by their name. Changes are kept in the settings store.
namespace Shortcuts {

struct MenuCommand {
    QString id;        // "Edit/Free Transform"
    QAction* action;
    QList<QKeySequence> defaults; // the current workspace style's keys
    QList<QKeySequence> standard; // the keys in the Standard style
};

// Call once after the menus are built: remembers the default keys and applies saved changes.
void registerMenus(QMenuBar* bar);
const QList<MenuCommand>& menuCommands();
// Commands that aren't in a menu (swap colours, command search...): ids start with "Keys/".
void registerExtra(const QString& id, QAction* action);
QAction* findCommand(const QString& id);
QList<QAction*> commandsUnder(const QString& prefix); // every command of a menu, e.g. "Filter/" // by id ("Edit/Free Transform"), whatever the menus look like now

// Workspace style (UiStyle): each style has its own default keys, and its own saved changes.
// Styles other than Standard pick tools directly by key (no Shift+letter cycling through a group).
void setStyle(int style);
int style();
bool directToolKeys();
QString defaultToolKey(const ToolVariant& v);
void setMenuShortcuts(const QString& id, const QList<QKeySequence>& keys); // saves and applies
void resetAll();

// Tool letter (Shift+letter cycles the group). Empty = no shortcut.
QString toolKey(const ToolVariant& v);
void setToolKey(const QString& toolName, const QString& key, const QString& defaultKey);

QString cleanText(QString menuText); // "Free &Transform…" -> "Free Transform"
// The menus a command stands in now, from the menu bar on: {"Edit", "Warp and Scale"}. Empty when it's in none.
QStringList menusOf(const QAction* a);
} // namespace Shortcuts
