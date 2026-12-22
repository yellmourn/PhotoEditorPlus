#pragma once

#include <QHash>
#include <QJsonObject>
#include <QRect>
#include <QString>
#include <QStringList>

// Workspace styles (Preferences > Interface > Workspace style, Window > Workspace > Style, or the
// installer). Each style lays out the window, menus and keyboard shortcuts like another editor,
// with our own look and names:
//   0 Standard (today's layout), 1 GIMP-like, 2 Krita-like, 3 Affinity-like, 4 Paint.NET-like.
// The numbers match the installer's choice (QSettings setup/uiStyle).
namespace UiStyle {

enum Style { Standard = 0, Gimp = 1, Krita = 2, Affinity = 3, PaintNet = 4 };
constexpr int kCount = 5;

QString name(int style);
QString description(int style);

// Default keys: menu command id -> keys (PortableText), and tool name -> key. Commands a style
// doesn't name keep their Standard keys unless the style uses those keys for something else.
QHash<QString, QStringList> menuKeys(int style);
QHash<QString, QString> toolKeys(int style); // empty for Standard (uses the tools' own letters)

// The panel layout (PanelArea JSON). `window` places floating panels (Paint.NET-like style).
QJsonObject panelLayout(int style, const QRect& window);
bool twoColumnTools(int style);

} // namespace UiStyle
