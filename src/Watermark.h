#pragma once

#include <QImage>
#include <QJsonObject>

// A watermark for exported pictures: text or a logo. The settings live in QSettings ("watermark"):
// auto (put it on every export), kind (0 text, 1 picture), text, font, bold, color, file, picture (PNG, base64), size (% of
// the picture's width), opacity, angle, place (0..8 = the nine corners, sides and middle; 9 = all over), margin (%), shadow.
namespace Watermark {

QJsonObject settings();
void setSettings(const QJsonObject& s);
bool onExports();                 // is it switched on for every export?
QImage apply(const QImage& img, const QJsonObject& s);
inline QImage forExport(const QImage& img) { return onExports() ? apply(img, settings()) : img; }
// Only the watermark, on a see-through picture of this size.
QImage alone(const QSize& size, const QJsonObject& s);

} // namespace Watermark
