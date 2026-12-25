#include "Stencils.h"

#include <algorithm>
#include <cmath>

namespace Stencils {
namespace {

constexpr float kPi = 3.14159265f;

float chance(int x, int y, int seed)
{
    quint32 h = quint32(x) * 374761393u + quint32(y) * 668265263u + quint32(seed) * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xffffff) / float(0xffffff);
}

int around(int v, int n) { return (v % n + n) % n; }

// Soft clouds that repeat after `cells`
float noise(float x, float y, int cells, int seed)
{
    x *= float(cells);
    y *= float(cells);
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    float fx = x - float(x0), fy = y - float(y0);
    fx = fx * fx * (3 - 2 * fx);
    fy = fy * fy * (3 - 2 * fy);
    auto at = [&](int i, int k) { return chance(around(x0 + i, cells), around(y0 + k, cells), seed); };
    return (at(0, 0) * (1 - fx) + at(1, 0) * fx) * (1 - fy) + (at(0, 1) * (1 - fx) + at(1, 1) * fx) * fy;
}

float clouds(float x, float y, int cells, int seed)
{
    float sum = 0, k = 0.5f;
    for (int i = 0; i < 5; ++i, k /= 2, cells *= 2)
        sum += noise(x, y, cells, seed + i) * k;
    return sum / 0.96875f;
}

float step(float lo, float hi, float v)
{
    const float t = std::clamp((v - lo) / (hi - lo), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

// x, y = 0..1; `e` = the width of a soft edge
float value(const QString& id, float x, float y, float e)
{
    auto grid = [](float v, float n) { return v * n - std::floor(v * n); };
    if (id == "dots") {
        // every other row moved by half
        float best = 9;
        for (int k = 0; k < 2; ++k) {
            const float u = grid(x + float(k) / 16, 8) - 0.5f, v = grid(y + float(k) / 16, 8) - 0.5f;
            best = std::min(best, std::sqrt(u * u + v * v));
        }
        return step(-e * 8, e * 8, 0.27f - best);
    }
    if (id == "mesh") {
        const float u = std::min(grid(x + y, 6), 1 - grid(x + y, 6)), v = std::min(grid(x - y, 6), 1 - grid(x - y, 6));
        return step(-e * 6, e * 6, 0.12f - std::min(u, v));
    }
    if (id == "stripes")
        return step(-e * 8, e * 8, 0.25f - std::abs(grid(x, 8) - 0.5f));
    if (id == "warning")
        return step(-e * 6, e * 6, 0.25f - std::abs(grid(x + y, 4) - 0.5f));
    if (id == "hexagons") {
        // six across and (nearly even) seven rows
        const float rows = 6, cols = 6;
        float best = 9, second = 9;
        const int r0 = int(std::floor(y * rows));
        for (int r = r0 - 1; r <= r0 + 1; ++r)
            for (int c = int(std::floor(x * cols)) - 1; c <= int(std::floor(x * cols)) + 1; ++c) {
                const float cx = float(c) + 0.5f + (around(r, 2) ? 0.5f : 0.f), cy = (float(r) + 0.5f) / rows * cols * 0.95f;
                const float d = std::hypot(x * cols - cx, y * cols * 0.95f - cy);
                if (d < best) {
                    second = best;
                    best = d;
                } else {
                    second = std::min(second, d);
                }
            }
        return step(0.1f - e * 6, 0.1f + e * 6, second - best);
    }
    if (id == "checker")
        return (int(std::floor(x * 8)) + int(std::floor(y * 8))) & 1 ? 1.f : 0.f;
    if (id == "brick") {
        const float row = std::floor(y * 10), u = grid(x + (int(row) & 1 ? 0.1f : 0.f), 5), v = grid(y, 10);
        const float edge = std::min(std::min(u, 1 - u) * 2, std::min(v, 1 - v));
        return step(0.06f, 0.06f + e * 20, edge);
    }
    if (id == "camouflage")
        return step(0.5f - e * 3, 0.5f + e * 3, clouds(x, y, 4, 11));
    if (id == "grunge")
        return step(0.42f, 0.62f, clouds(x, y, 5, 3)) * step(0.3f, 0.5f, clouds(x, y, 24, 7));
    if (id == "splatter") {
        float sum = 0;
        for (int layer = 0; layer < 3; ++layer) {
            const int cells = 5 << layer;
            const float u = x * float(cells), v = y * float(cells);
            for (int j = -1; j <= 1; ++j)
                for (int i = -1; i <= 1; ++i) {
                    const int cx = int(std::floor(u)) + i, cy = int(std::floor(v)) + j, ax = around(cx, cells), ay = around(cy, cells);
                    if (chance(ax, ay, 40 + layer) < 0.45f)
                        continue;
                    const float dx = u - float(cx) - chance(ax, ay, 50 + layer), dy = v - float(cy) - chance(ax, ay, 60 + layer);
                    const float r = 0.1f + 0.3f * chance(ax, ay, 70 + layer) * chance(ax, ay, 80 + layer), wobble = 1 + 0.18f * std::sin(std::atan2(dy, dx) * float(3 + int(chance(ax, ay, 90) * 5)) + chance(ax, ay, 91) * 6);
                    sum = std::max(sum, step(-e * float(cells), e * float(cells), r * wobble - std::hypot(dx, dy)));
                }
        }
        return sum;
    }
    if (id == "scratches") {
        float most = 0;
        for (int layer = 0; layer < 4; ++layer) {
            // Slanted lines: whole numbers of turns, so that they repeat
            const int n = 22 + layer * 9, slant = layer * 5 - 7;
            const float across = y * float(n) + x * float(slant), at = across - std::floor(across) - 0.5f;
            const int line = around(int(std::floor(across)), n);
            const float along = grid(x + chance(line, layer, 5), 1), length = 0.1f + 0.5f * chance(line, layer, 6);
            if (chance(line, layer, 7) > 0.35f && along < length)
                most = std::max(most, step(0, e * float(n), 0.05f + 0.04f * std::sin(along / length * kPi) - std::abs(at)));
        }
        return most;
    }
    return 1;
}

} // namespace

QList<QPair<QString, QString>> all()
{
    return {{"grunge", "Grunge"}, {"splatter", "Splatter"}, {"scratches", "Scratches"}, {"camouflage", "Camouflage"}, {"dots", "Dots"}, {"mesh", "Wire Mesh"}, {"hexagons", "Hexagons"},
            {"stripes", "Stripes"}, {"warning", "Warning Stripes"}, {"checker", "Checkerboard"}, {"brick", "Bricks"}};
}

QImage make(const QString& id, int size)
{
    QImage out(size, size, QImage::Format_Grayscale8);
    const float e = 0.75f / float(size);
    for (int y = 0; y < size; ++y) {
        uchar* o = out.scanLine(y);
        for (int x = 0; x < size; ++x)
            o[x] = uchar(std::lround(255 * std::clamp(value(id, (float(x) + 0.5f) / float(size), (float(y) + 0.5f) / float(size), e), 0.f, 1.f)));
    }
    return out;
}

QImage fromPicture(const QImage& picture)
{
    const QImage img = picture.convertToFormat(QImage::Format_ARGB32);
    bool holes = false;
    for (int y = 0; y < img.height() && !holes; ++y)
        for (int x = 0; x < img.width(); ++x)
            holes |= qAlpha(reinterpret_cast<const QRgb*>(img.constScanLine(y))[x]) < 128;
    QImage out(img.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < img.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        uchar* o = out.scanLine(y);
        for (int x = 0; x < img.width(); ++x)
            o[x] = uchar(holes ? qAlpha(s[x]) : qGray(s[x]));
    }
    return out;
}

} // namespace Stencils
