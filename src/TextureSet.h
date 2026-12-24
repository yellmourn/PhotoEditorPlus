#pragma once

#include <QImage>
#include <QJsonObject>
#include <QString>

#include <vector>

// One photo of a surface becomes everything a 3D program or a game needs to show it: color, height, normals, roughness,
// metal and the shade in its cracks (ambient occlusion). Works on any thread.
namespace TextureSet {

struct Maps {
    QImage color;    // ARGB32
    QImage normal;   // RGB32, the green direction as chosen
    QImage rough, metal, shade; // Grayscale8
    QImage height;   // Grayscale16
    bool wraps = false; // the edges fit together
    bool isNull() const { return color.isNull(); }
};

// Settings (the window's values): size (0 as it is, else 512...4096), tile (edges fit together), blend (% of the width),
// even (% of uneven light taken away), detail, shape (fine and coarse height), contrast, soften, invert, normal (strength),
// directx, rough, roughVary, roughInvert, metal (0 none, 1 all, 2 one color), metalColor, metalReach, shade, shadeSize.
QJsonObject defaults();
Maps make(const QImage& photo, const QJsonObject& s);
// The picture made ready: cropped to a square size if one was chosen, and with edges that fit together.
QImage prepared(const QImage& photo, const QJsonObject& s);

// The surface on something, lit from `light` (-1..1 left to right): shape 0 ball, 1 cube, 2 floor.
QImage lit(const Maps& m, int shape, double light, double repeat, QSize size);
// Every map side by side.
QImage overview(const Maps& m, QSize size);

// The files a program wants.
struct File {
    QString suffix;  // "_Normal"
    QImage image;
};
struct Program {
    const char* id;
    const char* name;
    const char* note;
    bool directx; // its green direction
};
const std::vector<Program>& programs();
std::vector<File> files(const Maps& m, const QString& program);

} // namespace TextureSet
