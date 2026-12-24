#pragma once

#include <QImage>
#include <QString>
#include <QStringList>

#include <vector>

class Document;
class QObject;

// Reading and writing Photoshop-format (.psd / .psb) files.
namespace Psd {

Document* read(const QString& path, QString* errorMessage, QObject* parent = nullptr);
// The same from memory. Linked files next to the document aren't found this way.
Document* fromBytes(const QByteArray& psd, QString* errorMessage, QObject* parent = nullptr);
bool write(const Document& doc, const QString& path, QString* errorMessage);

// What saving this document as a Photoshop file would lose of the file it came from, in plain words
// (empty = nothing).
QStringList lostOnSave(const Document& doc);

// For checks: read files as another program would, without our own data blocks.
void setIgnoreOwnData(bool on);

// A quick preview: the embedded thumbnail if the file has one, otherwise the
// flattened image. Returns a null image if the file can't be read. Thread-safe.
QImage readThumbnail(const QString& path);

// The pattern tiles stored in a "Patt" block; pattern and brush files hold the same entries. In .pat files they
// follow each other without lengths in front (lengths = false).
struct PatternTile {
    QString id, name;
    QImage image; // ARGB32_Premultiplied
};
std::vector<PatternTile> readPatternTiles(const QByteArray& block, bool lengths = true);

} // namespace Psd
