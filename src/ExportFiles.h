#pragma once

#include "PsdKeep.h"

#include <QImage>
#include <QString>

#include <vector>

class Document;
class Layer;

// Shared by everything that writes pictures out of a document (defined in MainWindowExport.cpp).
namespace ExportFiles {
QString docBase(Document* d);  // file name without the ending
QString docDir(Document* d);   // the document's folder, or where exports went last
QString safeName(QString n);   // without characters Windows doesn't allow
// Writes one image in the format of the file name's ending.
bool writeImage(QImage img, const QString& path, int quality, double dpi, QString* why,
                const std::vector<PsdKeep::Resource>& info = {});
QRect visibleRect(const QImage& img); // the part that isn't see-through (32-bit images)
QImage trimmed(const QImage& img); // without empty edges
// The document with only `keep` (and its parents) showing.
QImage renderAlone(Document* d, const Layer* keep, bool forceVisible);
} // namespace ExportFiles
