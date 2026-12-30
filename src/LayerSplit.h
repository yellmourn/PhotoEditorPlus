// AI > Split into Layers: from the small layers an AI model draws to layers as big and as sharp as the picture itself.
// The model works on a small copy and draws everything anew; what can be seen in the picture must keep its own pixels,
// and only what was hidden behind something may be the model's. Works in any thread, knows nothing of documents.
#pragma once

#include <QImage>
#include <QList>
#include <QPoint>
#include <QString>

#include <functional>

namespace LayerSplit {

struct Piece {
    QImage image;  // ARGB32_Premultiplied, only as big as it needs to be
    QPoint at;     // in the picture
    QString name;
    int from = 0;  // the model's layer it comes from, 0 = the bottom one
};

struct Options {
    bool separate = false; // things on one layer that don't touch each other get layers of their own
    int mostPieces = 24;   // no more than this many layers in all; the smallest things stay together
};

// layers: the bottom one first, all of one size (any size, the shape of the picture), with transparency.
// Returns the bottom one first. Stacked up they show the picture again. Empty layers are left out.
// progress(0..1) may return false to stop (the answer is empty then).
QList<Piece> rebuild(const QImage& picture, const QList<QImage>& layers, const Options& o = {},
                     const std::function<bool(double)>& progress = {});

// Where the bottom layer still shows a thing that also has a layer of its own: the model cut it out and left a copy behind
// (with photos it does that often). Grayscale8 of the layers' size, 255 = to be filled in anew; null when all is well.
QImage leftBehind(const QList<QImage>& layers);

// How far the pieces, stacked up, are from the picture: the mean difference per channel, 0..255.
double difference(const QImage& picture, const QList<Piece>& pieces);

// The things in a mask that stand apart from each other (Grayscale8, the same size as `alpha`), the biggest first.
// Specks and what is over `most` go with the nearest bigger one.
QList<QImage> apart(const QImage& alpha, int most);

} // namespace LayerSplit
