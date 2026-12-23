#pragma once

#include <QImage>
#include <QString>
#include <QStringList>

class Document;
class QObject;

// Reading and writing Photoshop-format (.psd / .psb) files.
namespace Psd {

Document* read(const QString& path, QString* errorMessage, QObject* parent = nullptr);
bool write(const Document& doc, const QString& path, QString* errorMessage);

// What saving this document as a Photoshop file would lose of the file it came from, in plain words
// (empty = nothing).
QStringList lostOnSave(const Document& doc);

// For checks: read files as another program would, without our own data blocks.
void setIgnoreOwnData(bool on);

// A quick preview: the embedded thumbnail if the file has one, otherwise the
// flattened image. Returns a null image if the file can't be read. Thread-safe.
QImage readThumbnail(const QString& path);

} // namespace Psd
