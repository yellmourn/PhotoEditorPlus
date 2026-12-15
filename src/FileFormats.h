#pragma once

#include <QImage>
#include <QString>
#include <QStringList>

// File formats for Save As / Export: which can be written, their dialog filters, and our own
// writers for the ones Qt can't write (Targa, PDF). GIF lives in GifWriter.
namespace FileFormats {

struct Format {
    QString name;      // "Photoshop"
    QString ext;       // "psd" (first is the default extension)
    QStringList exts;  // all extensions
    bool layers = false;
    QString filter() const;   // "Photoshop (*.psd)"
};

const QList<Format>& writable();     // in the order shown in Save As
const Format* byFilter(const QString& filter);
const Format* bySuffix(const QString& suffix);
bool keepsLayers(const QString& suffix);
bool canWrite(const QString& suffix);

bool writeTga(const QImage& img, const QString& path, QString* error);
bool writePdf(const QImage& img, double dpi, const QString& path, QString* error);
// .ico holds at most 256 × 256: larger images are scaled down.
QImage forIcon(const QImage& img);

} // namespace FileFormats
