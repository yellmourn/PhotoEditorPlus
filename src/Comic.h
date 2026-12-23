#pragma once

#include <QPolygonF>
#include <QString>
#include <QStringList>

#include <vector>

class Document;
class Layer;

// Comic pages: every panel is a group with a straight-edged vector mask, white paper, a layer to draw on and a border
// (a shape), so panels stay ordinary layers that open anywhere.
namespace Comic {

struct Look {
    double gutter = 24;  // px between panels
    double margin = 60;  // px around the page
    double border = 6;   // px, 0 = none
};

QStringList layouts();
// Panels of a ready-made page.
std::vector<QPolygonF> layout(int index, const QSize& page, const Look& look);
// All of a layout's panels as a new "Comic Page" group.
Layer* addPage(Document* doc, int index, const Look& look);
Layer* addPanel(Document* doc, const QPolygonF& shape, const Look& look);

std::vector<Layer*> panels(const Document* doc);
QPolygonF shape(const Layer* panel);          // empty when it isn't a panel
void setShape(Layer* panel, const QPolygonF& p);
Layer* drawing(Layer* panel);                 // the layer to paint on
bool setBorder(Document* doc, double width);  // of every panel

// Both sides of the line a-b with the gutter between them; false when the line misses the panel.
bool split(const QPolygonF& p, const QPointF& a, const QPointF& b, double gutter, QPolygonF* one, QPolygonF* two);
// Cuts panels along the line; the drawing stays in both parts. Returns how many were cut (no history step).
int cut(Document* doc, const std::vector<Layer*>& panels, const QPointF& a, const QPointF& b, double gutter);
// Makes one panel of two; `other` goes away, its drawing is kept.
void join(Layer* panel, Layer* other);

struct Edge {
    Layer* panel = nullptr;
    int index = 0;
};
// The edge and those of the neighbours that face it across the gutter.
std::vector<Edge> facing(const std::vector<Layer*>& panels, const Edge& e, double gutter);
QPolygonF withEdgeMoved(const QPolygonF& p, int edge, double by); // outwards = positive

} // namespace Comic
