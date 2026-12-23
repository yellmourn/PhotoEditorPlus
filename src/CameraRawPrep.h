#pragma once

#include <QByteArray>
#include <QImage>
#include <QJsonObject>
#include <QLineF>
#include <QPoint>
#include <QPointF>
#include <QSize>
#include <QTransform>
#include <vector>

// The Camera Raw steps that need the whole picture and run before the develop settings: noise removal,
// lens corrections, purple/green fringes, spot removal and straightening (Upright, Transform).
// CameraRaw::develop() calls these by itself; the window also uses the pieces directly.
namespace CameraRaw {

// True when `p` has any of these steps turned on.
bool needsPrep(const QJsonObject& p);
// The picture after these steps (same format as src). Kept for the last few pictures, so moving a
// tone slider doesn't repeat them. scale/offset/docSize as in develop().
QImage prepare(const QImage& src, const QJsonObject& p, double scale = 1.0, QPoint offset = {}, QSize docSize = {});
// The settings that are left for develop() after prepare().
QJsonObject afterPrep(const QJsonObject& p);
// Forgets the kept pictures (frees their memory).
void clearPrepCache();

// ---- Spot removal: p["spots"] = [{x, y, sx, sy (fractions of the document), r (fraction of its width),
// type: heal|clone, feather, opacity}]. x, y is the spot, sx, sy the place that covers it.
// A good place to copy from for a spot; `spots` are the others (their places are avoided).
QPointF findSpotSource(const QImage& picture, QPointF spot, double r, const QJsonArray& spots);
// A black and white picture that makes dust and marks stand out ("Visualize Spots"). threshold 0..1.
QImage visualizeSpots(const QImage& picture, double threshold);

// ---- Straightening. Lines are in pixels of the picture.
std::vector<QLineF> findLines(const QImage& picture);
// The correction that makes `lines` upright and level, as nine numbers for p["upright"] (empty when there
// are too few lines). mode: auto, level, vertical, full or guided. focal: in half picture diagonals, 0 = unknown.
QJsonArray solveUpright(const QString& mode, const std::vector<QLineF>& lines, QSize size, double focal = 0);
// Picture pixels -> straightened picture pixels, for all transform settings together.
QTransform transformFor(const QJsonObject& p, QSize docSize);

// ---- Noise removal: p["denoise"] 0..100. Uses the AI result when the window made one for this very
// picture (setDenoised), otherwise a wavelet method.
void setDenoised(const QImage& src, const QImage& clean);
bool hasDenoised(const QImage& src);
QImage denoiseClassic(const QImage& src, double amount, double scale = 1.0);

} // namespace CameraRaw
