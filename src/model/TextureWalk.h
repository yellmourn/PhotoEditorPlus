#pragma once

// The loop over the texels of a triangle; include it where TextureSpots::walk() is used.
#include "ModelPaint.h"

#include <cmath>

template <class F>
void TextureSpots::walk(const Model3d& model, int triangle, const QSize& size, int top, int bottom, F&& spot)
{
    const QVector2D* uv = &model.uvs[qsizetype(triangle) * 3];
    const int w = size.width(), h = size.height();
    double x[3], y[3];
    for (int k = 0; k < 3; ++k) {
        x[k] = double(uv[k].x()) * w;
        y[k] = double(uv[k].y()) * h;
    }
    const double area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
    if (std::abs(area) < 1e-9)
        return;
    const double lowX = std::min({x[0], x[1], x[2]}), highX = std::max({x[0], x[1], x[2]});
    const double lowY = std::min({y[0], y[1], y[2]}), highY = std::max({y[0], y[1], y[2]});
    if (highX - lowX > w * 64.0 || highY - lowY > h * 64.0)
        return;
    const int x0 = int(std::ceil(lowX - 0.501)), x1 = int(std::floor(highX - 0.499));
    int y0 = int(std::ceil(lowY - 0.501)), y1 = int(std::floor(highY - 0.499));
    const bool tiled = x0 < 0 || y0 < 0 || x1 >= w || y1 >= h;
    if (!tiled) {
        y0 = std::max(y0, top);
        y1 = std::min(y1, bottom);
    }
    const double bx = (y[2] - y[0]) / area, by = -(x[2] - x[0]) / area, cx = -(y[1] - y[0]) / area, cy = (x[1] - x[0]) / area;
    const double slack = 0.02 * (std::abs(bx) + std::abs(by) + std::abs(cx) + std::abs(cy)) + 1e-9;
    for (int py = y0; py <= y1; ++py) {
        const int ty = tiled ? wrap(py, h) : py;
        if (ty < top || ty > bottom)
            continue;
        const double dy = py + 0.5 - y[0];
        for (int px = x0; px <= x1; ++px) {
            const double dx = px + 0.5 - x[0];
            const double b = dx * bx + dy * by, c = dx * cx + dy * cy;
            if (b < -slack || c < -slack || b + c > 1 + slack)
                continue;
            spot(tiled ? wrap(px, w) : px, ty, float(b), float(c));
        }
    }
}
