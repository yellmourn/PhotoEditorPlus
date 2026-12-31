#pragma once

#include "Collage.h"
#include "VectorPath.h"

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QLineF>
#include <QPainterPath>
#include <QString>
#include <QStringList>

#include <vector>

// Stickers: a border and a cut line around a picture, as many as fit on a sheet, and files for cutting machines.
// Every length is in millimeters. Works on any thread.
namespace Sticker {

struct Look {
    enum Shape { Around, Rounded, Rectangle, Oval, Circle };
    int shape = Around;
    double border = 3;
    QColor color = Qt::white;
    double smooth = 2;       // Around: gaps narrower than twice this are bridged
    double radius = 5;       // Rounded: of the corners
    bool holes = false;      // Around: holes in the picture are cut out too
    bool onePiece = true;    // Around: loose parts are joined, so that there is one sticker
};

// Where a sticker is cut. Its bounding box starts at 0, 0.
struct Cut {
    VectorPath path;
    QRectF art;              // where the picture lies
    QPainterPath clip;       // the picture shows only inside this (empty = everywhere)
    QSizeF size;
    bool isEmpty() const { return path.subs.empty(); }
    QPainterPath area() const; // the path with its holes, curves kept
};
// `art`: ARGB32_Premultiplied. `longest`: the longer side of the finished sticker, border included.
Cut cut(const QImage& art, const Look& look, double longest);

// The finished sticker. Its picture reaches `bleed` past the cut line on every side.
QImage draw(const QImage& art, const Cut& c, const Look& look, double pixelsPerMm, double bleed = 0);

// Does the picture stand on a background of one color? Then a copy without it, otherwise a null image.
QImage withoutPlainBackground(const QImage& picture);

struct Paper {
    QString name;
    QSizeF size;
    QSizeF cricut, joy2;     // what Cricut machines can print and cut on it (empty = not possible)
};
const std::vector<Paper>& papers();

struct Machine {
    enum Kind { Cricut, CricutJoy2, Silhouette, Brother, Other, ByHand };
    QString name;
    double margin;           // a good distance to the edge of the paper
    bool png, svg, dxf, pdf; // the files it needs
    QString steps;           // what to do with them
    bool isCricut = false;
};
const std::vector<Machine>& machines(); // in the order of Kind

// How many of each sticker (0 = as many as fit; several of those share the space evenly).
struct Want {
    QSizeF size;
    int copies = 0;
};
using Sheets = std::vector<std::vector<Collage::Placed>>;
Sheets arrange(const QSizeF& area, double margin, double gap, const std::vector<Want>& wants);

// The cut line of a sticker on the sheet.
QTransform placed(const Collage::Placed& p, const QSizeF& sticker);

// Files with cut lines, at their real size. `frame`: the part of the sheet that the file shows.
// `folds`: lines to score, in a color / on a layer of their own.
QByteArray svg(const std::vector<VectorPath>& lines, const QRectF& frame, const std::vector<QLineF>& folds = {});
QByteArray dxf(const std::vector<VectorPath>& lines, const QRectF& frame, const std::vector<QLineF>& folds = {});

} // namespace Sticker
