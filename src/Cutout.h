#pragma once

#include <QImage>
#include <QString>
#include <QStringList>

class Document;
class Layer;

// What Select and Mask, Focus Area and the like do with the mask they made.
namespace Cutout {

enum Output { ToSelection, ToLayerMask, ToNewLayer, ToNewLayerWithMask, ToNewDocument, ToNewDocumentWithMask };
QStringList outputNames();

// Puts the mask (Grayscale8, document size) where `output` says as one history step called `step`.
// decontaminate 0..1 takes the old background's colour out of soft edges (new layers and documents only).
// Returns a new document (the caller shows and owns it) for the last two kinds, otherwise null.
Document* deliver(Document* d, const QImage& mask, Output output, double decontaminate, const QString& step);

// Multiplies a layer's pixels (also its 16/32-bit ones) by a document-sized mask.
void applyMask(Document* d, Layer* layer, const QImage& mask);

} // namespace Cutout
