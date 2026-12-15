// Filter Gallery effects: Artistic, Brush Strokes, Distort, Sketch, Stylize and Texture.
// These are our own painterly approximations, built from a few shared building blocks.
#include "FilterUtil.h"

#include <QJsonArray>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace Filters {

using namespace util;

namespace {

// ------------------------------------------------------------------ building blocks

struct Gray {
    int w = 0, h = 0;
    std::vector<float> v;
    float at(int x, int y) const { return v[size_t(std::clamp(y, 0, h - 1)) * w + size_t(std::clamp(x, 0, w - 1))]; }
    float& operator()(int x, int y) { return v[size_t(y) * w + size_t(x)]; }
};

Gray grayOf(const QImage& img)
{
    Gray g{img.width(), img.height(), heights(img)};
    return g;
}

void blurGray(Gray& g, double sigma)
{
    if (sigma < 0.2 || g.v.empty())
        return;
    FImg f;
    f.w = g.w;
    f.h = g.h;
    f.d.resize(g.v.size() * 4);
    for (size_t i = 0; i < g.v.size(); ++i) {
        f.d[i * 4] = g.v[i];
        f.d[i * 4 + 1] = f.d[i * 4 + 2] = 0;
        f.d[i * 4 + 3] = 1;
    }
    blurF(f, sigma);
    for (size_t i = 0; i < g.v.size(); ++i)
        g.v[i] = f.d[i * 4];
}

// Sobel edge strength (0 = flat).
Gray edgesOf(const Gray& g)
{
    Gray e{g.w, g.h, std::vector<float>(g.v.size())};
    parallelRows(g.h, [&](int y) {
        for (int x = 0; x < g.w; ++x) {
            const float gx = g.at(x + 1, y - 1) + 2 * g.at(x + 1, y) + g.at(x + 1, y + 1) - g.at(x - 1, y - 1) - 2 * g.at(x - 1, y) - g.at(x - 1, y + 1);
            const float gy = g.at(x - 1, y + 1) + 2 * g.at(x, y + 1) + g.at(x + 1, y + 1) - g.at(x - 1, y - 1) - 2 * g.at(x, y - 1) - g.at(x + 1, y - 1);
            e(x, y) = std::sqrt(gx * gx + gy * gy) * 0.25f;
        }
    });
    return e;
}

// Directional streaks (0..1) like pencil or brush strokes at `angle` degrees.
float streak(const Noise& n, double x, double y, double angle, double length, double width)
{
    const double a = angle * kPi / 180.0;
    const double u = x * std::cos(a) + y * std::sin(a), v = -x * std::sin(a) + y * std::cos(a);
    return n.smooth(u / std::max(1.0, length) + 0.37 * n.smooth(v / 7.0, u / 31.0), v / std::max(0.4, width));
}

// Procedural paper/canvas textures (heights 0..1). kind: 0 brick, 1 burlap, 2 canvas, 3 sandstone.
float textureAt(int kind, double x, double y, double scale, const Noise& n)
{
    x /= scale;
    y /= scale;
    switch (kind) {
    case 0: { // brick
        const double bh = 16, bw = 36;
        const int row = int(std::floor(y / bh));
        const double xx = x + (row & 1 ? bw / 2 : 0);
        const double fx = xx - std::floor(xx / bw) * bw, fy = y - std::floor(y / bh) * bh;
        const double d = std::min({fx, bw - fx, fy, bh - fy});
        return float(std::clamp(d / 3.0, 0.0, 1.0) * (0.85 + 0.15 * n.smooth(x / 3, y / 3)));
    }
    case 1: { // burlap: coarse uneven weave
        const double wx = std::sin(x * 0.9 + n.smooth(x / 9, y / 2) * 2), wy = std::sin(y * 0.9 + n.smooth(x / 2, y / 9) * 2);
        return float(0.5 + 0.25 * wx * (y - std::floor(y / 7) * 7 < 3.5 ? 1 : -1) + 0.25 * wy * 0.6 + 0.15 * (n.smooth(x / 2, y / 2) - 0.5));
    }
    case 2: { // canvas: fine regular weave
        const double wx = std::sin(x * 1.6), wy = std::sin(y * 1.6);
        return float(0.5 + 0.22 * wx * (std::sin(y * 0.8) > 0 ? 1 : -1) + 0.22 * wy * (std::sin(x * 0.8) > 0 ? -1 : 1));
    }
    default: // sandstone
        return n.fractal(x, y, 4, 6.0);
    }
}

// Lights `img` with the bumps of `h` (like the Texturizer).
void bumpLight(QImage& img, const Gray& hgt, double angleDeg, double depth)
{
    const double a = angleDeg * kPi / 180;
    const float lx = float(std::cos(a) * 0.7), ly = float(-std::sin(a) * 0.7), lz = 0.7f;
    const float d = float(depth);
    perPixel(img, [&](float& r, float& g, float& b, int x, int y) {
        const float gx = (hgt.at(x + 1, y) - hgt.at(x - 1, y)) * d, gy = (hgt.at(x, y + 1) - hgt.at(x, y - 1)) * d;
        const float len = std::sqrt(gx * gx + gy * gy + 1);
        const float dot = (-gx * lx - gy * ly + lz) / len;
        const float k = 0.3f + dot / lz * 0.7f;
        r *= k;
        g *= k;
        b *= k;
    });
}

// Puts grey values on the image as a mix of the foreground (0) and background (1) colours.
void toFgBg(QImage& img, const Gray& g, const Context& c)
{
    perPixel(img, [&](float& r, float& gg, float& b, int x, int y) {
        const float t = std::clamp(g.at(x, y), 0.f, 1.f);
        r = float(c.foreground.redF() + (c.background.redF() - c.foreground.redF()) * t);
        gg = float(c.foreground.greenF() + (c.background.greenF() - c.foreground.greenF()) * t);
        b = float(c.foreground.blueF() + (c.background.blueF() - c.foreground.blueF()) * t);
    });
}

float smoothstep(float a, float b, float x)
{
    const float t = std::clamp((x - a) / std::max(1e-5f, b - a), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

void posterize(QImage& img, int levels)
{
    levels = std::max(2, levels);
    perPixel(img, [levels](float& r, float& g, float& b, int, int) {
        const float l = float(levels - 1);
        r = std::round(r * l) / l;
        g = std::round(g * l) / l;
        b = std::round(b * l) / l;
    });
}

void contrastSat(QImage& img, float contrast, float sat)
{
    perPixel(img, [=](float& r, float& g, float& b, int, int) {
        const float L = lumf(r, g, b);
        r = (L + (r - L) * sat - 0.5f) * contrast + 0.5f;
        g = (L + (g - L) * sat - 0.5f) * contrast + 0.5f;
        b = (L + (b - L) * sat - 0.5f) * contrast + 0.5f;
    });
}

// Voronoi: distance to the nearest and second nearest cell point, and the nearest point.
struct Cell {
    double d1, d2;
    QPointF p;
};
Cell voronoi(double x, double y, double size, quint32 seed)
{
    const int gx = int(std::floor(x / size)), gy = int(std::floor(y / size));
    Cell c{1e18, 1e18, {}};
    for (int j = -1; j <= 1; ++j)
        for (int i = -1; i <= 1; ++i) {
            Rng r(seed, gx + i, gy + j);
            const QPointF q((gx + i + 0.15 + 0.7 * r.uni()) * size, (gy + j + 0.15 + 0.7 * r.uni()) * size);
            const double d = std::hypot(q.x() - x, q.y() - y);
            if (d < c.d1) {
                c.d2 = c.d1;
                c.d1 = d;
                c.p = q;
            } else if (d < c.d2)
                c.d2 = d;
        }
    return c;
}

void runId(const char* id, QImage& img, const QJsonObject& p, const Context& c) { Filters::run(id, img, p, c); }

const QStringList kTextures = {"Brick", "Burlap", "Canvas", "Sandstone"};

} // namespace

void addGalleryFilters(std::vector<Def>& v)
{
    auto add = [&v](const QString& group, const QString& id, const QString& name, std::vector<Param> params,
                    std::function<void(QImage&, const QJsonObject&, const Context&)> fn, bool colors = false) {
        Def d;
        d.menu = "Gallery/" + group;
        d.id = id;
        d.name = name;
        d.params = std::move(params);
        d.run = std::move(fn);
        d.usesColors = colors;
        v.push_back(d);
    };

    // ================================================================ Artistic
    add("Artistic", "coloredPencil", "Colored Pencil", {P("width", "Pencil Width", 1, 24, 4), P("pressure", "Stroke Pressure", 0, 15, 8),
                                                         P("paper", "Paper Brightness", 0, 50, 25)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const Noise n(7);
            const double w = num(p, "width", 4);
            const float pressure = float(num(p, "pressure", 8) / 15.0), paper = float(num(p, "paper", 25) / 50.0);
            const Gray e = edgesOf(grayOf(img));
            perPixel(img, [&](float& r, float& g, float& b, int x, int y) {
                const double X = x + c.offset.x(), Y = y + c.offset.y();
                const float s1 = streak(n, X, Y, 45, 40, w * 0.8), s2 = streak(n, X, Y, -45, 40, w * 0.8);
                const float dark = 1 - lumf(r, g, b);
                const float amount = std::clamp(dark * (0.6f + pressure) + e.at(x, y) * 2, 0.f, 1.f);
                const float m = std::max(smoothstep(1 - amount, 1.1f - amount, s1), smoothstep(1.05f - amount, 1.15f - amount, s2) * 0.8f);
                r = paper + (r - paper) * m;
                g = paper + (g - paper) * m;
                b = paper + (b - paper) * m;
            });
        });
    add("Artistic", "cutout", "Cutout", {P("levels", "Number of Levels", 2, 8, 4), P("simplicity", "Edge Simplicity", 0, 10, 4),
                                         P("fidelity", "Edge Fidelity", 1, 3, 2)},
        [](QImage& img, const QJsonObject& p, const Context&) {
            rankFilter(img, std::max(1, int(num(p, "simplicity", 4) * 0.8 + (3 - num(p, "fidelity", 2)))), 0);
            FImg f = toF(img);
            blurF(f, 0.8);
            fromF(f, img);
            posterize(img, int(num(p, "levels", 4)));
        });
    add("Artistic", "dryBrush", "Dry Brush", {P("size", "Brush Size", 0, 10, 2), P("detail", "Brush Detail", 0, 10, 8), P("texture", "Texture", 1, 3, 1)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            runId("oilPaint", img, QJsonObject{{"radius", 1 + num(p, "size", 2) / 2}, {"detail", num(p, "detail", 8) / 2}}, c);
            posterize(img, 8 + int(num(p, "detail", 8)));
            const float t = float(num(p, "texture", 1) * 0.05);
            const Noise n(3);
            perPixel(img, [&](float& r, float& g, float& b, int x, int y) {
                const float k = 1 + (streak(n, x + c.offset.x(), y + c.offset.y(), 30, 12, 1.5) - 0.5f) * t * 2;
                r *= k; g *= k; b *= k;
            });
        });
    add("Artistic", "filmGrain", "Film Grain", {P("grain", "Grain", 0, 20, 4), P("highlight", "Highlight Area", 0, 20, 0), P("intensity", "Intensity", 0, 10, 10)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const float grain = float(num(p, "grain", 4) / 20.0 * 0.5), hl = float(num(p, "highlight") / 20.0), inten = float(num(p, "intensity", 10) / 10.0);
            perPixel(img, [&](float& r, float& g, float& b, int x, int y) {
                Rng rng(11, x + c.offset.x(), y + c.offset.y());
                const float L = lumf(r, g, b);
                const float n = rng.gauss() * grain * (1 - std::abs(L - 0.5f));
                const float glow = hl * smoothstep(0.5f, 1.f, L) * (1 - inten * 0.5f) * 0.6f;
                r += n + glow; g += n + glow; b += n + glow;
            });
        });
    add("Artistic", "fresco", "Fresco", {P("size", "Brush Size", 0, 10, 2), P("detail", "Brush Detail", 0, 10, 8), P("texture", "Texture", 1, 3, 1)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            runId("oilPaint", img, QJsonObject{{"radius", 2 + num(p, "size", 2) / 2}, {"detail", 0}}, c);
            const Gray e = edgesOf(grayOf(img));
            const float t = float(num(p, "texture", 1)) * 0.06f;
            const Noise n(5);
            perPixel(img, [&](float& r, float& g, float& b, int x, int y) {
                const float k = (1 - std::min(0.7f, e.at(x, y) * 2.5f)) * (1 + (n.fractal(x + c.offset.x(), y + c.offset.y(), 3, 4) - 0.5f) * t * 3);
                r = r * k; g = g * k; b = b * k;
            });
            contrastSat(img, 1.35f, 1.2f);
        });
    add("Artistic", "neonGlow", "Neon Glow", {P("size", "Glow Size", -24, 24, 5), P("brightness", "Glow Brightness", 0, 50, 15)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            // Grey image tinted from foreground to background, with a glow in the foreground colour.
            Gray g = grayOf(img);
            Gray glow = edgesOf(g);
            const double size = num(p, "size", 5);
            blurGray(glow, std::abs(size) / 2 + 0.5);
            const float br = float(num(p, "brightness", 15) / 50.0 * 3);
            toFgBg(img, g, c);
            const QColor gc = c.foreground.lightness() < 40 ? QColor(60, 140, 255) : c.foreground;
            perPixel(img, [&](float& r, float& gg, float& b, int x, int y) {
                float k = std::clamp(glow.at(x, y) * br, 0.f, 1.f);
                if (size < 0)
                    k = std::clamp((1 - glow.at(x, y) * br), 0.f, 1.f) * 0.5f;
                r += float(gc.redF()) * k;
                gg += float(gc.greenF()) * k;
                b += float(gc.blueF()) * k;
            });
        }, true);
    add("Artistic", "paintDaubs", "Paint Daubs", {P("size", "Brush Size", 1, 50, 8), P("sharpness", "Sharpness", 0, 40, 7),
                                                  C("type", "Brush Type", {"Simple", "Light Rough", "Dark Rough", "Wide Sharp", "Wide Blurry", "Sparkle"})},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            runId("oilPaint", img, QJsonObject{{"radius", std::max(1.0, num(p, "size", 8) / 4)}, {"detail", 0}}, c);
            unsharp(img, num(p, "sharpness", 7) / 10.0, 1.5, 0);
            const int type = int(num(p, "type"));
            if (type == 1 || type == 2)
                contrastSat(img, type == 1 ? 1.1f : 1.3f, 1.0f);
            if (type == 2)
                perPixel(img, [](float& r, float& g, float& b, int, int) { r *= 0.85f; g *= 0.85f; b *= 0.85f; });
            if (type == 4) {
                FImg f = toF(img);
                blurF(f, 1.2);
                fromF(f, img);
            }
            if (type == 5)
                unsharp(img, 2.0, 0.8, 0);
        });
    add("Artistic", "paletteKnife", "Palette Knife", {P("size", "Stroke Size", 1, 50, 25), P("detail", "Stroke Detail", 1, 3, 3), P("softness", "Softness", 0, 10, 0)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            runId("crystallize", img, QJsonObject{{"cell", 3 + num(p, "size", 25) / 3}, {"seed", 4}}, c);
            runId("oilPaint", img, QJsonObject{{"radius", 4 - num(p, "detail", 3)}, {"detail", 0}}, c);
            if (num(p, "softness") > 0) {
                FImg f = toF(img);
                blurF(f, num(p, "softness") / 4);
                fromF(f, img);
            }
        });
    add("Artistic", "plasticWrap", "Plastic Wrap", {P("strength", "Highlight Strength", 0, 20, 15), P("detail", "Detail", 1, 15, 9), P("smoothness", "Smoothness", 1, 15, 7)},
        [](QImage& img, const QJsonObject& p, const Context&) {
            Gray g = grayOf(img);
            blurGray(g, 1 + num(p, "smoothness", 7) * 0.6);
            const float s = float(num(p, "strength", 15) / 20.0), det = float(num(p, "detail", 9));
            perPixel(img, [&](float& r, float& gg, float& b, int x, int y) {
                const float gx = (g.at(x + 1, y) - g.at(x - 1, y)) * det * 4, gy = (g.at(x, y + 1) - g.at(x, y - 1)) * det * 4;
                const float len = std::sqrt(gx * gx + gy * gy + 1);
                const float spec = std::pow(std::max(0.f, (-gx * 0.5f - gy * 0.5f + 0.7f) / len), 24.f) * s * 1.6f;
                r += spec; gg += spec; b += spec;
            });
        });
    add("Artistic", "posterEdges", "Poster Edges", {P("thickness", "Edge Thickness", 0, 10, 2), P("intensity", "Edge Intensity", 0, 10, 1), P("levels", "Posterization", 0, 6, 2)},
        [](QImage& img, const QJsonObject& p, const Context&) {
            Gray e = edgesOf(grayOf(img));
            blurGray(e, num(p, "thickness", 2) * 0.3);
            posterize(img, 3 + int(num(p, "levels", 2)));
            const float k = float(1 + num(p, "intensity", 1)) * 2.5f;
            perPixel(img, [&](float& r, float& g, float& b, int x, int y) {
                const float m = 1 - smoothstep(0.08f, 0.25f, e.at(x, y) * k);
                r *= m; g *= m; b *= m;
            });
        });
    add("Artistic", "roughPastels", "Rough Pastels", {P("length", "Stroke Length", 0, 40, 6), P("detail", "Stroke Detail", 1, 20, 4),
                                                       C("texture", "Texture", kTextures, 2), P("relief", "Relief", 0, 50, 20)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            runId("motionBlur", img, QJsonObject{{"angle", 45}, {"distance", 2 + num(p, "length", 6)}}, c);
            const Noise n(9);
            Gray t{img.width(), img.height(), std::vector<float>(size_t(img.width()) * img.height())};
            const int kind = int(num(p, "texture", 2));
            for (int y = 0; y < t.h; ++y)
                for (int x = 0; x < t.w; ++x)
                    t(x, y) = textureAt(kind, x + c.offset.x(), y + c.offset.y(), 1.0, n);
            bumpLight(img, t, 135, num(p, "relief", 20) / 10.0);
            contrastSat(img, 1.1f, 1.15f);
        });
    add("Artistic", "smudgeStick", "Smudge Stick", {P("length", "Stroke Length", 0, 10, 2), P("highlight", "Highlight Area", 0, 20, 0), P("intensity", "Intensity", 0, 10, 10)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const QImage orig = img.copy();
            runId("motionBlur", img, QJsonObject{{"angle", -45}, {"distance", 3 + num(p, "length", 2) * 2}}, c);
            // Dark areas smear, light ones stay crisp.
            const float hl = float(num(p, "highlight") / 20.0 * 0.4);
            for (int y = 0; y < img.height(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                const QRgb* s = reinterpret_cast<const QRgb*>(orig.constScanLine(y));
                for (int x = 0; x < img.width(); ++x) {
                    const QRgb a = qGray(o[x]) < qGray(s[x]) ? o[x] : s[x];
                    o[x] = a;
                }
            }
            if (hl > 0)
                perPixel(img, [hl](float& r, float& g, float& b, int, int) { const float k = smoothstep(0.6f, 1.f, lumf(r, g, b)) * hl; r += k; g += k; b += k; });
        });
    add("Artistic", "sponge", "Sponge", {P("size", "Brush Size", 0, 10, 2), P("definition", "Definition", 0, 25, 12), P("smoothness", "Smoothness", 1, 15, 5)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const Noise n(13);
            const double size = 2 + num(p, "size", 2), smooth = num(p, "smoothness", 5);
            const float def = float(num(p, "definition", 12) / 25.0);
            FImg f = toF(img);
            blurF(f, smooth * 0.3);
            fromF(f, img);
            perPixel(img, [&](float& r, float& g, float& b, int x, int y) {
                const float s = n.fractal(x + c.offset.x(), y + c.offset.y(), 3, size);
                const float k = 1 - smoothstep(0.45f, 0.65f, s) * def * 0.6f;
                r *= k; g *= k; b *= k;
            });
        });
    add("Artistic", "underpainting", "Underpainting", {P("size", "Brush Size", 0, 40, 6), P("coverage", "Texture Coverage", 0, 40, 16),
                                                       C("texture", "Texture", kTextures, 2), P("relief", "Relief", 0, 50, 4)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            FImg f = toF(img);
            blurF(f, 0.5 + num(p, "size", 6) * 0.3);
            fromF(f, img);
            posterize(img, 12);
            const Noise n(9);
            Gray t{img.width(), img.height(), std::vector<float>(size_t(img.width()) * img.height())};
            const int kind = int(num(p, "texture", 2));
            for (int y = 0; y < t.h; ++y)
                for (int x = 0; x < t.w; ++x)
                    t(x, y) = textureAt(kind, x + c.offset.x(), y + c.offset.y(), 1.0, n) * float(num(p, "coverage", 16) / 40.0);
            bumpLight(img, t, 135, num(p, "relief", 4) / 4.0 + 0.5);
        });
    add("Artistic", "watercolor", "Watercolor", {P("detail", "Brush Detail", 1, 14, 9), P("shadow", "Shadow Intensity", 0, 10, 1), P("texture", "Texture", 1, 3, 1)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            rankFilter(img, std::max(1, int(16 - num(p, "detail", 9)) / 3), 0);
            FImg f = toF(img);
            blurF(f, 1.5);
            fromF(f, img);
            const Gray e = edgesOf(grayOf(img));
            const float sh = float(num(p, "shadow", 1) / 10.0), tex = float(num(p, "texture", 1) * 0.04);
            const Noise n(21);
            perPixel(img, [&](float& r, float& g, float& b, int x, int y) {
                const float L = lumf(r, g, b);
                const float k = (1 - std::min(0.6f, e.at(x, y) * 3) * 0.6f) * (1 - (1 - L) * sh * 0.5f)
                                * (1 + (n.fractal(x + c.offset.x(), y + c.offset.y(), 3, 5) - 0.5f) * tex * 4);
                r *= k; g *= k; b *= k;
            });
            contrastSat(img, 1.1f, 1.4f);
        });

    // ================================================================ Brush Strokes
    add("Brush Strokes", "accentedEdges", "Accented Edges", {P("width", "Edge Width", 1, 14, 2), P("brightness", "Edge Brightness", 0, 50, 38), P("smoothness", "Smoothness", 1, 15, 5)},
        [](QImage& img, const QJsonObject& p, const Context&) {
            Gray e = edgesOf(grayOf(img));
            blurGray(e, num(p, "width", 2) * 0.4 + num(p, "smoothness", 5) * 0.1);
            const float br = float(num(p, "brightness", 38) / 50.0); // high = light edges, low = dark
            perPixel(img, [&](float& r, float& g, float& b, int x, int y) {
                const float m = std::clamp(e.at(x, y) * 4, 0.f, 1.f);
                const float target = br > 0.5f ? 1.f : 0.f, amt = std::abs(br - 0.5f) * 2 * m;
                r += (target - r) * amt; g += (target - g) * amt; b += (target - b) * amt;
            });
        });
    add("Brush Strokes", "angledStrokes", "Angled Strokes", {P("balance", "Direction Balance", 0, 100, 50), P("length", "Stroke Length", 3, 50, 15), P("sharpness", "Sharpness", 0, 10, 3)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            QImage a = img.copy(), b = img.copy();
            const double len = num(p, "length", 15);
            runId("motionBlur", a, QJsonObject{{"angle", 45}, {"distance", len}}, c);
            runId("motionBlur", b, QJsonObject{{"angle", -45}, {"distance", len}}, c);
            const float bal = float(num(p, "balance", 50) / 100.0);
            for (int y = 0; y < img.height(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                const QRgb* pa = reinterpret_cast<const QRgb*>(a.constScanLine(y));
                const QRgb* pb = reinterpret_cast<const QRgb*>(b.constScanLine(y));
                for (int x = 0; x < img.width(); ++x)
                    o[x] = (qGray(o[x]) / 255.f > bal) ? pb[x] : pa[x];
            }
            unsharp(img, num(p, "sharpness", 3) / 3.0, 1.0, 0);
        });
    add("Brush Strokes", "crosshatch", "Crosshatch", {P("length", "Stroke Length", 3, 50, 9), P("sharpness", "Sharpness", 0, 20, 6), P("strength", "Strength", 1, 3, 1)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const Noise n(17);
            const double len = num(p, "length", 9);
            const float str = float(num(p, "strength", 1)) * 0.12f;
            perPixel(img, [&](float& r, float& g, float& b, int x, int y) {
                const double X = x + c.offset.x(), Y = y + c.offset.y();
                const float s = (streak(n, X, Y, 45, len, 1.2) + streak(n, X, Y, -45, len, 1.2) - 1.f) * str * 2;
                r += s; g += s; b += s;
            });
            unsharp(img, num(p, "sharpness", 6) / 8.0, 1.0, 0);
        });
    add("Brush Strokes", "darkStrokes", "Dark Strokes", {P("balance", "Balance", 0, 10, 5), P("black", "Black Intensity", 0, 10, 6), P("white", "White Intensity", 0, 10, 2)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            QImage dark = img.copy(), light = img.copy();
            runId("motionBlur", dark, QJsonObject{{"angle", -45}, {"distance", 8}}, c);
            runId("motionBlur", light, QJsonObject{{"angle", 45}, {"distance", 14}}, c);
            const float bal = float(num(p, "balance", 5) / 10.0), bk = float(num(p, "black", 6) / 10.0), wh = float(num(p, "white", 2) / 10.0);
            for (int y = 0; y < img.height(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                const QRgb* d = reinterpret_cast<const QRgb*>(dark.constScanLine(y));
                const QRgb* l = reinterpret_cast<const QRgb*>(light.constScanLine(y));
                for (int x = 0; x < img.width(); ++x)
                    o[x] = qGray(o[x]) / 255.f < bal ? d[x] : l[x];
            }
            perPixel(img, [&](float& r, float& g, float& b, int, int) {
                const float L = lumf(r, g, b);
                const float k = L < bal ? 1 - bk * 0.7f : 1 + wh * 0.5f;
                r *= k; g *= k; b *= k;
            });
        });
    add("Brush Strokes", "inkOutlines", "Ink Outlines", {P("length", "Stroke Length", 1, 50, 4), P("dark", "Dark Intensity", 0, 50, 20), P("light", "Light Intensity", 0, 50, 10)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            runId("motionBlur", img, QJsonObject{{"angle", 45}, {"distance", 1 + num(p, "length", 4)}}, c);
            const Gray e = edgesOf(grayOf(img));
            const float dk = float(num(p, "dark", 20) / 50.0), lt = float(num(p, "light", 10) / 50.0);
            perPixel(img, [&](float& r, float& g, float& b, int x, int y) {
                const float m = std::clamp(e.at(x, y) * 5 * (0.3f + dk), 0.f, 1.f);
                const float k = (1 - m) * (1 + lt * 0.4f);
                r *= k; g *= k; b *= k;
            });
        });
    add("Brush Strokes", "spatter", "Spatter", {P("radius", "Spray Radius", 0, 25, 10), P("smoothness", "Smoothness", 1, 15, 5)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const double rad = num(p, "radius", 10);
            const Noise n(23);
            const double sm = num(p, "smoothness", 5);
            const QPoint o = c.offset;
            displace(img, [&](double x, double y, double& sx, double& sy) {
                sx = x + (n.fractal(x + o.x(), y + o.y(), 2, sm) - 0.5) * rad * 2 + (Rng(1, int(x) + o.x(), int(y) + o.y()).uni() - 0.5) * rad * 0.6;
                sy = y + (n.fractal(x + o.x() + 97, y + o.y() + 31, 2, sm) - 0.5) * rad * 2;
                return true;
            });
        });
    add("Brush Strokes", "sprayedStrokes", "Sprayed Strokes", {P("length", "Stroke Length", 0, 20, 12), P("radius", "Spray Radius", 0, 25, 7),
                                                               C("direction", "Stroke Direction", {"Right Diagonal", "Horizontal", "Left Diagonal", "Vertical"})},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const double angles[4] = {45, 0, -45, 90};
            runId("motionBlur", img, QJsonObject{{"angle", angles[std::clamp(int(num(p, "direction")), 0, 3)]}, {"distance", 1 + num(p, "length", 12)}}, c);
            const double rad = num(p, "radius", 7);
            const QPoint o = c.offset;
            displace(img, [&](double x, double y, double& sx, double& sy) {
                Rng r(5, int(x) + o.x(), int(y) + o.y());
                sx = x + (r.uni() - 0.5) * rad;
                sy = y + (r.uni() - 0.5) * rad;
                return true;
            });
        });
    add("Brush Strokes", "sumie", "Sumi-e", {P("width", "Stroke Width", 3, 15, 10), P("pressure", "Stroke Pressure", 0, 15, 2), P("contrast", "Contrast", 0, 40, 16)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const QImage orig = img.copy();
            runId("motionBlur", img, QJsonObject{{"angle", 45}, {"distance", num(p, "width", 10)}}, c);
            for (int y = 0; y < img.height(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                const QRgb* s = reinterpret_cast<const QRgb*>(orig.constScanLine(y));
                for (int x = 0; x < img.width(); ++x)
                    if (qGray(s[x]) < qGray(o[x]))
                        o[x] = s[x];
            }
            const float pr = float(num(p, "pressure", 2) / 15.0);
            // Ink pools in the darks: strokes darken by their own darkness.
            perPixel(img, [](float& r, float& g, float& b, int, int) {
                const float k = 0.35f + 0.65f * smoothstep(0.1f, 0.8f, lumf(r, g, b));
                r *= k; g *= k; b *= k;
            });
            contrastSat(img, 1.f + float(num(p, "contrast", 16) / 40.0), 0.9f);
            perPixel(img, [pr](float& r, float& g, float& b, int, int) { const float k = 1 - pr * 0.4f; r *= k; g *= k; b *= k; });
        });

    // ================================================================ Distort
    add("Distort", "diffuseGlow", "Diffuse Glow", {P("grain", "Graininess", 0, 10, 6), P("glow", "Glow Amount", 0, 20, 10), P("clear", "Clear Amount", 0, 20, 15)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            Gray g = grayOf(img);
            blurGray(g, 6);
            const float grain = float(num(p, "grain", 6) / 10.0 * 0.3), glow = float(num(p, "glow", 10) / 20.0), clear = float(num(p, "clear", 15) / 20.0);
            const QColor bg = c.background;
            perPixel(img, [&](float& r, float& gg, float& b, int x, int y) {
                Rng rng(31, x + c.offset.x(), y + c.offset.y());
                const float k = std::clamp(smoothstep(clear * 0.5f, 1.f, g.at(x, y)) * glow * 1.4f + (rng.uni() - 0.5f) * grain, 0.f, 1.f);
                r += (float(bg.redF()) - r) * k;
                gg += (float(bg.greenF()) - gg) * k;
                b += (float(bg.blueF()) - b) * k;
            });
        }, true);
    add("Distort", "glass", "Glass", {P("distortion", "Distortion", 0, 20, 5), P("smoothness", "Smoothness", 1, 15, 3),
                                      C("texture", "Texture", {"Blocks", "Canvas", "Frosted", "Tiny Lens"}, 2), P("scaling", "Scaling", 50, 200, 100, " %"), B("invert", "Invert", false)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const int tex = int(num(p, "texture", 2));
            const double scale = num(p, "scaling", 100) / 100.0, amt = num(p, "distortion", 5) * 1.5;
            const double sm = num(p, "smoothness", 3);
            const Noise n(37);
            const bool inv = p.value("invert").toBool();
            auto H = [&](double x, double y) -> double {
                x /= scale;
                y /= scale;
                double v;
                switch (tex) {
                case 0: { const double s = 24; const double fx = x / s - std::floor(x / s), fy = y / s - std::floor(y / s); v = std::min(std::min(fx, 1 - fx), std::min(fy, 1 - fy)) * 2; break; }
                case 1: v = textureAt(2, x, y, 1.0, n); break;
                case 3: { const Cell cl = voronoi(x, y, 18, 3); v = 1 - std::min(1.0, cl.d1 / 12); break; }
                default: v = n.fractal(x, y, 3, sm * 1.5 + 1); break;
                }
                return inv ? 1 - v : v;
            };
            const QPoint o = c.offset;
            displace(img, [&](double x, double y, double& sx, double& sy) {
                const double X = x + o.x(), Y = y + o.y();
                sx = x + (H(X + 1, Y) - H(X - 1, Y)) * amt * 4;
                sy = y + (H(X, Y + 1) - H(X, Y - 1)) * amt * 4;
                return true;
            });
        });
    add("Distort", "oceanRipple", "Ocean Ripple", {P("size", "Ripple Size", 1, 15, 9), P("magnitude", "Ripple Magnitude", 0, 20, 9)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const Noise n(41);
            const double size = num(p, "size", 9) * 1.2, mag = num(p, "magnitude", 9) * 1.2;
            const QPoint o = c.offset;
            displace(img, [&](double x, double y, double& sx, double& sy) {
                sx = x + (n.fractal(x + o.x(), y + o.y(), 2, size) - 0.5) * mag * 2;
                sy = y + (n.fractal(x + o.x() + 51, y + o.y() + 13, 2, size) - 0.5) * mag * 2;
                return true;
            });
        });

    // ================================================================ Sketch (foreground = ink, background = paper)
    add("Sketch", "basRelief", "Bas Relief", {P("detail", "Detail", 1, 15, 13), P("smoothness", "Smoothness", 1, 15, 3),
                                              C("light", "Light", {"Bottom", "Bottom Left", "Left", "Top Left", "Top", "Top Right", "Right", "Bottom Right"}, 4)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            Gray g = grayOf(img);
            blurGray(g, num(p, "smoothness", 3) * 0.5);
            const double a = (270 - num(p, "light", 4) * 45) * kPi / 180;
            const double dx = std::cos(a) * 1.5, dy = -std::sin(a) * 1.5;
            const float det = float(num(p, "detail", 13) / 15.0) * 4;
            Gray out{g.w, g.h, std::vector<float>(g.v.size())};
            for (int y = 0; y < g.h; ++y)
                for (int x = 0; x < g.w; ++x)
                    out(x, y) = 0.5f + (g.at(int(x + dx), int(y + dy)) - g.at(int(x - dx), int(y - dy))) * det;
            toFgBg(img, out, c);
        }, true);
    add("Sketch", "chalkCharcoal", "Chalk & Charcoal", {P("charcoal", "Charcoal Area", 0, 20, 6), P("chalk", "Chalk Area", 0, 20, 6), P("pressure", "Stroke Pressure", 0, 5, 1)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            Gray g = grayOf(img);
            const Noise n(43);
            const float ch = float(num(p, "charcoal", 6) / 20.0), ck = float(num(p, "chalk", 6) / 20.0), pr = float(num(p, "pressure", 1) / 5.0);
            Gray out{g.w, g.h, std::vector<float>(g.v.size())};
            for (int y = 0; y < g.h; ++y)
                for (int x = 0; x < g.w; ++x) {
                    const double X = x + c.offset.x(), Y = y + c.offset.y();
                    const float L = g.at(x, y);
                    float v = 0.5f;
                    if (L < 0.3f + ch * 0.4f)
                        v -= smoothstep(0.4f - pr * 0.3f, 0.6f, streak(n, X, Y, 45, 20, 1.5) + (0.5f - L)) * 0.5f;
                    if (L > 0.7f - ck * 0.4f)
                        v += smoothstep(0.4f - pr * 0.3f, 0.6f, streak(n, X, Y, -45, 20, 1.5) + (L - 0.5f)) * 0.5f;
                    // Charcoal = foreground, chalk = background, mid grey in between.
                    out(x, y) = v;
                }
            toFgBg(img, out, c);
        }, true);
    add("Sketch", "charcoal", "Charcoal", {P("thickness", "Charcoal Thickness", 1, 7, 1), P("detail", "Detail", 0, 5, 5), P("balance", "Light/Dark Balance", 0, 100, 50)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            Gray g = grayOf(img);
            const Gray e = edgesOf(g);
            const Noise n(47);
            const float bal = float(num(p, "balance", 50) / 100.0), th = float(num(p, "thickness", 1));
            const float det = float(num(p, "detail", 5) / 5.0);
            Gray out{g.w, g.h, std::vector<float>(g.v.size())};
            for (int y = 0; y < g.h; ++y)
                for (int x = 0; x < g.w; ++x) {
                    const float s = streak(n, x + c.offset.x(), y + c.offset.y(), 45, 25, th);
                    const float dark = (1 - g.at(x, y)) * (0.6f + bal) + e.at(x, y) * 3 * det;
                    out(x, y) = s < dark - 0.15f ? 0.f : 1.f;
                }
            blurGray(out, 0.6);
            toFgBg(img, out, c);
        }, true);
    add("Sketch", "chrome", "Chrome", {P("detail", "Detail", 0, 10, 4), P("smoothness", "Smoothness", 0, 10, 7)},
        [](QImage& img, const QJsonObject& p, const Context&) {
            Gray g = grayOf(img);
            blurGray(g, 1 + num(p, "smoothness", 7) * 0.8);
            // Stretch the tones so every image gets the full metallic banding.
            const auto [lo, hi] = std::minmax_element(g.v.begin(), g.v.end());
            const float mn = *lo, range = std::max(0.05f, *hi - *lo);
            for (float& v : g.v)
                v = (v - mn) / range;
            const float det = float(1 + num(p, "detail", 4) / 2);
            perPixel(img, [&](float& r, float& gg, float& b, int x, int y) {
                const float v = 0.5f + 0.5f * std::sin(g.at(x, y) * float(kPi) * det * 2);
                r = gg = b = std::pow(v, 1.4f);
            });
        });
    add("Sketch", "conteCrayon", "Conté Crayon", {P("fg", "Foreground Level", 1, 15, 11), P("bg", "Background Level", 1, 15, 7),
                                                   C("texture", "Texture", kTextures, 2), P("relief", "Relief", 0, 50, 4)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            Gray g = grayOf(img);
            const Noise n(53);
            const float fgL = float(num(p, "fg", 11) / 15.0), bgL = float(num(p, "bg", 7) / 15.0);
            Gray out{g.w, g.h, std::vector<float>(g.v.size())};
            Gray tex{g.w, g.h, std::vector<float>(g.v.size())};
            const int kind = int(num(p, "texture", 2));
            for (int y = 0; y < g.h; ++y)
                for (int x = 0; x < g.w; ++x) {
                    const double X = x + c.offset.x(), Y = y + c.offset.y();
                    tex(x, y) = textureAt(kind, X, Y, 1.0, n);
                    const float L = g.at(x, y);
                    const float s = streak(n, X, Y, 45, 18, 1.2);
                    out(x, y) = std::clamp(0.5f + (L - 0.5f) * 1.5f + (s - 0.5f) * 0.4f * (fgL + bgL), 0.f, 1.f);
                }
            toFgBg(img, out, c);
            bumpLight(img, tex, 135, num(p, "relief", 4) / 8.0 + 0.3);
        }, true);
    add("Sketch", "graphicPen", "Graphic Pen", {P("length", "Stroke Length", 1, 15, 15), P("balance", "Light/Dark Balance", 0, 100, 50),
                                                C("direction", "Stroke Direction", {"Right Diagonal", "Horizontal", "Left Diagonal", "Vertical"})},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            Gray g = grayOf(img);
            const double angles[4] = {45, 0, -45, 90};
            const double ang = angles[std::clamp(int(num(p, "direction")), 0, 3)];
            const Noise n(59);
            const float bal = float(num(p, "balance", 50) / 100.0);
            const double len = num(p, "length", 15) * 2;
            Gray out{g.w, g.h, std::vector<float>(g.v.size())};
            for (int y = 0; y < g.h; ++y)
                for (int x = 0; x < g.w; ++x)
                    out(x, y) = streak(n, x + c.offset.x(), y + c.offset.y(), ang, len, 0.7) < (1 - g.at(x, y)) * (0.5f + bal) ? 0.f : 1.f;
            toFgBg(img, out, c);
        }, true);
    add("Sketch", "halftonePattern", "Halftone Pattern", {P("size", "Size", 1, 12, 1), P("contrast", "Contrast", 0, 50, 5), C("type", "Pattern Type", {"Circle", "Dot", "Line"}, 1)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            Gray g = grayOf(img);
            const double size = 3 + num(p, "size", 1) * 1.5;
            const int type = int(num(p, "type", 1));
            const float con = 1 + float(num(p, "contrast", 5) / 5.0);
            const double cx = c.docSize.width() / 2.0, cy = c.docSize.height() / 2.0;
            Gray out{g.w, g.h, std::vector<float>(g.v.size())};
            for (int y = 0; y < g.h; ++y)
                for (int x = 0; x < g.w; ++x) {
                    const double X = x + c.offset.x(), Y = y + c.offset.y();
                    double pat;
                    if (type == 0)
                        pat = 0.5 + 0.5 * std::sin(std::hypot(X - cx, Y - cy) / size * 2 * kPi);
                    else if (type == 2)
                        pat = 0.5 + 0.5 * std::sin(Y / size * 2 * kPi);
                    else
                        pat = 0.5 + 0.25 * (std::sin(X / size * 2 * kPi) + std::sin(Y / size * 2 * kPi));
                    out(x, y) = std::clamp(0.5f + (g.at(x, y) - float(pat)) * con * 2, 0.f, 1.f);
                }
            toFgBg(img, out, c);
        }, true);
    add("Sketch", "notePaper", "Note Paper", {P("balance", "Image Balance", 0, 50, 25), P("grain", "Graininess", 0, 20, 10), P("relief", "Relief", 0, 25, 11)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            Gray g = grayOf(img);
            blurGray(g, 1);
            const float bal = float(num(p, "balance", 25) / 50.0), grain = float(num(p, "grain", 10) / 20.0);
            Gray out{g.w, g.h, std::vector<float>(g.v.size())};
            for (int y = 0; y < g.h; ++y)
                for (int x = 0; x < g.w; ++x) {
                    Rng r(61, x + c.offset.x(), y + c.offset.y());
                    out(x, y) = (g.at(x, y) < bal ? 0.25f : 0.85f) + (r.uni() - 0.5f) * grain * 0.3f;
                }
            Gray h = out;
            blurGray(h, 1.2);
            toFgBg(img, out, c);
            bumpLight(img, h, 135, num(p, "relief", 11) / 3.0);
        }, true);
    add("Sketch", "photocopy", "Photocopy", {P("detail", "Detail", 1, 24, 7), P("darkness", "Darkness", 1, 50, 8)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            Gray g = grayOf(img);
            Gray bl = g;
            blurGray(bl, 1 + num(p, "detail", 7) * 0.6);
            const float dk = float(num(p, "darkness", 8) / 50.0);
            Gray out{g.w, g.h, std::vector<float>(g.v.size())};
            for (size_t i = 0; i < g.v.size(); ++i)
                out.v[i] = 1 - smoothstep(0.01f, 0.06f + (1 - dk) * 0.06f, bl.v[i] - g.v[i]);
            toFgBg(img, out, c);
        }, true);
    add("Sketch", "plaster", "Plaster", {P("balance", "Image Balance", 0, 50, 20), P("smoothness", "Smoothness", 1, 15, 2),
                                         C("light", "Light", {"Bottom", "Bottom Left", "Left", "Top Left", "Top", "Top Right", "Right", "Bottom Right"}, 4)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            Gray g = grayOf(img);
            blurGray(g, num(p, "smoothness", 2) * 0.8 + 1);
            const float bal = float(num(p, "balance", 20) / 50.0);
            Gray h{g.w, g.h, std::vector<float>(g.v.size())};
            for (size_t i = 0; i < g.v.size(); ++i)
                h.v[i] = smoothstep(bal - 0.05f, bal + 0.05f, g.v[i]);
            Gray hb = h;
            blurGray(hb, 2);
            Gray out{g.w, g.h, std::vector<float>(g.v.size())};
            const double a = (270 - num(p, "light", 4) * 45) * kPi / 180;
            const int dx = int(std::round(std::cos(a) * 2)), dy = int(std::round(-std::sin(a) * 2));
            for (int y = 0; y < g.h; ++y)
                for (int x = 0; x < g.w; ++x)
                    out(x, y) = std::clamp(0.6f + (hb.at(x + dx, y + dy) - hb.at(x - dx, y - dy)) * 1.5f - (1 - h(x, y)) * 0.3f, 0.f, 1.f);
            toFgBg(img, out, c);
        }, true);
    add("Sketch", "reticulation", "Reticulation", {P("density", "Density", 0, 50, 12), P("fg", "Foreground Level", 0, 50, 40), P("bg", "Background Level", 0, 50, 5)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            Gray g = grayOf(img);
            const float den = float(num(p, "density", 12) / 50.0), fgL = float(num(p, "fg", 40) / 50.0), bgL = float(num(p, "bg", 5) / 50.0);
            Gray out{g.w, g.h, std::vector<float>(g.v.size())};
            const Noise n(67);
            for (int y = 0; y < g.h; ++y)
                for (int x = 0; x < g.w; ++x) {
                    const float clump = n.fractal(x + c.offset.x(), y + c.offset.y(), 2, 1.5 + (1 - den) * 2);
                    const float L = g.at(x, y);
                    out(x, y) = clump > L * (0.5f + bgL) + (1 - fgL) * 0.3f ? 0.f : 1.f;
                }
            toFgBg(img, out, c);
        }, true);
    add("Sketch", "stamp", "Stamp", {P("balance", "Light/Dark Balance", 0, 50, 25), P("smoothness", "Smoothness", 1, 50, 5)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            Gray g = grayOf(img);
            blurGray(g, num(p, "smoothness", 5) * 0.4);
            const float bal = float(num(p, "balance", 25) / 50.0);
            for (float& v : g.v)
                v = smoothstep(bal - 0.02f, bal + 0.02f, v);
            toFgBg(img, g, c);
        }, true);
    add("Sketch", "tornEdges", "Torn Edges", {P("balance", "Image Balance", 0, 50, 25), P("smoothness", "Smoothness", 1, 15, 11), P("contrast", "Contrast", 1, 25, 17)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            Gray g = grayOf(img);
            blurGray(g, 1.5);
            const Noise n(71);
            const float bal = float(num(p, "balance", 25) / 50.0), sm = float(num(p, "smoothness", 11));
            const float con = float(num(p, "contrast", 17) / 25.0);
            for (int y = 0; y < g.h; ++y)
                for (int x = 0; x < g.w; ++x) {
                    const float rough = (n.fractal(x + c.offset.x(), y + c.offset.y(), 4, 3 + (15 - sm) * 0.2) - 0.5f) * 0.25f;
                    const float w = 0.01f + (1 - con) * 0.1f;
                    g(x, y) = smoothstep(bal - w, bal + w, g(x, y) + rough);
                }
            toFgBg(img, g, c);
        }, true);
    add("Sketch", "waterPaper", "Water Paper", {P("fiber", "Fiber Length", 3, 50, 15), P("brightness", "Brightness", 0, 100, 60), P("contrast", "Contrast", 0, 100, 80)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const Noise n(73);
            const double len = num(p, "fiber", 15);
            const QImage orig = img.copy();
            runId("motionBlur", img, QJsonObject{{"angle", 90}, {"distance", len / 2}}, c);
            const float br = float(num(p, "brightness", 60) / 100.0), con = float(num(p, "contrast", 80) / 100.0);
            perPixel(img, [&](float& r, float& g, float& b, int x, int y) {
                const float f = streak(n, x + c.offset.x(), y + c.offset.y(), 90, len, 1.0) * 0.3f + 0.85f;
                auto adj = [&](float v) { return ((v - 0.5f) * (0.5f + con) + 0.5f) * (0.6f + br * 0.6f) * f; };
                r = adj(r); g = adj(g); b = adj(b);
            });
        });

    // ================================================================ Stylize
    add("Stylize", "glowingEdges", "Glowing Edges", {P("width", "Edge Width", 1, 14, 2), P("brightness", "Edge Brightness", 0, 20, 6), P("smoothness", "Smoothness", 1, 15, 5)},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const FImg src = toF(img);
            FImg sm = src;
            blurF(sm, num(p, "smoothness", 5) * 0.2);
            const float br = float(num(p, "brightness", 6) / 6.0);
            const int w = int(num(p, "width", 2));
            FImg out = src;
            parallelRows(src.h, [&](int y) {
                for (int x = 0; x < src.w; ++x) {
                    float* o = out.px(x, y);
                    for (int ch = 0; ch < 3; ++ch) {
                        auto v = [&](int i, int j) { return sm.px(std::clamp(x + i, 0, src.w - 1), std::clamp(y + j, 0, src.h - 1))[ch]; };
                        const float gx = v(w, 0) - v(-w, 0), gy = v(0, w) - v(0, -w);
                        o[ch] = std::clamp(std::sqrt(gx * gx + gy * gy) * 2.5f * br, 0.f, 1.f) * o[3];
                    }
                }
            });
            fromF(out, img);
        });

    // ================================================================ Texture
    add("Texture", "craquelure", "Craquelure", {P("spacing", "Crack Spacing", 2, 100, 15), P("depth", "Crack Depth", 0, 10, 6), P("brightness", "Crack Brightness", 0, 10, 9)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const double sp = num(p, "spacing", 15) + 4;
            Gray h{img.width(), img.height(), std::vector<float>(size_t(img.width()) * img.height())};
            for (int y = 0; y < h.h; ++y)
                for (int x = 0; x < h.w; ++x) {
                    const Cell cl = voronoi(x + c.offset.x(), y + c.offset.y(), sp, 77);
                    h(x, y) = float(std::clamp((cl.d2 - cl.d1) / 2.0, 0.0, 1.0));
                }
            bumpLight(img, h, 135, num(p, "depth", 6) / 3.0);
            const float br = float(num(p, "brightness", 9) / 10.0);
            perPixel(img, [&](float& r, float& g, float& b, int x, int y) {
                const float crack = 1 - h(x, y);
                const float k = 1 - crack * (1 - br) * 0.8f;
                r *= k; g *= k; b *= k;
            });
        });
    add("Texture", "grain", "Grain", {P("intensity", "Intensity", 0, 100, 40), P("contrast", "Contrast", 0, 100, 50),
                                      C("type", "Grain Type", {"Regular", "Soft", "Sprinkles", "Clumped", "Contrasty", "Enlarged", "Stippled", "Horizontal", "Vertical", "Speckle"})},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const int type = int(num(p, "type"));
            const float in = float(num(p, "intensity", 40) / 100.0), con = float(num(p, "contrast", 50) / 50.0);
            const Noise n(79);
            perPixel(img, [&](float& r, float& g, float& b, int x, int y) {
                const int X = x + c.offset.x(), Y = y + c.offset.y();
                Rng rng(83, type == 7 ? 0 : X, type == 8 ? 0 : Y);
                float v = rng.uni() - 0.5f;
                switch (type) {
                case 1: v *= 0.5f; break;
                case 2: v = rng.uni() < in * 0.3f ? (rng.uni() < 0.5f ? -0.6f : 0.6f) : 0.f; break;
                case 3: v = n.fractal(X, Y, 2, 2.0) - 0.5f; break;
                case 4: v = v > 0 ? 0.5f : -0.5f; break;
                case 5: v = n.smooth(X / 2.5, Y / 2.5) - 0.5f; break;
                case 6: { const float L = lumf(r, g, b); const float t = rng.uni() < (1 - L) ? 0.f : 1.f; r = g = b = t; return; }
                case 9: v = rng.uni() < in * 0.15f ? -0.7f : 0.f; break;
                default: break;
                }
                const float k = v * in * (type == 2 || type == 9 ? 1.f : 0.8f);
                r = (r - 0.5f) * con + 0.5f + k;
                g = (g - 0.5f) * con + 0.5f + k;
                b = (b - 0.5f) * con + 0.5f + k;
            });
        });
    add("Texture", "mosaicTiles", "Mosaic Tiles", {P("size", "Tile Size", 2, 100, 12), P("grout", "Grout Width", 1, 15, 3), P("lighten", "Lighten Grout", 0, 10, 9)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const double size = num(p, "size", 12) + 2;
            const double grout = num(p, "grout", 3) * 0.6;
            const float light = float(num(p, "lighten", 9) / 10.0);
            Gray h{img.width(), img.height(), std::vector<float>(size_t(img.width()) * img.height())};
            const Noise n(89);
            for (int y = 0; y < h.h; ++y)
                for (int x = 0; x < h.w; ++x) {
                    // Slightly irregular square tiles.
                    const double X = x + c.offset.x() + (n.smooth((x + c.offset.x()) / 20.0, (y + c.offset.y()) / 20.0) - 0.5) * size * 0.3;
                    const double Y = y + c.offset.y() + (n.smooth((x + c.offset.x()) / 20.0 + 9, (y + c.offset.y()) / 20.0) - 0.5) * size * 0.3;
                    const double fx = X - std::floor(X / size) * size, fy = Y - std::floor(Y / size) * size;
                    const double d = std::min({fx, size - fx, fy, size - fy});
                    h(x, y) = float(std::clamp((d - grout / 2) / 2.0, 0.0, 1.0));
                }
            bumpLight(img, h, 135, 1.5);
            perPixel(img, [&](float& r, float& g, float& b, int x, int y) {
                if (h(x, y) <= 0.01f) {
                    const float L = lumf(r, g, b) * (0.4f + light * 0.6f);
                    r = g = b = L;
                }
            });
        });
    add("Texture", "patchwork", "Patchwork", {P("size", "Square Size", 0, 10, 4), P("relief", "Relief", 0, 25, 8)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const int size = 4 + int(num(p, "size", 4)) * 2;
            runId("mosaic", img, QJsonObject{{"cell", size}}, c);
            Gray h{img.width(), img.height(), std::vector<float>(size_t(img.width()) * img.height())};
            for (int y = 0; y < h.h; ++y)
                for (int x = 0; x < h.w; ++x) {
                    const int X = ((x + c.offset.x()) % size + size) % size, Y = ((y + c.offset.y()) % size + size) % size;
                    const float d = float(std::min({X, size - 1 - X, Y, size - 1 - Y}));
                    Rng r(97, (x + c.offset.x()) / size, (y + c.offset.y()) / size);
                    h(x, y) = std::min(1.f, d / 2.f) * (0.6f + 0.4f * r.uni());
                }
            bumpLight(img, h, 135, num(p, "relief", 8) / 5.0);
        });
    add("Texture", "stainedGlass", "Stained Glass", {P("cell", "Cell Size", 2, 50, 10), P("border", "Border Thickness", 1, 20, 4), P("light", "Light Intensity", 0, 10, 3)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const double cell = num(p, "cell", 10) * 2 + 4, border = num(p, "border", 4) * 0.5;
            const float light = float(num(p, "light", 3) / 10.0);
            const QImage src = img.copy();
            const double lx = c.docSize.width() / 2.0, ly = c.docSize.height() / 2.0, lr = std::max(c.docSize.width(), c.docSize.height()) / 2.0;
            for (int y = 0; y < img.height(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                for (int x = 0; x < img.width(); ++x) {
                    const double X = x + c.offset.x(), Y = y + c.offset.y();
                    const Cell cl = voronoi(X, Y, cell, 101);
                    const int a = qAlpha(o[x]);
                    if (!a)
                        continue;
                    if (cl.d2 - cl.d1 < border) {
                        o[x] = qRgba(c.foreground.red() * a / 255, c.foreground.green() * a / 255, c.foreground.blue() * a / 255, a);
                        continue;
                    }
                    const int sx = std::clamp(int(cl.p.x()) - c.offset.x(), 0, src.width() - 1), sy = std::clamp(int(cl.p.y()) - c.offset.y(), 0, src.height() - 1);
                    const QRgb s = qUnpremultiply(src.pixel(sx, sy));
                    const float k = 1 + light * float(std::max(0.0, 1 - std::hypot(X - lx, Y - ly) / lr));
                    o[x] = qPremultiply(qRgba(std::min(255, int(qRed(s) * k)), std::min(255, int(qGreen(s) * k)), std::min(255, int(qBlue(s) * k)), a));
                }
            }
        }, true);
    add("Texture", "texturizer", "Texturizer", {C("texture", "Texture", kTextures, 2), P("scaling", "Scaling", 50, 200, 100, " %"), P("relief", "Relief", 0, 50, 4),
                                                C("light", "Light", {"Bottom", "Bottom Left", "Left", "Top Left", "Top", "Top Right", "Right", "Bottom Right"}, 3), B("invert", "Invert", false)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const Noise n(103);
            Gray h{img.width(), img.height(), std::vector<float>(size_t(img.width()) * img.height())};
            const int kind = int(num(p, "texture", 2));
            const double scale = num(p, "scaling", 100) / 100.0;
            const bool inv = p.value("invert").toBool();
            for (int y = 0; y < h.h; ++y)
                for (int x = 0; x < h.w; ++x) {
                    const float t = textureAt(kind, x + c.offset.x(), y + c.offset.y(), scale, n);
                    h(x, y) = inv ? 1 - t : t;
                }
            bumpLight(img, h, 270 - num(p, "light", 3) * 45, num(p, "relief", 4) / 4.0 + 0.2);
        });

    // The gallery itself, as one (smart) filter: params.stack = [{id, params}, ...] applied in order.
    Def gal;
    gal.menu = "Hidden";
    gal.id = "filterGallery";
    gal.name = "Filter Gallery…";
    gal.run = [](QImage& img, const QJsonObject& p, const Context& c) {
        for (const QJsonValue& e : p.value("stack").toArray()) {
            const QJsonObject o = e.toObject();
            if (!o.value("hidden").toBool())
                Filters::run(o.value("id").toString(), img, o.value("params").toObject(), c);
        }
    };
    gal.usesColors = true;
    v.push_back(gal);
}

} // namespace Filters
