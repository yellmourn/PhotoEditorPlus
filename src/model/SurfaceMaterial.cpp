#include "SurfaceMaterial.h"

#include "../Parallel.h"
#include "ModelRender.h"
#include "SurfaceLines.h"
#include "TextureWalk.h"

#include <QBuffer>
#include <QHash>

#include <atomic>
#include <cmath>

namespace SurfaceMaterial {
namespace {

constexpr float kPi = 3.14159265f;

// ------------------------------------------------------------------ noise

inline quint32 mix(quint32 h)
{
    h ^= h >> 15;
    h *= 0x2c1b3c6du;
    h ^= h >> 12;
    h *= 0x297a2d39u;
    return h ^ h >> 15;
}
inline quint32 hash(int x, int y, int z, int seed)
{
    return mix(quint32(x) * 0x8da6b343u ^ quint32(y) * 0xd8163841u ^ quint32(z) * 0xcb1ab31fu ^ quint32(seed) * 0x9e3779b1u);
}
inline float part(quint32 h, int which) // 0..1, three from one number
{
    return float((h >> (which * 10)) & 1023) / 1023.f;
}
inline int down(float v)
{
    const int i = int(v);
    return v < float(i) ? i - 1 : i;
}
inline float ease(float t) { return t * t * t * (t * (t * 6 - 15) + 10); }
inline float step(float lo, float hi, float v)
{
    if (std::abs(hi - lo) < 1e-6f)
        return v >= hi ? 1.f : 0.f;
    const float t = std::clamp((v - lo) / (hi - lo), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

struct P3 {
    float x, y, z;
    P3 operator*(float k) const { return {x * k, y * k, z * k}; }
    P3 operator+(const P3& o) const { return {x + o.x, y + o.y, z + o.z}; }
};

float slope(quint32 h, float x, float y, float z)
{
    h &= 15;
    const float u = h < 8 ? x : y, v = h < 4 ? y : h == 12 || h == 14 ? x : z;
    return (h & 1 ? -u : u) + (h & 2 ? -v : v);
}
float noise(const P3& p, int seed) // about -1..1
{
    const int x = down(p.x), y = down(p.y), z = down(p.z);
    const float fx = p.x - float(x), fy = p.y - float(y), fz = p.z - float(z), u = ease(fx), v = ease(fy), w = ease(fz);
    float n[2][2];
    for (int k = 0; k < 2; ++k)
        for (int j = 0; j < 2; ++j) {
            const float a = slope(hash(x, y + j, z + k, seed), fx, fy - float(j), fz - float(k)), b = slope(hash(x + 1, y + j, z + k, seed), fx - 1, fy - float(j), fz - float(k));
            n[k][j] = a + (b - a) * u;
        }
    const float a = n[0][0] + (n[0][1] - n[0][0]) * v, b = n[1][0] + (n[1][1] - n[1][0]) * v;
    return a + (b - a) * w;
}
float cloud(P3 p, int seed, int octaves) // about -1..1
{
    float sum = 0, k = 1, all = 0;
    for (int i = 0; i < octaves; ++i) {
        sum += noise(p, seed + i * 17) * k;
        all += k;
        k *= 0.5f;
        p = P3{p.y * 2.03f + 11.3f, p.z * 2.03f + 4.7f, p.x * 2.03f + 7.9f}; // (turned, so that the grid never shows)
    }
    return sum / all * 1.6f;
}
struct Cells {
    float first, second; // distances to the closest two dots
    quint32 id;
};
Cells cells(const P3& p, int seed)
{
    Cells c{9, 9, 0};
    const int x = down(p.x), y = down(p.y), z = down(p.z);
    for (int k = -1; k <= 1; ++k)
        for (int j = -1; j <= 1; ++j)
            for (int i = -1; i <= 1; ++i) {
                const quint32 h = hash(x + i, y + j, z + k, seed);
                const float dx = float(x + i) + 0.1f + 0.8f * part(h, 0) - p.x, dy = float(y + j) + 0.1f + 0.8f * part(h, 1) - p.y, dz = float(z + k) + 0.1f + 0.8f * part(h, 2) - p.z;
                const float d = dx * dx + dy * dy + dz * dz;
                if (d < c.first) {
                    c.second = c.first;
                    c.first = d;
                    c.id = h;
                } else if (d < c.second) {
                    c.second = d;
                }
            }
    c.first = std::sqrt(c.first);
    c.second = std::sqrt(c.second);
    return c;
}

// ------------------------------------------------------------------ patterns

enum Type { Noise, Veins, Spots, Cracks, Flakes, Dents, Wood, FirstFlat, Scratches = FirstFlat, Brushed, Weave, Carbon, Bricks, Planks, Tiles, Stripes, Tread, Knurl, Holes, Hexagons, Checks, Picture, TypeCount };

struct Pattern {
    int type = Noise;
    float size = 0.2f, lo = 0, hi = 1, stretch = 1, warp = 0, turn = 0;
    int seed = 0;
    bool colored = false;
    float color[3] = {0, 0, 0};
    float mix = 1, rough = 0, metal = 0, bump = 0, vary = 0;
    bool glowing = false;
    float glow[3] = {0, 0, 0};
    QImage picture;
    float cosine = 1, sine = 0;
};
struct Value {
    float v = 0;
    float random = 0.5f; // of the brick, tile, flake...
    float color[3] = {0, 0, 0}; // pictures
};

inline float turned(float v) { return v - std::floor(v); }
inline float border(float v, float width) { return step(0, width, std::min(v, 1 - v)); } // 0 at the edges of a cell, 1 inside

Value flat(const Pattern& p, float u, float v)
{
    Value o;
    const float ru = u * p.cosine - v * p.sine;
    v = u * p.sine + v * p.cosine;
    u = ru;
    switch (p.type) {
    case Scratches: {
        // Each cell has a few straight lines that may reach into its neighbors.
        const int x = down(u), y = down(v);
        for (int j = -1; j <= 1; ++j)
            for (int i = -1; i <= 1; ++i)
                for (int n = 0; n < 2; ++n) {
                    const quint32 h = hash(x + i, y + j, n, p.seed), g = mix(h + 91);
                    const float cx = float(x + i) + part(h, 0), cy = float(y + j) + part(h, 1), a = part(h, 2) * 2 * kPi;
                    const float bend = (part(g, 0) - 0.5f) * 0.5f, dx = std::cos(a), dy = std::sin(a);
                    const float along = (u - cx) * dx + (v - cy) * dy, off = (v - cy) * dx - (u - cx) * dy - bend * along * along;
                    const float length = 0.25f + 0.65f * part(g, 1), width = (0.006f + 0.014f * part(g, 2)) * (1 - (along / length) * (along / length));
                    if (std::abs(along) < length && std::abs(off) < width * 2)
                        o.v = std::max(o.v, (1 - step(width * 0.6f, width * 2, std::abs(off))) * (0.4f + 0.6f * part(g, 0)));
                }
        break;
    }
    case Brushed:
        o.v = 0.5f + 0.5f * (noise({u * 1.5f, v * 45, 3.3f}, p.seed) * 0.6f + noise({u * 4, v * 140, 8.1f}, p.seed + 5) * 0.5f);
        break;
    case Weave:
    case Carbon: {
        const int x = down(u), y = down(v);
        const float fu = u - float(x), fv = v - float(y);
        const bool over = p.type == Weave ? (x + y) & 1 : ((x + y) & 3) < 2;
        const float across = over ? fu : fv, along = over ? fv : fu;
        const float round = std::sqrt(std::max(0.f, 1 - (2 * across - 1) * (2 * across - 1)));
        o.v = round * (p.type == Weave ? 0.55f + 0.45f * std::sin(along * kPi) : 0.8f + 0.2f * std::sin(along * kPi));
        o.random = over ? 0.25f + 0.2f * part(hash(x, 0, 0, p.seed), 0) : 0.75f + 0.2f * part(hash(0, y, 1, p.seed), 0);
        break;
    }
    case Bricks:
    case Planks:
    case Tiles: {
        const float long1 = p.type == Bricks ? 2.4f : p.type == Planks ? 9.f : 1.f, joint = p.type == Planks ? 0.035f : 0.09f;
        const int row = down(v);
        const float shift = p.type == Bricks ? (row & 1 ? 0.5f : 0.f) + 0.06f * part(hash(row, 1, 0, p.seed), 0) : p.type == Planks ? part(hash(row, 2, 0, p.seed), 0) : 0.f;
        const float along = u / long1 + shift;
        const int col = down(along);
        const float a = (along - float(col)) * long1, b = v - float(row);
        o.v = std::min(step(0, joint, std::min(a, long1 - a)), step(0, joint, std::min(b, 1 - b)));
        o.random = part(hash(col, row, 3, p.seed), 1);
        break;
    }
    case Stripes:
        o.v = 0.5f + 0.5f * std::sin(v * 2 * kPi);
        break;
    case Tread: { // raised bars that lie across each other
        const int x = down(u), y = down(v);
        const float fu = u - float(x) - 0.5f, fv = v - float(y) - 0.5f, k = 0.70710678f;
        const float a = (x + y) & 1 ? (fu + fv) * k : (fu - fv) * k, b = (x + y) & 1 ? (fu - fv) * k : (fu + fv) * k;
        o.v = 1 - step(0.75f, 1.f, std::sqrt(a * a / (0.46f * 0.46f) + b * b / (0.13f * 0.13f)));
        break;
    }
    case Knurl: {
        const float a = std::abs(2 * turned((u + v) * 0.5f) - 1), b = std::abs(2 * turned((u - v) * 0.5f) - 1);
        o.v = a * b;
        break;
    }
    case Holes: {
        const float fu = turned(u) - 0.5f, fv = turned(v) - 0.5f;
        o.v = 1 - step(0.27f, 0.33f, std::sqrt(fu * fu + fv * fv));
        break;
    }
    case Hexagons: {
        const float s = 1.7320508f;
        const float au = turned(u) - 0.5f, av = (turned(v / s) - 0.5f) * s, bu = turned(u + 0.5f) - 0.5f, bv = (turned(v / s + 0.5f) - 0.5f) * s;
        const bool first = au * au + av * av < bu * bu + bv * bv;
        const float x = std::abs(first ? au : bu), y = std::abs(first ? av : bv);
        const float edge = std::max(x, x * 0.5f + y * (s / 2)); // 0.5 at the border
        o.v = 1 - step(0.42f, 0.48f, edge);
        o.random = part(hash(int(std::lround((u - (first ? au : bu)) * 2)), int(std::lround((v - (first ? av : bv)) * 2)), 4, p.seed), 0);
        break;
    }
    case Checks:
        o.v = (down(u) + down(v)) & 1 ? 1.f : 0.f;
        break;
    case Picture: {
        if (p.picture.isNull())
            break;
        const int w = p.picture.width(), h = p.picture.height();
        const float x = turned(u) * float(w) - 0.5f, y = turned(-v * float(w) / float(h)) * float(h) - 0.5f;
        const int xi = down(x), yi = down(y);
        const float fx = x - float(xi), fy = y - float(yi);
        for (int i = 0; i < 4; ++i) {
            const float k = (i & 1 ? fx : 1 - fx) * (i & 2 ? fy : 1 - fy);
            const QRgb c = reinterpret_cast<const QRgb*>(p.picture.constScanLine((yi + (i >> 1) + h) % h))[(xi + (i & 1) + w) % w];
            o.color[0] += float(qRed(c)) * k / 255;
            o.color[1] += float(qGreen(c)) * k / 255;
            o.color[2] += float(qBlue(c)) * k / 255;
        }
        o.v = o.color[0] * 0.299f + o.color[1] * 0.587f + o.color[2] * 0.114f;
        break;
    }
    }
    return o;
}

Value solid(const Pattern& p, P3 q)
{
    Value o;
    switch (p.type) {
    case Noise:
        o.v = 0.5f + 0.5f * cloud(q, p.seed, 5);
        break;
    case Veins: {
        const float n = std::abs(cloud(q, p.seed, 4));
        o.v = 1 - std::min(1.f, n * 2.2f);
        break;
    }
    case Spots: {
        const Cells c = cells(q, p.seed);
        const float r = 0.15f + 0.4f * part(mix(c.id + 5), 0);
        o.v = 1 - step(r * 0.75f, r, c.first);
        o.random = part(mix(c.id + 9), 1);
        break;
    }
    case Cracks: {
        const Cells c = cells(q, p.seed);
        o.v = 1 - std::min(1.f, (c.second - c.first) * 3.2f);
        o.random = part(mix(c.id + 9), 1);
        break;
    }
    case Flakes: {
        const Cells c = cells(q, p.seed);
        o.v = o.random = part(mix(c.id + 3), 0);
        break;
    }
    case Dents: {
        const Cells c = cells(q, p.seed);
        o.v = std::min(1.f, c.first * c.first * 1.6f);
        break;
    }
    case Wood: { // rings around a trunk that grows a little crooked, and its fine grain along it
        const float wob = noise({q.x * 0.35f, q.y * 0.35f, q.z * 0.06f}, p.seed) * 1.3f;
        const float r = std::sqrt((q.x + wob) * (q.x + wob) + (q.y - 3.1f + wob * 0.6f) * (q.y - 3.1f + wob * 0.6f)) + 0.16f * noise(q * 0.9f, p.seed + 3);
        const float ring = turned(r * 1.5f);
        const float late = ring < 0.82f ? ring / 0.82f : (1 - ring) / 0.18f;
        const float grain = 0.5f + 0.5f * noise({q.x * 22, q.y * 22, q.z * 0.9f}, p.seed + 9);
        o.v = std::clamp(late * late * 0.8f + grain * 0.35f, 0.f, 1.f);
        break;
    }
    }
    return o;
}

struct Coat {
    float color[3], glow[3], rough = 0.6f, metal = 0, bump = 0, size = 1;
    bool glowing = false;
    QVector<Pattern> patterns;
};

const char* const kTypes[TypeCount] = {"noise", "veins", "spots", "cracks", "flakes", "dents", "wood", "scratches", "brushed", "weave", "carbon",
                                       "bricks", "planks", "tiles", "stripes", "tread", "knurl", "holes", "hexagons", "checks", "picture"};

void put(const QJsonValue& v, float* c)
{
    const QColor q(v.toString());
    c[0] = float(q.redF());
    c[1] = float(q.greenF());
    c[2] = float(q.blueF());
}

QImage decoded(const QString& data)
{
    static std::mutex lock;
    static QHash<size_t, QImage> kept;
    const size_t key = qHash(data) ^ size_t(data.size());
    const std::lock_guard<std::mutex> guard(lock);
    const auto it = kept.constFind(key);
    if (it != kept.constEnd())
        return *it;
    const QImage img = QImage::fromData(QByteArray::fromBase64(data.toLatin1())).convertToFormat(QImage::Format_RGB32);
    if (kept.size() > 12)
        kept.clear();
    kept.insert(key, img);
    return img;
}

Coat read(const QJsonObject& o, int seed)
{
    Coat c;
    put(o.value("color").toString("#808080"), c.color);
    c.glowing = o.contains("glow");
    put(o.value("glow").toString("#000000"), c.glow);
    c.rough = float(o.value("rough").toDouble(0.6));
    c.metal = float(o.value("metal").toDouble(0));
    c.bump = float(o.value("bump").toDouble(0));
    c.size = std::clamp(float(o.value("size").toDouble(1)), 0.01f, 100.f);
    const float relief = float(o.value("relief").toDouble(1)); // all dents and bumps together
    int n = 0;
    for (const QJsonValue& v : o.value("patterns").toArray()) {
        const QJsonObject j = v.toObject();
        Pattern p;
        const QString type = j.value("type").toString();
        p.type = -1;
        for (int i = 0; i < TypeCount; ++i)
            if (type == QLatin1String(kTypes[i]))
                p.type = i;
        ++n;
        if (p.type < 0)
            continue;
        p.size = std::max(1e-4f, float(j.value("size").toDouble(0.2)));
        p.lo = float(j.value("lo").toDouble(0));
        p.hi = float(j.value("hi").toDouble(1));
        p.stretch = std::max(1e-3f, float(j.value("stretch").toDouble(1)));
        p.warp = float(j.value("warp").toDouble(0));
        p.turn = float(j.value("turn").toDouble(0)) * kPi / 180;
        p.cosine = std::cos(p.turn);
        p.sine = std::sin(p.turn);
        p.seed = j.value("seed").toInt(n * 101) + seed * 7919;
        p.colored = j.contains("color") || (p.type == Picture && !j.contains("plain"));
        put(j.value("color"), p.color);
        p.mix = float(j.value("mix").toDouble(1));
        p.rough = float(j.value("rough").toDouble(0));
        p.metal = float(j.value("metal").toDouble(0));
        p.bump = float(j.value("bump").toDouble(0)) * relief;
        p.vary = float(j.value("vary").toDouble(0));
        p.glowing = j.contains("glow");
        put(j.value("glow"), p.glow);
        c.glowing |= p.glowing;
        if (p.type == Picture)
            p.picture = decoded(j.value("data").toString());
        c.patterns << p;
    }
    return c;
}

struct Spot {
    float color[3], glow[3], rough, metal, bump;
};

Spot look(const Coat& c, const P3& place, const QVector3D& n)
{
    Spot s;
    for (int k = 0; k < 3; ++k) {
        s.color[k] = c.color[k];
        s.glow[k] = c.glow[k];
    }
    s.rough = c.rough;
    s.metal = c.metal;
    s.bump = 0;
    // How much each of the three directions a flat pattern is laid from counts here
    float side[3] = {-1, 0, 0};
    for (const Pattern& p : c.patterns) {
        P3 q = place * (1 / (c.size * p.size));
        if (p.warp > 0) {
            const P3 w = q * 0.7f;
            q = q + P3{noise(w, p.seed + 41), noise(w, p.seed + 42), noise(w, p.seed + 43)} * p.warp;
        }
        Value v;
        if (p.type < FirstFlat) {
            if (p.stretch != 1)
                q.y /= p.stretch;
            v = solid(p, q);
        } else {
            if (side[0] < 0) {
                const float a[3] = {std::abs(n.x()), std::abs(n.y()), std::abs(n.z())};
                float sum = 0;
                for (int k = 0; k < 3; ++k) {
                    const float a2 = a[k] * a[k], a4 = a2 * a2;
                    side[k] = a4 * a4;
                    sum += side[k];
                }
                for (float& k : side)
                    k = sum > 0 ? k / sum : 1 / 3.f;
                float rest = 0;
                for (float& k : side) {
                    k = k < 0.06f ? 0 : k;
                    rest += k;
                }
                for (float& k : side)
                    k /= rest;
            }
            v.random = 0;
            for (int k = 0; k < 3; ++k) {
                if (side[k] <= 0)
                    continue;
                const float u0 = k == 0 ? (n.x() < 0 ? q.z : -q.z) : q.x * (k == 2 && n.z() < 0 ? -1.f : 1.f), v0 = k == 1 ? -q.z : q.y;
                const Value one = flat(p, u0 / p.stretch, v0);
                v.v += one.v * side[k];
                v.random += one.random * side[k];
                for (int i = 0; i < 3; ++i)
                    v.color[i] += one.color[i] * side[k];
            }
        }
        const float t = step(p.lo, p.hi, v.v);
        if (p.colored) {
            const float m = t * p.mix;
            const float* to = p.type == Picture ? v.color : p.color;
            const float full = p.type == Picture ? p.mix : m;
            for (int k = 0; k < 3; ++k)
                s.color[k] += (to[k] - s.color[k]) * full;
        }
        if (p.vary != 0)
            for (float& k : s.color)
                k = std::clamp(k * (1 + (v.random - 0.5f) * 2 * p.vary * (p.type >= Bricks ? t : 1.f)), 0.f, 1.f);
        s.rough += p.rough * t;
        s.metal += p.metal * t;
        s.bump += p.bump * t;
        if (p.glowing)
            for (int k = 0; k < 3; ++k)
                s.glow[k] += (p.glow[k] - s.glow[k]) * t * p.mix;
    }
    return s;
}

// ------------------------------------------------------------------ wear

float sampled(const QImage& img, float u, float v)
{
    const int w = img.width(), h = img.height();
    const float x = u * float(w) - 0.5f, y = v * float(h) - 0.5f;
    const int xi = down(x), yi = down(y);
    const float fx = x - float(xi), fy = y - float(yi);
    const int x0 = std::clamp(xi, 0, w - 1), x1 = std::clamp(xi + 1, 0, w - 1), y0 = std::clamp(yi, 0, h - 1), y1 = std::clamp(yi + 1, 0, h - 1);
    const uchar *a = img.constScanLine(y0), *b = img.constScanLine(y1);
    return ((float(a[x0]) * (1 - fx) + float(a[x1]) * fx) * (1 - fy) + (float(b[x0]) * (1 - fx) + float(b[x1]) * fx) * fy) / 255;
}

struct Wear {
    QString kind;
    float amount = 0.5f, soft = 0.3f, size = 1, breakup = 0.5f, reach = 0.5f, strength = 1;
    bool invert = false;
    int seed = 0;
};
Wear readWear(const QJsonObject& o, int seed)
{
    Wear w;
    w.kind = o.value("kind").toString();
    w.amount = float(o.value("amount").toDouble(0.5));
    w.soft = float(o.value("soft").toDouble(0.3));
    w.size = std::clamp(float(o.value("size").toDouble(1)), 0.05f, 20.f);
    w.breakup = float(o.value("breakup").toDouble(0.5));
    w.reach = float(o.value("reach").toDouble(0.5));
    w.strength = float(o.value("strength").toDouble(1));
    w.invert = o.value("invert").toBool();
    w.seed = o.value("seed").toInt() + seed * 131;
    return w;
}

} // namespace

const QVector<Kind>& patternKinds()
{
    static const QVector<Kind> list = {{"noise", "Clouds"}, {"veins", "Veins"}, {"spots", "Spots"}, {"cracks", "Cracks"}, {"flakes", "Flakes"}, {"dents", "Hammered Dents"}, {"wood", "Wood Grain"},
        {"scratches", "Scratches"}, {"brushed", "Brushed Lines"}, {"weave", "Weave"}, {"carbon", "Carbon Weave"}, {"bricks", "Bricks"}, {"planks", "Planks"}, {"tiles", "Tiles"}, {"stripes", "Stripes"},
        {"tread", "Tread Plate"}, {"knurl", "Grip"}, {"holes", "Holes"}, {"hexagons", "Hexagons"}, {"checks", "Checkerboard"}, {"picture", "Picture"}};
    return list;
}

const QVector<Kind>& wearKinds()
{
    static const QVector<Kind> list = {{"edges", "Worn Edges"}, {"hollows", "Dirt in Hollows"}, {"dust", "Dust on Top"}, {"drips", "Drips"}, {"bottom", "Mud from Below"}, {"spots", "Patches"},
        {"scratches", "Scratches"}, {"under", "Undersides"}};
    return list;
}

bool wearNeedsShape(const QString& kind) { return kind == "edges" || kind == "hollows" || kind == "dust" || kind == "scratches" || kind == "drips"; }

QJsonObject newWear(const QString& kind)
{
    QJsonObject o{{"kind", kind}, {"amount", 0.5}, {"soft", 0.25}, {"size", 1.0}, {"breakup", 0.5}};
    if (kind == "dust")
        o["soft"] = 0.6;
    if (kind == "bottom")
        o["amount"] = 0.35;
    if (kind == "drips")
        o["reach"] = 0.5;
    return o;
}

QJsonObject newWearCoat(const QString& kind)
{
    QString name = kind;
    for (const Kind& k : wearKinds())
        if (k.id == kind)
            name = k.name;
    QJsonObject c{{"name", name}, {"wear", newWear(kind)}};
    auto clouds = [](const char* color, double size, double mix) { return QJsonObject{{"type", "noise"}, {"size", size}, {"lo", 0.3}, {"hi", 0.75}, {"color", color}, {"mix", mix}}; };
    if (kind == "edges" || kind == "scratches") {
        c["color"] = "#a9abae";
        c["rough"] = 0.38;
        c["metal"] = 1.0;
        c["bump"] = -0.12;
        c["patterns"] = QJsonArray{clouds("#7d8084", 0.1, 0.6)};
    } else if (kind == "dust") {
        c["color"] = "#b5a78f";
        c["rough"] = 0.95;
        c["patterns"] = QJsonArray{clouds("#9b8d76", 0.12, 0.6)};
        c["affect"] = QJsonObject{{"bump", 0.5}, {"color", 0.85}};
    } else if (kind == "drips") {
        c["color"] = "#6b3312";
        c["rough"] = 0.85;
        c["patterns"] = QJsonArray{clouds("#8f4a1b", 0.08, 0.7)};
        c["affect"] = QJsonObject{{"bump", 0.3}, {"color", 0.9}, {"metal", 0.9}};
    } else if (kind == "bottom") {
        c["color"] = "#5b4630";
        c["rough"] = 0.92;
        c["bump"] = 0.06;
        c["patterns"] = QJsonArray{clouds("#3f2f1f", 0.1, 0.7), QJsonObject{{"type", "noise"}, {"size", 0.05}, {"bump", 0.16}}};
    } else if (kind == "under") {
        c["color"] = "#3a3632";
        c["rough"] = 0.9;
        c["affect"] = QJsonObject{{"bump", 0.0}, {"metal", 0.0}, {"color", 0.7}};
    } else {
        c["color"] = "#2e261d";
        c["rough"] = 0.92;
        c["patterns"] = QJsonArray{clouds("#4a3d2d", 0.1, 0.7)};
        c["affect"] = QJsonObject{{"bump", 0.35}, {"color", 0.9}, {"metal", 0.9}};
    }
    return c;
}

static const char* mapKey(int map)
{
    static const char* keys[Model3d::MapCount] = {"color", "rough", "metal", "bump", "glow", "normal"};
    return keys[map];
}

double strength(const QJsonObject& coat, int map) { return std::clamp(coat.value("affect").toObject().value(mapKey(map)).toDouble(1), 0.0, 1.0); }

bool affects(const QJsonObject& coat, int map) { return map < Model3d::Normal && strength(coat, map) > 0; }

bool glows(const QJsonObject& material)
{
    for (const QJsonValue& v : material.value("coats").toArray()) {
        if (v.toObject().contains("glow"))
            return true;
        for (const QJsonValue& p : v.toObject().value("patterns").toArray())
            if (p.toObject().contains("glow"))
                return true;
    }
    return false;
}

bool needsShape(const QJsonObject& material)
{
    for (const QJsonValue& v : material.value("coats").toArray())
        if (wearNeedsShape(v.toObject().value("wear").toObject().value("kind").toString()))
            return true;
    return false;
}

Result render(const ModelPtr& model, int material, const QSize& size, const QJsonObject& o, int seed, Want want, const std::function<bool(int)>& progress)
{
    Result out;
    const Coat coat = read(o, seed);
    const Model3d& m = *model;
    const int w = size.width(), h = size.height();
    auto to8 = [](float v) { return int(std::lround(std::clamp(v, 0.f, 1.f) * 255)); };
    const float bumpBase = 0.5f + coat.bump * 0.5f;
    out.plain[Model3d::Color] = QColor(to8(coat.color[0]), to8(coat.color[1]), to8(coat.color[2]));
    out.plain[Model3d::Glow] = QColor(to8(coat.glow[0]), to8(coat.glow[1]), to8(coat.glow[2]));
    for (const auto& [map, v] : {std::pair(Model3d::Roughness, coat.rough), std::pair(Model3d::Metal, coat.metal), std::pair(Model3d::Bump, bumpBase)})
        out.plain[map] = QColor(to8(v), to8(v), to8(v));
    std::array<uchar*, Model3d::MapCount> bits{};
    qsizetype stride = 0;
    if (want.maps) {
        bool varies[Model3d::MapCount] = {};
        for (const Pattern& p : coat.patterns) {
            varies[Model3d::Color] |= p.colored || p.vary != 0;
            varies[Model3d::Roughness] |= p.rough != 0;
            varies[Model3d::Metal] |= p.metal != 0;
            varies[Model3d::Bump] |= p.bump != 0;
            varies[Model3d::Glow] |= p.glowing;
        }
        for (int i = 0; i < Model3d::Normal; ++i)
            if (varies[i] && affects(o, i)) {
                out.maps[size_t(i)] = QImage(size, QImage::Format_ARGB32_Premultiplied);
                out.maps[size_t(i)].fill(out.plain[size_t(i)]);
                bits[size_t(i)] = out.maps[size_t(i)].bits();
                stride = out.maps[size_t(i)].bytesPerLine();
            }
    }
    const bool any = std::any_of(bits.begin(), bits.end(), [](const uchar* b) { return b != nullptr; });
    const QJsonObject wearJson = o.value("wear").toObject();
    const Wear wear = readWear(wearJson, seed);
    const bool masked = want.mask && !wear.kind.isEmpty();
    ModelGeometry::Maps shape;
    QImage drips;
    if (masked && wearNeedsShape(wear.kind)) {
        shape = ModelGeometry::of(model)->maps(material, size, [&](int v) { return !progress || progress(v * 6 / 10); });
        if (shape.shade.isNull())
            return {};
        if (wear.kind == "drips")
            drips = SurfaceLines::drips(model, material, size, shape, wear.amount, wear.reach, wear.size, wear.seed);
    }
    if (masked && wear.kind == "line")
        drips = SurfaceLines::mask(model, material, size, wearJson);
    uchar* mask = nullptr;
    qsizetype maskStride = 0;
    if (masked) {
        out.mask = QImage(size, QImage::Format_Grayscale8);
        out.mask.fill(0);
        mask = out.mask.bits();
        maskStride = out.mask.bytesPerLine();
    }
    if (!any && !masked)
        return out;

    const float k = 1 / m.radius();
    const QVector3D middle = m.center();
    const float low = m.low.y(), high = std::max(m.high.y() - low, 1e-9f);
    const int kind = wear.kind == "edges" ? 0 : wear.kind == "hollows" ? 1 : wear.kind == "dust" ? 2 : wear.kind == "drips" ? 3 : wear.kind == "bottom" ? 4 : wear.kind == "spots" ? 5 : wear.kind == "scratches" ? 6 : wear.kind == "line" ? 8 : 7;
    Pattern lines;
    lines.type = Scratches;
    lines.seed = wear.seed + 5;
    std::atomic<int> next{0};
    constexpr int kRows = 16;
    std::atomic<bool> stop{false};
    parallelBands(0, h - 1, w * 200, [&](int, int) {
        for (int band = next++; band * kRows < h && !stop; band = next++) {
            const int top = band * kRows, bottom = std::min(h, top + kRows) - 1;
            for (int t = 0; t < m.triangles.size(); ++t) {
                const Model3d::Triangle& tri = m.triangles[t];
                if (tri.material != material)
                    continue;
                const QVector3D p[3] = {(m.points[tri.v[0]] - middle) * k, (m.points[tri.v[1]] - middle) * k, (m.points[tri.v[2]] - middle) * k};
                const QVector3D* n = &m.normals[qsizetype(t) * 3];
                TextureSpots::walk(m, t, size, top, bottom, [&](int x, int y, float b, float c) {
                    const float a = 1 - b - c;
                    const QVector3D q = p[0] * a + p[1] * b + p[2] * c;
                    const QVector3D normal = n[0] * a + n[1] * b + n[2] * c;
                    const P3 place{q.x() + 5.3f, q.y() + 5.3f, q.z() + 5.3f}; // (away from zero, where patterns would be symmetric)
                    if (any) {
                        const Spot s = look(coat, place, normal);
                        auto set = [&](int map, float r, float g, float bl) {
                            if (bits[size_t(map)])
                                reinterpret_cast<QRgb*>(bits[size_t(map)] + y * stride)[x] = qRgb(to8(r), to8(g), to8(bl));
                        };
                        set(Model3d::Color, s.color[0], s.color[1], s.color[2]);
                        set(Model3d::Roughness, s.rough, s.rough, s.rough);
                        set(Model3d::Metal, s.metal, s.metal, s.metal);
                        const float up = bumpBase + s.bump * 0.5f;
                        set(Model3d::Bump, up, up, up);
                        set(Model3d::Glow, s.glow[0], s.glow[1], s.glow[2]);
                    }
                    if (!mask)
                        return;
                    const float u = (float(x) + 0.5f) / float(w), v = (float(y) + 0.5f) / float(h), size1 = 1 / wear.size;
                    const float rough = cloud(place * (7 * size1), wear.seed + 11, 4), fine = cloud(place * (34 * size1), wear.seed + 23, 3); // -1..1
                    const float broken = (rough * 0.65f + fine * 0.35f) * wear.breakup;
                    const float soft = 0.02f + wear.soft * 0.6f;
                    const float ny = normal.y() / std::max(1e-6f, normal.length());
                    float g = 0;
                    // `level` runs from 0 to 1; how much of it shows depends on the amount.
                    auto cut = [&](float level) { return step(1 - wear.amount * 1.12f, 1 - wear.amount * 1.12f + soft, level + broken * 0.55f); };
                    switch (kind) {
                    case 0: {
                        const float e = std::max(std::min(1.f, sampled(shape.fine, u, v) * 1.25f), sampled(shape.coarse, u, v) * (0.6f + wear.amount * 0.6f));
                        g = e <= 0.004f ? 0 : cut(e) * step(0.0f, 0.12f, e);
                        break;
                    }
                    case 1: {
                        const float d = std::max(sampled(shape.hollow, u, v), std::min(1.f, (1 - sampled(shape.shade, u, v)) * 1.7f));
                        g = cut(d) * step(0.02f, 0.2f, d);
                        break;
                    }
                    case 2: {
                        const float up = step(0.05f, 0.95f, ny) * (0.55f + 0.45f * sampled(shape.shade, u, v));
                        g = cut(up) * step(0.02f, 0.25f, up);
                        break;
                    }
                    case 3:
                        g = std::clamp(float(drips.constScanLine(y)[x]) / 255 * (1 + broken * 0.8f), 0.f, 1.f);
                        break;
                    case 4: {
                        const float level = 1 - (q.y() / k + middle.y() - low) / high;
                        g = step(1 - wear.amount - soft * 0.5f, 1 - wear.amount + soft * 0.5f, level + broken * 0.35f);
                        break;
                    }
                    case 5:
                        g = step(1 - wear.amount, 1 - wear.amount + soft, 0.5f + 0.5f * (cloud(place * (3.2f * size1), wear.seed, 5) * 0.8f + fine * wear.breakup * 0.4f));
                        break;
                    case 6: {
                        const P3 s = place * (4.5f * size1);
                        const float ax = std::abs(normal.x()), ay = std::abs(normal.y()), az = std::abs(normal.z());
                        const Value l = ax > ay && ax > az ? flat(lines, s.z, s.y) : ay > az ? flat(lines, s.x, s.z) : flat(lines, s.x, s.y);
                        const float e = std::max(sampled(shape.fine, u, v), sampled(shape.coarse, u, v));
                        g = l.v * step(1 - wear.amount - 0.25f, 1 - wear.amount + 0.35f, 0.5f + 0.5f * rough + e * 0.4f);
                        break;
                    }
                    case 8:
                        g = float(drips.constScanLine(y)[x]) / 255;
                        break;
                    default:
                        g = cut(step(-0.1f, 0.9f, -ny));
                    }
                    if (wear.invert)
                        g = 1 - g;
                    mask[y * maskStride + x] = uchar(to8(g * wear.strength));
                });
            }
            if (progress && !progress(std::min(99, 60 + 40 * (top + kRows) / h)))
                stop = true;
        }
    });
    if (stop)
        return {};

    TextureSpots seams;
    seams.set(model, material, size);
    for (const TextureSpots::Seam& s : seams.seams()) {
        for (uchar* b : bits)
            if (b)
                reinterpret_cast<QRgb*>(b + (s.to / w) * stride)[s.to % w] = reinterpret_cast<const QRgb*>(b + (s.from / w) * stride)[s.from % w];
        if (mask)
            mask[(s.to / w) * maskStride + s.to % w] = mask[(s.from / w) * maskStride + s.from % w];
    }
    return out;
}

// ------------------------------------------------------------------ pictures for the library

ModelPtr previewModel()
{
    static const ModelPtr made = [] {
        auto m = std::make_shared<Model3d>();
        m->name = "Ball";
        m->materials.append(Model3d::Material());
        m->parts << "Ball";
        // The outline, turned around the middle: a ball with a groove, on a foot.
        QVector<QVector2D> line;
        auto arc = [&](double from, double to, double r, int steps) {
            for (int i = 0; i <= steps; ++i) {
                const double a = qDegreesToRadians(from + (to - from) * i / steps);
                line << QVector2D(float(std::sin(a) * r), float(std::cos(a) * r));
            }
        };
        arc(0, 104, 1, 34);
        arc(104, 112, 0.9, 4);
        arc(112, 142, 1, 10);
        line << QVector2D(0.6f, -0.86f) << QVector2D(0.72f, -0.92f) << QVector2D(0.72f, -1.04f) << QVector2D(0, -1.04f);
        QVector<float> along(line.size(), 0);
        for (int i = 1; i < line.size(); ++i)
            along[i] = along[i - 1] + (line[i] - line[i - 1]).length();
        const int around = 64;
        for (int i = 0; i < line.size(); ++i)
            for (int k = 0; k <= around; ++k) {
                const double a = 2 * 3.14159265358979 * k / around;
                m->points << QVector3D(float(std::sin(a)) * line[i].x(), line[i].y(), float(std::cos(a)) * line[i].x());
            }
        auto normal = [&](int i, int k, bool before) {
            // Sharp where the outline has a corner
            const int a = before ? i - 1 : i, b = a + 1;
            QVector2D d = line[b] - line[a];
            const int other = before ? i + 1 : i - 1;
            if (other >= 0 && other < line.size()) {
                const QVector2D e = before ? line[other] - line[i] : line[i] - line[other];
                if (QVector2D::dotProduct(e.normalized(), d.normalized()) > 0.9f)
                    d = d.normalized() + e.normalized();
            }
            const double t = 2 * 3.14159265358979 * k / around;
            return QVector3D(float(std::sin(t)) * -d.y(), d.x(), float(std::cos(t)) * -d.y()).normalized();
        };
        const float all = along.last();
        for (int i = 0; i + 1 < line.size(); ++i)
            for (int k = 0; k < around; ++k) {
                const int row = around + 1, a = i * row + k, b = a + 1, c = a + row, d = c + 1;
                auto uv = [&](int q) { return QVector2D(0.01f + 0.98f * float(q % row) / around, 0.01f + 0.98f * along[q / row] / all); };
                auto add = [&](int p, int q, int r) {
                    Model3d::Triangle t;
                    t.v[0] = p;
                    t.v[1] = q;
                    t.v[2] = r;
                    m->triangles << t;
                    for (int v : {p, q, r}) {
                        m->normals << normal(v / row, v % row, v / row == i + 1);
                        m->uvs << uv(v);
                    }
                };
                if (line[i].x() > 0)
                    add(a, c, b);
                if (line[i + 1].x() > 0)
                    add(b, c, d);
            }
        m->finish();
        return ModelPtr(m);
    }();
    return made;
}

QImage thumbnail(const QJsonObject& material, int pixels)
{
    const ModelPtr model = previewModel();
    const QSize size(512, 384);
    // The coats, one over the other
    std::array<QImage, Model3d::MapCount> maps;
    const QJsonArray coats = material.value("coats").toArray();
    const bool glowing = glows(material);
    for (int i = 0; i < coats.size(); ++i) {
        const QJsonObject c = coats[i].toObject();
        const Result r = render(model, 0, size, c, 1, Want());
        for (int map = 0; map < Model3d::Normal; ++map) {
            if (map == Model3d::Glow && !glowing)
                continue;
            QImage& to = maps[size_t(map)];
            if (to.isNull()) {
                to = QImage(size, QImage::Format_ARGB32_Premultiplied);
                to.fill(map == Model3d::Color ? QColor(170, 170, 170) : map == Model3d::Roughness ? QColor(150, 150, 150) : map == Model3d::Bump ? QColor(128, 128, 128) : QColor(Qt::black));
            }
            const double k = strength(c, map);
            if (k <= 0)
                continue;
            const QImage& from = r.maps[size_t(map)];
            const QRgb plain = r.plain[size_t(map)].rgb();
            for (int y = 0; y < size.height(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(to.scanLine(y));
                const QRgb* s = from.isNull() ? nullptr : reinterpret_cast<const QRgb*>(from.constScanLine(y));
                const uchar* a = r.mask.isNull() ? nullptr : r.mask.constScanLine(y);
                for (int x = 0; x < size.width(); ++x) {
                    const QRgb p = s ? s[x] : plain;
                    const int t = int((a ? a[x] : 255) * k + 0.5);
                    o[x] = qRgb((qRed(o[x]) * (255 - t) + qRed(p) * t) / 255, (qGreen(o[x]) * (255 - t) + qGreen(p) * t) / 255, (qBlue(o[x]) * (255 - t) + qBlue(p) * t) / 255);
                }
            }
        }
    }
    ModelRender render;
    render.setModel(model);
    ModelCamera camera;
    camera.frame(*model);
    camera.yaw = 20;
    camera.pitch = 16;
    camera.distance *= 0.86;
    const QSize big(pixels * 2, pixels * 2);
    render.trace(ModelProjection(camera, big));
    QImage picture(big, QImage::Format_RGB32);
    QVector<ModelRender::Surface> surfaces(1);
    for (int map = 0; map < Model3d::Normal; ++map)
        if (!maps[size_t(map)].isNull()) {
            surfaces[0].maps[size_t(map)] = std::make_shared<MipImage>();
            surfaces[0].maps[size_t(map)]->set(maps[size_t(map)]);
        }
    render.shade(picture, surfaces, ModelRender::Look(), picture.rect());
    picture = picture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < big.height(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(picture.scanLine(y));
        for (int x = 0; x < big.width(); ++x)
            if (render.at(x, y).triangle < 0)
                o[x] = 0;
    }
    return picture.scaled(pixels, pixels, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

} // namespace SurfaceMaterial
