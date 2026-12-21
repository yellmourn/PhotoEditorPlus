#pragma once

#include <QString>

class Document;
class QObject;

// GIMP .xcf files (read only): layers, layer groups, positions, opacity, visibility, blend modes and
// layer masks. 8-bit, 16-bit, 32-bit and floating point images (16-bit and deeper open as 16 bits).
// RGB, grayscale and indexed colour; uncompressed, RLE and zlib tiles.
namespace Xcf {

bool isXcf(const QString& path);
Document* read(const QString& path, QString* errorMessage, QObject* parent = nullptr);

} // namespace Xcf
