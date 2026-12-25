#pragma once

#include <algorithm>
#include <cmath>

// A small 3D renderer for things described by their distance ("how far is the nearest surface from here?"): walks along
// each view ray until it touches something. Used by the mockups and the pose figures; works on any thread.
namespace Render3d {

struct V3 {
    float x = 0, y = 0, z = 0;
    V3 operator+(const V3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    V3 operator-(const V3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    V3 operator*(float k) const { return {x * k, y * k, z * k}; }
    V3 operator*(const V3& o) const { return {x * o.x, y * o.y, z * o.z}; }
    V3 operator-() const { return {-x, -y, -z}; }
    V3& operator+=(const V3& o) { return *this = *this + o; }
};
inline float dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(const V3& a, const V3& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(const V3& a) { return std::sqrt(dot(a, a)); }
inline V3 normalize(const V3& a)
{
    const float l = length(a);
    return l > 1e-12f ? a * (1 / l) : V3{0, 0, 1};
}
inline V3 mix(const V3& a, const V3& b, float t) { return a + (b - a) * t; }
inline float smooth(float a, float b, float v)
{
    const float t = std::clamp((v - a) / (b - a), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}
// Turned about an axis through the origin (radians).
inline V3 turnX(const V3& p, float a) { const float c = std::cos(a), s = std::sin(a); return {p.x, c * p.y - s * p.z, s * p.y + c * p.z}; }
inline V3 turnY(const V3& p, float a) { const float c = std::cos(a), s = std::sin(a); return {c * p.x + s * p.z, p.y, c * p.z - s * p.x}; }
inline V3 turnZ(const V3& p, float a) { const float c = std::cos(a), s = std::sin(a); return {c * p.x - s * p.y, s * p.x + c * p.y, p.z}; }

// Distances to simple shapes around the origin.
inline float box(const V3& p, const V3& half, float round)
{
    const V3 q{std::abs(p.x) - half.x + round, std::abs(p.y) - half.y + round, std::abs(p.z) - half.z + round};
    const V3 o{std::max(q.x, 0.f), std::max(q.y, 0.f), std::max(q.z, 0.f)};
    return length(o) + std::min(std::max(q.x, std::max(q.y, q.z)), 0.f) - round;
}
inline float cylinder(const V3& p, float r, float half, float round) // stands along y
{
    const float a = std::hypot(p.x, p.z) - r + round, b = std::abs(p.y) - half + round;
    return std::min(std::max(a, b), 0.f) + std::hypot(std::max(a, 0.f), std::max(b, 0.f)) - round;
}
inline float smin(float a, float b, float k) // joined softly
{
    const float h = std::max(k - std::abs(a - b), 0.f) / k;
    return std::min(a, b) - h * h * k * 0.25f;
}
// A limb from a to b, thicker or thinner towards the end.
inline float limb(const V3& p, const V3& a, const V3& b, float ra, float rb)
{
    const V3 pa = p - a, ba = b - a;
    const float h = std::clamp(dot(pa, ba) / std::max(1e-9f, dot(ba, ba)), 0.f, 1.f);
    return length(pa - ba * h) - (ra + (rb - ra) * h);
}

class Scene
{
public:
    virtual ~Scene() = default;
    // Distance to the nearest surface; *what (may be null) = which one.
    virtual float map(const V3& p, int* what) const = 0;
};

struct Hit {
    bool on = false;
    V3 p, n;
    int what = 0;
};

inline V3 normalAt(const Scene& s, const V3& p, float e)
{
    const V3 k1{1, -1, -1}, k2{-1, -1, 1}, k3{-1, 1, -1}, k4{1, 1, 1};
    return normalize(k1 * s.map(p + k1 * e, nullptr) + k2 * s.map(p + k2 * e, nullptr) + k3 * s.map(p + k3 * e, nullptr) + k4 * s.map(p + k4 * e, nullptr));
}

inline Hit trace(const Scene& s, const V3& from, const V3& dir, float near, float far, float detail = 0.0008f)
{
    Hit h;
    float t = near;
    for (int i = 0; i < 160 && t < far; ++i) {
        const V3 p = from + dir * t;
        const float d = s.map(p, nullptr);
        if (d < detail * t) {
            h.on = true;
            h.p = p;
            s.map(p, &h.what);
            h.n = normalAt(s, p, std::max(0.0006f, detail * t * 0.6f));
            return h;
        }
        t += d * 0.95f;
    }
    return h;
}

// 0 = in the shadow, 1 = lit; `soft`: larger = sharper shadows.
inline float shadow(const Scene& s, const V3& p, const V3& toLight, float far, float soft)
{
    float res = 1, t = 0.02f;
    for (int i = 0; i < 40 && t < far; ++i) {
        const float d = s.map(p + toLight * t, nullptr);
        res = std::min(res, 0.5f + 0.5f * soft * d / t);
        if (res < 0)
            break;
        t += std::clamp(d, 0.015f, 0.35f);
    }
    res = std::max(res, 0.f);
    return res * res * (3 - 2 * res);
}

// How open to the sky a point is (0..1): darker in corners.
inline float openness(const Scene& s, const V3& p, const V3& n, float reach)
{
    float dark = 0, k = 1;
    for (int i = 1; i <= 5; ++i) {
        const float h = reach * float(i) / 5;
        dark += (h - s.map(p + n * h, nullptr)) * k;
        k *= 0.72f;
    }
    return std::clamp(1 - dark * 0.9f / reach, 0.f, 1.f);
}

struct Camera {
    V3 from{0, 0, 6}, at{0, 0, 0};
    float view = 0.32f; // half the picture's height at distance 1; flat = parallel rays, half the height in world units
    bool flat = false;
    float roll = 0;
    float shiftX = 0, shiftY = 0; // slides the finished picture, in halves of its height (y up); the view stays the same
    // The ray through a point of the picture: x, y from -1 to 1 (y up), aspect = width / height.
    void ray(float x, float y, float aspect, V3* from, V3* dir) const
    {
        const V3 f = normalize(at - this->from);
        V3 r = normalize(cross(f, V3{0, 1, 0}));
        V3 u = cross(r, f);
        if (roll != 0) {
            const V3 a = r * std::cos(roll) + u * std::sin(roll);
            u = u * std::cos(roll) - r * std::sin(roll);
            r = a;
        }
        const float X = (x * aspect - shiftX) * view, Y = (y - shiftY) * view;
        if (flat) {
            *from = this->from + r * X + u * Y;
            *dir = f;
        } else {
            *from = this->from;
            *dir = normalize(f + r * X + u * Y);
        }
    }
    // Where a point is in the picture (the same units); z = distance.
    V3 project(const V3& p, float aspect) const
    {
        const V3 f = normalize(at - from);
        V3 r = normalize(cross(f, V3{0, 1, 0}));
        V3 u = cross(r, f);
        if (roll != 0) {
            const V3 a = r * std::cos(roll) + u * std::sin(roll);
            u = u * std::cos(roll) - r * std::sin(roll);
            r = a;
        }
        const V3 q = p - from;
        const float z = dot(q, f), k = flat ? 1 : 1 / std::max(1e-4f, z);
        return {(dot(q, r) * k / view + shiftX) / aspect, dot(q, u) * k / view + shiftY, z};
    }
};

} // namespace Render3d
