// Edit > Hide Private Things: finds faces, license plates and words in a photo (with the AI helper) and works out what to put over them.
// Nothing here changes a document.
#pragma once

#include "ai/AiMake.h"

#include <QColor>
#include <QImage>
#include <QList>
#include <QPainterPath>
#include <QPolygonF>
#include <QString>

namespace Privacy {

enum Kind { Face, Plate, Words, Own }; // Own: a box someone drew

struct Thing {
    Kind kind = Face;
    QPolygonF shape;   // four corners in the picture, as tight as it was found
    QString text;      // Words: what they say
    double score = 0;
    bool on = true;    // gets hidden
};

// Everything of one kind. False + *why when the search failed; nothing found is no failure.
bool find(Kind kind, const QImage& picture, const AiMake::Runner& run, QList<Thing>* out, QString* why);
bool canFind(Kind kind);
// The words on a plate are found as words too: such double finds go (from both lists as one).
void tidy(QList<Thing>* things);
// Phone numbers, mail addresses, account numbers...
bool looksPrivate(const QString& text);

enum Style { Blur, Pixels, Solid };
struct Look {
    Style style = Blur;
    int strength = 50; // 0..100, not for Solid
    QColor color = Qt::black;
    quint32 seed = 1;  // the colors are taken from slightly wrong places, so that nobody can calculate backwards
};
// What gets covered: larger than what was found, and round for faces.
QPainterPath outline(const Thing& t);
struct Cover {
    QImage image;      // ARGB32 premultiplied
    QRect rect;        // of the picture
};
Cover cover(const QImage& picture, const Thing& t, const Look& look);
Cover together(const QList<Cover>& covers);

} // namespace Privacy
