// Edit Text in Photo: turns a line of text in a picture into a type layer that looks the same, and works out what was behind it.
// The lines themselves are found and read by the AI helper (task "read"). Nothing here changes a document; every
// function may run in another thread.
#pragma once

#include "TextEngine.h"

#include <QImage>
#include <QJsonObject>
#include <QPolygonF>
#include <QRect>
#include <QString>
#include <QVector>

#include <functional>

namespace PhotoText {

struct Line {
    QPolygonF quad;    // corners in the picture, from the one at the start of the text's top edge, clockwise
    QString text;
    double score = 0;  // how sure the reader is, 0..1
    double height() const;
};

// The answer of the AI helper. The picture it saw was a part of the whole one, starting at `origin`, `scale` times as large.
QVector<Line> linesFrom(const QJsonObject& info, const QPointF& origin = {}, double scale = 1);

struct Lifted {
    TextData text;       // the same words at the same place: font, size, color, slant, perspective, softness
    double match = 0;    // how well the new letters cover the old ones, 0..1
    QRect area;          // of the picture; the images below belong there
    QImage hole;         // Grayscale8: where the old letters are, with their soft edges, outlines and shadows
    QImage behind;       // what was behind them (ARGB32 premultiplied, only inside the hole). Null when the surface isn't
                         // plain: then the picture around it has to tell (AiEdit::removalPatch)
};

struct Options {
    bool matchFont = true;    // look through the installed fonts; otherwise `family` and `style`
    QString family = "Arial", style = "Regular";
    bool soften = true;       // as soft as the photo
};

// `progress` gets 0..100; returning false stops the work ("Cancelled.").
bool lift(const QImage& picture, const Line& line, double dpi, const Options& options, Lifted* out, QString* why,
          const std::function<bool(int)>& progress = {});

} // namespace PhotoText
