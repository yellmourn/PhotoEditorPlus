#pragma once

#include <QImage>
#include <QList>
#include <QPair>
#include <QString>

// Pictures to paint through (ModelStage::startStencil): white lets the paint through. They repeat without a seam.
namespace Stencils {
QList<QPair<QString, QString>> all(); // id, name
QImage make(const QString& id, int size); // Grayscale8
// The shape of a see-through picture, or the brightness of a full one
QImage fromPicture(const QImage& picture);
} // namespace Stencils
