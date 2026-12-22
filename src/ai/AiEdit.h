// Editor-side offline AI commands. Each one uses the AI helper when its model is installed and the
// classic (non-AI) way otherwise, and always puts its result in a new layer, a mask or the selection.
#pragma once

#include <QImage>
#include <QList>
#include <QPointF>
#include <QRect>
#include <QString>

class Document;
class QWidget;

namespace AiEdit {

// Document-sized Grayscale8 mask of the main subject (null + *why when it can't).
QImage subjectMask(Document* d, QWidget* parent, QString* why);
// Document-sized mask of the object in `box` and/or at the points (label 1 = include, 0 = exclude).
// Without the AI model a colour-based guess inside the box is used.
QImage objectMask(Document* d, const QRect& box, const QList<QPointF>& points, const QList<int>& labels, QWidget* parent,
                  QString* why, bool* usedAi = nullptr);
// Classic object finder: separates the box's contents from colours along its edge.
QImage classicObjectMask(const QImage& image, const QRect& box);

// Removes what's under `hole` (document-sized Grayscale8): the fill goes into a "Remove" layer above the
// active layer (reused when the active layer already is one). Returns false + *why when it can't.
bool removeArea(Document* d, const QImage& hole, QWidget* parent, QString* why, bool* usedAi = nullptr);

// Select > Subject, Layer > Remove Background.
bool selectSubject(Document* d, QWidget* parent);
bool removeBackground(Document* d, QWidget* parent);

} // namespace AiEdit
