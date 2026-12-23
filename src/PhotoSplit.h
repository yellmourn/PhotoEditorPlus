#pragma once

#include <QImage>
#include <QPolygonF>

#include <vector>

// Finds the separate photos on one scan (File > Automate > Crop and Straighten Photos).
namespace PhotoSplit {

// Four corners per photo (top left, top right, bottom right, bottom left), left to right and top to bottom.
std::vector<QPolygonF> find(const QImage& scan);
// One photo cut out and turned straight.
QImage cut(const QImage& scan, const QPolygonF& corners);
// The smallest rectangle around points: corners as above, turned by 45 degrees at most.
QPolygonF smallestBox(std::vector<QPointF> points);

} // namespace PhotoSplit
