#include "TextureSet.h"

#include "Render3d.h"

#include <QColor>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <functional>

namespace TextureSet {
namespace {

struct Plane {
    int w = 0, h = 0;
    std::vector<float> v;
    Plane() = default;
    Plane(int width, int height) : w(width), h(height), v(size_t(width) * height) {}
    float& at(int x, int y) { return v[size_t(y) * w + x]; }
    float at(int x, int y) const { return v[size_t(y) * w + x]; }
};

int place(int i, int n, bool wrap)
{
    if (wrap)
        return ((i % n) + n) % n;
    return std::clamp(i, 0, n - 1);
}

// One running average along the rows of `a`, written turned (so that two of them do both directions).
void averageTurned(const Plane& a, Plane& out, int r, bool wrap)
{
    out = Plane(a.h, a.w);
    const float k = 1.f / float(2 * r + 1);
    for (int y = 0; y < a.h; ++y) {
        const float* s = &a.v[size_t(y) * a.w];
        double sum = 0;
        for (int i = -r; i <= r; ++i)
            sum += s[place(i, a.w, wrap)];
        for (int x = 0; x < a.w; ++x) {
            out.v[size_t(x) * a.h + y] = float(sum) * k;
            sum += s[place(x + r + 1, a.w, wrap)] - s[place(x - r, a.w, wrap)];
        }
    }
}

Plane blurred(const Plane& a, double radius, bool wrap)
{
    const int r = int(std::lround(radius * 0.7));
    if (r < 1)
        return a;
    Plane p = a, t;
    for (int i = 0; i < 3; ++i) {
        averageTurned(p, t, std::min(r, std::max(1, a.w - 1)), wrap);
        averageTurned(t, p, std::min(r, std::max(1, a.h - 1)), wrap);
    }
    return p;
}

Plane light(const QImage& img)
{
    Plane p(img.width(), img.height());
    for (int y = 0; y < p.h; ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < p.w; ++x)
            p.at(x, y) = float(qRed(s[x]) * 0.299 + qGreen(s[x]) * 0.587 + qBlue(s[x]) * 0.114) / 255.f;
    }
    return p;
}

// From..to of the values without the outermost ones.
void range(const Plane& p, float* lo, float* hi)
{
    std::vector<float> s;
    const size_t step = std::max<size_t>(1, p.v.size() / 40000);
    for (size_t i = 0; i < p.v.size(); i += step)
        s.push_back(p.v[i]);
    std::sort(s.begin(), s.end());
    *lo = s[s.size() / 200];
    *hi = s[s.size() - 1 - s.size() / 200];
    if (*hi - *lo < 1e-4f)
        *hi = *lo + 1e-4f;
}

QImage gray(const Plane& p)
{
    QImage img(p.w, p.h, QImage::Format_Grayscale8);
    for (int y = 0; y < p.h; ++y)
        for (int x = 0; x < p.w; ++x)
            img.scanLine(y)[x] = uchar(std::clamp(p.at(x, y), 0.f, 1.f) * 255.f + 0.5f);
    return img;
}

float value(const QJsonObject& s, const char* key) { return float(s.value(QLatin1String(key)).toDouble(defaults().value(QLatin1String(key)).toDouble())); }
bool on(const QJsonObject& s, const char* key) { return s.value(QLatin1String(key)).toBool(defaults().value(QLatin1String(key)).toBool()); }

// Crossfades one end of the picture into the other along x, so that the two ends continue each other. The crossfade
// keeps the crispness: only the slow changes of brightness are mixed evenly.
QImage joined(const QImage& img, int overlap)
{
    const int w = img.width() - overlap, h = img.height();
    if (overlap < 2 || w < overlap)
        return img;
    QImage out = img.copy(0, 0, w, h);
    Plane low[3];
    for (int c = 0; c < 3; ++c) {
        Plane p(img.width(), h);
        for (int y = 0; y < h; ++y) {
            const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < img.width(); ++x)
                p.at(x, y) = float((s[x] >> (16 - 8 * c)) & 255);
        }
        low[c] = blurred(p, overlap * 0.35, false);
    }
    for (int y = 0; y < h; ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < overlap; ++x) {
            const float t = Render3d::smooth(0, 1, (float(x) + 0.5f) / float(overlap));
            const float sharp = 1 / std::sqrt(t * t + (1 - t) * (1 - t));
            int v[3];
            for (int c = 0; c < 3; ++c) {
                const float a = low[c].at(x, y), b = low[c].at(w + x, y);
                const float ha = float((s[x] >> (16 - 8 * c)) & 255) - a, hb = float((s[w + x] >> (16 - 8 * c)) & 255) - b;
                v[c] = std::clamp(int(a * t + b * (1 - t) + (ha * t + hb * (1 - t)) * sharp + 0.5f), 0, 255);
            }
            o[x] = qRgb(v[0], v[1], v[2]);
        }
    }
    return out;
}

// Takes away the light and shade that fell on the surface when the photo was taken.
void evenOut(QImage& img, float amount)
{
    if (amount <= 0)
        return;
    img = img.convertToFormat(QImage::Format_RGB32);
    const Plane broad = blurred(light(img), std::min(img.width(), img.height()) * 0.12, false);
    double sum = 0;
    for (float v : broad.v)
        sum += v;
    const float mean = float(sum / double(broad.v.size()));
    for (int y = 0; y < img.height(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            const float k = std::pow(std::clamp((mean + 0.02f) / (broad.at(x, y) + 0.02f), 0.3f, 3.f), amount);
            o[x] = qRgb(std::min(255, int(float(qRed(o[x])) * k + 0.5f)), std::min(255, int(float(qGreen(o[x])) * k + 0.5f)),
                        std::min(255, int(float(qBlue(o[x])) * k + 0.5f)));
        }
    }
}

float sampleGray(const QImage& g, float u, float v)
{
    const float x = u * float(g.width()) - 0.5f, y = v * float(g.height()) - 0.5f;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const float fx = x - float(x0), fy = y - float(y0);
    auto at = [&](int a, int b) { return float(g.constScanLine(place(b, g.height(), true))[place(a, g.width(), true)]); };
    return ((at(x0, y0) * (1 - fx) + at(x0 + 1, y0) * fx) * (1 - fy) + (at(x0, y0 + 1) * (1 - fx) + at(x0 + 1, y0 + 1) * fx) * fy) / 255.f;
}

Render3d::V3 sampleRgb(const QImage& g, float u, float v)
{
    const float x = u * float(g.width()) - 0.5f, y = v * float(g.height()) - 0.5f;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const float fx = x - float(x0), fy = y - float(y0);
    auto at = [&](int a, int b) {
        const QRgb c = reinterpret_cast<const QRgb*>(g.constScanLine(place(b, g.height(), true)))[place(a, g.width(), true)];
        return Render3d::V3{float(qRed(c)), float(qGreen(c)), float(qBlue(c))} * (1 / 255.f);
    };
    return (at(x0, y0) * (1 - fx) + at(x0 + 1, y0) * fx) * (1 - fy) + (at(x0, y0 + 1) * (1 - fx) + at(x0 + 1, y0 + 1) * fx) * fy;
}

} // namespace

QJsonObject defaults()
{
    return {{"size", 0}, {"tile", true}, {"blend", 15}, {"even", 80}, {"detail", 50}, {"shape", 50}, {"contrast", 0}, {"soften", 10}, {"invert", false},
            {"normal", 50}, {"directx", false}, {"rough", 65}, {"roughVary", 35}, {"roughInvert", false}, {"metal", 0}, {"metalColor", "#b0b4b8"},
            {"metalReach", 30}, {"shade", 60}, {"shadeSize", 30}};
}

QImage prepared(const QImage& photo, const QJsonObject& s)
{
    QImage img = photo.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (img.hasAlphaChannel()) { // on its own average color: empty places have no surface
        QImage flat(img.size(), QImage::Format_RGB32);
        const QImage one = img.scaled(1, 1, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32);
        flat.fill(QColor(one.pixel(0, 0) | 0xff000000));
        QPainter p(&flat);
        p.drawImage(0, 0, img);
        p.end();
        img = flat;
    }
    const int size = int(value(s, "size"));
    QSize want = img.size();
    if (size > 0) {
        const int side = std::min(img.width(), img.height());
        img = img.copy((img.width() - side) / 2, (img.height() - side) / 2, side, side);
        want = QSize(size, size);
    }
    evenOut(img, value(s, "even") / 100.f);
    if (on(s, "tile")) {
        const double k = std::clamp(value(s, "blend") / 100.0, 0.02, 0.45);
        img = joined(img, int(img.width() * k));
        const QTransform turn(0, 1, 1, 0, 0, 0);
        img = joined(img.transformed(turn), int(img.height() * k)).transformed(turn);
    }
    if (img.size() != want)
        img = img.scaled(want, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return img.convertToFormat(QImage::Format_RGB32);
}

Maps make(const QImage& photo, const QJsonObject& s)
{
    Maps m;
    if (photo.width() < 4 || photo.height() < 4)
        return m;
    m.wraps = on(s, "tile");
    m.color = prepared(photo, s);
    const int w = m.color.width(), h = m.color.height();
    const float side = float(std::min(w, h));

    const Plane l = light(m.color);

    // Height: what is brighter than its surroundings sticks out, looked at in three sizes.
    const Plane fine = blurred(l, side * 0.004, m.wraps), middle = blurred(l, side * 0.02, m.wraps), coarse = blurred(l, side * 0.09, m.wraps);
    const float detail = value(s, "detail") / 50.f, shape = value(s, "shape") / 50.f;
    Plane hm(w, h);
    for (size_t i = 0; i < hm.v.size(); ++i)
        hm.v[i] = (l.v[i] - fine.v[i]) * 0.6f * detail + (fine.v[i] - middle.v[i]) * detail + (middle.v[i] - coarse.v[i]) * 1.6f * shape;
    if (value(s, "soften") > 0)
        hm = blurred(hm, value(s, "soften") / 100.f * side * 0.02f, m.wraps);
    float lo, hi;
    range(hm, &lo, &hi);
    const float contrast = std::pow(2.f, value(s, "contrast") / 50.f);
    const bool invert = on(s, "invert");
    for (float& v : hm.v) {
        v = ((v - lo) / (hi - lo) - 0.5f) * contrast + 0.5f;
        v = std::clamp(invert ? 1 - v : v, 0.f, 1.f);
    }
    m.height = QImage(w, h, QImage::Format_Grayscale16);
    for (int y = 0; y < h; ++y) {
        quint16* o = reinterpret_cast<quint16*>(m.height.scanLine(y));
        for (int x = 0; x < w; ++x)
            o[x] = quint16(hm.at(x, y) * 65535.f + 0.5f);
    }

    // Normals: which way the surface leans. The strength counts for a picture 1024 pixels wide, so that a larger one looks the same.
    m.normal = QImage(w, h, QImage::Format_RGB32);
    const float strength = value(s, "normal") / 50.f * 5.f * side / 1024.f;
    const float green = on(s, "directx") ? -1.f : 1.f;
    for (int y = 0; y < h; ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(m.normal.scanLine(y));
        const int ya = place(y - 1, h, m.wraps), yb = place(y + 1, h, m.wraps);
        for (int x = 0; x < w; ++x) {
            const int xa = place(x - 1, w, m.wraps), xb = place(x + 1, w, m.wraps);
            const float gx = (hm.at(xb, ya) + 2 * hm.at(xb, y) + hm.at(xb, yb)) - (hm.at(xa, ya) + 2 * hm.at(xa, y) + hm.at(xa, yb));
            const float gy = (hm.at(xa, yb) + 2 * hm.at(x, yb) + hm.at(xb, yb)) - (hm.at(xa, ya) + 2 * hm.at(x, ya) + hm.at(xb, ya));
            const Render3d::V3 n = Render3d::normalize({-gx * strength, gy * strength * green, 1});
            o[x] = qRgb(int(n.x * 127.5f + 128), int(n.y * 127.5f + 128), int(n.z * 127.5f + 127.5f));
        }
    }

    // Shade: places lower than what is around them get less light.
    const float shade = value(s, "shade") / 100.f, reach = 0.004f + value(s, "shadeSize") / 100.f * 0.05f;
    Plane open(w, h);
    std::fill(open.v.begin(), open.v.end(), 1.f);
    for (int i = 0; i < 3 && shade > 0; ++i) {
        const Plane around = blurred(hm, side * reach * float(1 << i) * 0.5f, m.wraps);
        for (size_t k = 0; k < open.v.size(); ++k)
            open.v[k] *= 1 - std::clamp((around.v[k] - hm.v[k]) * 1.5f * shade, 0.f, 0.75f);
    }
    m.shade = gray(open);

    // Roughness: a level for all of it, varied by the surface (worn, raised and light places are smoother).
    const float rough = value(s, "rough") / 100.f, vary = value(s, "roughVary") / 100.f * (on(s, "roughInvert") ? -1.f : 1.f);
    Plane r(w, h);
    for (size_t i = 0; i < r.v.size(); ++i)
        r.v[i] = std::clamp(rough + vary * ((0.5f - hm.v[i]) * 0.7f - (l.v[i] - coarse.v[i]) * 1.2f), 0.03f, 1.f);

    // Metal: all, nothing, or what has one color.
    Plane metal(w, h);
    const int kind = int(value(s, "metal"));
    if (kind == 1)
        std::fill(metal.v.begin(), metal.v.end(), 1.f);
    if (kind == 2) {
        const QColor c(s.value("metalColor").toString(defaults().value("metalColor").toString()));
        const float most = 0.03f + value(s, "metalReach") / 100.f * 0.7f;
        for (int y = 0; y < h; ++y) {
            const QRgb* o = reinterpret_cast<const QRgb*>(m.color.constScanLine(y));
            for (int x = 0; x < w; ++x) {
                const float dr = float(qRed(o[x]) - c.red()), dg = float(qGreen(o[x]) - c.green()), db = float(qBlue(o[x]) - c.blue());
                // A different hue counts more than a different brightness.
                const float mean = (dr + dg + db) / 3;
                const float hue = std::sqrt((dr - mean) * (dr - mean) + (dg - mean) * (dg - mean) + (db - mean) * (db - mean));
                metal.at(x, y) = 1 - Render3d::smooth(most * 0.75f, most * 1.25f, (std::abs(mean) * 0.7f + hue * 1.6f) / 255.f);
            }
        }
        metal = blurred(metal, side * 0.0015, m.wraps);
        for (size_t i = 0; i < r.v.size(); ++i)
            r.v[i] = std::max(0.03f, r.v[i] - metal.v[i] * 0.25f);
    }
    m.rough = gray(r);
    m.metal = gray(metal);
    return m;
}

// ------------------------------------------------------------------ looking at it

QImage lit(const Maps& m, int shape, double lightAt, double repeat, QSize size)
{
    using namespace Render3d;
    QImage out(size, QImage::Format_RGB32);
    if (m.isNull())
        return out;
    const float aspect = float(size.width()) / float(size.height());
    Camera cam;
    cam.from = shape == 1 ? V3{1.9f, 1.5f, 3.4f} : shape == 2 ? V3{0, 1.15f, 2.6f} : V3{0, 0.35f, 3.6f};
    cam.at = shape == 2 ? V3{0, -0.15f, 0} : V3{0, 0, 0};
    cam.view = shape == 2 ? 0.5f : 0.36f;
    const V3 sun = normalize({float(lightAt) * 1.6f, 1.1f, 1.2f}), back = normalize({-float(lightAt) * 1.2f - 0.3f, 0.5f, -0.9f});
    const float rep = float(repeat);
    // A studio around it: bright above, a soft window on the side of the light, dark below.
    auto studio = [&](const V3& d, float rough) {
        const float up = smooth(-0.6f - rough, 0.7f + rough, d.y);
        const float window = smooth(0.80f - 0.75f * rough, 0.96f + 0.04f * rough, dot(d, normalize({float(lightAt) * 1.8f, 0.7f, 0.9f})));
        const float rim = smooth(0.7f - 0.6f * rough, 1.f, dot(d, back));
        return V3{0.12f, 0.13f, 0.15f} + V3{0.36f, 0.40f, 0.46f} * up + V3{1.5f, 1.42f, 1.3f} * (window * (1 - 0.75f * rough)) + V3{0.5f, 0.6f, 0.75f} * (rim * (1 - 0.7f * rough));
    };
    const int over = 2;
    for (int py = 0; py < size.height(); ++py) {
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(py));
        for (int px = 0; px < size.width(); ++px) {
            V3 total;
            for (int sub = 0; sub < over * over; ++sub) {
                const float x = ((float(px) + (float(sub % over) + 0.5f) / over) / float(size.width()) * 2 - 1);
                const float y = 1 - (float(py) + (float(sub / over) + 0.5f) / over) / float(size.height()) * 2;
                V3 from, dir;
                cam.ray(x, y, aspect, &from, &dir);
                const float dim = 1 - 0.35f * (x * x + y * y) * 0.5f;
                V3 color = V3{0.055f, 0.058f, 0.064f} * dim;
                // Where the ray meets the shape: place, normal, the two directions of the texture, and the texture's place.
                V3 p, n, tx, ty;
                float u = 0, v = 0;
                bool hit = false;
                float fade = 1;
                if (shape == 0) {
                    const float b = dot(from, dir), c = dot(from, from) - 1, q = b * b - c;
                    if (q > 0) {
                        p = from + dir * (-b - std::sqrt(q));
                        n = p;
                        const float a = std::atan2(p.x, p.z);
                        tx = {std::cos(a), 0, -std::sin(a)};
                        ty = cross(n, tx);
                        u = (a / 6.2831853f + 0.5f) * 2 * rep;
                        v = std::acos(std::clamp(p.y, -1.f, 1.f)) / 3.1415927f * rep;
                        hit = true;
                    }
                } else if (shape == 1) {
                    const float half = 0.82f;
                    float near = -1e9f, far = 1e9f;
                    int axis = 0;
                    const float f[3] = {from.x, from.y, from.z}, d[3] = {dir.x, dir.y, dir.z};
                    for (int i = 0; i < 3; ++i) {
                        const float inv = 1 / (std::abs(d[i]) < 1e-6f ? 1e-6f : d[i]);
                        const float a = (-half - f[i]) * inv, b = (half - f[i]) * inv;
                        if (std::min(a, b) > near) {
                            near = std::min(a, b);
                            axis = i;
                        }
                        far = std::min(far, std::max(a, b));
                    }
                    if (near < far) {
                        p = from + dir * near;
                        const float q[3] = {p.x, p.y, p.z};
                        const float side = q[axis] > 0 ? 1.f : -1.f;
                        n = axis == 0 ? V3{side, 0, 0} : axis == 1 ? V3{0, side, 0} : V3{0, 0, side};
                        tx = axis == 0 ? V3{0, 0, -side} : V3{axis == 2 ? side : 1.f, 0, 0};
                        ty = axis == 1 ? V3{0, 0, -side} : V3{0, 1, 0};
                        u = (dot(p, tx) / half * 0.5f + 0.5f) * rep;
                        v = (0.5f - dot(p, ty) / half * 0.5f) * rep;
                        hit = true;
                    }
                } else if (dir.y < -1e-3f) {
                    const float t = -(from.y + 0.5f) / dir.y;
                    p = from + dir * t;
                    n = {0, 1, 0};
                    tx = {1, 0, 0};
                    ty = {0, 0, -1};
                    u = (p.x * 0.5f + 0.5f) * rep;
                    v = (p.z * 0.5f + 0.5f) * rep;
                    fade = 1 - smooth(4.f, 11.f, t);
                    hit = fade > 0;
                }
                if (hit) {
                    const V3 c = sampleRgb(m.color, u, v), nm = sampleRgb(m.normal, u, v) * 2 - V3{1, 1, 1};
                    const V3 base{c.x * c.x, c.y * c.y, c.z * c.z};
                    const float rough = sampleGray(m.rough, u, v), metal = sampleGray(m.metal, u, v), open = sampleGray(m.shade, u, v);
                    const V3 bent = normalize(tx * nm.x + ty * nm.y + n * std::max(0.05f, nm.z));
                    const V3 eye = -dir, mirror = bent * (2 * dot(bent, eye)) - eye;
                    const V3 half = normalize(sun + eye);
                    const float nl = std::max(0.f, dot(bent, sun)) * smooth(-0.1f, 0.15f, dot(n, sun)), nh = std::max(0.f, dot(bent, half)), nv = std::max(0.02f, dot(bent, eye));
                    const float a = std::max(0.02f, rough * rough), d = nh * nh * (a * a - 1) + 1;
                    const float glint = std::min(12.f, a * a / (3.1416f * d * d) / (4 * std::max(0.15f, nl + nv)) * 2);
                    const V3 f0 = mix({0.04f, 0.04f, 0.04f}, base, metal);
                    const float edge = std::pow(1 - nv, 5.f) * (1 - rough * 0.8f);
                    const V3 f = mix(f0, {1, 1, 1}, edge);
                    const V3 around = studio(bent, 1) * open, seen = studio(mirror, rough) * open;
                    const V3 diffuse = base * (1 - metal) * (V3{2.3f, 2.2f, 2.05f} * nl + around * 0.9f);
                    const V3 shine = f * (V3{2.6f, 2.5f, 2.3f} * (glint * nl) + seen);
                    color = mix(color, diffuse + shine, fade);
                } else if (shape != 2) {
                    // A soft shadow under it.
                    if (dir.y < -1e-3f) {
                        const V3 g = from + dir * (-(from.y + 1.0f) / dir.y);
                        color = color * (1 - 0.6f * (1 - smooth(0.3f, 1.5f, std::hypot(g.x, g.z))));
                    }
                }
                total += color;
            }
            total = total * (1.f / (over * over));
            auto tone = [](float v) { return std::clamp(int(std::pow(1 - std::exp(-v * 1.25f), 1 / 2.2f) * 255 + 0.5f), 0, 255); };
            o[px] = qRgb(tone(total.x), tone(total.y), tone(total.z));
        }
    }
    return out;
}

QImage overview(const Maps& m, QSize size)
{
    QImage out(size, QImage::Format_RGB32);
    out.fill(QColor(24, 25, 28));
    if (m.isNull())
        return out;
    const std::pair<QString, QImage> all[] = {{"Color", m.color}, {"Height", m.height.convertToFormat(QImage::Format_Grayscale8)}, {"Normal", m.normal},
                                              {"Roughness", m.rough}, {"Metal", m.metal}, {"Ambient Occlusion", m.shade}};
    QPainter p(&out);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const int gap = std::max(6, size.width() / 90), text = std::max(16, size.height() / 28);
    QFont f = p.font();
    f.setPixelSize(int(text * 0.72));
    p.setFont(f);
    const double cw = (size.width() - gap * 4) / 3.0, ch = (size.height() - gap * 3) / 2.0 - text;
    for (int i = 0; i < 6; ++i) {
        const QRectF cell(gap + (i % 3) * (cw + gap), gap + (i / 3) * (ch + text + gap / 2.0), cw, ch);
        const QSizeF s = QSizeF(all[i].second.size()).scaled(cell.size(), Qt::KeepAspectRatio);
        const QRectF r(cell.center().x() - s.width() / 2, cell.center().y() - s.height() / 2, s.width(), s.height());
        p.drawImage(r, all[i].second.scaled(s.toSize(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
        p.setPen(QColor(205, 207, 212));
        p.drawText(QRectF(cell.left(), r.bottom(), cell.width(), text), Qt::AlignCenter, all[i].first);
    }
    return out;
}

// ------------------------------------------------------------------ files

const std::vector<Program>& programs()
{
    static const std::vector<Program> list = {
        {"files", "Separate files", "Color, normal, roughness, metal, ambient occlusion and height, one file each. Blender takes them as they are.", false},
        {"unity", "Unity", "Color, normal, metal with smoothness in its transparency, ambient occlusion and height, plus a mask map for HDRP.", false},
        {"unreal", "Unreal Engine", "Color, a DirectX normal map, height, and one ORM file: ambient occlusion, roughness and metal in red, green and blue.", true},
        {"godot", "Godot", "Color, normal, height, and one ORM file: ambient occlusion, roughness and metal in red, green and blue.", false}};
    return list;
}

std::vector<File> files(const Maps& m, const QString& program)
{
    const int w = m.color.width(), h = m.color.height();
    // One file from up to four gray pictures.
    auto packed = [&](const std::function<QRgb(int, int, int)>& rgba, bool alpha) { // roughness, metal, shade
        QImage out(w, h, alpha ? QImage::Format_ARGB32 : QImage::Format_RGB32);
        for (int y = 0; y < h; ++y) {
            QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
            for (int x = 0; x < w; ++x)
                o[x] = rgba(m.rough.constScanLine(y)[x], m.metal.constScanLine(y)[x], m.shade.constScanLine(y)[x]);
        }
        return out;
    };
    const QImage orm = program == "unreal" || program == "godot" ? packed([](int r, int me, int s) { return qRgb(s, r, me); }, false) : QImage();
    if (program == "unity")
        return {{"_Albedo", m.color}, {"_Normal", m.normal}, {"_MetallicSmoothness", packed([](int r, int me, int) { return qRgba(me, me, me, 255 - r); }, true)},
                {"_Occlusion", m.shade}, {"_Height", m.height}, {"_MaskMap", packed([](int r, int me, int s) { return qRgba(me, s, 0, 255 - r); }, true)}};
    if (program == "unreal")
        return {{"_BaseColor", m.color}, {"_Normal", m.normal}, {"_ORM", orm}, {"_Height", m.height}};
    if (program == "godot")
        return {{"_albedo", m.color}, {"_normal", m.normal}, {"_orm", orm}, {"_height", m.height}};
    return {{"_Color", m.color}, {"_Normal", m.normal}, {"_Roughness", m.rough}, {"_Metallic", m.metal}, {"_AO", m.shade}, {"_Height", m.height}};
}

} // namespace TextureSet
