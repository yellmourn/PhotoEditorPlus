#pragma once

#include "Model3d.h"

#include <QMatrix4x4>

#include <functional>

// Moves what a finely modeled object shows (every wrinkle and screw) onto a simple one of the same shape: as a normal map, which
// makes the light behave as if the detail was there, and as a color picture.
namespace ModelBake {

// How the second model has to be turned, moved and sized to lie on the first one (models from different programs often stand
// on another side or are measured in other units). Leaves it alone when it fits already.
QMatrix4x4 align(const Model3d& onto, const Model3d& other);
std::shared_ptr<Model3d> moved(const Model3d& model, const QMatrix4x4& by);
// How far the second one is away from the first, on average, in half diagonals of the first (0 = the same shape).
float distance(const ModelPtr& onto, const ModelPtr& other);

struct Options {
    float reach = 0.03f; // how far to look for the detail, in half diagonals of the simple model
    bool fine = false; // four samples for each texel
    bool color = false;
};
struct Result {
    QImage normal; // RGB32, green points up (OpenGL)
    QImage color; // premultiplied; null = not asked for. See-through where nothing was found.
    int found = 0, missed = 0; // texels
};
// For one material of the simple model. `pictures` = the color pictures of the detailed one's materials (null = plain color).
Result bake(const ModelPtr& simple, int material, const QSize& size, const ModelPtr& detailed, const QVector<QImage>& pictures, const Options& options,
            const std::function<bool(int)>& progress = {});

} // namespace ModelBake
