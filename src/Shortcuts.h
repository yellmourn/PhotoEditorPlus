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
    QList<QKeySequence> defaults;
};

// Call once after the menus are built: remembers the default keys and applies saved changes.
void registerMenus(QMenuBar* bar);
const QList<MenuCommand>& menuCommands();
void setMenuShortcuts(const QString& id, const QList<QKeySequence>& keys); // saves and applies
void resetAll();

// Tool letter (Shift+letter cycles the group). Empty = no shortcut.
QString toolKey(const ToolVariant& v);
void setToolKey(const QString& toolName, const QString& key, const QString& defaultKey);

QString cleanText(QString menuText); // "Free &Transform…" -> "Free Transform"
} // namespace Shortcuts
