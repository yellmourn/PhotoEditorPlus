#pragma once

// Pixel helpers shared by the filter modules (Filters.cpp, FilterGallery.cpp, ...).
#include "Filters.h"

#include <QColor>
#include <QImage>
#include <QJsonObject>

#include <cmath>
#include <functional>
#include <random>
#include <vector>

namespace Filters {
namespace util {

constexpr double kPi = 3.14159265358979323846;

struct FImg {
    int w = 0, h = 0;
    std::vector<float> d; // premultiplied r, g, b, a in 0..1
    float* px(int x, int y) { return d.data() + (size_t(y) * w + x) * 4; }
    const float* px(int x, int y) const { return d.data() + (size_t(y) * w + x) * 4; }
};

inline int to8(float v) { return v <= 0.f ? 0 : v >= 1.f ? 255 : int(v * 255.f + 0.5f); }
inline float lumf(float r, float g, float b) { return 0.299f * r + 0.587f * g + 0.114f * b; }

// Small fast random numbers seeded from a position, so results don't depend on tiling.
struct Rng {
    quint32 s;
    Rng(quint32 seed, int a, int b = 0, int c = 0)
    {
        quint32 h = seed * 0x9E3779B1u ^ quint32(a) * 0x85EBCA77u ^ quint32(b) * 0xC2B2AE3Du ^ quint32(c) * 0x27D4EB2Fu;
        h ^= h >> 15;
        h *= 0x2C1B3C6Du;
        h ^= h >> 12;
        s = h;
    }
    quint32 operator()()
    {
        quint32 t = (s += 0x6D2B79F5u);
        t = (t ^ (t >> 15)) * (t | 1u);
        t ^= t + (t ^ (t >> 7)) * (t | 61u);
        return t ^ (t >> 14);
    }
    float uni() { return ((*this)() >> 8) / 16777216.f; } // 0..1
    float gauss() { return (uni() + uni() + uni() + uni() - 2.f) * 0.87f; } // roughly normal, sd ~0.5
};

// Unpremultiplied colour of a pixel (0..1).
inline void unpre(const float* p, float& r, float& g, float& b)
{
    if (p[3] > 1e-5f) {
        r = p[0] / p[3];
        g = p[1] / p[3];
        b = p[2] / p[3];
    } else {
        r = g = b = 0.f;
    }
}

// Value noise with octaves, in document coordinates so tiles of an image match.
struct Noise {
    std::vector<float> grid;
    int n = 256;
    explicit Noise(quint32 seed)
    {
        std::mt19937 rng(seed);
        std::uniform_real_distribution<float> u(0.f, 1.f);
        grid.resize(size_t(n) * n);
        for (float& v : grid)
            v = u(rng);
    }
    float at(int x, int y) const { return grid[size_t(((y % n) + n) % n) * n + size_t(((x % n) + n) % n)]; }
    float smooth(double x, double y) const
    {
        const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
        double tx = x - x0, ty = y - y0;
        tx = tx * tx * (3 - 2 * tx);
        ty = ty * ty * (3 - 2 * ty);
        const float a = at(x0, y0), b = at(x0 + 1, y0), c = at(x0, y0 + 1), d = at(x0 + 1, y0 + 1);
        return float((a * (1 - tx) + b * tx) * (1 - ty) + (c * (1 - tx) + d * tx) * ty);
    }
    float fractal(double x, double y, int octaves, double base) const
    {
        float v = 0, amp = 0.5f, total = 0;
        double f = 1.0 / base;
        for (int o = 0; o < octaves; ++o) {
            v += smooth(x * f, y * f) * amp;
            total += amp;
            amp *= 0.5f;
            f *= 2;
        }
        return v / total;
    }
};

// Runs fn(y) for every row, split over the processor's cores.
void parallelRows(int rows, const std::function<void(int)>& fn);
FImg toF(const QImage& img);
void fromF(const FImg& f, QImage& img);
void blurF(FImg& f, double sigma);
void boxBlurF(FImg& f, int radius, int passes = 1);
void smartBlur(FImg& f, double radius);
double num(const QJsonObject& p, const char* k, double def = 0);
// Bilinear sample of premultiplied pixels. edge: 0 transparent, 1 repeat, 2 wrap.
void sampleF(const FImg& f, double x, double y, float* out, int edge);
// Maps every output pixel to a source position (inverse mapping).
void displace(QImage& img, const std::function<bool(double x, double y, double& sx, double& sy)>& map, int edge = 1);
// Per pixel colour change (unpremultiplied 0..1).
void perPixel(QImage& img, const std::function<void(float& r, float& g, float& b, int x, int y)>& fn);
void convolve3(QImage& img, const float k[9], float divisor = 1, float bias = 0);
// Grey heights (0..1) of an image.
std::vector<float> heights(const QImage& img);
quint32 seedOf(const QJsonObject& p);
void unsharp(QImage& img, double amount, double radius, int threshold);
void rankFilter(QImage& img, int radius, int kind); // 0 median, 1 minimum, 2 maximum
QRgb mixColor(const QColor& a, const QColor& b, float t);
// Parameter builders: number (P), choice (C), check box (B), angle (A), random seed (S).
Param P(const QString& key, const QString& label, double min, double max, double def, const QString& suffix = {},
        int decimals = 0);
Param C(const QString& key, const QString& label, const QStringList& choices, int def = 0);
Param B(const QString& key, const QString& label, bool def);
Param A(const QString& key, const QString& label, double def);
Param S();

} // namespace util

// Registered by FilterGallery.cpp (Filter Gallery effects; menu "Gallery/<group>").
void addGalleryFilters(std::vector<Def>& v);
// Registered by FilterCorrections.cpp (Lens Correction; menu "Top").
void addCorrectionFilters(std::vector<Def>& v);
// Registered by FilterMore.cpp (Blur Gallery, Lighting Effects, Flame/Tree/Frame, Video...).
void addMoreFilters(std::vector<Def>& v);
// Registered by FilterRemove.cpp (Remove Wires and Power Lines, Relight).
void addRemoveFilters(std::vector<Def>& v);

} // namespace Filters
