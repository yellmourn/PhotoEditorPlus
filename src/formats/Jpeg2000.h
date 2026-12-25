#pragma once

#include <QByteArray>
#include <QImage>
#include <QString>
#include <QStringList>

// JPEG 2000 pictures (.jp2, .j2k, .jpx ...), through OpenJPEG in third_party/openjpeg.
namespace Jpeg2000 {

QStringList suffixes();
bool handles(const QString& suffix);
// 8 or 16 bits for each color, see-through parts included. `icc` gets the color profile in the file.
// `reduce` = read it at 1/2, 1/4, ... of its size (for small pictures, much quicker).
QImage read(const QString& path, QString* why, QByteArray* icc = nullptr, int longest = 0);
// Quality 1..100; 100 = nothing is lost.
bool write(const QImage& img, const QString& path, int quality, const QByteArray& icc, QString* why);

} // namespace Jpeg2000
