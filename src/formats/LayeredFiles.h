#pragma once

#include <QImage>
#include <QPoint>
#include <QString>
#include <QStringList>

class Document;
class QObject;
class Layer;

// Opens the files of other painting and layout programs with their layers: Krita (.kra), Paint.NET (.pdn), Clip Studio Paint
// (.clip), and through the helper program in docreader/ (DocReader.h) Affinity, CorelDRAW, InDesign and EPS files.
// What can't be brought over ends up in Document::loadWarnings().
namespace LayeredFiles {

struct Format {
    QString name;
    QStringList suffixes; // lower case, without the dot
    bool needsHelper = false;
};
const QList<Format>& formats();
QStringList suffixes(); // those that can be opened here
bool handles(const QString& path);
bool needsMissingHelper(const QString& suffix); // it could be opened if the helper program were there
QString fileFilter(); // "Krita (*.kra *.krz);;Paint.NET (*.pdn)..."

// Null = could not be read, with the reason in `error`.
Document* read(const QString& path, QString* error, QObject* parent = nullptr);
// The small picture kept in the file (quick, for the photo browser and thumbnails); null when it has none.
QImage preview(const QString& path);

Document* readKrita(const QString& path, QString* error, QObject* parent);
QImage previewKrita(const QString& path);
Document* readPaintNet(const QString& path, QString* error, QObject* parent);
QImage previewPaintNet(const QString& path);
Document* readClipStudio(const QString& path, QString* error, QObject* parent);
QImage previewClipStudio(const QString& path);

} // namespace LayeredFiles
