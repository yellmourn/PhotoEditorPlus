#pragma once

#include <QString>
#include <QStringList>

class Document;
class QObject;

// GIMP .xcf files (read only): layers, layer groups, positions, opacity, visibility, blend modes and
// layer masks. 8-bit, 16-bit, 32-bit and floating point images (16-bit and deeper open as 16 bits).
// RGB, grayscale and indexed colour; uncompressed, RLE and zlib tiles.
namespace Xcf {

bool isXcf(const QString& path);
Document* read(const QString& path, QString* errorMessage, QObject* parent = nullptr);

// Saves layers, groups, masks, opacity, visibility, blend modes (with GIMP's linear or perceptual mixing),
// alpha channels and resolution. Type, shapes and smart objects become pixels; effects and fill layers are
// baked in; adjustment layers are left out. `notes` gets one plain sentence per thing that changed.
bool write(const Document& doc, const QString& path, QString* errorMessage, QStringList* notes = nullptr);

} // namespace Xcf
