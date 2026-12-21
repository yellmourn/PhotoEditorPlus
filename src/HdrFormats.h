#pragma once

#include <QImage>
#include <QString>
#include <QStringList>

// High dynamic range files for 32-bit documents: OpenEXR (.exr), Radiance (.hdr), Portable Float Map
// (.pfm). Our own readers and writers (no extra libraries). Pixels are Format_RGBA32FPx4 (straight,
// not premultiplied) in linear light, as the files store them.
namespace HdrFormats {

QStringList suffixes();                       // "exr", "hdr", "pfm"
bool handles(const QString& suffix);
QImage read(const QString& path, QString* why = nullptr);
bool write(const QImage& linear, const QString& path, QString* why = nullptr);

// A 32-bit document's composite (gamma-encoded premultiplied floats) -> linear straight floats, and back.
QImage toLinearStraight(const QImage& encodedPremul);
QImage fromLinearStraight(const QImage& linearStraight);

} // namespace HdrFormats
