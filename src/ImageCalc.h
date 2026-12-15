#pragma once

#include "Layer.h"

#include <QImage>
#include <QPoint>
#include <QString>
#include <QStringList>

#include <vector>

class Document;

// Image › Apply Image, Image › Calculations and Image › Adjustments › Match Color.
namespace ImageCalc {

// Channel ids for sources: colour channels, grey, transparency, alpha channels, the selection.
enum : int { Red = 0, Green = 1, Blue = 2, Gray = 3, Transparency = 4, Composite = 5, Selection = 50, AlphaBase = 100 };

struct ChannelChoice {
    QString name;
    int id;
};
// Channels a document offers. withComposite: "RGB" first (Apply Image); otherwise "Gray" (Calculations).
std::vector<ChannelChoice> channelsOf(const Document* doc, bool withComposite);

// The document (layerId 0 = merged) at document size, ARGB premultiplied.
QImage layerPixels(const Document* doc, quint64 layerId);
// One channel as a document-sized grey image.
QImage channel(const Document* doc, quint64 layerId, int channelId, bool invert);

// Apply Image blending: the extra "Add" and "Subtract" use scale and offset.
struct Blend {
    int mode = 0;            // index into blendNames()
    double opacity = 1.0;
    double scale = 1.0;      // Add/Subtract
    int offset = 0;          // Add/Subtract
};
QStringList blendNames();
float blend(const Blend& b, float base, float src); // 0..1

// Blends `src` (document-sized; ARGB, or grey when `srcGray`) into `target`, whose top-left sits at `offset`
// in the document. mask: document-sized grey or null. preserveTransparency keeps target alpha.
void applyImage(QImage& target, const QPoint& offset, const QImage& src, bool srcGray, const Blend& b,
                const QImage& mask, bool preserveTransparency);
// Calculations: two grey channels blended into a new grey image.
QImage calculate(const QImage& a, const QImage& b, const Blend& blend, const QImage& mask);

// Match Color: moves the colour statistics (Lab mean and spread) of `target` towards `source`.
// Selections (grey, same size as the image they belong to, or null) restrict where statistics are taken.
struct MatchOptions {
    int luminance = 100;   // 1..200
    int intensity = 100;   // 1..200 (colour saturation)
    int fade = 0;          // 0..100
    bool neutralize = false;
};
QImage matchColor(const QImage& target, const QImage& targetSel, const QImage& source, const QImage& sourceSel,
                  const MatchOptions& o);

} // namespace ImageCalc
