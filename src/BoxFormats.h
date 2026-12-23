#pragma once

#include <QByteArray>
#include <QImage>
#include <QString>

// Modern picture files built from boxes: HEIC, AVIF and JPEG XL. The bundled FFmpeg squeezes the
// pixels; the file around them (colour profile, transparency, photo information) is put together here.
namespace BoxFormats {

struct Extras {
    QByteArray icc;  // empty = sRGB
    QByteArray exif; // a TIFF structure (ExifData)
    QByteArray xmp;
    bool isEmpty() const { return icc.isEmpty() && exif.isEmpty() && xmp.isEmpty(); }
};

bool handles(const QString& suffix);  // heic, heif, avif, jxl
bool canWrite();                      // needs the bundled FFmpeg
// quality 0..100 (100 = as good as it gets; JPEG XL is then exact). 16-bit pictures are kept at 10
// bits in HEIC and AVIF, 16 in JPEG XL.
bool write(const QImage& img, const QString& path, int quality, const Extras& extras, QString* why);
bool encode(const QImage& img, const QString& suffix, int quality, const Extras& extras, QByteArray* out, QString* why);

// What such a file says besides its pixels.
Extras readExtras(const QByteArray& file);
// Pixels through FFmpeg: JPEG XL, and AVIF where no other decoder is there.
QImage decode(const QByteArray& file, const QString& suffix, QString* why);

} // namespace BoxFormats
