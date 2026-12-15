#pragma once

#include "Filters.h"

#include <QImage>
#include <QJsonObject>
#include <QString>
#include <QStringList>

// Photoshop-compatible .8bf filter plug-ins (Windows only).
// The plug-ins run inside a small helper program (pep8bf.exe, next to the app) so a plug-in
// that crashes can't take the editor down. Found filters are added to the Filter menu under
// their own category and work as smart filters and in actions too (their settings are saved
// as an opaque block in the filter's params under "data").
namespace Plugins {

// Folders searched: the app's own "Plug-ins" folder and the one chosen in Preferences.
QStringList folders();
// Scans the folders and registers what it finds with Filters::registerExternal. Returns the count.
int scan();
bool available();          // false when the helper program is missing (or not on Windows)

// Runs a plug-in. With showDialog the plug-in's own settings window opens; params["data"] is
// updated with the settings chosen. Returns 0 done, 1 cancelled, 2 failed (see lastError()).
int run(const QString& id, QImage& img, QJsonObject& params, const Filters::Context& c, bool showDialog);
QString lastError();

} // namespace Plugins
