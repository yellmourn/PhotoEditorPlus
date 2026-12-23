#pragma once

#include <QByteArray>
#include <QList>
#include <QPair>
#include <QSize>
#include <QString>

#include <map>
#include <vector>

// The camera's notes ("EXIF") in the shape every format shares: a small TIFF structure with lists of
// tags. The same reader works on whole TIFF files and TIFF-like camera RAW files.
namespace ExifData {

struct Entry {
    quint16 tag = 0, type = 0;
    quint32 count = 0;
    QByteArray data; // in the block's own byte order
};
struct Block {
    bool little = true;
    std::vector<Entry> main, exif, gps;
    bool isEmpty() const { return main.empty() && exif.empty() && gps.empty(); }
    const Entry* find(const std::vector<Entry>& list, int tag) const;
    QString text(const std::vector<Entry>& list, int tag) const;
    double number(const std::vector<Entry>& list, int tag, double def = 0, int index = 0) const;
    void setText(std::vector<Entry>& list, int tag, const QString& text); // empty = remove
    void setNumber(std::vector<Entry>& list, int tag, int value);         // a SHORT
    void setRational(std::vector<Entry>& list, int tag, double value);
};

Block parse(const QByteArray& tiff);
// A fresh EXIF block. Maker notes, previews and picture layout tags are left out.
QByteArray build(const Block& b);
// Changes description / author / copyright and leaves everything else (maker notes too) where it is.
QByteArray withTexts(const QByteArray& tiff, const std::map<int, QString>& texts);
// Orientation "as is", no preview picture, and the size of the saved picture.
QByteArray clean(QByteArray tiff, QSize size = {});
// Camera settings in words: "Exposure" -> "1/250 s".
QList<QPair<QString, QString>> describe(const QByteArray& tiff);

struct TiffExtras {
    QByteArray exif, xmp, iptc, resources;
};
TiffExtras readTiff(const QByteArray& file);
bool addToTiff(QByteArray& file, const TiffExtras& extras);

} // namespace ExifData
