#pragma once

#include "Model3d.h"

#include <functional>

// Opens 3D model files. FBX and OBJ go through ufbx, .blend and .max through readers of our own, the rest through assimp.
namespace ModelImport {

struct Format {
    QString name;
    QStringList suffixes;
};
const QList<Format>& formats();
QStringList suffixes(); // lower case, without the dot
bool canRead(const QString& path);
// Suffixes that are also something else ("ase" is a color library too, "x"...) are only taken when the content fits.
QString fileFilter(); // for file windows

// Null = could not be read, with the reason in `error`. Works on any thread.
std::shared_ptr<Model3d> read(const QString& path, QString* error);

// Looks for the picture files of the materials: where the file says, then next to the model and in the usual folders.
void findPictures(Model3d& model, const QString& extraFolder = QString());

// The readers (also used on their own by the checks). They leave cleaning up to read().
bool readBlend(const QString& path, Model3d& model, QString* error);
bool readMax(const QString& path, Model3d& model, QString* error);
bool readUfbx(const QString& path, Model3d& model, QString* error);
bool readAssimp(const QString& path, Model3d& model, QString* error);
bool readUsd(const QString& path, Model3d& model, QString* error);
bool readMaya(const QString& path, Model3d& model, QString* error);
bool readZBrush(const QString& path, Model3d& model, QString* error);

} // namespace ModelImport
