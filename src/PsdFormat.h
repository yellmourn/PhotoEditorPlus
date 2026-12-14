#pragma once

#include <QImage>
#include <QString>

class Document;
class QObject;

// Reading and writing Photoshop-format (.psd / .psb) files.
namespace Psd {

Document* read(const QString& path, QString* errorMessage, QObject* parent = nullptr);
bool write(const Document& doc, const QString& path, QString* errorMessage);

// A quick preview: the embedded thumbnail if the file has one, otherwise the
// flattened image. Returns a null image if the file can't be read. Thread-safe.
QImage readThumbnail(const QString& path);

} // namespace Psd
