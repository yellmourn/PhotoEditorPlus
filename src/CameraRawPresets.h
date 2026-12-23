#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

// Camera Raw presets (built in, saved by the user, or read from Lightroom / Camera Raw .xmp files) and
// the settings remembered for each photo file.
namespace CameraRawPresets {

struct Preset {
    QString group, name;
    QJsonObject params; // only the settings the preset changes
    QString file;       // empty for built-in ones
};

QList<Preset> builtIn();
QList<Preset> user();
bool save(const QString& group, const QString& name, const QJsonObject& params, QString* why = nullptr);
bool remove(const Preset& p);
// Reads a preset file (.xmp from other raw converters, or our own .json) into the user presets.
// Returns the preset's name, or empty + *why.
QString import(const QString& path, QString* why);
// The settings in an .xmp file's text that Camera Raw here has too.
QJsonObject fromXmp(const QByteArray& xmp, QString* name = nullptr, QString* group = nullptr);

// Kinds of settings, for "save only these" and "copy only these".
struct Group { const char* id; const char* label; };
const QList<Group>& groups();
QString groupOf(const QString& key); // empty = internal
// The settings of the ticked groups that `params` has.
QJsonObject pick(const QJsonObject& params, const QStringList& groups);
// `params` with every setting of `groups` replaced by those in `from`.
QJsonObject copyInto(const QJsonObject& params, const QJsonObject& from, const QStringList& groups);

// Settings that belong to one picture only (spots, masks, straightening...), taken out.
QJsonObject withoutPictureSettings(const QJsonObject& params);

// What was last used for a photo file, so that opening it again carries on from there.
void remember(const QString& file, const QJsonObject& params);
QJsonObject recall(const QString& file);

} // namespace CameraRawPresets
