#pragma once

#include <QImage>
#include <QPointF>
#include <QPolygonF>
#include <QRect>

#include <array>
#include <functional>

struct TextWarp;

// Edit > Transform > Warp: a 4 x 4 grid of Bezier control points (a bicubic patch)
// that bends an image. Row-major: point (i, j) is at index j * 4 + i, corners are 0, 3, 15, 12.
namespace WarpMesh {

using Grid = std::array<QPointF, 16>;

// Control points spread evenly over a (possibly distorted) quad (TL, TR, BR, BL).
Grid fromQuad(const QPolygonF& quad);
// The point of the surface at u, v in 0..1.
QPointF eval(const Grid& g, double u, double v);
// Bernstein weights for t in 0..1.
void basis(double t, double out[4]);
// The corners of the grid as a quad (TL, TR, BR, BL).
QPolygonF corners(const Grid& g);
// Every control point moved through a transform.
Grid mapped(const Grid& g, const QTransform& t);
// Grid that best follows a preset warp style applied inside the quad.
Grid fromPreset(const TextWarp& warp, const QPolygonF& quad);
// Finds u, v of the surface nearest to `p` (coarse search). Returns false if p is far outside.
bool hit(const Grid& g, const QPointF& p, double tolerance, double* u, double* v);
// Moves the control points so that the surface point at (u, v) shifts by `delta`.
void dragSurface(Grid& g, const Grid& start, double u, double v, const QPointF& delta);
// The warped surface as a polyline grid (for drawing): n x n lines.
QPolygonF isoLine(const Grid& g, bool alongU, double t, int steps = 32);

// Draws `src` (whose rectangle is 0,0..w,h) through any forward mapping, tessellated into an
// N x N triangle mesh. The result covers the mapped bounds intersected with `limit`;
// its top-left is written to `offset`.
QImage warpImage(const QImage& src, const std::function<QPointF(double, double)>& fwd, int N,
                 const QRect& limit, QPoint* offset);
// Draws `src` through the grid.
QImage render(const QImage& src, const Grid& g, const QRect& limit, QPoint* offset, bool fast = false);
// Bends a grayscale mask (selection) through the grid into a doc-sized grayscale image.
QImage renderMask(const QImage& mask, const QRect& srcRect, const Grid& g, const QSize& docSize);

} // namespace WarpMesh
