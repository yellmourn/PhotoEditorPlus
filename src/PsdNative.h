#pragma once

#include "Layer.h"

#include <QByteArray>
#include <QColor>
#include <QPolygonF>
#include <QString>
#include <QVariant>

#include <utility>
#include <vector>

struct TextData;
struct ShapeData;
struct SmartObjectData;
struct StrokeStyle;
struct CharStyle;
class PsdObj;

// Writes our layers the way Photoshop itself stores them, so text, shapes, fills and smart objects
// stay editable there. PsdFormat puts the blocks into the file.
namespace PsdNative {

// Any colour object of a descriptor (RGB, HSB, CMYK, gray, Lab) as RGB. Invalid when there is none.
QColor color(const QVariantMap& c);

// ---- type layers
// "TySh" block. Empty when the text can't be described there (type on a path, or none at all).
QByteArray textBlock(const TextData& data, double dpi);
// The same block with its text moved by (dx, dy).
QByteArray moveTextBlock(const QByteArray& tysh, double dx, double dy);
// PostScript name of the font a style uses ("Arial-BoldMT"); the saved name when it isn't installed.
QString postScriptName(const CharStyle& s);

// ---- fills and shapes
// Fill contents: the block key (SoCo, GdFl or PtFl) and its descriptor.
std::pair<QByteArray, PsdObj> fillContent(const FillData& f);
PsdObj gradient(const FillData& f);
QByteArray strokeBlock(const ShapeData& s, double dpi);  // vstk
QByteArray originBlock(const ShapeData& s, double dpi);  // vogk; empty for free paths

// ---- patterns
QString patternId(const QImage& tile);                   // the same tile always gets the same id
QByteArray patternEntry(const QImage& tile, const QString& name, const QString& id);

// ---- smart objects
QString smartId(const QString& uid, const QByteArray& contents); // in the form Photoshop expects (GUID)
QByteArray placedBlock(const SmartObjectData& d, const QPolygonF& quad, const QString& id, double dpi); // SoLd
QByteArray placedBlockOld(const SmartObjectData& d, const QPolygonF& quad, const QString& id);          // PlLd
QByteArray embeddedFile(const SmartObjectData& d, const QString& id); // one entry of the lnk2 block
// Moves the corners stored in a SoLd / PlLd / SoLE block.
QByteArray movePlaced(const QByteArray& key, const QByteArray& block, const QPolygonF& quad);

// ---- artboards
QByteArray artboardBlock(const QRect& frame, const QColor& color);

} // namespace PsdNative
