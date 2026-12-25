#pragma once

#include "Model3d.h"

#include <array>

// Writes a painted model for other programs.
namespace ModelExport {
using Pictures = QVector<std::array<QImage, Model3d::MapCount>>; // for each material; a null picture = not painted

// One .glb file with everything inside.
bool writeGlb(const Model3d& model, const Pictures& pictures, const QString& path, QString* error);
// An .obj with its .mtl file and the pictures as PNG files beside it. `written` gets all the files.
bool writeObj(const Model3d& model, const Pictures& pictures, const QString& path, QString* error, QStringList* written = nullptr);
// The file name of a painted picture: "robot_Body_Color.png".
QString pictureName(const Model3d& model, int material, int map, const QString& ending = QStringLiteral("png"));
// Light grey up, dark down, as the direction every spot faces.
QImage normalFromBump(const QImage& bump, float strength = 1);
}
