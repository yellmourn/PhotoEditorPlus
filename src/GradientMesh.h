#pragma once

#include <QColor>
#include <QImage>
#include <QJsonObject>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>

#include <vector>

class Document;
class Layer;

// Gradient mesh: a net of points with colors that flow smoothly into each other. The layer holds the drawn picture; the
// net it was made from is kept on it (`Layer::recipe`, kind "mesh").
namespace GradientMesh {

struct Point {
    QPointF p;
    QColor color = Qt::white; // with its opacity
};
struct Data {
    int rows = 0, columns = 0;  // of squares
    std::vector<Point> points;  // (rows + 1) x (columns + 1), row by row

    Point& at(int row, int column) { return points[size_t(row * (columns + 1) + column)]; }
    const Point& at(int row, int column) const { return points[size_t(row * (columns + 1) + column)]; }
    QJsonObject toJson() const;
    static Data fromJson(const QJsonObject& o);
};

Data grid(const QRectF& area, int rows, int columns, const QColor& color);
void sample(Data& d, const QImage& picture, const std::vector<int>& points = {}); // colors from the picture; none = all points
QPointF place(const Data& d, double row, double column); // on the curved surface (0..rows, 0..columns)
QColor color(const Data& d, double row, double column);
bool locate(const Data& d, const QPointF& p, double* row, double* column); // where in the net a spot is
QPainterPath line(const Data& d, bool alongRow, int index); // one of the net's lines
QPainterPath outline(const Data& d);
// A new line of points through the middle of the net (nothing changes in the picture except at the new points' neighbors).
void insertRow(Data& d, double at);
void insertColumn(Data& d, double at);
bool removeRow(Data& d, int row);       // false for the outer ones
bool removeColumn(Data& d, int column);

QImage render(const Data& d, const QRect& limits, QPoint* offset);

bool is(const Layer* l);
Data data(const Layer* l);              // where it is now, also after the layer was moved or resized
void apply(Document* doc, Layer* l, const Data& d); // draws it into the layer, no history step

} // namespace GradientMesh
