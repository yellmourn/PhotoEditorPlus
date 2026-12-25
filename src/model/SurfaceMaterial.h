#pragma once

#include "ModelGeometry.h"

#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>

#include <array>
#include <functional>

// Materials for 3D models: color, roughness, metal, bump and glow in one. They are patterns in space, not pictures, so they run
// on over the seams of the texture and need no particular layout. A material is JSON:
//   {"id", "name", "group", "coats": [coat, ...]}     the first coat lies at the bottom
// A coat: {"name", "color", "rough", "metal", "bump", "glow", "size", "patterns": [...], "wear": {...}, "affect": {"bump": 0.5}}.
//   Without "wear" it covers everything; with it only where the wear says ("edges", "hollows", "dust", "drips"...).
// A pattern: {"type", "size", "lo", "hi", "stretch", "warp", "turn", "seed", "color", "mix", "rough", "metal", "bump", "glow", "vary"}.
namespace SurfaceMaterial {

struct Kind {
    QString id, name;
};
const QVector<Kind>& patternKinds();
const QVector<Kind>& wearKinds();
bool wearNeedsShape(const QString& kind); // edges, hollows...: the maps of ModelGeometry

// The settings a wear starts with.
QJsonObject newWear(const QString& kind);
// A coat of its own for this kind of wear, with fitting colors.
QJsonObject newWearCoat(const QString& kind);

// The maps a coat has something to say about (Model3d::Map); glow only when it glows.
bool affects(const QJsonObject& coat, int map);
double strength(const QJsonObject& coat, int map); // 0..1
bool glows(const QJsonObject& material);
bool needsShape(const QJsonObject& material);

struct Result {
    std::array<QImage, Model3d::MapCount> maps; // premultiplied and opaque; null = all of it has the plain color
    std::array<QColor, Model3d::MapCount> plain;
    QImage mask; // Grayscale8; null = everywhere
};
struct Want {
    bool maps = true, mask = true;
};
// Works out one coat for the texture of a material of the model. `seed` makes every piece different.
Result render(const ModelPtr& model, int material, const QSize& size, const QJsonObject& coat, int seed, Want want, const std::function<bool(int)>& progress = {});

// A ball (with a groove, so that wear shows) made of the material.
QImage thumbnail(const QJsonObject& material, int pixels);
ModelPtr previewModel();

} // namespace SurfaceMaterial
