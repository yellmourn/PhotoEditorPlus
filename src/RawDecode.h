#pragma once

#include <QByteArray>
#include <QImage>
#include <QString>

// Camera RAW decoding with LibRaw (third_party/libraw): demosaics the sensor data into a 16-bit
// sRGB picture, using the white balance the camera recorded.
namespace RawDecode {

struct Options {
    bool halfSize = false;     // quicker, half the width and height
    int highlights = 2;        // 0 clip, 1 unclip, 2 blend (recovers some blown highlights)
    bool autoBright = true;    // brighten so that 1% of the pixels are white, like most RAW apps
    bool cameraWhiteBalance = true;
};

// Returns a Format_RGBX64 image (camera orientation applied), or a null image and *why.
QImage decode(const QByteArray& data, QString* why, QString* format = nullptr, const Options& o = {});
// Camera make and model ("Canon EOS 40D") or empty.
QString cameraName(const QByteArray& data);

// Lens metadata for lens profile corrections. Zero / empty = unknown.
struct LensInfo {
    QString make, model, lens;
    double focal = 0, aperture = 0, distance = 0, focal35 = 0;
    double iso = 0, exposure = 0; // exposure in seconds
    QString taken, artist;        // taken: "2024:05:01 12:30:00"
};
LensInfo lensInfo(const QByteArray& data);

} // namespace RawDecode
