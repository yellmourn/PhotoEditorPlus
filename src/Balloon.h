#pragma once

#include <QColor>
#include <QJsonObject>
#include <QPainterPath>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QStringList>

#include <vector>

class Document;
class Layer;
struct CharStyle;

// Speech balloons: a group with a shape layer (body and tails in one outline) and a type layer. What the shape was made
// from is kept on it (`Layer::recipe`, kind "balloon"), so the tails can still be dragged later. Other programs see an
// ordinary shape and ordinary text.
namespace Balloon {

enum Style { Speech, Box, Thought, Shout, Whisper, Caption, Radio, StyleCount };
QStringList styleNames();

struct Tail {
    QPointF tip;
    double bend = 0; // sideways, in parts of its length
};
struct Data {
    int style = Speech;
    QRectF rect; // of the body
    std::vector<Tail> tails;
    double line = 4;
    QColor fill = Qt::white, ink = Qt::black;

    QJsonObject toJson() const;
    static Data fromJson(const QJsonObject& o);
};

QPainterPath body(const Data& d);
QPainterPath outline(const Data& d);        // body and tails joined
QPointF bendPoint(const Data& d, size_t tail); // the handle in the middle of a tail
double bendFor(const Data& d, size_t tail, const QPointF& handle);
QRectF textRect(const Data& d);             // room for the words

// The balloon a layer belongs to: its shape layer, or nullptr.
Layer* shapeOf(Layer* any);
Layer* textOf(const Layer* shape);
std::vector<Layer*> all(const Document* doc); // shape layers, top one last
Data data(const Layer* shape);              // where it is now, also after the Move tool

// `look` = font, size and color of its words. No history step.
Layer* add(Document* doc, const Data& d, const QString& text, const CharStyle& look);
void apply(Document* doc, Layer* shape, const Data& d); // draws it anew and puts the words in the middle
QString text(const Layer* shape);
void setText(Document* doc, Layer* shape, const QString& text, const CharStyle& look);
bool fits(const Document* doc, const Layer* shape);
void fitToText(Document* doc, Layer* shape); // as big as its words need, around the same middle

} // namespace Balloon
