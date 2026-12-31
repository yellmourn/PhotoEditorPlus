#pragma once

#include "PsdKeep.h"

#include <QByteArray>
#include <QImage>
#include <QJsonObject>
#include <QString>

#include <memory>
#include <vector>

class Document;

// HDR photos for phones ("Ultra HDR" / ISO 21496-1): an ordinary JPEG that every program can show, with a second small
// picture behind it, the gain map. It says how much brighter each place gets on a screen that can do more than white.
// The map is described twice, the way Android 14 reads it (XMP) and the way iPhones and newer Androids do (ISO).
namespace UltraHdr {

// All brightness steps are base 2 logarithms of linear light: 2 = four times as bright.
struct GainMap {
    QImage map;            // Grayscale8, or RGB32 when each color has its own
    double min[3] = {0, 0, 0}, max[3] = {0, 0, 0}, gamma[3] = {1, 1, 1};
    double offsetSdr[3] = {1 / 64., 1 / 64., 1 / 64.}, offsetHdr[3] = {1 / 64., 1 / 64., 1 / 64.};
    double from = 0, full = 0; // screens below `from` ignore the map, those that reach `full` use all of it
    bool isNull() const { return map.isNull(); }
    bool glows() const { return !map.isNull() && full > 0.01; }
};

// ---- files
bool looksLike(const QByteArray& jpeg);            // quick: may it hold a gain map?
GainMap read(const QByteArray& jpeg);              // null when there is none we understand
QByteArray join(const QByteArray& jpeg, const GainMap& gain, int quality); // empty = that isn't a JPEG we can add to

// ---- the photo to save
struct Photo {
    QImage sdr;       // as every screen shows it: RGB32, sRGB or Display P3
    QByteArray icc;   // of these pixels
    QImage deep;      // 32-bit documents: floats that may go above 1.0, same size
    bool ownColors = true; // sdr has the document's own colors (false = they were converted)
    QImage selection; // grey, or null
    GainMap kept;     // the glow the opened photo came with, as far as it still fits
};
Photo of(const Document& doc);
// Settings: "source" glow (bright parts) / range (32 bits) / kept, "times" how much brighter at most, "start" % brightness
// where it begins, "colored" also strong colors, "inside" only in the selection. `longest` = size of the map.
GainMap make(const Photo& photo, const QJsonObject& settings, int longest);
int mapSize(const QSize& photo);

// The gain at every pixel of a picture of this size, 0..`full` steps, and what an HDR screen shows (linear floats, 1 = white).
QImage shown(const QImage& sdr, const GainMap& gain, double weight = 1);
QImage imitated(const QImage& sdr, const GainMap& gain); // as an HDR screen, but darker so that it fits a normal one
QImage marked(const QImage& sdr, const GainMap& gain);   // the glowing places in orange
double share(const GainMap& gain);                       // how much of the photo glows, 0..1

struct Options {
    int quality = 92;
    int longest = 0; // pixels of the longer side, 0 = as it is
    double dpi = 72;
    std::vector<PsdKeep::Resource> info;
};
bool save(const Photo& photo, const GainMap& gain, const QString& path, const Options& o, QString* error);

// ---- opened photos
// Remembers the gain map of a photo that was just opened, so that it can be saved with it again.
void keep(Document* doc, const QString& path);

} // namespace UltraHdr
