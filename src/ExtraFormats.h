#pragma once

#include <QImage>
#include <QString>
#include <QStringList>

// Picture formats Qt can't read on its own (the same set the companion PhotoViewerPlus opens):
// TGA (all kinds), DDS (BC1-BC5, BC7, uncompressed), BLP (Warcraft/WoW textures), camera RAW (the
// full-size preview the camera embeds), HEIC/HEIF and AVIF (bundled libheif / libvips in the
// "codecs" folder on Windows), JPEG XR and anything else Windows Imaging (WIC) can decode, and SVG
// (rendered at its own size, larger if tiny).
namespace ExtraFormats {

QStringList readableSuffixes();           // lower case, without dots
bool handles(const QString& suffix);
bool isRaw(const QString& suffix);
QStringList rawSuffixes();

// Reads the file. On failure returns a null image and sets *why. *format gets a short description.
QImage read(const QString& path, QString* why, QString* format = nullptr);

// A small picture for lists, quickly (null when there is none to be had quickly).
QImage thumbnail(const QString& path, QSize box);

// Windows only: decodes with Windows Imaging Component (JPEG XR, HEIF/AVIF/RAW/WebP extensions when
// installed). Returns a null image elsewhere.
QImage readWic(const QString& path, QString* why);

// Decoders on bytes (exposed for tests).
QImage decodeTga(const QByteArray& d, QString* why, QString* format = nullptr);
QImage decodeDds(const QByteArray& d, QString* why, QString* format = nullptr);
QImage decodeBlp(const QByteArray& d, const QString& path, QString* why, QString* format = nullptr);

} // namespace ExtraFormats
