#pragma once

#include <QColor>
#include <QJsonArray>
#include <QLineF>
#include <QPointF>
#include <QString>

#include <vector>

class CanvasView;
class Document;
class QPainter;

// Things placed on top of the picture that are not pixels: colour sampler points, notes, count marks,
// the ruler line and the measurement log. Kept in the document's metadata (saved in our PSD block).
namespace Annotations {

struct Note {
    QPointF pos;
    QString author;
    QString text;
    QColor color{0xff, 0xd6, 0x3c};
};

struct CountGroup {
    QString name = "Count Group 1";
    QColor color{0x2a, 0x8c, 0xff};
    bool visible = true;
    int markerSize = 3;   // 1..10
    int labelSize = 10;   // points
    std::vector<QPointF> points;
};

struct Data {
    std::vector<QPointF> samplers;      // up to 10
    std::vector<Note> notes;
    int currentNote = -1;
    std::vector<CountGroup> counts{CountGroup()};
    int currentCount = 0;
    bool hasRuler = false;
    QPointF r0, r1, r2;                 // r2 used when protractor is on (angle at r0)
    bool protractor = false;
    QJsonArray log;                     // Measurement Log rows
};

Data load(const Document* doc);
void save(Document* doc, const Data& d); // emits Document::annotationsChanged
void draw(QPainter& p, const CanvasView* view, const Data& d, bool showRuler);

// Ruler readouts: angle in degrees (familiar sign: counter-clockwise positive) and lengths.
double rulerAngle(const Data& d);
double rulerLength(const Data& d, int which = 1);

} // namespace Annotations
