#pragma once

#include <QImage>
#include <QJsonObject>
#include <QPolygonF>

// Cage warp (Edit > Cage Warp): a polygon "cage" is drawn around part of a layer, then its corners are
// moved; everything inside bends smoothly with them (mean value coordinates).
namespace Cage {

// Weights of `p` against the polygon (sum 1). Exact at the corners, smooth inside.
void weights(const QPolygonF& cage, const QPointF& p, std::vector<double>& w);

// src is ARGB32 premultiplied at `offset` in the document; cage/moved are in document coordinates.
// clearOriginal: the area inside the original cage becomes transparent before the bent part is drawn
// (otherwise the original stays underneath). `step` = grid spacing of the exact map (smaller = slower).
QImage render(const QImage& src, const QPoint& offset, const QPolygonF& cage, const QPolygonF& moved,
              bool clearOriginal, int step = 6);

QJsonObject toJson(const QPolygonF& cage, const QPolygonF& moved, bool clearOriginal);
void fromJson(const QJsonObject& o, QPolygonF* cage, QPolygonF* moved, bool* clearOriginal);

} // namespace Cage
