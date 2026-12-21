#pragma once

#include <QJsonObject>
#include <QImage>
#include <QPoint>
#include <QSize>
#include <QStringList>

// The Camera Raw engine: develops a picture with the settings of the Camera Raw window (Basic,
// Curve, Detail, Color Mixer, Color Grading, Optics, Effects). Works on 8-bit (ARGB32 premultiplied)
// and 16-bit (RGBA64 / RGBX64) images and returns the same format. Used by Filter > Camera Raw Filter,
// smart filters and RAW files when they open.
namespace CameraRaw {

// Colour Mixer bands, in order: red, orange, yellow, green, aqua, blue, purple, magenta.
const QStringList& bands();

// `scale` < 1 when developing a smaller preview (radii shrink with it). `offset`/`docSize` place
// the image in the document so the vignette is centred on the canvas.
QImage develop(const QImage& src, const QJsonObject& p, double scale = 1.0, QPoint offset = {}, QSize docSize = {});
// develop() on the graphics card (8-bit pictures, main thread only): a null image when the card
// can't do it, so the caller uses the processor. develop() tries this first by itself.
QImage developOnGpu(const QImage& src, const QJsonObject& p, double scale = 1.0, QPoint offset = {}, QSize docSize = {});

// True when every setting is at its default (nothing to do).
bool isIdentity(const QJsonObject& p);

// Temperature/tint that make the picture's average neutral (the "Auto" white balance).
void autoWhiteBalance(const QImage& img, double* temp, double* tint);
// Settings that brighten and balance the picture (the "Auto" button in Basic).
QJsonObject autoTone(const QImage& img);

// White balance presets: name -> temperature, tint (relative to the camera's setting).
struct WbPreset { const char* name; double temp, tint; };
const std::vector<WbPreset>& wbPresets();

} // namespace CameraRaw
