// AI > Draw a Change: arrows, scribbles and rough drawings on the picture say what should change.
// Tried with the real FLUX.2 klein 4B (2026-12): shown a picture with a color scribble on it, it only wipes the
// scribble off. So the program does what the marks say by itself (outlines from the object model, gaps from the inpainting
// model), exactly where they were drawn, and the image model turns that draft, with the rough drawings in it, into one photo.
#pragma once

#include "AiMake.h"

#include <QColor>
#include <QImage>
#include <QList>
#include <QPolygonF>

#include <functional>

class QPainter;

namespace AiDraw {

struct Mark {
    enum Kind { Move, Color, Remove, Draw } kind = Move;
    QPolygonF line;      // one stroke, in pixels of the picture
    QColor color = Qt::red;
    double width = 12;
};

struct Draft {
    QImage picture;      // the picture with the marks carried out, rough drawings painted on; opaque or as the original
    QImage touched;      // Grayscale8: where it isn't the original any more
    QImage filled;       // Grayscale8: the gaps that were filled in (null = none)
    QList<Mark::Kind> done; // the kinds of marks in it
    QStringList paints;  // the colors of the rough drawing, in words
    bool has(Mark::Kind k) const { return done.contains(k); }
};

// Carries out the marks. Null picture + *why when it can't, or was cancelled.
Draft draft(const QImage& picture, const QList<Mark>& marks, const AiMake::Runner& run, QString* why);

struct Finish {
    QString drawing;     // what the rough drawing shows; without these words the model leaves it a drawing
    int size = 768;
    quint32 seed = 1;
};
QString sentence(const Draft& d, const QString& drawing); // what the image model is told
// Lets the image model finish the draft. The patch holds only what is different from the original.
AiEdit::Patch finish(const Draft& d, const Finish& f, const AiMake::Runner& run, QString* why);
// The draft as it is, as a patch.
AiEdit::Patch asPatch(const Draft& d);

// The marks as the person sees them; `toView` = from pixels of the picture to where it is drawn, `scale` its enlargement.
void paint(QPainter& p, const QList<Mark>& marks, const std::function<QPointF(QPointF)>& toView, double scale);

// ---- parts of it, for the checks
// Strokes that cross something out together (the two lines of an X) are one box.
QList<QRect> crossedOut(const QList<Mark>& marks, const QSize& size);
QString colorWord(const QColor& c); // "red", "brown"
// The thing in another color, lit and shaded as before. mask: Grayscale8.
QImage recolored(const QImage& picture, const QImage& mask, const QColor& color);

} // namespace AiDraw
