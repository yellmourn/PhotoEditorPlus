#pragma once

#include <QByteArray>
#include <QImage>
#include <QString>

#include <functional>

// Writing over a file so that a crash, a full disk or a power cut in the middle can't damage it: the new file is
// written completely and only then takes the place of the old one. Until that moment the old one isn't touched.
// Everything that writes a person's files goes through here (or through QSaveFile, which this is built on).
namespace SafeFile {
bool write(const QString& path, const QByteArray& data, QString* error = nullptr);
// For writers that need a file to write to: `make` gets the name of a temporary one with the same ending.
// When it returns false the old file stays; it then sets `error` itself.
bool replace(const QString& path, const std::function<bool(const QString& file)>& make, QString* error = nullptr);
bool save(const QImage& img, const QString& path, const char* format = nullptr, int quality = -1, QString* error = nullptr);
} // namespace SafeFile
