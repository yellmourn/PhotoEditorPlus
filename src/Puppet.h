#pragma once

#include <QImage>
#include <QJsonObject>
#include <QPointF>

#include <vector>

// Puppet Warp: a triangle mesh over the layer's visible pixels, bent by moving pins.
namespace Puppet {

struct Pin {
    QPointF from; // document position on the original
    QPointF to;   // where it was dragged
};

struct Mesh {
    int spacing = 24;
    int cols = 0, rows = 0;
    QPointF origin;                  // document position of vertex (0,0)
    std::vector<QPointF> src;        // vertex positions (document)
    std::vector<QPointF> dst;        // deformed positions
    std::vector<char> cell;          // cols*rows: cell is part of the mesh
    QPointF vertex(int i, int j) const { return src[size_t(j) * (cols + 1) + i]; }
};

enum Mode { Rigid = 0, Normal = 1, Distort = 2 };

// Builds the mesh over the non-transparent pixels of `img` (at `offset`), `density` 0 fewer, 1 normal, 2 more points.
Mesh build(const QImage& img, const QPoint& offset, int density, int expansion);
void deform(Mesh& m, const std::vector<Pin>& pins, Mode mode);
// Draws the deformed mesh: out (same size/offset as img) gets the warped pixels, transparent elsewhere.
void render(const QImage& img, const QPoint& offset, const Mesh& m, QImage& out);
// Where a document point moves to (same deformation as the mesh vertices).
QPointF map(const QPointF& v, const std::vector<Pin>& pins, Mode mode);

std::vector<Pin> pinsFromJson(const QJsonObject& params);
QJsonObject toJson(const std::vector<Pin>& pins, Mode mode, int density, int expansion);

} // namespace Puppet
