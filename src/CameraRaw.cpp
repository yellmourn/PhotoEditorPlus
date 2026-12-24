#include "CameraRaw.h"

#include "DepthTools.h"

#include "CameraRawPrep.h"
#include "LensProfiles.h"
#include "RawMath.h"
#include "gpu/GpuCompute.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QMutex>
#include <QPainter>
#include <QtConcurrent>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <vector>

namespace CameraRaw {

namespace {

constexpr double kPi = 3.14159265358979323846;

double num(const QJsonObject& p, const QString& k, double def = 0)
{
    const QJsonValue v = p.value(k);
    return v.isDouble() ? v.toDouble() : def;
}

// Runs fn(y) for every row on all cores.
template <class F> void rows(int h, F fn)
{
    std::vector<int> ys(size_t(std::max(0, h)));
    std::iota(ys.begin(), ys.end(), 0);
    QtConcurrent::blockingMap(ys, [&fn](int y) { fn(y); });
}

// Linear-ish working buffer: un-premultiplied r, g, b plus alpha.
struct Buf {
    int w = 0, h = 0;
    std::vector<float> r, g, b, a;
    void resize(int W, int H)
    {
        w = W;
        h = H;
        const size_t n = size_t(W) * H;
        r.assign(n, 0);
        g.assign(n, 0);
        b.assign(n, 0);
        a.assign(n, 1);
    }
};

Buf load(const QImage& src)
{
    Buf f;
    f.resize(src.width(), src.height());
    const bool deep = src.depth() == 64;
    const QImage img = deep ? src.convertToFormat(QImage::Format_RGBA64_Premultiplied)
                            : src.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    rows(f.h, [&](int y) {
        const size_t o = size_t(y) * f.w;
        if (deep) {
            const QRgba64* s = reinterpret_cast<const QRgba64*>(img.constScanLine(y));
            for (int x = 0; x < f.w; ++x) {
                const float a = s[x].alpha() / 65535.f;
                const float k = a > 0 ? 1.f / (65535.f * a) : 0.f;
                f.r[o + x] = s[x].red() * k;
                f.g[o + x] = s[x].green() * k;
                f.b[o + x] = s[x].blue() * k;
                f.a[o + x] = a;
            }
        } else {
            const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < f.w; ++x) {
                const float a = qAlpha(s[x]) / 255.f;
                const float k = a > 0 ? 1.f / (255.f * a) : 0.f;
                f.r[o + x] = qRed(s[x]) * k;
                f.g[o + x] = qGreen(s[x]) * k;
                f.b[o + x] = qBlue(s[x]) * k;
                f.a[o + x] = a;
            }
        }
    });
    return f;
}

QImage store(const Buf& f, const QImage& like)
{
    const bool deep = like.depth() == 64;
    QImage out(f.w, f.h, deep ? QImage::Format_RGBA64_Premultiplied : QImage::Format_ARGB32_Premultiplied);
    rows(f.h, [&](int y) {
        const size_t o = size_t(y) * f.w;
        if (deep) {
            QRgba64* d = reinterpret_cast<QRgba64*>(out.scanLine(y));
            for (int x = 0; x < f.w; ++x) {
                const float a = std::clamp(f.a[o + x], 0.f, 1.f);
                auto c = [&](float v) { return quint16(std::lround(std::clamp(v, 0.f, 1.f) * a * 65535.f)); };
                d[x] = qRgba64(c(f.r[o + x]), c(f.g[o + x]), c(f.b[o + x]), quint16(std::lround(a * 65535.f)));
            }
        } else {
            QRgb* d = reinterpret_cast<QRgb*>(out.scanLine(y));
            for (int x = 0; x < f.w; ++x) {
                const float a = std::clamp(f.a[o + x], 0.f, 1.f);
                auto c = [&](float v) { return int(std::lround(std::clamp(v, 0.f, 1.f) * a * 255.f)); };
                d[x] = qRgba(c(f.r[o + x]), c(f.g[o + x]), c(f.b[o + x]), int(std::lround(a * 255.f)));
            }
        }
    });
    if (like.format() != out.format() && deep)
        return out.convertToFormat(like.format());
    return out;
}

// Gaussian-like blur of one plane: three box passes each way.
void blurPlane(std::vector<float>& v, int w, int h, double sigma)
{
    if (sigma < 0.3 || w < 2 || h < 2)
        return;
    const int r = std::max(1, int(std::lround(std::sqrt(12.0 * sigma * sigma / 3 + 1) / 2)));
    std::vector<float> tmp(v.size());
    for (int pass = 0; pass < 3; ++pass) {
        rows(h, [&](int y) {
            const float* s = v.data() + size_t(y) * w;
            float* d = tmp.data() + size_t(y) * w;
            double acc = 0;
            for (int i = -r; i <= r; ++i)
                acc += s[std::clamp(i, 0, w - 1)];
            for (int x = 0; x < w; ++x) {
                d[x] = float(acc / (2 * r + 1));
                acc += s[std::min(x + r + 1, w - 1)] - s[std::max(x - r, 0)];
            }
        });
        std::vector<int> cols(static_cast<size_t>(w), 0);
        std::iota(cols.begin(), cols.end(), 0);
        QtConcurrent::blockingMap(cols, [&](int x) {
            double acc = 0;
            for (int i = -r; i <= r; ++i)
                acc += tmp[size_t(std::clamp(i, 0, h - 1)) * w + x];
            for (int y = 0; y < h; ++y) {
                v[size_t(y) * w + x] = float(acc / (2 * r + 1));
                acc += tmp[size_t(std::min(y + r + 1, h - 1)) * w + x] - tmp[size_t(std::max(y - r, 0)) * w + x];
            }
        });
    }
}

void rgbToHsv(float r, float g, float b, float& h, float& s, float& v)
{
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
    v = mx;
    s = mx > 1e-6f ? d / mx : 0.f;
    if (d < 1e-6f)
        h = 0;
    else if (mx == r)
        h = 60.f * std::fmod((g - b) / d + 6.f, 6.f);
    else if (mx == g)
        h = 60.f * ((b - r) / d + 2.f);
    else
        h = 60.f * ((r - g) / d + 4.f);
}

void hsvToRgb(float h, float s, float v, float& r, float& g, float& b)
{
    h = std::fmod(h + 360.f, 360.f);
    const float c = v * s, x = c * (1 - std::fabs(std::fmod(h / 60.f, 2.f) - 1)), m = v - c;
    float rr = 0, gg = 0, bb = 0;
    if (h < 60) rr = c, gg = x;
    else if (h < 120) rr = x, gg = c;
    else if (h < 180) gg = c, bb = x;
    else if (h < 240) gg = x, bb = c;
    else if (h < 300) rr = x, bb = c;
    else rr = c, bb = x;
    r = rr + m;
    g = gg + m;
    b = bb + m;
}

constexpr float kBandHue[8] = {0, 30, 60, 120, 180, 240, 270, 300};

// Weights of the 8 colour bands for a hue (two neighbours share it).
void bandWeights(float hue, float* w)
{
    std::fill(w, w + 8, 0.f);
    for (int i = 0; i < 8; ++i) {
        const float a = kBandHue[i], b = i == 7 ? 360.f : kBandHue[i + 1];
        if (hue >= a && hue < b) {
            const float t = (hue - a) / (b - a);
            w[i] = 1 - t;
            w[(i + 1) % 8] = t;
            return;
        }
    }
    w[0] = 1;
}

// Colour (unit-ish offsets around grey) for a colour-grading hue.
void hueTint(double hueDeg, float& r, float& g, float& b)
{
    hsvToRgb(float(hueDeg), 1.f, 1.f, r, g, b);
    const float L = RawMath::lum(r, g, b);
    r -= L;
    g -= L;
    b -= L;
}


// ---- Masks (local adjustments). Geometry is stored in fractions of the document size, so the same
// settings work on previews and on the full picture.
struct MaskComp {
    enum Type { Linear, Radial, Brush, Luminance, Color, Raster } type = Linear;
    enum Op { Add, Subtract, Intersect } op = Add;
    bool invert = false;
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;            // linear: full effect at 0, none at 1 (document px)
    double cx = 0, cy = 0, rx = 1, ry = 1, angle = 0, feather = 0.5; // radial (document px)
    float lo = 0, hi = 1, smooth = 0.1f;                // luminance
    std::vector<std::array<float, 3>> samples;          // colour range (a, b, L)
    float tol = 0.2f;
    std::vector<float> plane;                           // brush and raster (subject, sky), at the buffer size
};

struct LocalAdj {
    float temp = 0, tint = 0, exposure = 0, texture = 0, clarity = 0, dehaze = 0, saturation = 0, sharpness = 0;
    float colorR = 0, colorG = 0, colorB = 0, colorSat = 0;
    RawMath::Tone tone;
    bool needsLocal() const { return texture != 0 || clarity != 0 || dehaze != 0; }
};

struct LocalMask {
    std::vector<MaskComp> comps;
    LocalAdj adj;
    float amount = 1;
};

std::array<float, 3> colorKey(float r, float g, float b)
{
    return {r - g, 0.5f * (r + g) - b, RawMath::lum(r, g, b)};
}

float smooth01(float t)
{
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

// Paints one brush component's strokes into a plane of the buffer's size.
void rasterBrush(MaskComp& c, const QJsonArray& strokes, int W, int H, double scale, QPoint offset, QSize doc)
{
    c.plane.assign(size_t(W) * H, 0.f);
    for (const QJsonValue& sv : strokes) {
        const QJsonObject st = sv.toObject();
        const QJsonArray pts = st.value("pts").toArray();
        const double size = std::max(0.5, st.value("size").toDouble(0.05) * doc.width() * scale);
        const double rad = size / 2, inner = rad * (1 - std::clamp(st.value("feather").toDouble(50) / 100.0, 0.0, 1.0));
        const float flow = float(std::clamp(st.value("flow").toDouble(100) / 100.0, 0.01, 1.0));
        const bool erase = st.value("erase").toBool();
        std::vector<QPointF> path;
        for (int i = 0; i + 1 < pts.size(); i += 2)
            path.push_back(QPointF((pts[i].toDouble() * doc.width() - offset.x()) * scale,
                                   (pts[i + 1].toDouble() * doc.height() - offset.y()) * scale));
        std::vector<QPointF> dabs;
        const double step = std::max(0.5, size * 0.12);
        for (size_t i = 0; i < path.size(); ++i) {
            if (i == 0) {
                dabs.push_back(path[0]);
                continue;
            }
            const QPointF a = path[i - 1], b = path[i];
            const double len = std::hypot(b.x() - a.x(), b.y() - a.y());
            const int n = std::max(1, int(len / step));
            for (int k = 1; k <= n; ++k)
                dabs.push_back(a + (b - a) * (double(k) / n));
        }
        for (const QPointF& d : dabs) {
            const int x0 = std::max(0, int(d.x() - rad - 1)), x1 = std::min(W - 1, int(d.x() + rad + 1));
            const int y0 = std::max(0, int(d.y() - rad - 1)), y1 = std::min(H - 1, int(d.y() + rad + 1));
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    const double dist = std::hypot(x + 0.5 - d.x(), y + 0.5 - d.y());
                    if (dist >= rad)
                        continue;
                    const float f = dist <= inner ? 1.f : smooth01(float((rad - dist) / std::max(1e-6, rad - inner)));
                    const float a = f * flow;
                    float& v = c.plane[size_t(y) * W + x];
                    v = erase ? v * (1 - a) : v + a * (1 - v);
                }
        }
    }
}

// The stored picture of a subject / sky mask (kept decoded while sliders move).
QImage rasterPicture(const QString& png)
{
    static QMutex mutex;
    static std::vector<std::pair<QByteArray, QImage>> kept;
    const QByteArray raw = png.toLatin1();
    const QByteArray key = QCryptographicHash::hash(raw, QCryptographicHash::Md5);
    QMutexLocker lock(&mutex);
    for (const auto& k : kept)
        if (k.first == key)
            return k.second;
    const QImage img = QImage::fromData(QByteArray::fromBase64(raw)).convertToFormat(QImage::Format_Grayscale8);
    if (kept.size() >= 8)
        kept.erase(kept.begin());
    kept.emplace_back(key, img);
    return img;
}

// Spreads a mask picture that covers the whole document over the buffer.
void rasterMask(MaskComp& c, const QImage& m, int W, int H, double scale, QPoint offset, QSize doc)
{
    c.plane.assign(size_t(W) * H, 0.f);
    if (m.isNull())
        return;
    const int mw = m.width(), mh = m.height();
    rows(H, [&](int y) {
        const double my = std::clamp(((y + 0.5) / scale + offset.y()) / doc.height() * mh - 0.5, 0.0, mh - 1.0);
        const int y0 = int(my), y1 = std::min(y0 + 1, mh - 1);
        const float ty = float(my - y0);
        const uchar *a = m.constScanLine(y0), *b = m.constScanLine(y1);
        float* o = c.plane.data() + size_t(y) * W;
        for (int x = 0; x < W; ++x) {
            const double mx = std::clamp(((x + 0.5) / scale + offset.x()) / doc.width() * mw - 0.5, 0.0, mw - 1.0);
            const int x0 = int(mx), x1 = std::min(x0 + 1, mw - 1);
            const float tx = float(mx - x0);
            o[x] = ((a[x0] * (1 - tx) + a[x1] * tx) * (1 - ty) + (b[x0] * (1 - tx) + b[x1] * tx) * ty) / 255.f;
        }
    });
}

std::vector<LocalMask> parseMasks(const QJsonObject& p, int W, int H, double scale, QPoint offset, QSize doc)
{
    std::vector<LocalMask> out;
    const double dw = doc.width(), dh = doc.height();
    for (const QJsonValue& mv : p.value("masks").toArray()) {
        const QJsonObject m = mv.toObject();
        if (m.value("hidden").toBool())
            continue;
        LocalMask lm;
        lm.amount = float(m.value("amount").toDouble(100) / 100.0);
        const QJsonObject a = m.value("adj").toObject();
        auto v = [&a](const char* k) { return float(a.value(k).toDouble() / 100.0); };
        lm.adj.temp = v("temp");
        lm.adj.tint = v("tint");
        lm.adj.exposure = float(a.value("exposure").toDouble());
        lm.adj.tone.contrast = v("contrast");
        lm.adj.tone.highlights = v("highlights");
        lm.adj.tone.shadows = v("shadows");
        lm.adj.tone.whites = v("whites");
        lm.adj.tone.blacks = v("blacks");
        lm.adj.texture = v("texture");
        lm.adj.clarity = v("clarity");
        lm.adj.dehaze = v("dehaze");
        lm.adj.saturation = v("saturation");
        lm.adj.sharpness = v("sharpness");
        lm.adj.colorSat = v("colorSat");
        hueTint(a.value("colorHue").toDouble(), lm.adj.colorR, lm.adj.colorG, lm.adj.colorB);
        for (const QJsonValue& cv : m.value("components").toArray()) {
            const QJsonObject c = cv.toObject();
            MaskComp mc;
            const QString type = c.value("type").toString();
            const QString op = c.value("op").toString();
            mc.op = op == "subtract" ? MaskComp::Subtract : op == "intersect" ? MaskComp::Intersect : MaskComp::Add;
            mc.invert = c.value("invert").toBool();
            if (type == "linear") {
                mc.type = MaskComp::Linear;
                mc.x0 = c.value("x0").toDouble() * dw;
                mc.y0 = c.value("y0").toDouble() * dh;
                mc.x1 = c.value("x1").toDouble() * dw;
                mc.y1 = c.value("y1").toDouble() * dh;
            } else if (type == "radial") {
                mc.type = MaskComp::Radial;
                mc.cx = c.value("cx").toDouble(0.5) * dw;
                mc.cy = c.value("cy").toDouble(0.5) * dh;
                mc.rx = std::max(1.0, c.value("rx").toDouble(0.25) * dw);
                mc.ry = std::max(1.0, c.value("ry").toDouble(0.25) * dh);
                mc.angle = c.value("angle").toDouble() * kPi / 180.0;
                mc.feather = std::clamp(c.value("feather").toDouble(50) / 100.0, 0.0, 1.0);
            } else if (type == "brush") {
                mc.type = MaskComp::Brush;
                rasterBrush(mc, c.value("strokes").toArray(), W, H, scale, offset, doc);
            } else if (type == "depth") {
                // A depth map (near = bright): the distances asked for, 0 = near.
                mc.type = MaskComp::Raster;
                const double soft = c.value("smooth").toDouble(15);
                rasterMask(mc, DepthTools::range(rasterPicture(c.value("png").toString()), c.value("lo").toDouble(), c.value("hi").toDouble(40), soft), W, H, scale, offset, doc);
            } else if (c.contains("png")) {
                mc.type = MaskComp::Raster;
                rasterMask(mc, rasterPicture(c.value("png").toString()), W, H, scale, offset, doc);
            } else if (type == "luminance") {
                mc.type = MaskComp::Luminance;
                mc.lo = float(c.value("lo").toDouble(50) / 100.0);
                mc.hi = float(c.value("hi").toDouble(100) / 100.0);
                mc.smooth = float(std::max(0.005, c.value("smooth").toDouble(10) / 100.0));
            } else if (type == "color") {
                mc.type = MaskComp::Color;
                for (const QJsonValue& sv : c.value("samples").toArray()) {
                    const QJsonArray s3 = sv.toArray();
                    mc.samples.push_back(colorKey(float(s3.at(0).toDouble()), float(s3.at(1).toDouble()), float(s3.at(2).toDouble())));
                }
                mc.tol = float(0.03 + c.value("amount").toDouble(50) / 100.0 * 0.35);
            } else {
                continue;
            }
            lm.comps.push_back(std::move(mc));
        }
        if (!lm.comps.empty())
            out.push_back(std::move(lm));
    }
    return out;
}

// Weight of one component for buffer pixel i at document point (X, Y) with colour (r, g, b).
float compWeight(const MaskComp& c, size_t i, double X, double Y, float r, float g, float b)
{
    float w = 0;
    switch (c.type) {
    case MaskComp::Linear: {
        const double dx = c.x1 - c.x0, dy = c.y1 - c.y0, len2 = dx * dx + dy * dy;
        const double t = len2 > 0 ? ((X - c.x0) * dx + (Y - c.y0) * dy) / len2 : 0;
        w = 1 - smooth01(float(t));
        break;
    }
    case MaskComp::Radial: {
        const double ca = std::cos(c.angle), sa = std::sin(c.angle);
        const double u = (X - c.cx) * ca + (Y - c.cy) * sa, v = -(X - c.cx) * sa + (Y - c.cy) * ca;
        const double d = std::sqrt((u / c.rx) * (u / c.rx) + (v / c.ry) * (v / c.ry));
        const double inner = 1 - c.feather;
        w = d <= inner ? 1.f : d >= 1 ? 0.f : smooth01(float((1 - d) / std::max(1e-6, 1 - inner)));
        break;
    }
    case MaskComp::Brush:
    case MaskComp::Raster:
        w = i < c.plane.size() ? c.plane[i] : 0.f;
        break;
    case MaskComp::Luminance: {
        const float L = std::clamp(RawMath::lum(r, g, b), 0.f, 1.f);
        if (L >= c.lo && L <= c.hi)
            w = 1;
        else
            w = 1 - smooth01((L < c.lo ? c.lo - L : L - c.hi) / c.smooth);
        break;
    }
    case MaskComp::Color: {
        const auto k = colorKey(r, g, b);
        for (const auto& s : c.samples) {
            const float d = std::sqrt((k[0] - s[0]) * (k[0] - s[0]) + (k[1] - s[1]) * (k[1] - s[1]) + 0.15f * (k[2] - s[2]) * (k[2] - s[2]));
            w = std::max(w, 1 - smooth01((d - c.tol * 0.5f) / (c.tol * 0.5f)));
        }
        break;
    }
    }
    return c.invert ? 1 - w : w;
}

float maskWeight(const LocalMask& m, size_t i, double X, double Y, float r, float g, float b)
{
    float w = 0;
    bool first = true;
    for (const MaskComp& c : m.comps) {
        const float cw = compWeight(c, i, X, Y, r, g, b);
        if (first) {
            w = c.op == MaskComp::Subtract ? 0.f : cw;
            first = false;
            continue;
        }
        if (c.op == MaskComp::Add)
            w = std::max(w, cw);
        else if (c.op == MaskComp::Subtract)
            w *= 1 - cw;
        else
            w *= cw;
    }
    return std::clamp(w * m.amount, 0.f, 1.f);
}

// ---- Point Color: p["pointColors"] = [{r, g, b (the picked colour), hue, sat, lum (shifts, -100..100),
// range 0..100}]. Colours near the picked one change, everything else stays.
struct PointColor {
    float h, s, v;
    float dh, ds, dv;
    float hueTol, satTol, valTol;
};

std::vector<PointColor> parsePoints(const QJsonObject& p)
{
    std::vector<PointColor> out;
    for (const QJsonValue& v : p.value("pointColors").toArray()) {
        const QJsonObject o = v.toObject();
        PointColor c;
        rgbToHsv(float(num(o, "r")), float(num(o, "g")), float(num(o, "b")), c.h, c.s, c.v);
        c.dh = float(num(o, "hue") / 100.0 * 60.0);
        c.ds = float(num(o, "sat") / 100.0);
        c.dv = float(num(o, "lum") / 100.0);
        if (c.dh == 0 && c.ds == 0 && c.dv == 0)
            continue;
        const float r = float(num(o, "range", 50) / 100.0);
        c.hueTol = 8 + 60 * r;
        c.satTol = 0.12f + 0.6f * r;
        c.valTol = 0.15f + 0.9f * r;
        out.push_back(c);
    }
    return out;
}

float pointWeight(const PointColor& c, float h, float s, float v)
{
    float d = std::fabs(h - c.h);
    d = std::min(d, 360 - d);
    // The hue of a nearly grey colour says little, so a grey pick goes by the other two.
    const float trust = std::min(1.f, 4 * std::min(s, c.s));
    const float a = d / c.hueTol * trust, b = (s - c.s) / c.satTol, e = (v - c.v) / c.valTol;
    const float q = std::sqrt(a * a + b * b + e * e);
    return 1 - smooth01((q - 0.45f) / 0.55f);
}

// r0, g0, b0: the colour as it came in, which decides how strongly each pick applies (so a pick keeps
// hitting the same places while other sliders move).
void applyPoints(const std::vector<PointColor>& pts, float r0, float g0, float b0, float& r, float& g, float& b)
{
    float h, s, v;
    rgbToHsv(std::max(r0, 0.f), std::max(g0, 0.f), std::max(b0, 0.f), h, s, v);
    float dh = 0, ds = 1, dv = 1;
    bool any = false;
    for (const PointColor& c : pts) {
        const float w = pointWeight(c, h, s, v);
        if (w <= 0)
            continue;
        any = true;
        dh += w * c.dh;
        ds *= 1 + w * c.ds;
        dv *= 1 + w * c.dv * 0.7f;
    }
    if (!any)
        return;
    rgbToHsv(std::max(r, 0.f), std::max(g, 0.f), std::max(b, 0.f), h, s, v);
    h = std::fmod(h + dh + 720.f, 360.f);
    hsvToRgb(h, std::clamp(s * ds, 0.f, 1.f), std::max(0.f, v * dv), r, g, b);
}

// ---- Calibration: what the camera's red, green and blue mean, plus a tint for the shadows.
struct Calibration {
    bool on = false;
    float m[3][3];
    float tint = 0;
};

Calibration parseCalibration(const QJsonObject& p)
{
    Calibration c;
    const char* names[3] = {"Red", "Green", "Blue"};
    double col[3][3];
    bool matrix = false;
    for (int i = 0; i < 3; ++i) {
        const double hue = num(p, QString("cal%1Hue").arg(names[i])) / 100.0, sat = num(p, QString("cal%1Sat").arg(names[i])) / 100.0;
        matrix = matrix || hue != 0 || sat != 0;
        // The primary leans toward the next one round the wheel (red to yellow) or the one before (red to magenta).
        const int next = (i + 1) % 3, prev = (i + 2) % 3;
        double v[3] = {0, 0, 0};
        v[i] = 1;
        v[hue > 0 ? next : prev] += std::fabs(hue) * 0.5;
        const double mean = (v[0] + v[1] + v[2]) / 3;
        for (int k = 0; k < 3; ++k)
            col[i][k] = mean + (v[k] - mean) * (1 + sat * 0.6);
    }
    // Greys stay grey: whatever white lost or gained is shared out over the three.
    for (int k = 0; k < 3; ++k) {
        const double rest = 1 - (col[0][k] + col[1][k] + col[2][k]);
        for (int i = 0; i < 3; ++i)
            c.m[k][i] = float(col[i][k] + rest / 3);
    }
    c.tint = float(num(p, "calShadowTint") / 100.0);
    c.on = matrix || c.tint != 0;
    return c;
}

void calibrate(const Calibration& c, float& r, float& g, float& b)
{
    const float R = c.m[0][0] * r + c.m[0][1] * g + c.m[0][2] * b;
    const float G = c.m[1][0] * r + c.m[1][1] * g + c.m[1][2] * b;
    const float B = c.m[2][0] * r + c.m[2][1] * g + c.m[2][2] * b;
    r = std::max(0.f, R);
    g = std::max(0.f, G);
    b = std::max(0.f, B);
    if (c.tint != 0) {
        const float L = std::clamp(RawMath::lum(r, g, b), 0.f, 1.f), k = (1 - L) * (1 - L) * (1 - L) * c.tint;
        g = std::max(0.f, g - 0.10f * k * std::min(1.f, L * 6));
        r += 0.05f * k * std::min(1.f, L * 6);
        b += 0.05f * k * std::min(1.f, L * 6);
    }
}

void applyLocal(const LocalAdj& a, float& r, float& g, float& b, float baseMinusBroad, float baseMinusFine)
{
    if (a.temp != 0 || a.tint != 0)
        RawMath::whiteBalance(r, g, b, a.temp, a.tint);
    if (a.exposure != 0)
        RawMath::exposure(r, g, b, a.exposure);
    if (a.clarity != 0)
        RawMath::clarity(r, g, b, a.clarity, baseMinusBroad);
    if (a.texture != 0) {
        const float add = a.texture * 1.5f * baseMinusFine;
        r += add; g += add; b += add;
    }
    if (a.dehaze != 0)
        RawMath::dehaze(r, g, b, a.dehaze);
    if (a.tone.active())
        a.tone.apply(r, g, b);
    if (a.saturation != 0)
        RawMath::vibranceSaturation(r, g, b, 0.f, a.saturation);
    if (a.colorSat != 0) {
        const float k = 0.6f * a.colorSat;
        r += a.colorR * k; g += a.colorG * k; b += a.colorB * k;
    }
}


// ---- The same develop on the graphics card (8-bit pictures only). Each step matches the
// processor code above it in develop(); gpucheck compares the two.
struct GpuP {
    qint32 dims[4];
    float params[4];
};

int blurRadius(double sigma) { return std::max(1, int(std::lround(std::sqrt(12.0 * sigma * sigma / 3 + 1) / 2))); }

void gpuBlurPlane(GpuCompute::Job& job, int plane, int tmp, int w, int h, double sigma)
{
    if (sigma < 0.3 || w < 2 || h < 2)
        return;
    const int r = blurRadius(sigma);
    for (int pass = 0; pass < 3; ++pass) {
        GpuP a{{w, h, r, 0}, {}};
        job.run("rawblur", {{plane, 'r'}, {tmp, 'w'}}, &a, sizeof(a), (h + 63) / 64);
        GpuP b{{w, h, r, 1}, {}};
        job.run("rawblur", {{tmp, 'r'}, {plane, 'w'}}, &b, sizeof(b), (w + 63) / 64);
    }
}

void gpuCopyPlane(GpuCompute::Job& job, int from, int to, qint64 n)
{
    // A blur works in place, so planes that are needed both sharp and blurred are copied first.
    GpuP p{{int(n), 1, 0, 0}, {}};
    int gx, gy;
    GpuCompute::Job::groupsFor(n, gx, gy);
    job.run("rawcopy", {{from, 'r'}, {to, 'w'}}, &p, sizeof(p), gx, gy);
}

} // namespace

QImage developOnGpu(const QImage& src, const QJsonObject& p, double scale, QPoint offset, QSize docSize)
{
    if (src.isNull() || src.depth() == 64)
        return {};
    // Lens profiles and masks are done by the processor only.
    if (num(p, "lensProfile") != 0 || num(p, "removeCA") != 0 || !p.value("masks").toArray().isEmpty() || needsPrep(p))
        return {};
    if (parseCalibration(p).on || !parsePoints(p).empty())
        return {};
    const int W = src.width(), H = src.height();
    const qint64 N = qint64(W) * H;
    const double distortion = num(p, "distortion") / 100.0;
    // Graphics memory: picture (16 bytes a pixel, twice for distortion), five planes, in/out.
    const qint64 bytes = N * (16 + (distortion != 0 ? 16 : 0) + 5 * 4 + 4);
    // Many steps per pixel, so the card pays off from a quarter of the usual size.
    if (bytes > (qint64(1) << 30) || !GpuCompute::usable(N * 4))
        return {};
    if (docSize.isEmpty())
        docSize = src.size();
    scale = std::max(0.02, scale);
    QImage img = src.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (img.bytesPerLine() != W * 4)
        img = img.copy();
    using GpuCompute::Job;
    Job job;
    int gx, gy;
    Job::groupsFor(N, gx, gy);
    const int pix = job.buffer(N * 4, img.constBits());
    int f = job.buffer(N * 16);
    const int P0 = job.buffer(N * 4), P1 = job.buffer(N * 4), P2 = job.buffer(N * 4), P3 = job.buffer(N * 4),
              T = job.buffer(N * 4);
    // Placeholders for unused planes: one per slot, since Direct3D 11 drops a step that has
    // the same buffer in two slots.
    const int dummy = job.buffer(16), dummy2 = job.buffer(16), dummy3 = job.buffer(16);
    GpuP base{{W, H, 0, 0}, {}};
    job.run("rawin", {{pix, 'r'}, {f, 'w'}}, &base, sizeof(base), gx, gy);

    // Noise reduction.
    const double nr = num(p, "noise") / 100.0, cnr = num(p, "colorNoise") / 100.0;
    if (nr > 0 || cnr > 0) {
        GpuP sp{{W, H, 1, 0}, {}};
        job.run("rawsplit", {{f, 'r'}, {P0, 'w'}, {P1, 'w'}, {P2, 'w'}}, &sp, sizeof(sp), gx, gy);
        if (nr > 0) {
            gpuCopyPlane(job, P0, P3, N);
            gpuBlurPlane(job, P3, T, W, H, (0.6 + nr * 2.0) * scale);
        }
        if (cnr > 0) {
            gpuBlurPlane(job, P1, T, W, H, (1 + cnr * 6) * scale);
            gpuBlurPlane(job, P2, T, W, H, (1 + cnr * 6) * scale);
        }
        GpuP np{{W, H, nr > 0 ? 1 : 0, 0}, {float(nr), float(cnr), 0, 0}};
        job.run("rawnoise", {{f, 'b'}, {P0, 'r'}, {nr > 0 ? P3 : dummy, 'r'}, {P1, 'r'}, {P2, 'r'}}, &np, sizeof(np), gx, gy);
    }

    // Lens distortion.
    const double rr = std::hypot(W / 2.0, H / 2.0);
    if (distortion != 0) {
        const int o = job.buffer(N * 16);
        GpuP wp{{W, H, 0, 0}, {float(distortion), float(rr), 0, 0}};
        job.run("rawwarp", {{f, 'r'}, {o, 'w'}}, &wp, sizeof(wp), gx, gy);
        f = o;
    }

    // Clarity / Texture / Dehaze planes.
    const double clarity = num(p, "clarity") / 100.0, texture = num(p, "texture") / 100.0, dehaze = num(p, "dehaze") / 100.0;
    const bool local = clarity != 0 || texture != 0 || dehaze != 0;
    if (local) {
        GpuP sp{{W, H, 0, 0}, {}};
        job.run("rawsplit", {{f, 'r'}, {P0, 'w'}, {dummy, 'w'}, {dummy2, 'w'}}, &sp, sizeof(sp), gx, gy);
        gpuCopyPlane(job, P0, P1, N);
        gpuCopyPlane(job, P0, P2, N);
        gpuBlurPlane(job, P1, T, W, H, RawMath::clarityRadius(int(W / scale), int(H / scale)) * scale);
        gpuBlurPlane(job, P2, T, W, H, 2.0 * scale);
    }

    // Colour and tone.
    struct ToneP {
        qint32 dims[4];
        float a[4], b[4], tn[4], c[4], d[4], e[4];
        float hueS[8], satS[8], lumS[8];
        float gS[4], gM[4], gH[4], gL[4];
    } tp{};
    const double temp = num(p, "temp") / 100.0, tint = num(p, "tint") / 100.0, expo = num(p, "exposure");
    const double lensVig = num(p, "lensVignette") / 100.0;
    int fl = 0;
    if (temp != 0 || tint != 0) fl |= 1;
    if (expo != 0) fl |= 2;
    if (lensVig != 0) fl |= 4;
    if (local) fl |= 8;
    const float contrast = float(num(p, "contrast") / 100.0), highlights = float(num(p, "highlights") / 100.0),
                shadows = float(num(p, "shadows") / 100.0), whites = float(num(p, "whites") / 100.0),
                blacks = float(num(p, "blacks") / 100.0);
    if (contrast != 0 || highlights != 0 || shadows != 0 || whites != 0 || blacks != 0) fl |= 16;
    const float cHi = float(num(p, "curveHighlights") / 100.0), cLi = float(num(p, "curveLights") / 100.0);
    const float cDa = float(num(p, "curveDarks") / 100.0), cSh = float(num(p, "curveShadows") / 100.0);
    if (cHi != 0 || cLi != 0 || cDa != 0 || cSh != 0) fl |= 32;
    for (int i = 0; i < 8; ++i) {
        tp.hueS[i] = float(num(p, "hue_" + bands()[i]) / 100.0);
        tp.satS[i] = float(num(p, "sat_" + bands()[i]) / 100.0);
        tp.lumS[i] = float(num(p, "lum_" + bands()[i]) / 100.0);
        if (tp.hueS[i] != 0 || tp.satS[i] != 0 || tp.lumS[i] != 0) fl |= 64;
    }
    const float vib = float(num(p, "vibrance") / 100.0), sat = float(num(p, "saturation") / 100.0);
    if (vib != 0 || sat != 0) fl |= 128;
    auto grade = [&](const char* hk, const char* sk, float* out) {
        hueTint(num(p, hk), out[0], out[1], out[2]);
        out[3] = float(num(p, sk) / 100.0);
    };
    grade("gradeShadowHue", "gradeShadowSat", tp.gS);
    grade("gradeMidHue", "gradeMidSat", tp.gM);
    grade("gradeHighHue", "gradeHighSat", tp.gH);
    tp.gL[0] = float(num(p, "gradeShadowLum") / 100.0);
    tp.gL[1] = float(num(p, "gradeMidLum") / 100.0);
    tp.gL[2] = float(num(p, "gradeHighLum") / 100.0);
    if (tp.gS[3] || tp.gM[3] || tp.gH[3] || tp.gL[0] || tp.gL[1] || tp.gL[2]) fl |= 256;
    tp.dims[0] = W;
    tp.dims[1] = H;
    tp.dims[2] = fl;
    const float a[4] = {float(temp), float(tint), float(expo), float(lensVig)};
    const float b[4] = {float(clarity), float(texture), float(dehaze), float(rr)};
    const float tn[4] = {contrast, highlights, shadows, whites};
    const float c[4] = {blacks, cHi, cLi, cDa};
    const float d[4] = {cSh, float(num(p, "gradeBalance") / 100.0), float(num(p, "gradeBlending", 50) / 100.0), vib};
    std::copy(a, a + 4, tp.a);
    std::copy(b, b + 4, tp.b);
    std::copy(tn, tn + 4, tp.tn);
    std::copy(c, c + 4, tp.c);
    std::copy(d, d + 4, tp.d);
    tp.e[0] = sat;
    job.run("rawtone", {{f, 'b'}, {local ? P0 : dummy, 'r'}, {local ? P1 : dummy2, 'r'}, {local ? P2 : dummy3, 'r'}}, &tp,
            sizeof(tp), gx, gy);

    // Sharpening.
    const double sharpen = num(p, "sharpen") / 100.0;
    if (sharpen > 0) {
        GpuP sp{{W, H, 0, 0}, {}};
        job.run("rawsplit", {{f, 'r'}, {P0, 'w'}, {dummy, 'w'}, {dummy2, 'w'}}, &sp, sizeof(sp), gx, gy);
        gpuCopyPlane(job, P0, P1, N);
        gpuBlurPlane(job, P1, T, W, H, num(p, "sharpenRadius", 1.0) * scale);
        GpuP shp{{W, H, 0, 0},
                 {float(sharpen), float(num(p, "sharpenDetail", 25) / 100.0), float(num(p, "sharpenMasking") / 100.0), 0}};
        job.run("rawsharp", {{f, 'b'}, {P0, 'r'}, {P1, 'r'}}, &shp, sizeof(shp), gx, gy);
    }

    // Vignette and grain.
    const double vig = num(p, "vignette") / 100.0, grain = num(p, "grain") / 100.0;
    if (vig != 0 || grain > 0) {
        struct FxP {
            qint32 dims[4], opt[4];
            float v[4], g[4];
        } fp{};
        fp.dims[0] = W;
        fp.dims[1] = H;
        fp.dims[2] = offset.x();
        fp.dims[3] = offset.y();
        fp.opt[0] = qint32(uint32_t(num(p, "seed", 7)));
        fp.opt[1] = (vig != 0 ? 1 : 0) | (grain > 0 ? 2 : 0);
        fp.v[0] = float(vig);
        fp.v[1] = float(num(p, "vignetteMidpoint", 50) / 100.0);
        fp.v[2] = float(std::hypot(docSize.width() / 2.0, docSize.height() / 2.0));
        fp.v[3] = float(scale);
        fp.g[0] = float(docSize.width() / 2.0 - offset.x());
        fp.g[1] = float(docSize.height() / 2.0 - offset.y());
        fp.g[2] = float(grain);
        fp.g[3] = float(num(p, "grainSize", 25) / 100.0);
        job.run("rawfx", {{f, 'b'}}, &fp, sizeof(fp), gx, gy);
    }

    job.run("rawout", {{f, 'r'}, {pix, 'w'}}, &base, sizeof(base), gx, gy);
    QImage out(W, H, QImage::Format_ARGB32_Premultiplied);
    if (!job.ok() || !job.read(pix, out.bits(), N * 4))
        return {};
    return out;
}


const QStringList& bands()
{
    static const QStringList b{"red", "orange", "yellow", "green", "aqua", "blue", "purple", "magenta"};
    return b;
}

const std::vector<WbPreset>& wbPresets()
{
    static const std::vector<WbPreset> p{{"As Shot", 0, 0},   {"Daylight", 8, 2},    {"Cloudy", 22, 4}, {"Shade", 35, 6},
                                         {"Tungsten", -55, 8}, {"Fluorescent", -30, 25}, {"Flash", 18, 2}};
    return p;
}

bool isIdentity(const QJsonObject& p)
{
    for (auto it = p.begin(); it != p.end(); ++it) {
        if (it.key() == "seed" || it.key() == "wb" || it.key() == "sharpenRadius" || it.key() == "sharpenDetail"
            || it.key() == "vignetteMidpoint" || it.key() == "grainSize" || it.key() == "gradeBlending"
            || (it.key().startsWith("lens") && it.key() != "lensVignette") || it.key().startsWith("crop")
            || it.key() == "tScale" || it.key() == "tFill" || (it.key().startsWith("fringe") && (it.key().endsWith("From") || it.key().endsWith("To"))))
            continue;
        if (it.key() == "masks" && !it.value().toArray().isEmpty())
            return false;
        if (it.value().isDouble() && it.value().toDouble() != 0)
            return false;
    }
    return num(p, "lensProfile") == 0 && !needsPrep(p) && parsePoints(p).empty();
}

QImage develop(const QImage& src, const QJsonObject& p, double scale, QPoint offset, QSize docSize)
{
    if (src.isNull())
        return src;
    if (needsPrep(p))
        return develop(prepare(src, p, scale, offset, docSize), afterPrep(p), scale, offset, docSize);
    {
        const QImage g = developOnGpu(src, p, scale, offset, docSize);
        if (!g.isNull())
            return g;
    }
    if (docSize.isEmpty())
        docSize = src.size();
    Buf f = load(src);
    const int W = f.w, H = f.h;
    const size_t N = size_t(W) * H;
    scale = std::max(0.02, scale);

    // ---- Detail: noise reduction first, so later steps don't boost the noise.
    const double nr = num(p, "noise") / 100.0, cnr = num(p, "colorNoise") / 100.0;
    if (nr > 0 || cnr > 0) {
        std::vector<float> L(N), cb(N), cr(N);
        for (size_t i = 0; i < N; ++i) {
            L[i] = RawMath::lum(f.r[i], f.g[i], f.b[i]);
            cb[i] = f.b[i] - L[i];
            cr[i] = f.r[i] - L[i];
        }
        if (nr > 0) {
            std::vector<float> bl = L;
            blurPlane(bl, W, H, (0.6 + nr * 2.0) * scale);
            for (size_t i = 0; i < N; ++i) {
                // Edge-aware: keep strong edges, smooth flat areas.
                const float d = std::fabs(L[i] - bl[i]);
                const float k = float(nr) * std::clamp(1.f - d * 8.f, 0.f, 1.f);
                L[i] = L[i] * (1 - k) + bl[i] * k;
            }
        }
        if (cnr > 0) {
            blurPlane(cb, W, H, (1 + cnr * 6) * scale);
            blurPlane(cr, W, H, (1 + cnr * 6) * scale);
        }
        for (size_t i = 0; i < N; ++i) {
            const float b = cb[i] + L[i], r = cr[i] + L[i];
            const float g = (L[i] - 0.299f * r - 0.114f * b) / 0.587f;
            f.r[i] = r;
            f.g[i] = g;
            f.b[i] = b;
        }
    }

    // ---- Optics: lens profile corrections (vignetting, then distortion and colour fringes).
    if (num(p, "lensProfile") != 0 || num(p, "removeCA") != 0) {
        const int li = LensProfiles::lensIndex(p.value("lensModel").toString());
        LensProfiles::Correction lc;
        const bool prof = num(p, "lensProfile") != 0;
        if (li >= 0 && lc.init(LensProfiles::lenses()[size_t(li)], num(p, "lensFocal"), num(p, "lensAperture"), num(p, "lensDistance"),
                               num(p, "lensCrop"), docSize.width(), docSize.height(), prof ? num(p, "lensDistortionAmt", 100) / 100.0 : 0.0,
                               prof ? num(p, "lensVignetteAmt", 100) / 100.0 : 0.0, num(p, "removeCA") != 0)) {
            auto docX = [&](int x) { return (x + 0.5) / scale + offset.x(); };
            auto docY = [&](int y) { return (y + 0.5) / scale + offset.y(); };
            if (lc.vignetting()) {
                rows(H, [&](int y) {
                    for (int x = 0; x < W; ++x) {
                        const size_t i = size_t(y) * W + x;
                        const float g = std::pow(lc.vignetteGain(docX(x), docY(y)), 1.f / 2.2f);
                        f.r[i] *= g;
                        f.g[i] *= g;
                        f.b[i] *= g;
                    }
                });
            }
            if (lc.geometry()) {
                Buf o = f;
                const double dw = docSize.width(), dh = docSize.height();
                rows(H, [&](int y) {
                    double src3[6];
                    for (int x = 0; x < W; ++x) {
                        const size_t i = size_t(y) * W + x;
                        lc.source(docX(x), docY(y), src3);
                        if (src3[2] < 0 || src3[3] < 0 || src3[2] > dw || src3[3] > dh) {
                            o.a[i] = 0;
                            continue;
                        }
                        auto sample = [&](const std::vector<float>& v, double X, double Y) {
                            const double bx = std::clamp((X - offset.x()) * scale - 0.5, 0.0, double(W - 1));
                            const double by = std::clamp((Y - offset.y()) * scale - 0.5, 0.0, double(H - 1));
                            const int x0 = int(bx), y0 = int(by), x1 = std::min(x0 + 1, W - 1), y1 = std::min(y0 + 1, H - 1);
                            const float tx = float(bx - x0), ty = float(by - y0);
                            const float a = v[size_t(y0) * W + x0] * (1 - tx) + v[size_t(y0) * W + x1] * tx;
                            const float b = v[size_t(y1) * W + x0] * (1 - tx) + v[size_t(y1) * W + x1] * tx;
                            return a * (1 - ty) + b * ty;
                        };
                        o.r[i] = sample(f.r, src3[0], src3[1]);
                        o.g[i] = sample(f.g, src3[2], src3[3]);
                        o.b[i] = sample(f.b, src3[4], src3[5]);
                        o.a[i] = sample(f.a, src3[2], src3[3]);
                    }
                });
                f = std::move(o);
            }
        }
    }

    // ---- Optics: lens distortion and lens vignetting.
    const double distortion = num(p, "distortion") / 100.0, lensVig = num(p, "lensVignette") / 100.0;
    const double rr = std::hypot(W / 2.0, H / 2.0);
    if (distortion != 0) {
        Buf o = f;
        rows(H, [&](int y) {
            for (int x = 0; x < W; ++x) {
                const double dx = (x - W / 2.0) / rr, dy = (y - H / 2.0) / rr;
                const double r2 = dx * dx + dy * dy;
                // Positive removes barrel distortion (pulls the middle in), negative removes pincushion.
                const double k = 1 + distortion * 0.25 * r2;
                const double sx = W / 2.0 + dx * k * rr, sy = H / 2.0 + dy * k * rr;
                const size_t i = size_t(y) * W + x;
                if (sx < 0 || sy < 0 || sx > W - 1 || sy > H - 1) {
                    o.a[i] = 0;
                    continue;
                }
                const int x0 = int(sx), y0 = int(sy), x1 = std::min(x0 + 1, W - 1), y1 = std::min(y0 + 1, H - 1);
                const float tx = float(sx - x0), ty = float(sy - y0);
                auto bil = [&](const std::vector<float>& v) {
                    const float a = v[size_t(y0) * W + x0] * (1 - tx) + v[size_t(y0) * W + x1] * tx;
                    const float b = v[size_t(y1) * W + x0] * (1 - tx) + v[size_t(y1) * W + x1] * tx;
                    return a * (1 - ty) + b * ty;
                };
                o.r[i] = bil(f.r);
                o.g[i] = bil(f.g);
                o.b[i] = bil(f.b);
                o.a[i] = bil(f.a);
            }
        });
        f = std::move(o);
    }

    // ---- Local contrast (Clarity / Texture / Dehaze) from blurred copies of the brightness.
    const double clarity = num(p, "clarity") / 100.0, texture = num(p, "texture") / 100.0, dehaze = num(p, "dehaze") / 100.0;
    std::vector<float> base, broad, fine;
    const std::vector<LocalMask> masks = parseMasks(p, W, H, scale, offset, docSize);
    bool maskLocal = false, maskSharp = false;
    for (const LocalMask& m : masks) {
        maskLocal = maskLocal || m.adj.needsLocal();
        maskSharp = maskSharp || m.adj.sharpness != 0;
    }
    std::vector<float> sharpLocal;
    if (maskSharp)
        sharpLocal.assign(N, 0.f);
    // Unchanged colours for colour / brightness range masks.
    std::vector<float> rangeR, rangeG, rangeB;
    if (!masks.empty()) {
        rangeR = f.r;
        rangeG = f.g;
        rangeB = f.b;
    }
    const bool globalLocal = clarity != 0 || texture != 0 || dehaze != 0;
    const bool local = globalLocal || maskLocal;
    if (local) {
        base.resize(N);
        for (size_t i = 0; i < N; ++i)
            base[i] = RawMath::lum(f.r[i], f.g[i], f.b[i]);
        broad = base;
        fine = base;
        blurPlane(broad, W, H, RawMath::clarityRadius(int(W / scale), int(H / scale)) * scale);
        blurPlane(fine, W, H, 2.0 * scale);
    }

    // ---- Per-pixel colour and tone.
    double temp = num(p, "temp") / 100.0, tint = num(p, "tint") / 100.0;
    const double expo = num(p, "exposure");
    RawMath::Tone tone;
    tone.contrast = float(num(p, "contrast") / 100.0);
    tone.highlights = float(num(p, "highlights") / 100.0);
    tone.shadows = float(num(p, "shadows") / 100.0);
    tone.whites = float(num(p, "whites") / 100.0);
    tone.blacks = float(num(p, "blacks") / 100.0);
    const float cHi = float(num(p, "curveHighlights") / 100.0), cLi = float(num(p, "curveLights") / 100.0);
    const float cDa = float(num(p, "curveDarks") / 100.0), cSh = float(num(p, "curveShadows") / 100.0);
    const bool curve = cHi != 0 || cLi != 0 || cDa != 0 || cSh != 0;
    float hueS[8], satS[8], lumS[8];
    bool mixer = false;
    for (int i = 0; i < 8; ++i) {
        hueS[i] = float(num(p, "hue_" + bands()[i]) / 100.0);
        satS[i] = float(num(p, "sat_" + bands()[i]) / 100.0);
        lumS[i] = float(num(p, "lum_" + bands()[i]) / 100.0);
        mixer = mixer || hueS[i] != 0 || satS[i] != 0 || lumS[i] != 0;
    }
    struct Grade { float r = 0, g = 0, b = 0, sat = 0; float lumAdj = 0; };
    auto grade = [&](const char* hk, const char* sk, const char* lk) {
        Grade gr;
        gr.sat = float(num(p, sk) / 100.0);
        hueTint(num(p, hk), gr.r, gr.g, gr.b);
        gr.lumAdj = float(num(p, lk) / 100.0);
        return gr;
    };
    const Grade gS = grade("gradeShadowHue", "gradeShadowSat", "gradeShadowLum");
    const Grade gM = grade("gradeMidHue", "gradeMidSat", "gradeMidLum");
    const Grade gH = grade("gradeHighHue", "gradeHighSat", "gradeHighLum");
    const bool grading = gS.sat || gM.sat || gH.sat || gS.lumAdj || gM.lumAdj || gH.lumAdj;
    const float balance = float(num(p, "gradeBalance") / 100.0);
    const float blending = float(num(p, "gradeBlending", 50) / 100.0);
    const float vib = float(num(p, "vibrance") / 100.0), sat = float(num(p, "saturation") / 100.0);

    const std::vector<PointColor> points = parsePoints(p);
    const Calibration cal = parseCalibration(p);

    rows(H, [&](int y) {
        for (int x = 0; x < W; ++x) {
            const size_t i = size_t(y) * W + x;
            float r = f.r[i], g = f.g[i], b = f.b[i];
            if (cal.on)
                calibrate(cal, r, g, b);
            if (temp != 0 || tint != 0)
                RawMath::whiteBalance(r, g, b, float(temp), float(tint));
            if (expo != 0)
                RawMath::exposure(r, g, b, float(expo));
            if (lensVig != 0) {
                const double d = std::hypot(x - W / 2.0, y - H / 2.0) / rr;
                const float k = float(1 + lensVig * 0.9 * d * d);
                r *= k; g *= k; b *= k;
            }
            if (globalLocal) {
                RawMath::clarity(r, g, b, float(clarity), base[i] - broad[i]);
                const float add = float(texture * 1.5) * (base[i] - fine[i]);
                r += add; g += add; b += add;
                RawMath::dehaze(r, g, b, float(dehaze));
            }
            if (tone.active())
                tone.apply(r, g, b);
            if (curve) {
                // Parametric curve: four overlapping regions of the brightness range.
                const float L = std::clamp(RawMath::lum(r, g, b), 0.f, 1.f);
                auto bump = [](float v, float c) { const float d = std::fabs(v - c) / 0.25f; return d < 1 ? 1 - d * d * (3 - 2 * d) : 0.f; };
                const float dl = 0.18f * (cSh * bump(L, 0.125f) + cDa * bump(L, 0.375f) + cLi * bump(L, 0.625f) + cHi * bump(L, 0.875f))
                                 * (L * (1 - L) * 4 * 0.5f + 0.5f);
                r += dl; g += dl; b += dl;
            }
            if (mixer) {
                float h, s, v;
                rgbToHsv(std::max(r, 0.f), std::max(g, 0.f), std::max(b, 0.f), h, s, v);
                if (s > 1e-4f) {
                    float w[8];
                    bandWeights(h, w);
                    float dh = 0, ds = 0, dv = 0;
                    for (int k = 0; k < 8; ++k) {
                        dh += w[k] * hueS[k];
                        ds += w[k] * satS[k];
                        dv += w[k] * lumS[k];
                    }
                    h += dh * 30.f;
                    s = std::clamp(s * (1 + ds), 0.f, 1.f);
                    // Luminance changes fade out for colours close to grey.
                    v = std::max(0.f, v * (1 + dv * 0.6f * std::min(1.f, s * 2)));
                    hsvToRgb(h, s, v, r, g, b);
                }
            }
            if (!points.empty())
                applyPoints(points, f.r[i], f.g[i], f.b[i], r, g, b);
            if (vib != 0 || sat != 0)
                RawMath::vibranceSaturation(r, g, b, vib, sat);
            if (grading) {
                const float L = std::clamp(RawMath::lum(r, g, b), 0.f, 1.f);
                const float pivot = 0.5f + balance * 0.3f;
                const float width = 0.3f + blending * 0.5f;
                const float ws = std::clamp((pivot - L) / width + 0.5f, 0.f, 1.f);
                const float wh = std::clamp((L - pivot) / width + 0.5f, 0.f, 1.f);
                const float wsS = ws * ws, whS = wh * wh, wm = std::max(0.f, 1 - wsS - whS);
                const float k = 0.6f;
                r += k * (gS.r * gS.sat * wsS + gM.r * gM.sat * wm + gH.r * gH.sat * whS);
                g += k * (gS.g * gS.sat * wsS + gM.g * gM.sat * wm + gH.g * gH.sat * whS);
                b += k * (gS.b * gS.sat * wsS + gM.b * gM.sat * wm + gH.b * gH.sat * whS);
                const float dl = 0.25f * (gS.lumAdj * wsS + gM.lumAdj * wm + gH.lumAdj * whS);
                r += dl; g += dl; b += dl;
            }
            if (!masks.empty()) {
                // Local adjustments: each mask blends its own settings in by its weight. Colour and
                // brightness ranges look at the picture as it came in (stable while sliders move).
                const double X = (x + 0.5) / scale + offset.x(), Y = (y + 0.5) / scale + offset.y();
                const float r0 = rangeR[i], g0 = rangeG[i], b0 = rangeB[i];
                for (const LocalMask& m : masks) {
                    const float w = maskWeight(m, i, X, Y, r0, g0, b0);
                    if (w <= 0)
                        continue;
                    float lr = r, lg = g, lb = b;
                    applyLocal(m.adj, lr, lg, lb, local ? base[i] - broad[i] : 0.f, local ? base[i] - fine[i] : 0.f);
                    r += (lr - r) * w;
                    g += (lg - g) * w;
                    b += (lb - b) * w;
                    if (maskSharp)
                        sharpLocal[i] += w * m.adj.sharpness;
                }
            }
            f.r[i] = std::clamp(r, 0.f, 1.f);
            f.g[i] = std::clamp(g, 0.f, 1.f);
            f.b[i] = std::clamp(b, 0.f, 1.f);
        }
    });

    // ---- Detail: sharpening on brightness only, with radius, detail and edge masking.
    const double sharpen = num(p, "sharpen") / 100.0;
    if (sharpen > 0 || maskSharp) {
        std::vector<float> L(N);
        for (size_t i = 0; i < N; ++i)
            L[i] = RawMath::lum(f.r[i], f.g[i], f.b[i]);
        std::vector<float> bl = L;
        blurPlane(bl, W, H, num(p, "sharpenRadius", 1.0) * scale);
        const float detail = float(num(p, "sharpenDetail", 25) / 100.0);
        const float masking = float(num(p, "sharpenMasking") / 100.0);
        rows(H, [&](int y) {
            for (int x = 0; x < W; ++x) {
                const size_t i = size_t(y) * W + x;
                float d = L[i] - bl[i];
                // Detail: low values damp small (noisy) differences.
                const float thr = (1 - detail) * 0.02f;
                d = std::fabs(d) < thr ? d * std::fabs(d) / std::max(thr, 1e-6f) : d;
                float m = 1;
                if (masking > 0) {
                    const int xl = std::max(0, x - 1), xr = std::min(W - 1, x + 1), yu = std::max(0, y - 1), yd = std::min(H - 1, y + 1);
                    const float gx = L[size_t(y) * W + xr] - L[size_t(y) * W + xl], gy = L[size_t(yd) * W + x] - L[size_t(yu) * W + x];
                    const float edge = std::min(1.f, std::hypot(gx, gy) * 6);
                    m = std::clamp((edge - masking * 0.8f) / 0.2f + 0.5f, 0.f, 1.f);
                }
                const float amt = std::max(0.f, float(sharpen) + (maskSharp ? sharpLocal[i] : 0.f));
                const float add = amt * 1.5f * d * m;
                f.r[i] = std::clamp(f.r[i] + add, 0.f, 1.f);
                f.g[i] = std::clamp(f.g[i] + add, 0.f, 1.f);
                f.b[i] = std::clamp(f.b[i] + add, 0.f, 1.f);
            }
        });
    }

    // ---- Effects: post-crop vignette (centred on the canvas) and film grain.
    const double vig = num(p, "vignette") / 100.0, grain = num(p, "grain") / 100.0;
    if (vig != 0 || grain > 0) {
        const double mid = num(p, "vignetteMidpoint", 50) / 100.0;
        const double R = std::hypot(docSize.width() / 2.0, docSize.height() / 2.0);
        const double vcx = docSize.width() / 2.0 - offset.x(), vcy = docSize.height() / 2.0 - offset.y();
        const uint32_t seed = uint32_t(num(p, "seed", 7));
        const float gsize = float(num(p, "grainSize", 25) / 100.0);
        rows(H, [&](int y) {
            for (int x = 0; x < W; ++x) {
                const size_t i = size_t(y) * W + x;
                float r = f.r[i], g = f.g[i], b = f.b[i];
                if (vig != 0) {
                    const double d = std::hypot(x / scale - vcx, y / scale - vcy) / R;
                    const double t = std::clamp((d - (mid * 0.7)) / (1.0 - mid * 0.7 + 1e-6), 0.0, 1.0);
                    const double s = t * t * (3 - 2 * t);
                    if (vig < 0) {
                        const float k = float(1 + vig * 0.85 * s);
                        r *= k; g *= k; b *= k;
                    } else {
                        const float k = float(vig * 0.85 * s);
                        r += (1 - r) * k; g += (1 - g) * k; b += (1 - b) * k;
                    }
                }
                if (grain > 0) {
                    const float n = RawMath::grainNoise(int(x / scale) + offset.x(), int(y / scale) + offset.y(), gsize, 0.5f, seed);
                    RawMath::grain(r, g, b, float(grain), n);
                }
                f.r[i] = std::clamp(r, 0.f, 1.f);
                f.g[i] = std::clamp(g, 0.f, 1.f);
                f.b[i] = std::clamp(b, 0.f, 1.f);
            }
        });
    }
    return store(f, src);
}

void autoWhiteBalance(const QImage& img, double* temp, double* tint)
{
    const QImage s = img.scaled(256, 256, Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32);
    double sr = 0, sg = 0, sb = 0, n = 0;
    for (int y = 0; y < s.height(); ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(s.constScanLine(y));
        for (int x = 0; x < s.width(); ++x) {
            const int r = qRed(row[x]), g = qGreen(row[x]), b = qBlue(row[x]);
            const int mx = std::max({r, g, b});
            if (qAlpha(row[x]) < 128 || mx > 245 || mx < 10)
                continue; // skip clipped and black pixels
            sr += r;
            sg += g;
            sb += b;
            n += 1;
        }
    }
    *temp = *tint = 0;
    if (n < 1)
        return;
    sr /= n;
    sg /= n;
    sb /= n;
    // whiteBalance(): r *= 1 + .25t + .08n, g *= 1 - .18n, b *= 1 - .25t + .08n. Solve for neutral.
    const double m = (sr + sg + sb) / 3;
    const double tn = std::clamp((1 - m / sg) / 0.18, -1.0, 1.0);
    const double kr = m / sr, kb = m / sb;
    const double tt = std::clamp(((kr - 1) - (kb - 1)) / 0.5, -1.0, 1.0);
    *temp = std::round(tt * 100);
    *tint = std::round(tn * 100);
}

QJsonObject autoTone(const QImage& img)
{
    const QImage s = img.scaled(400, 400, Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32);
    std::vector<int> hist(256, 0);
    int n = 0;
    for (int y = 0; y < s.height(); ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(s.constScanLine(y));
        for (int x = 0; x < s.width(); ++x) {
            hist[size_t(qGray(row[x]))]++;
            ++n;
        }
    }
    auto pct = [&](double q) {
        int acc = 0;
        for (int i = 0; i < 256; ++i) {
            acc += hist[size_t(i)];
            if (acc >= q * n)
                return i / 255.0;
        }
        return 1.0;
    };
    const double lo = pct(0.005), mid = pct(0.5), hi = pct(0.995);
    QJsonObject o;
    o["exposure"] = std::round(std::clamp(std::log2(0.40 / std::max(0.02, mid)), -1.5, 1.5) * 100) / 100;
    o["whites"] = std::round(std::clamp((0.97 - hi) * 300, -60.0, 60.0));
    o["blacks"] = std::round(std::clamp((lo - 0.02) * -300, -60.0, 60.0));
    o["highlights"] = hi > 0.97 ? -30.0 : 0.0;
    o["shadows"] = mid < 0.35 ? 25.0 : 0.0;
    o["contrast"] = std::round(std::clamp((0.75 - (hi - lo)) * 60, -30.0, 30.0));
    o["vibrance"] = 15.0;
    return o;
}

QImage pointWeights(const QImage& img, const QJsonObject& point)
{
    QJsonObject o = point;
    o["lum"] = 1.0; // any shift, so that parsePoints keeps it
    const auto pts = parsePoints(QJsonObject{{"pointColors", QJsonArray{o}}});
    if (pts.empty())
        return {};
    const QImage in = img.convertToFormat(QImage::Format_ARGB32);
    QImage out(in.size(), QImage::Format_Grayscale8);
    rows(in.height(), [&](int y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(in.constScanLine(y));
        uchar* d = out.scanLine(y);
        for (int x = 0; x < in.width(); ++x) {
            float h, sa, v;
            rgbToHsv(qRed(s[x]) / 255.f, qGreen(s[x]) / 255.f, qBlue(s[x]) / 255.f, h, sa, v);
            d[x] = uchar(std::lround(255 * pointWeight(pts[0], h, sa, v)));
        }
    });
    return out;
}

const std::vector<LocalKey>& localKeys()
{
    static const std::vector<LocalKey> k{
        {"temp", "Temperature", -100, 100, 0}, {"tint", "Tint", -100, 100, 0}, {"exposure", "Exposure", -4, 4, 2},
        {"contrast", "Contrast", -100, 100, 0}, {"highlights", "Highlights", -100, 100, 0}, {"shadows", "Shadows", -100, 100, 0},
        {"whites", "Whites", -100, 100, 0}, {"blacks", "Blacks", -100, 100, 0}, {"texture", "Texture", -100, 100, 0},
        {"clarity", "Clarity", -100, 100, 0}, {"dehaze", "Dehaze", -100, 100, 0}, {"saturation", "Saturation", -100, 100, 0},
        {"sharpness", "Sharpness", -100, 100, 0}, {"colorHue", "Color Hue", 0, 360, 0}, {"colorSat", "Color Amount", 0, 100, 0}};
    return k;
}

QImage maskWeights(const QImage& img, const QJsonObject& mask, double scale, QPoint offset, QSize docSize)
{
    if (img.isNull())
        return {};
    if (docSize.isEmpty())
        docSize = img.size();
    scale = std::max(0.02, scale);
    const Buf f = load(img);
    QJsonObject one = mask;
    one.remove("hidden");
    const std::vector<LocalMask> ms = parseMasks(QJsonObject{{"masks", QJsonArray{one}}}, f.w, f.h, scale, offset, docSize);
    QImage out(f.w, f.h, QImage::Format_Grayscale8);
    out.fill(0);
    if (ms.empty())
        return out;
    const LocalMask& m = ms.front();
    rows(f.h, [&](int y) {
        uchar* d = out.scanLine(y);
        for (int x = 0; x < f.w; ++x) {
            const size_t i = size_t(y) * f.w + x;
            const float w = maskWeight(m, i, (x + 0.5) / scale + offset.x(), (y + 0.5) / scale + offset.y(), f.r[i], f.g[i], f.b[i]);
            d[x] = uchar(std::lround(w * 255));
        }
    });
    return out;
}

bool hasCrop(const QJsonObject& p)
{
    const QRectF r = cropRect(p);
    return num(p, "cropAngle") != 0 || r.left() > 1e-6 || r.top() > 1e-6 || r.right() < 1 - 1e-6 || r.bottom() < 1 - 1e-6;
}

QRectF cropRect(const QJsonObject& p)
{
    const double l = std::clamp(num(p, "cropL", 0), 0.0, 1.0), t = std::clamp(num(p, "cropT", 0), 0.0, 1.0);
    const double r = std::clamp(num(p, "cropR", 1), 0.0, 1.0), b = std::clamp(num(p, "cropB", 1), 0.0, 1.0);
    if (r - l < 1e-4 || b - t < 1e-4)
        return QRectF(0, 0, 1, 1);
    return QRectF(QPointF(l, t), QPointF(r, b));
}

QPolygonF cropQuad(const QJsonObject& p, QSize size, QSize* outSize)
{
    const QRectF r = cropRect(p);
    const double W = size.width(), H = size.height();
    const QRectF px(r.left() * W, r.top() * H, r.width() * W, r.height() * H);
    // Straightened picture = original rotated about its centre; map the crop corners back.
    QTransform back;
    back.translate(W / 2, H / 2);
    back.rotate(-num(p, "cropAngle"));
    back.translate(-W / 2, -H / 2);
    if (outSize)
        *outSize = QSize(std::max(1, int(std::lround(px.width()))), std::max(1, int(std::lround(px.height()))));
    return QPolygonF({back.map(px.topLeft()), back.map(px.topRight()), back.map(px.bottomRight()), back.map(px.bottomLeft())});
}

QImage applyCrop(const QImage& img, const QJsonObject& p)
{
    if (!hasCrop(p) || img.isNull())
        return img;
    QSize os;
    const QPolygonF quad = cropQuad(p, img.size(), &os);
    QTransform t;
    if (!QTransform::quadToQuad(quad, QPolygonF({QPointF(0, 0), QPointF(os.width(), 0), QPointF(os.width(), os.height()), QPointF(0, os.height())}), t))
        return img;
    const bool deep = img.depth() == 64;
    QImage out(os, deep ? QImage::Format_RGBA64_Premultiplied : QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter pt(&out);
    pt.setRenderHint(QPainter::SmoothPixmapTransform);
    pt.setTransform(t);
    pt.drawImage(0, 0, img);
    pt.end();
    return out;
}

QRectF fitCrop(const QRectF& want, double angle, QSize size)
{
    const double W = size.width(), H = size.height();
    QTransform back;
    back.translate(W / 2, H / 2);
    back.rotate(-angle);
    back.translate(-W / 2, -H / 2);
    const QPointF c(want.center().x() * W, want.center().y() * H);
    const double hw = want.width() * W / 2, hh = want.height() * H / 2;
    auto inside = [&](double k) {
        for (const QPointF& d : {QPointF(-hw, -hh), QPointF(hw, -hh), QPointF(hw, hh), QPointF(-hw, hh)}) {
            const QPointF q = back.map(c + d * k);
            if (q.x() < -0.01 || q.y() < -0.01 || q.x() > W + 0.01 || q.y() > H + 0.01)
                return false;
        }
        return true;
    };
    if (inside(1.0))
        return want;
    double lo = 0, hi = 1;
    for (int i = 0; i < 40; ++i) {
        const double m = (lo + hi) / 2;
        (inside(m) ? lo : hi) = m;
    }
    return QRectF((c.x() - hw * lo) / W, (c.y() - hh * lo) / H, 2 * hw * lo / W, 2 * hh * lo / H);
}

} // namespace CameraRaw

