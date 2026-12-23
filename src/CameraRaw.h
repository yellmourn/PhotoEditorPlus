#pragma once

#include <QJsonObject>
#include <QImage>
#include <QPoint>
#include <QPolygonF>
#include <QRectF>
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

// ---- Masks: p["masks"] = [{name, amount, hidden, components: [{type: linear|radial|brush|luminance|color|subject|sky (the last two with a "png" picture),
// op: add|subtract|intersect, invert, ...}], adj: {exposure, contrast, ...}}]. Geometry in fractions
// of the document size. Local adjustment keys, as {key, label, min, max, decimals}:
struct LocalKey { const char* key; const char* label; double min, max; int decimals; };
const std::vector<LocalKey>& localKeys();
// How strongly `mask` applies to each pixel of `img` (placed like develop()): a Grayscale8 image.
QImage maskWeights(const QImage& img, const QJsonObject& mask, double scale = 1.0, QPoint offset = {}, QSize docSize = {});

// Which pixels a Point Color swatch (p["pointColors"] entry) changes: a Grayscale8 image.
QImage pointWeights(const QImage& img, const QJsonObject& point);

// ---- Crop and straighten (RAW files when they open): cropL/T/R/B (fractions of the straightened
// picture, default 0, 0, 1, 1) and cropAngle (degrees, clockwise).
bool hasCrop(const QJsonObject& p);
QRectF cropRect(const QJsonObject& p);
// Corners (TL, TR, BR, BL) of the crop in the original picture's pixels, and the result size.
QPolygonF cropQuad(const QJsonObject& p, QSize size, QSize* outSize = nullptr);
// The cropped picture (same format family as img).
QImage applyCrop(const QImage& img, const QJsonObject& p);
// Largest rectangle with the crop's centre and aspect that stays inside the picture when it is
// straightened by `angle` (fractions).
QRectF fitCrop(const QRectF& want, double angle, QSize size);

} // namespace CameraRaw
