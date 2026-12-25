#pragma once

#include "Model3d.h"

#include <QSet>

#include <functional>

// Texture layouts ("unwrapping"): where each triangle finds its paint.
namespace ModelUnwrap {
// How much of a material's texture is used by more than one place on the model, 0..1. Paint there shows up in all of them.
float shared(const Model3d& model, int material);
// Materials that can't be painted well as they are: no layout at all, or one where different sides share the same spot.
QSet<int> needed(const Model3d& model);
// Lays the materials out anew, each in a texture of its own. `progress` gets 0..100 and returns false to stop.
bool unwrap(Model3d& model, const QSet<int>& materials, int textureSize, const std::function<bool(int)>& progress = {});
}
