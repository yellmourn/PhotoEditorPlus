#pragma once

#include <QString>
#include <QStringList>

#include <functional>

// Lets the program a model comes from work out what only it can (modifier stacks and the like), when it is installed on this
// computer: Blender or 3ds Max start without a window, open the file and write it out in a form everybody can read.
namespace ModelConvert {

// "blender" or "3dsmax" -> the program file; empty when it isn't installed. Checks: PEP_BLENDER, PEP_3DSMAX = other places.
QString program(const QString& which);
QString programName(const QString& which); // "Blender", "3ds Max"
bool canConvert(const QString& path, const QString& which); // is this a file of that program?

// Writes the model into `folder` and returns the new file; empty with the reason in `error` when that failed.
// `waiting` is called all the time and returns false to stop.
QString convert(const QString& path, const QString& which, const QString& folder, QString* error, const std::function<bool()>& waiting);

} // namespace ModelConvert
