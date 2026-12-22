#pragma once

#include "PsdKeep.h"

#include <QString>

#include <vector>

// Author, copyright and camera details inside picture files. They are held the way Photoshop files
// store them (image resources), so they go from a JPEG into a PSD and back.
namespace PhotoInfo {

constexpr int kIptc = 1028;      // captions, author, keywords
constexpr int kCopyright = 1034; // "copyrighted" flag
constexpr int kUrl = 1035;
constexpr int kExif = 1058;      // camera settings
constexpr int kXmp = 1060;       // the newer form of all of them

// From a JPEG or PNG file; empty when there are none. The picture is taken to be turned upright
// already, so the stored camera orientation is reset.
std::vector<PsdKeep::Resource> read(const QString& path);
// Adds them to a JPEG or PNG file just written. Other formats stay as they are.
bool embed(const QString& path, const std::vector<PsdKeep::Resource>& info);

} // namespace PhotoInfo
