#pragma once

#include <QImage>
#include <QRect>

// Soft edges for selections: hair, fur and other fine detail that no hard outline can follow.
// Masks are Grayscale8 (255 = selected), pictures any 8-bit colour format.
namespace Matting {

// Works out how much of each pixel in `band` (> 0 = unsure) belongs to the selected thing, by comparing
// its colour with the surely selected and surely unselected colours around it. Pixels outside the band
// keep the mask's value. Only `area` is worked on (empty = everywhere the band reaches).
QImage solve(const QImage& picture, const QImage& mask, const QImage& band, const QRect& area = QRect());

// Pixels within `radius` of the mask's outline (255), for solve().
QImage edgeBand(const QImage& mask, double radius);

// Select and Mask's Edge Detection: solve() in a band of `radius` around the outline plus everything in
// `painted` (Refine Edge brush, may be null). `smart` keeps the band thin where the outline is crisp.
QImage detectEdges(const QImage& picture, const QImage& mask, double radius, bool smart, const QImage& painted,
                   const QRect& area = QRect());

// Decontaminate Colors: half-transparent edge pixels take the colour of the solid pixels next to them.
// amount 0..1. Returns the picture (its own alpha unchanged), same format family (ARGB32 premultiplied).
QImage decontaminate(const QImage& picture, const QImage& mask, double amount);

// Snaps a coarse mask (AI result, scaled up) to the edges of the picture, with soft detail.
QImage snapToPicture(const QImage& picture, const QImage& mask, double radius);

// Edge-preserving smoothing of `mask`, guided by the picture's colours (radius in pixels).
QImage guided(const QImage& picture, const QImage& mask, int radius, double eps);

// Select > Focus Area. range 0..1 (how much blur still counts as sharp), noise 0..1.
QImage focusMask(const QImage& picture, double range, double noise);
// The range that suits the picture ("Auto").
// How sharp each spot is (0..255), at a reduced size.
QImage focusMap(const QImage& picture, double noise);
double autoFocusRange(const QImage& picture, double noise);

// Sky by colour and position alone (no AI): smooth, bright or blue, connected to the top. May be empty.
QImage classicSky(const QImage& picture);

} // namespace Matting
