#pragma once

// The Camera Raw filter's colour and tone maths, shared with the Light, Color & Vibrance,
// Clarity & Dehaze and Grain adjustments (layers and Image > Adjustments) so they match.
// Colours are 0..1 floats (not premultiplied); amounts are -1..1 unless noted.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace RawMath {

inline float lum(float r, float g, float b) { return 0.299f * r + 0.587f * g + 0.114f * b; }

// Temperature warms (more red, less blue); tint adds magenta (negative: green).
inline void whiteBalance(float& r, float& g, float& b, float temp, float tint)
{
    r *= 1 + temp * 0.25f + tint * 0.08f;
    g *= 1 - tint * 0.18f;
    b *= 1 - temp * 0.25f + tint * 0.08f;
}

// Exposure in stops.
inline void exposure(float& r, float& g, float& b, float stops)
{
    const float k = std::pow(2.f, stops);
    r *= k;
    g *= k;
    b *= k;
}

struct Tone {
    float contrast = 0, highlights = 0, shadows = 0, whites = 0, blacks = 0;
    bool active() const { return contrast != 0 || highlights != 0 || shadows != 0 || whites != 0 || blacks != 0; }
    // Highlights/shadows act on their ranges, whites/blacks on the ends, contrast around the middle.
    float curve(float v) const
    {
        float o = v;
        o += highlights * 0.35f * std::max(0.f, v - 0.5f) * 2 * (1 - v) * 2;
        o += shadows * 0.35f * std::max(0.f, 0.5f - v) * 2 * v * 2;
        o += whites * 0.25f * v * v;
        o += blacks * 0.25f * (1 - v) * (1 - v);
        return 0.5f + (o - 0.5f) * (1 + contrast * 0.7f);
    }
    void apply(float& r, float& g, float& b) const
    {
        const float L = lum(r, g, b);
        if (L <= 1e-5f)
            return;
        const float k = curve(std::clamp(L, 0.f, 1.5f)) / L;
        r *= k;
        g *= k;
        b *= k;
    }
};

// Vibrance boosts dull colours more than strong ones; saturation boosts all.
inline void vibranceSaturation(float& r, float& g, float& b, float vibrance, float saturation)
{
    const float L = lum(r, g, b);
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b});
    const float s = mx > 1e-5f ? (mx - mn) / mx : 0.f;
    const float boost = 1 + saturation + vibrance * (1 - s) * 1.2f;
    r = L + (r - L) * boost;
    g = L + (g - L) * boost;
    b = L + (b - L) * boost;
}

// Local contrast: `local` = the pixel's brightness minus its blurred neighbourhood's.
inline void clarity(float& r, float& g, float& b, float amount, float local)
{
    const float add = amount * 0.8f * local;
    r += add;
    g += add;
    b += add;
}

// Removes (or adds, when negative) haze estimated from the darkest channel.
inline void dehaze(float& r, float& g, float& b, float amount)
{
    if (amount == 0)
        return;
    const float airlight = 1.f;
    const float dark = std::min({r, g, b});
    const float t = std::clamp(1.f - amount * 0.85f * dark, 0.15f, 1.6f);
    r = (r - airlight * (1 - t)) / t * 0.5f + r * 0.5f;
    g = (g - airlight * (1 - t)) / t * 0.5f + g * 0.5f;
    b = (b - airlight * (1 - t)) / t * 0.5f + b * 0.5f;
}

// Blur radius (pixels) that clarity compares against, for an image of this size.
inline double clarityRadius(int w, int h) { return std::max(4.0, std::min(w, h) / 60.0); }

// Film grain: a repeatable noise value at a document position. amount 0..1, size 0..1 (grain
// size), roughness 0..1 (how uneven it is).
inline float hashUnit(int x, int y, uint32_t seed)
{
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return float(h & 0xffffff) / float(0xffffff);
}
inline float grainNoise(int x, int y, float size, float roughness, uint32_t seed)
{
    // Value noise: cells grow with `size`; roughness mixes in a finer octave.
    const float cell = 1.f + size * 4.f;
    const float fx = x / cell, fy = y / cell;
    const int ix = int(std::floor(fx)), iy = int(std::floor(fy));
    const float tx = fx - ix, ty = fy - iy;
    auto v = [seed](int a, int b) { return hashUnit(a, b, seed) * 2.f - 1.f; };
    const float sx = tx * tx * (3 - 2 * tx), sy = ty * ty * (3 - 2 * ty);
    const float n0 = v(ix, iy) + (v(ix + 1, iy) - v(ix, iy)) * sx;
    const float n1 = v(ix, iy + 1) + (v(ix + 1, iy + 1) - v(ix, iy + 1)) * sx;
    float n = n0 + (n1 - n0) * sy;
    n = n * (1 - roughness * 0.5f) + (hashUnit(x, y, seed + 7) * 2.f - 1.f) * roughness * 0.5f;
    return n;
}
inline void grain(float& r, float& g, float& b, float amount, float noise)
{
    // Stronger in the midtones, like film.
    const float L = lum(r, g, b);
    const float n = noise * amount * 0.22f * (0.4f + 2.4f * L * (1 - L));
    r += n;
    g += n;
    b += n;
}

} // namespace RawMath
