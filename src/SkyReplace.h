#pragma once

#include <QImage>
#include <QList>
#include <QPointF>
#include <QRectF>
#include <QString>

class Document;

// Edit > Sky Replacement: puts another sky behind everything that isn't sky, and lets the new sky's
// light and colour fall on the rest of the picture. Everything stays editable as layers in a group.
namespace SkyReplace {

struct Sky {
    QString id;        // "clouds" (drawn by us) or the file's path
    QString name;
    bool own = false;  // the user's picture
};
QList<Sky> skies();                              // built-in ones, then the user's own
QImage skyImage(const QString& id, int width);   // opaque ARGB32; null when the file is gone
QString userFolder();
// Copies a picture into the user's skies; returns its id or an empty string + *why.
QString addUserSky(const QString& file, QString* why);

struct Settings {
    QString sky = "clouds";
    double shiftEdge = 0;      // -100..100 %: moves the border into the sky (-) or the foreground (+)
    double fadeEdge = 20;      // 0..100: how soft the border is
    double brightness = 0;     // -100..100, of the sky
    double temperature = 0;    // -100..100, of the sky
    double scale = 100;        // 10..400 %
    bool flip = false;
    QPointF offset;            // moved by hand, in fractions of the picture's width
    double light = 50;         // 0..100: how much the foreground takes on the sky's brightness
    double color = 40;         // 0..100: and its colour
    bool singleLayer = false;  // one flattened layer instead of a group of layers
};

// Where the sky picture goes (document pixels) for a mask and its size.
QRectF placement(const QImage& skyMask, const QSize& sky, const Settings& s);
// Adds the layers above everything else (no history step). `skyMask`: Grayscale8, document size.
// `sky`: from skyImage. Returns false when there is nothing to do.
bool apply(Document* d, const QImage& skyMask, const QImage& sky, const Settings& s);

} // namespace SkyReplace
