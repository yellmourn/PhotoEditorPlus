#include "Filters.h"
#include "PyPlugins.h"
#include "FilterUtil.h"
#include "Panorama360.h"
#include "PixelArt.h"
#include "LensBlur.h"
#include "HighBit.h"
#include "gpu/GpuCompute.h"

#include "SmartObject.h"

#include <QJsonArray>
#include <QPainter>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <atomic>
#include <random>
#include <thread>

namespace Filters {

namespace util {


// Runs fn(y) for every row, split over the processor's cores.
void parallelRows(int rows, const std::function<void(int)>& fn)
{
    const int n = std::clamp(int(std::thread::hardware_concurrency()), 1, 16);
    if (n == 1 || rows < 64) {
        for (int y = 0; y < rows; ++y)
            fn(y);
        return;
    }
    std::atomic<int> next{0};
    auto worker = [&] {
        for (;;) {
            const int y0 = next.fetch_add(8);
            if (y0 >= rows)
                return;
            for (int y = y0; y < std::min(rows, y0 + 8); ++y)
                fn(y);
        }
    };
    std::vector<std::thread> pool;
    for (int i = 1; i < n; ++i)
        pool.emplace_back(worker);
    worker();
    for (auto& t : pool)
        t.join();
}

// ------------------------------------------------------------------ float image helpers


FImg toF(const QImage& img)
{
    FImg f;
    f.w = img.width();
    f.h = img.height();
    if (HighBit::filterSource(img, f.d))
        return f; // 16/32-bit document: the layer's deep pixels
    f.d.resize(size_t(f.w) * f.h * 4);
    for (int y = 0; y < f.h; ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        float* o = f.px(0, y);
        for (int x = 0; x < f.w; ++x, o += 4) {
            o[0] = qRed(s[x]) / 255.f;
            o[1] = qGreen(s[x]) / 255.f;
            o[2] = qBlue(s[x]) / 255.f;
            o[3] = qAlpha(s[x]) / 255.f;
        }
    }
    return f;
}


void fromF(const FImg& f, QImage& img)
{
    for (int y = 0; y < f.h; ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
        const float* s = f.px(0, y);
        for (int x = 0; x < f.w; ++x, s += 4) {
            const int a = to8(s[3]);
            o[x] = qRgba(std::min(to8(s[0]), a), std::min(to8(s[1]), a), std::min(to8(s[2]), a), a);
        }
    }
    HighBit::filterResult(img, f.d, f.w, f.h);
}




// Separable Gaussian on all four channels (premultiplied, so edges stay clean).
// Big radii use three box blurs, which look the same and cost the same at any size.
void blurF(FImg& f, double sigma)
{
    if (sigma < 0.2 || f.w == 0 || f.h == 0)
        return;
    if (sigma > 3.0) {
        // Three box passes with width w approximate a Gaussian with sigma^2 = passes * (w^2 - 1) / 12.
        const int r = std::max(1, int(std::lround((std::sqrt(12.0 * sigma * sigma / 3 + 1) - 1) / 2)));
        boxBlurF(f, r, 3);
        return;
    }
    const int r = std::max(1, int(std::ceil(sigma * 3)));
    std::vector<float> k(size_t(2 * r + 1));
    float sum = 0;
    for (int i = -r; i <= r; ++i)
        sum += k[size_t(i + r)] = float(std::exp(-(i * i) / (2 * sigma * sigma)));
    for (float& v : k)
        v /= sum;
    // Horizontal
    parallelRows(f.h, [&](int y) {
        std::vector<float> line(size_t(f.w + 2 * r) * 4, 0.f);
        float* row = f.px(0, y);
        std::copy(row, row + size_t(f.w) * 4, line.begin() + size_t(r) * 4);
        for (int x = 0; x < f.w; ++x)
            for (int c = 0; c < 4; ++c) {
                float acc = 0;
                for (int i = 0; i <= 2 * r; ++i)
                    acc += line[size_t(x + i) * 4 + c] * k[size_t(i)];
                row[x * 4 + c] = acc;
            }
    });
    // Vertical
    parallelRows(f.w, [&](int x) {
        std::vector<float> line(size_t(f.h + 2 * r) * 4, 0.f);
        for (int y = 0; y < f.h; ++y)
            std::copy(f.px(x, y), f.px(x, y) + 4, line.begin() + size_t(y + r) * 4);
        for (int y = 0; y < f.h; ++y)
            for (int c = 0; c < 4; ++c) {
                float acc = 0;
                for (int i = 0; i <= 2 * r; ++i)
                    acc += line[size_t(y + i) * 4 + c] * k[size_t(i)];
                f.px(x, y)[c] = acc;
            }
    });
}

// Large radius: three box blurs (fast at any size).
void boxBlurF(FImg& f, int radius, int passes)
{
    if (radius < 1)
        return;
    const float norm = 1.f / float(2 * radius + 1);
    for (int pass = 0; pass < passes; ++pass) {
        parallelRows(f.h, [&](int y) {
            float* row = f.px(0, y);
            std::vector<float> line(row, row + size_t(f.w) * 4);
            for (int c = 0; c < 4; ++c) {
                float acc = 0;
                for (int x = 0; x <= std::min(radius, f.w - 1); ++x)
                    acc += line[size_t(x) * 4 + c];
                for (int x = 0; x < f.w; ++x) {
                    row[x * 4 + c] = acc * norm;
                    const int out = x - radius, in = x + radius + 1;
                    if (out >= 0)
                        acc -= line[size_t(out) * 4 + c];
                    if (in < f.w)
                        acc += line[size_t(in) * 4 + c];
                }
            }
        });
        parallelRows(f.w, [&](int x) {
            std::vector<float> line(size_t(f.h) * 4);
            for (int y = 0; y < f.h; ++y)
                std::copy(f.px(x, y), f.px(x, y) + 4, line.begin() + size_t(y) * 4);
            for (int c = 0; c < 4; ++c) {
                float acc = 0;
                for (int y = 0; y <= std::min(radius, f.h - 1); ++y)
                    acc += line[size_t(y) * 4 + c];
                for (int y = 0; y < f.h; ++y) {
                    f.px(x, y)[c] = acc * norm;
                    const int out = y - radius, in = y + radius + 1;
                    if (out >= 0)
                        acc -= line[size_t(out) * 4 + c];
                    if (in < f.h)
                        acc += line[size_t(in) * 4 + c];
                }
            }
        });
    }
}

void smartBlur(FImg& f, double radius)
{
    blurF(f, std::max(0.2, radius / 2.0));
}

double num(const QJsonObject& p, const char* k, double def) { return p.value(k).toDouble(def); }

// Bilinear sample of premultiplied pixels.
void sampleF(const FImg& f, double x, double y, float* out, int edge)
{
    x -= 0.5;
    y -= 0.5;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const float tx = float(x - x0), ty = float(y - y0);
    for (int c = 0; c < 4; ++c)
        out[c] = 0;
    for (int dy = 0; dy < 2; ++dy)
        for (int dx = 0; dx < 2; ++dx) {
            int sx = x0 + dx, sy = y0 + dy;
            if (sx < 0 || sy < 0 || sx >= f.w || sy >= f.h) {
                if (edge == 0)
                    continue;
                if (edge == 1) {
                    sx = std::clamp(sx, 0, f.w - 1);
                    sy = std::clamp(sy, 0, f.h - 1);
                } else {
                    sx = ((sx % f.w) + f.w) % f.w;
                    sy = ((sy % f.h) + f.h) % f.h;
                }
            }
            const float w = (dx ? tx : 1 - tx) * (dy ? ty : 1 - ty);
            const float* p = f.px(sx, sy);
            for (int c = 0; c < 4; ++c)
                out[c] += p[c] * w;
        }
}

// Maps every output pixel to a source position (inverse mapping).
void displace(QImage& img, const std::function<bool(double x, double y, double& sx, double& sy)>& map, int edge)
{
    const FImg src = toF(img);
    FImg dst = src;
    parallelRows(src.h, [&](int y) {
        for (int x = 0; x < src.w; ++x) {
            double sx, sy;
            if (!map(x + 0.5, y + 0.5, sx, sy))
                continue;
            sampleF(src, sx, sy, dst.px(x, y), edge);
        }
    });
    fromF(dst, img);
}

// Per pixel colour change (unpremultiplied 0..1).
void perPixel(QImage& img, const std::function<void(float& r, float& g, float& b, int x, int y)>& fn)
{
    for (int y = 0; y < img.height(); ++y) {
        QRgb* l = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            const int a = qAlpha(l[x]);
            if (!a)
                continue;
            float r = qRed(l[x]) / float(a), g = qGreen(l[x]) / float(a), b = qBlue(l[x]) / float(a);
            fn(r, g, b, x, y);
            l[x] = qRgba(to8(r) * a / 255, to8(g) * a / 255, to8(b) * a / 255, a);
        }
    }
}

// 3x3 convolution on colour (alpha kept).
void convolve3(QImage& img, const float k[9], float divisor, float bias)
{
    const FImg src = toF(img);
    FImg dst = src;
    parallelRows(src.h, [&](int y) {
        for (int x = 0; x < src.w; ++x) {
            float acc[3] = {0, 0, 0};
            for (int j = -1; j <= 1; ++j)
                for (int i = -1; i <= 1; ++i) {
                    const float* p = src.px(std::clamp(x + i, 0, src.w - 1), std::clamp(y + j, 0, src.h - 1));
                    float r, g, b;
                    unpre(p, r, g, b);
                    const float kv = k[(j + 1) * 3 + (i + 1)];
                    acc[0] += r * kv;
                    acc[1] += g * kv;
                    acc[2] += b * kv;
                }
            float* o = dst.px(x, y);
            const float a = o[3];
            for (int c = 0; c < 3; ++c)
                o[c] = std::clamp(acc[c] / divisor + bias, 0.f, 1.f) * a;
        }
    });
    fromF(dst, img);
}

// Grey heights (0..1) of an image, flattened on its own alpha.
std::vector<float> heights(const QImage& img)
{
    std::vector<float> h(size_t(img.width()) * img.height());
    for (int y = 0; y < img.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            const int a = qAlpha(s[x]);
            h[size_t(y) * img.width() + x] = a ? lumf(qRed(s[x]), qGreen(s[x]), qBlue(s[x])) / float(a) : 0.f;
        }
    }
    return h;
}


quint32 seedOf(const QJsonObject& p) { return quint32(p.value("seed").toDouble(1)); }

void unsharp(QImage& img, double amount, double radius, int threshold)
{
    const FImg orig = toF(img);
    FImg bl = orig;
    smartBlur(bl, radius * 2);
    FImg out = orig;
    for (size_t i = 0; i < out.d.size(); i += 4) {
        const float a = orig.d[i + 3];
        if (a <= 0)
            continue;
        for (int c = 0; c < 3; ++c) {
            const float diff = orig.d[i + c] - bl.d[i + c];
            if (std::abs(diff) * 255.f < threshold)
                continue;
            out.d[i + c] = std::clamp(orig.d[i + c] + diff * float(amount), 0.f, a);
        }
    }
    fromF(out, img);
}

void rankFilter(QImage& img, int radius, int kind) // 0 median, 1 minimum (darkest), 2 maximum (lightest)
{
    if (radius < 1)
        return;
    const FImg src = toF(img);
    FImg dst = src;
    parallelRows(src.h, [&](int y) {
        std::vector<std::pair<float, int>> vals;
        for (int x = 0; x < src.w; ++x) {
            vals.clear();
            for (int j = -radius; j <= radius; ++j)
                for (int i = -radius; i <= radius; ++i) {
                    if (i * i + j * j > radius * radius + radius)
                        continue;
                    const int sx = std::clamp(x + i, 0, src.w - 1), sy = std::clamp(y + j, 0, src.h - 1);
                    const float* p = src.px(sx, sy);
                    vals.push_back({lumf(p[0], p[1], p[2]) + p[3] * 0.0001f, sy * src.w + sx});
                }
            if (kind == 0) {
                std::nth_element(vals.begin(), vals.begin() + vals.size() / 2, vals.end());
                const float* p = src.d.data() + size_t(vals[vals.size() / 2].second) * 4;
                std::copy(p, p + 4, dst.px(x, y));
            } else {
                // Per channel, like the familiar Minimum / Maximum.
                float* o = dst.px(x, y);
                for (int c = 0; c < 4; ++c) {
                    float best = kind == 1 ? 1e9f : -1e9f;
                    for (const auto& v : vals) {
                        const float val = src.d[size_t(v.second) * 4 + c];
                        best = kind == 1 ? std::min(best, val) : std::max(best, val);
                    }
                    o[c] = best;
                }
            }
        }
    });
    fromF(dst, img);
}

QRgb mixColor(const QColor& a, const QColor& b, float t)
{
    return qRgb(int(a.red() + (b.red() - a.red()) * t), int(a.green() + (b.green() - a.green()) * t),
                int(a.blue() + (b.blue() - a.blue()) * t));
}

Param P(const QString& key, const QString& label, double min, double max, double def, const QString& suffix,
        int decimals)
{
    Param p;
    p.key = key;
    p.label = label;
    p.type = decimals ? Param::Double : Param::Int;
    p.min = min;
    p.max = max;
    p.def = def;
    p.decimals = decimals;
    p.suffix = suffix;
    return p;
}
Param C(const QString& key, const QString& label, const QStringList& choices, int def)
{
    Param p;
    p.key = key;
    p.label = label;
    p.type = Param::Choice;
    p.choices = choices;
    p.def = def;
    return p;
}
Param B(const QString& key, const QString& label, bool def)
{
    Param p;
    p.key = key;
    p.label = label;
    p.type = Param::Bool;
    p.def = def ? 1 : 0;
    return p;
}
Param A(const QString& key, const QString& label, double def)
{
    Param p = P(key, label, -360, 360, def, "°");
    p.type = Param::Angle;
    return p;
}
Param S()
{
    Param p;
    p.key = "seed";
    p.label = "Randomize";
    p.type = Param::Seed;
    p.min = 1;
    p.max = 1e9;
    p.def = 1;
    return p;
}

} // namespace util

namespace {
using namespace util;

// ------------------------------------------------------------------ the filters

std::vector<Def> build()
{
    std::vector<Def> v;
    auto add = [&v](const QString& menu, const QString& id, const QString& name, std::vector<Param> params,
                    std::function<void(QImage&, const QJsonObject&, const Context&)> fn) -> Def& {
        Def d;
        d.menu = menu;
        d.id = id;
        d.name = name;
        d.params = std::move(params);
        d.run = std::move(fn);
        v.push_back(d);
        return v.back();
    };

    // ---- Blur
    add("Blur", "average", "Average", {}, [](QImage& img, const QJsonObject&, const Context&) {
        double s[4] = {0, 0, 0, 0};
        qint64 n = 0;
        for (int y = 0; y < img.height(); ++y) {
            const QRgb* l = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < img.width(); ++x)
                if (qAlpha(l[x])) {
                    s[0] += qRed(l[x]);
                    s[1] += qGreen(l[x]);
                    s[2] += qBlue(l[x]);
                    s[3] += qAlpha(l[x]);
                    ++n;
                }
        }
        if (!n || s[3] <= 0)
            return;
        const QColor c(int(s[0] * 255 / s[3]), int(s[1] * 255 / s[3]), int(s[2] * 255 / s[3]));
        perPixel(img, [&c](float& r, float& g, float& b, int, int) {
            r = c.redF();
            g = c.greenF();
            b = c.blueF();
        });
    });
    add("Blur", "blur", "Blur", {}, [](QImage& img, const QJsonObject&, const Context&) {
        FImg f = toF(img);
        blurF(f, 0.6);
        fromF(f, img);
    });
    add("Blur", "blurMore", "Blur More", {}, [](QImage& img, const QJsonObject&, const Context&) {
        FImg f = toF(img);
        blurF(f, 1.2);
        fromF(f, img);
    });
    add("Blur", "boxBlur", "Box Blur…", {P("radius", "Radius", 1, 999, 10, " px")},
        [](QImage& img, const QJsonObject& p, const Context&) {
            FImg f = toF(img);
            boxBlurF(f, int(num(p, "radius", 10)));
            fromF(f, img);
        });
    add("Blur", "gaussianBlur", "Gaussian Blur…", {P("radius", "Radius", 0.1, 250, 4, " px", 1)},
        [](QImage& img, const QJsonObject& p, const Context&) {
            if (GpuCompute::blur(img, num(p, "radius", 4)))
                return;
            FImg f = toF(img);
            blurF(f, num(p, "radius", 4));
            fromF(f, img);
        });
    add("Blur", "lensBlur", "Lens Blur…", {P("radius", "Iris Radius", 1, 100, 15, " px"), P("brightness", "Specular Brightness", 0, 100, 0),
                                          P("threshold", "Specular Threshold", 0, 255, 255)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            if (num(p, "engine") >= 2) {
                FImg f = toF(img);
                LensBlur::run(f, p, c.offset, c.docSize.isEmpty() ? img.size() : c.docSize);
                fromF(f, img);
                return;
            }
            // Settings saved before the depth map came: a plain disc-shaped blur; bright spots bloom.
            const int r = int(num(p, "radius", 15));
            const float bright = float(num(p, "brightness") / 100.0 * 4), thr = float(num(p, "threshold", 255) / 255.0);
            FImg src = toF(img);
            if (bright > 0)
                for (size_t i = 0; i < src.d.size(); i += 4) {
                    const float l = lumf(src.d[i], src.d[i + 1], src.d[i + 2]);
                    if (l >= thr && src.d[i + 3] > 0)
                        for (int c = 0; c < 3; ++c)
                            src.d[i + c] *= 1 + bright;
                }
            FImg dst = src;
            // Sum along each row of the disc with prefix sums.
            std::vector<double> pref(size_t(src.w + 1) * 4);
            std::vector<int> half(size_t(2 * r + 1));
            for (int j = -r; j <= r; ++j)
                half[size_t(j + r)] = int(std::sqrt(double(r * r - j * j)));
            std::vector<std::vector<double>> rows(size_t(src.h));
            for (int y = 0; y < src.h; ++y) {
                auto& rp = rows[size_t(y)];
                rp.assign(size_t(src.w + 1) * 4, 0);
                for (int x = 0; x < src.w; ++x)
                    for (int c = 0; c < 4; ++c)
                        rp[size_t(x + 1) * 4 + c] = rp[size_t(x) * 4 + c] + src.px(x, y)[c];
            }
            parallelRows(src.h, [&](int y) {
                for (int x = 0; x < src.w; ++x) {
                    double acc[4] = {0, 0, 0, 0};
                    double cnt = 0;
                    for (int j = -r; j <= r; ++j) {
                        const int sy = y + j;
                        if (sy < 0 || sy >= src.h)
                            continue;
                        const int hw = half[size_t(j + r)];
                        const int x0 = std::max(0, x - hw), x1 = std::min(src.w - 1, x + hw);
                        const auto& rp = rows[size_t(sy)];
                        for (int c = 0; c < 4; ++c)
                            acc[c] += rp[size_t(x1 + 1) * 4 + c] - rp[size_t(x0) * 4 + c];
                        cnt += x1 - x0 + 1;
                    }
                    float* o = dst.px(x, y);
                    for (int c = 0; c < 4; ++c)
                        o[c] = float(acc[c] / std::max(1.0, cnt));
                    for (int c = 0; c < 3; ++c)
                        o[c] = std::min(o[c], o[3]);
                }
            });
            fromF(dst, img);
        });
    add("Blur", "motionBlur", "Motion Blur…", {A("angle", "Angle", 0), P("distance", "Distance", 1, 2000, 10, " px")},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const double ang = num(p, "angle") * kPi / 180.0, dist = num(p, "distance", 10);
            const FImg src = toF(img);
            FImg dst = src;
            const int steps = std::max(2, int(dist));
            const double dx = std::cos(ang), dy = -std::sin(ang);
            parallelRows(src.h, [&](int y) {
                for (int x = 0; x < src.w; ++x) {
                    float acc[4] = {0, 0, 0, 0}, s[4];
                    for (int i = 0; i < steps; ++i) {
                        const double t = (i / double(steps - 1) - 0.5) * dist;
                        sampleF(src, x + 0.5 + dx * t, y + 0.5 + dy * t, s, 1);
                        for (int c = 0; c < 4; ++c)
                            acc[c] += s[c];
                    }
                    for (int c = 0; c < 4; ++c)
                        dst.px(x, y)[c] = acc[c] / steps;
                }
            });
            fromF(dst, img);
        });
    add("Blur", "radialBlur", "Radial Blur…", {P("amount", "Amount", 1, 100, 10), C("method", "Blur Method", {"Spin", "Zoom"}),
                                              P("cx", "Center X", 0, 100, 50, " %"), P("cy", "Center Y", 0, 100, 50, " %")},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const double amount = num(p, "amount", 10);
            const bool zoom = int(num(p, "method")) == 1;
            const double cx = num(p, "cx", 50) / 100.0 * c.docSize.width() - c.offset.x();
            const double cy = num(p, "cy", 50) / 100.0 * c.docSize.height() - c.offset.y();
            if (GpuCompute::radialBlur(img, zoom ? 1 : 0, amount, cx, cy, 0))
                return;
            const FImg src = toF(img);
            FImg dst = src;
            parallelRows(src.h, [&](int y) {
                for (int x = 0; x < src.w; ++x) {
                    const double rx = x + 0.5 - cx, ry = y + 0.5 - cy;
                    const double dist = std::hypot(rx, ry);
                    const int steps = std::clamp(int(dist * amount / 100.0 * (zoom ? 1.0 : 0.5)), 2, 64);
                    float acc[4] = {0, 0, 0, 0}, s[4];
                    for (int i = 0; i < steps; ++i) {
                        const double t = i / double(steps - 1) - 0.5;
                        double sx, sy;
                        if (zoom) {
                            const double k = 1 + t * amount / 100.0 * 0.5;
                            sx = cx + rx * k;
                            sy = cy + ry * k;
                        } else {
                            const double a = t * amount / 100.0 * 0.6;
                            sx = cx + rx * std::cos(a) - ry * std::sin(a);
                            sy = cy + rx * std::sin(a) + ry * std::cos(a);
                        }
                        sampleF(src, sx, sy, s, 1);
                        for (int k = 0; k < 4; ++k)
                            acc[k] += s[k];
                    }
                    for (int k = 0; k < 4; ++k)
                        dst.px(x, y)[k] = acc[k] / steps;
                }
            });
            fromF(dst, img);
        });
    add("Blur", "surfaceBlur", "Surface Blur…", {P("radius", "Radius", 1, 100, 5, " px"), P("threshold", "Threshold", 2, 255, 15, " levels")},
        [](QImage& img, const QJsonObject& p, const Context&) {
            // Blurs smooth areas but keeps edges: neighbours that differ a lot don't count.
            const int r = int(num(p, "radius", 5));
            const float thr = float(num(p, "threshold", 15) / 255.0);
            if (GpuCompute::surfaceBlur(img, r, num(p, "threshold", 15)))
                return;
            const FImg src = toF(img);
            FImg dst = src;
            const int step = std::max(1, r / 6);
            parallelRows(src.h, [&](int y) {
                for (int x = 0; x < src.w; ++x) {
                    const float* c0 = src.px(x, y);
                    if (c0[3] <= 0)
                        continue;
                    float acc[4] = {0, 0, 0, 0}, wsum = 0;
                    for (int j = -r; j <= r; j += step)
                        for (int i = -r; i <= r; i += step) {
                            const float* q = src.px(std::clamp(x + i, 0, src.w - 1), std::clamp(y + j, 0, src.h - 1));
                            float d = 0;
                            for (int c = 0; c < 3; ++c)
                                d = std::max(d, std::abs(q[c] - c0[c]));
                            const float w = std::max(0.f, 1.f - d / (2.5f * thr));
                            for (int c = 0; c < 4; ++c)
                                acc[c] += q[c] * w;
                            wsum += w;
                        }
                    for (int c = 0; c < 4; ++c)
                        dst.px(x, y)[c] = acc[c] / std::max(1e-6f, wsum);
                }
            });
            fromF(dst, img);
        });

    // ---- Distort
    add("Distort", "pinch", "Pinch…", {P("amount", "Amount", -100, 100, 50, " %")},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const double amt = num(p, "amount", 50) / 100.0;
            const double cx = img.width() / 2.0, cy = img.height() / 2.0, rad = std::min(cx, cy);
            displace(img, [=](double x, double y, double& sx, double& sy) {
                const double dx = (x - cx) / rad, dy = (y - cy) / rad, d = std::hypot(dx, dy);
                if (d >= 1 || d == 0)
                    return false;
                const double k = std::pow(std::sin(kPi * d / 2), -amt);
                sx = cx + dx * k * rad * d / std::max(1e-6, d) * std::pow(d, 0.0);
                sy = cy + dy * k * rad;
                sx = cx + dx * k * rad;
                return true;
            });
        });
    add("Distort", "polar", "Polar Coordinates…", {C("mode", "Mode", {"Rectangular to Polar", "Polar to Rectangular"})},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const bool toPolar = int(num(p, "mode")) == 0;
            const double w = img.width(), h = img.height(), cx = w / 2, cy = h / 2, rmax = std::min(cx, cy);
            displace(img, [=](double x, double y, double& sx, double& sy) {
                if (toPolar) {
                    const double dx = (x - cx) / cx, dy = (y - cy) / cy;
                    const double r = std::hypot(dx, dy);
                    double a = std::atan2(dx, -dy);
                    if (a < 0)
                        a += 2 * kPi;
                    sx = a / (2 * kPi) * w;
                    sy = r * h;
                } else {
                    const double a = x / w * 2 * kPi, r = y / h * rmax;
                    sx = cx + r * std::sin(a) * cx / rmax;
                    sy = cy - r * std::cos(a) * cy / rmax;
                }
                return true;
            }, 2);
        });
    add("Distort", "rotate360", "Rotate 360° Photo…", {P("yaw", "Turn to the side", -180, 180, 0, "°"), P("pitch", "Tilt up or down", -90, 90, 0, "°"),
                                                       P("roll", "Level the horizon", -180, 180, 0, "°")},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const double yaw = num(p, "yaw"), pitch = num(p, "pitch"), roll = num(p, "roll");
            if (yaw == 0 && pitch == 0 && roll == 0)
                return;
            // The whole sphere is needed, also when the layer covers only a part of it.
            const QSize size = c.docSize.isValid() && !c.docSize.isEmpty() ? c.docSize : img.size();
            if (img.size() == size && c.offset.isNull()) {
                img = Panorama360::turn(img, yaw, pitch, roll);
                return;
            }
            QImage all(size, QImage::Format_ARGB32_Premultiplied);
            all.fill(Qt::transparent);
            QPainter(&all).drawImage(c.offset, img);
            img = Panorama360::turn(all, yaw, pitch, roll).copy(QRect(c.offset, img.size()));
        });
    add("Distort", "ripple", "Ripple…", {P("amount", "Amount", -999, 999, 100, " %"), C("size", "Size", {"Small", "Medium", "Large"}, 1)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const double amt = num(p, "amount", 100) / 100.0 * 4;
            const double wl = std::array<double, 3>{6, 12, 24}[size_t(std::clamp(int(num(p, "size", 1)), 0, 2))];
            const QPoint o = c.offset;
            displace(img, [=](double x, double y, double& sx, double& sy) {
                sx = x + amt * std::sin((y + o.y()) / wl * 2 * kPi);
                sy = y + amt * std::sin((x + o.x()) / wl * 2 * kPi);
                return true;
            });
        });
    add("Distort", "spherize", "Spherize…", {P("amount", "Amount", -100, 100, 100, " %"), C("mode", "Mode", {"Normal", "Horizontal only", "Vertical only"})},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const double amt = num(p, "amount", 100) / 100.0;
            const int mode = int(num(p, "mode"));
            const double cx = img.width() / 2.0, cy = img.height() / 2.0;
            displace(img, [=](double x, double y, double& sx, double& sy) {
                double dx = (x - cx) / cx, dy = (y - cy) / cy;
                if (mode == 1) dy = 0;
                if (mode == 2) dx = 0;
                const double d = std::hypot(dx, dy);
                if (d >= 1) {
                    sx = x;
                    sy = y;
                    return true;
                }
                // Refraction through a glass ball.
                const double z = std::sqrt(1 - d * d);
                const double k = amt >= 0 ? (1 - amt) + amt * (std::asin(d) / (kPi / 2)) / std::max(1e-6, d) * (1 - z * 0.0)
                                          : 1 + (-amt) * (d - std::sin(d * kPi / 2)) / std::max(1e-6, d);
                const double kk = amt >= 0 ? (1 - amt) + amt * (d > 1e-6 ? std::asin(d) / (kPi / 2) / d : 1.0) : k;
                sx = mode == 2 ? x : cx + dx * kk * cx;
                sy = mode == 1 ? y : cy + dy * kk * cy;
                return true;
            });
        });
    add("Distort", "twirl", "Twirl…", {P("angle", "Angle", -999, 999, 50, "°")},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const double ang = num(p, "angle", 50) * kPi / 180.0;
            const double cx = img.width() / 2.0, cy = img.height() / 2.0, rad = std::min(cx, cy);
            displace(img, [=](double x, double y, double& sx, double& sy) {
                const double dx = x - cx, dy = y - cy, d = std::hypot(dx, dy);
                if (d >= rad)
                    return false;
                const double a = ang * (1 - d / rad);
                sx = cx + dx * std::cos(a) - dy * std::sin(a);
                sy = cy + dx * std::sin(a) + dy * std::cos(a);
                return true;
            });
        });
    add("Distort", "wave", "Wave…", {P("wavelength", "Wavelength", 2, 999, 60, " px"), P("amplitude", "Amplitude", 0, 999, 12, " px"),
                                    C("type", "Type", {"Sine", "Triangle", "Square"}), P("xscale", "Horizontal Scale", 0, 100, 100, " %"),
                                    P("yscale", "Vertical Scale", 0, 100, 100, " %")},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const double wl = num(p, "wavelength", 60), amp = num(p, "amplitude", 12);
            const int type = int(num(p, "type"));
            const double xs = num(p, "xscale", 100) / 100.0, ys = num(p, "yscale", 100) / 100.0;
            const QPoint o = c.offset;
            auto wave = [type](double t) {
                t = t - std::floor(t);
                if (type == 1) return t < 0.5 ? 4 * t - 1 : 3 - 4 * t;
                if (type == 2) return t < 0.5 ? 1.0 : -1.0;
                return std::sin(t * 2 * kPi);
            };
            displace(img, [=](double x, double y, double& sx, double& sy) {
                sx = x + amp * xs * wave((y + o.y()) / wl);
                sy = y + amp * ys * wave((x + o.x()) / wl + 0.25);
                return true;
            });
        });
    add("Distort", "zigzag", "ZigZag…", {P("amount", "Amount", -100, 100, 10), P("ridges", "Ridges", 1, 20, 5)},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const double amt = num(p, "amount", 10) / 100.0, ridges = num(p, "ridges", 5);
            const double cx = img.width() / 2.0, cy = img.height() / 2.0, rad = std::min(cx, cy);
            displace(img, [=](double x, double y, double& sx, double& sy) {
                const double dx = x - cx, dy = y - cy, d = std::hypot(dx, dy);
                if (d >= rad)
                    return false;
                const double a = amt * std::sin(d / rad * ridges * 2 * kPi) * (1 - d / rad) * 2;
                sx = cx + dx * std::cos(a) - dy * std::sin(a);
                sy = cy + dx * std::sin(a) + dy * std::cos(a);
                return true;
            });
        });

    // ---- Noise
    add("Noise", "addNoise", "Add Noise…", {P("amount", "Amount", 0.1, 400, 12.5, " %", 1), C("distribution", "Distribution", {"Uniform", "Gaussian"}, 1),
                                           B("mono", "Monochromatic", false), S()},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const float amt = float(num(p, "amount", 12.5) / 100.0);
            const bool gauss = int(num(p, "distribution", 1)) == 1, mono = p.value("mono").toBool();
            const quint32 seed = seedOf(p);
            const int ox = c.offset.x(), oy = c.offset.y();
            perPixel(img, [=](float& r, float& g, float& b, int x, int y) {
                Rng rng(seed, x + ox, y + oy);
                auto n = [&] { return (gauss ? rng.gauss() : rng.uni() * 2.f - 1.f) * amt; };
                if (mono) {
                    const float v = n();
                    r += v;
                    g += v;
                    b += v;
                } else {
                    r += n();
                    g += n();
                    b += n();
                }
            });
        });
    add("Noise", "despeckle", "Despeckle", {}, [](QImage& img, const QJsonObject&, const Context&) {
        // Blurs everything except the edges.
        const FImg orig = toF(img);
        FImg bl = orig;
        blurF(bl, 1.0);
        FImg out = orig;
        for (int y = 0; y < orig.h; ++y)
            for (int x = 0; x < orig.w; ++x) {
                const float* a = orig.px(std::max(0, x - 1), y);
                const float* b = orig.px(std::min(orig.w - 1, x + 1), y);
                const float* c = orig.px(x, std::max(0, y - 1));
                const float* d = orig.px(x, std::min(orig.h - 1, y + 1));
                const float edge = std::abs(lumf(a[0], a[1], a[2]) - lumf(b[0], b[1], b[2]))
                                   + std::abs(lumf(c[0], c[1], c[2]) - lumf(d[0], d[1], d[2]));
                const float k = std::clamp(edge * 4.f, 0.f, 1.f);
                for (int ch = 0; ch < 4; ++ch)
                    out.px(x, y)[ch] = bl.px(x, y)[ch] * (1 - k) + orig.px(x, y)[ch] * k;
            }
        fromF(out, img);
    });
    add("Noise", "dustScratches", "Dust & Scratches…", {P("radius", "Radius", 1, 100, 1, " px"), P("threshold", "Threshold", 0, 255, 0, " levels")},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const QImage orig = img.copy();
            rankFilter(img, int(num(p, "radius", 1)), 0);
            const int thr = int(num(p, "threshold"));
            if (thr <= 0)
                return;
            for (int y = 0; y < img.height(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                const QRgb* s = reinterpret_cast<const QRgb*>(orig.constScanLine(y));
                for (int x = 0; x < img.width(); ++x)
                    if (std::abs(qGray(o[x]) - qGray(s[x])) < thr)
                        o[x] = s[x];
            }
        });
    add("Noise", "median", "Median…", {P("radius", "Radius", 1, 100, 1, " px")},
        [](QImage& img, const QJsonObject& p, const Context&) { rankFilter(img, int(num(p, "radius", 1)), 0); });
    add("Noise", "reduceNoise", "Reduce Noise…", {P("strength", "Strength", 0, 10, 6), P("details", "Preserve Details", 0, 100, 60, " %"),
                                                 P("color", "Reduce Color Noise", 0, 100, 45, " %")},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const FImg orig = toF(img);
            FImg bl = orig;
            blurF(bl, 0.4 + num(p, "strength", 6) * 0.25);
            FImg cbl = orig;
            blurF(cbl, 2.5);
            const float keep = float(num(p, "details", 60) / 100.0), colorK = float(num(p, "color", 45) / 100.0);
            FImg out = orig;
            for (int y = 0; y < orig.h; ++y)
                for (int x = 0; x < orig.w; ++x) {
                    const float* o = orig.px(x, y);
                    const float* b = bl.px(x, y);
                    const float* cb = cbl.px(x, y);
                    float* d = out.px(x, y);
                    const float detail = std::abs(lumf(o[0], o[1], o[2]) - lumf(b[0], b[1], b[2])) * 8.f;
                    const float k = std::clamp(detail * keep, 0.f, 1.f);
                    for (int c = 0; c < 3; ++c)
                        d[c] = b[c] * (1 - k) + o[c] * k;
                    // Colour noise: take the colour from a wider blur, keep the brightness.
                    const float L = lumf(d[0], d[1], d[2]), Lc = lumf(cb[0], cb[1], cb[2]);
                    for (int c = 0; c < 3; ++c)
                        d[c] = std::clamp(d[c] * (1 - colorK) + (cb[c] - Lc + L) * colorK, 0.f, d[3]);
                }
            fromF(out, img);
        });

    // ---- Pixelate
    add("Pixelate", "colorHalftone", "Color Halftone…", {P("radius", "Max. Radius", 4, 127, 8, " px")},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const int cell = int(num(p, "radius", 8)) * 2;
            // Each dot shows the average colour of its cell.
            QImage src = img.copy();
            {
                FImg f = toF(src);
                boxBlurF(f, std::max(1, cell / 2));
                fromF(f, src);
            }
            const double angles[3] = {108, 162, 90};
            QImage cover[3];
            for (int ch = 0; ch < 3; ++ch) {
                // Ink coverage of one screen (cyan for red, magenta for green, yellow for blue).
                cover[ch] = QImage(img.size(), QImage::Format_ARGB32_Premultiplied);
                cover[ch].fill(Qt::black);
                QPainter pt(&cover[ch]);
                pt.setRenderHint(QPainter::Antialiasing);
                pt.setPen(Qt::NoPen);
                pt.setBrush(Qt::white);
                QTransform t;
                t.rotate(angles[ch]);
                const QTransform inv = t.inverted();
                const QRectF bounds = inv.mapRect(QRectF(src.rect()).translated(c.offset));
                for (double gy = std::floor(bounds.top() / cell) * cell; gy < bounds.bottom() + cell; gy += cell)
                    for (double gx = std::floor(bounds.left() / cell) * cell; gx < bounds.right() + cell; gx += cell) {
                        const QPointF centre = t.map(QPointF(gx + cell / 2.0, gy + cell / 2.0)) - QPointF(c.offset);
                        if (centre.x() < -cell || centre.y() < -cell || centre.x() > src.width() + cell || centre.y() > src.height() + cell)
                            continue;
                        const int sx = std::clamp(int(centre.x()), 0, src.width() - 1), sy = std::clamp(int(centre.y()), 0, src.height() - 1);
                        const QRgb px = qUnpremultiply(src.pixel(sx, sy));
                        const int v = ch == 0 ? qRed(px) : ch == 1 ? qGreen(px) : qBlue(px);
                        const double r = std::sqrt(1.0 - v / 255.0) * cell * 0.72;
                        if (r > 0.05)
                            pt.drawEllipse(centre, r, r);
                    }
            }
            for (int y = 0; y < img.height(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                const QRgb* c0 = reinterpret_cast<const QRgb*>(cover[0].constScanLine(y));
                const QRgb* c1 = reinterpret_cast<const QRgb*>(cover[1].constScanLine(y));
                const QRgb* c2 = reinterpret_cast<const QRgb*>(cover[2].constScanLine(y));
                for (int x = 0; x < img.width(); ++x) {
                    const int a = qAlpha(o[x]);
                    o[x] = qRgba((255 - qRed(c0[x])) * a / 255, (255 - qRed(c1[x])) * a / 255, (255 - qRed(c2[x])) * a / 255, a);
                }
            }
        });
    auto cells = [](QImage& img, int cell, quint32 seed, const QPoint& off, bool pointillize, const QColor& bg) {
        // Voronoi cells from jittered grid points (in document coordinates).
        const QImage src = img.copy();
        auto pointOf = [cell, seed](int gx, int gy) {
            Rng rng(seed, gx, gy);
            const double ux = 0.1 + 0.8 * rng.uni(), uy = 0.1 + 0.8 * rng.uni();
            return QPointF((gx + ux) * cell, (gy + uy) * cell);
        };
        for (int y = 0; y < img.height(); ++y) {
            QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = 0; x < img.width(); ++x) {
                const double dx = x + off.x() + 0.5, dy = y + off.y() + 0.5;
                const int gx = int(std::floor(dx / cell)), gy = int(std::floor(dy / cell));
                double best = 1e18;
                QPointF bp;
                for (int j = -1; j <= 1; ++j)
                    for (int i = -1; i <= 1; ++i) {
                        const QPointF q = pointOf(gx + i, gy + j);
                        const double d = (q.x() - dx) * (q.x() - dx) + (q.y() - dy) * (q.y() - dy);
                        if (d < best) {
                            best = d;
                            bp = q;
                        }
                    }
                const int sx = std::clamp(int(bp.x()) - off.x(), 0, src.width() - 1);
                const int sy = std::clamp(int(bp.y()) - off.y(), 0, src.height() - 1);
                QRgb c = src.pixel(sx, sy);
                if (pointillize && std::sqrt(best) > cell * 0.42) {
                    const int a = qAlpha(o[x]);
                    c = qRgba(bg.red() * a / 255, bg.green() * a / 255, bg.blue() * a / 255, a);
                }
                if (qAlpha(o[x]))
                    o[x] = qRgba(qRed(c), qGreen(c), qBlue(c), qAlpha(c));
            }
        }
    };
    add("Pixelate", "crystallize", "Crystallize…", {P("cell", "Cell Size", 3, 300, 10), S()},
        [cells](QImage& img, const QJsonObject& p, const Context& c) {
            cells(img, int(num(p, "cell", 10)), seedOf(p), c.offset, false, c.background);
        });
    {
        QStringList palettes{"The picture's own colors"};
        for (const PixelArt::Palette& p : PixelArt::palettes())
            palettes << p.name;
        add("Pixelate", "pixelArt", "Pixel Art…", {P("cell", "Pixel Size", 2, 64, 8), C("palette", "Colors", palettes), P("colors", "Number of Colors", 2, 64, 16),
                                                   P("dither", "Dither", 0, 100, 25, " %"), P("contrast", "Contrast", 0, 100, 20)},
            [](QImage& img, const QJsonObject& p, const Context& c) {
                const int cell = std::max(2, int(num(p, "cell", 8)));
                // One color for every square; the squares keep their places when only a part is drawn.
                const int ox = ((c.offset.x() % cell) + cell) % cell, oy = ((c.offset.y() % cell) + cell) % cell;
                const int w = (img.width() + ox + cell - 1) / cell, h = (img.height() + oy + cell - 1) / cell;
                QImage tiny(w, h, QImage::Format_ARGB32);
                const double boost = 1 + num(p, "contrast", 20) / 100;
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x) {
                        const QRect r = QRect(x * cell - ox, y * cell - oy, cell, cell) & img.rect();
                        qint64 s[4] = {0, 0, 0, 0};
                        for (int py = r.top(); py <= r.bottom(); ++py) {
                            const QRgb* l = reinterpret_cast<const QRgb*>(img.constScanLine(py));
                            for (int px = r.left(); px <= r.right(); ++px) {
                                s[0] += qRed(l[px]);
                                s[1] += qGreen(l[px]);
                                s[2] += qBlue(l[px]);
                                s[3] += qAlpha(l[px]);
                            }
                        }
                        const double n = double(std::max(1, r.width() * r.height()));
                        if (s[3] / n < 128) {
                            tiny.setPixel(x, y, 0);
                            continue;
                        }
                        int v[3];
                        for (int k = 0; k < 3; ++k)
                            v[k] = std::clamp(int((double(s[k]) * 255 / double(s[3]) - 128) * boost + 128), 0, 255);
                        tiny.setPixel(x, y, qRgb(v[0], v[1], v[2]));
                    }
                const int which = int(num(p, "palette"));
                const auto& ready = PixelArt::palettes();
                const std::vector<QRgb> colors = which > 0 && which <= int(ready.size()) ? ready[size_t(which - 1)].colors : PixelArt::colorsOf(tiny, int(num(p, "colors", 16)));
                static constexpr int kOrder[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
                const double spread = num(p, "dither", 25) / 100 * 512 / std::cbrt(double(std::max<size_t>(2, colors.size()))) / 2;
                const int gx = (c.offset.x() - ox) / cell, gy = (c.offset.y() - oy) / cell;
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x) {
                        const QRgb q = tiny.pixel(x, y);
                        if (!qAlpha(q) || colors.empty())
                            continue;
                        const int add = int((kOrder[(y + gy) & 3][(x + gx) & 3] / 15.0 - 0.5) * spread);
                        tiny.setPixel(x, y, PixelArt::nearest(qRgb(std::clamp(qRed(q) + add, 0, 255), std::clamp(qGreen(q) + add, 0, 255), std::clamp(qBlue(q) + add, 0, 255)), colors));
                    }
                for (int y = 0; y < img.height(); ++y) {
                    QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                    const QRgb* t = reinterpret_cast<const QRgb*>(tiny.constScanLine((y + oy) / cell));
                    for (int x = 0; x < img.width(); ++x)
                        o[x] = t[(x + ox) / cell];
                }
            });
    }
    add("Pixelate", "fragment", "Fragment", {}, [](QImage& img, const QJsonObject&, const Context&) {
        // Four offset copies averaged.
        const FImg src = toF(img);
        FImg dst = src;
        const int o[4][2] = {{-4, -4}, {4, -4}, {-4, 4}, {4, 4}};
        parallelRows(src.h, [&](int y) {
            for (int x = 0; x < src.w; ++x) {
                float acc[4] = {0, 0, 0, 0};
                for (const auto& d : o) {
                    const float* p = src.px(std::clamp(x + d[0], 0, src.w - 1), std::clamp(y + d[1], 0, src.h - 1));
                    for (int c = 0; c < 4; ++c)
                        acc[c] += p[c] / 4;
                }
                std::copy(acc, acc + 4, dst.px(x, y));
            }
        });
        fromF(dst, img);
    });
    add("Pixelate", "mezzotint", "Mezzotint…", {C("type", "Type", {"Fine Dots", "Medium Dots", "Coarse Dots", "Short Lines", "Long Lines", "Short Strokes"}), S()},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const int type = int(num(p, "type"));
            const quint32 seed = seedOf(p);
            const int ox = c.offset.x(), oy = c.offset.y();
            const int sizes[] = {1, 2, 3, 1, 1, 1};
            const int len[] = {1, 1, 1, 4, 12, 3};
            const int s = sizes[std::clamp(type, 0, 5)], l = len[std::clamp(type, 0, 5)];
            perPixel(img, [=](float& r, float& g, float& b, int x, int y) {
                // A random threshold per dot / line segment and channel.
                const int gx = (x + ox) / (s * (type >= 3 ? l : 1)), gy = (y + oy) / s;
                auto thr = [&](int ch) {
                    return Rng(seed, gx, gy, ch).uni();
                };
                r = r > thr(0) ? 1.f : 0.f;
                g = g > thr(1) ? 1.f : 0.f;
                b = b > thr(2) ? 1.f : 0.f;
            });
        });
    add("Pixelate", "mosaic", "Mosaic…", {P("cell", "Cell Size", 2, 200, 8, " square")},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const int cell = int(num(p, "cell", 8));
            const int ox = ((c.offset.x() % cell) + cell) % cell, oy = ((c.offset.y() % cell) + cell) % cell;
            for (int by = -oy; by < img.height(); by += cell)
                for (int bx = -ox; bx < img.width(); bx += cell) {
                    const QRect r = QRect(bx, by, cell, cell) & img.rect();
                    double s[4] = {0, 0, 0, 0};
                    int n = 0;
                    for (int y = r.top(); y <= r.bottom(); ++y)
                        for (int x = r.left(); x <= r.right(); ++x) {
                            const QRgb q = reinterpret_cast<const QRgb*>(img.constScanLine(y))[x];
                            s[0] += qRed(q); s[1] += qGreen(q); s[2] += qBlue(q); s[3] += qAlpha(q);
                            ++n;
                        }
                    if (!n)
                        continue;
                    const QRgb avg = qRgba(int(s[0] / n), int(s[1] / n), int(s[2] / n), int(s[3] / n));
                    for (int y = r.top(); y <= r.bottom(); ++y)
                        for (int x = r.left(); x <= r.right(); ++x)
                            reinterpret_cast<QRgb*>(img.scanLine(y))[x] = avg;
                }
        });
    add("Pixelate", "pointillize", "Pointillize…", {P("cell", "Cell Size", 3, 300, 5), S()},
        [cells](QImage& img, const QJsonObject& p, const Context& c) {
            cells(img, int(num(p, "cell", 5)), seedOf(p), c.offset, true, c.background);
        }).usesColors = true;

    // ---- Render
    add("Render", "clouds", "Clouds", {S()}, [](QImage& img, const QJsonObject& p, const Context& c) {
        const Noise n(seedOf(p));
        const QColor fg = c.foreground, bg = c.background;
        const double base = std::max(c.docSize.width(), c.docSize.height()) / 3.0;
        for (int y = 0; y < img.height(); ++y) {
            QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = 0; x < img.width(); ++x) {
                const float v = std::clamp((n.fractal(x + c.offset.x(), y + c.offset.y(), 8, base) - 0.5f) * 1.6f + 0.5f, 0.f, 1.f);
                o[x] = mixColor(fg, bg, v);
            }
        }
    }).usesColors = true;
    add("Render", "differenceClouds", "Difference Clouds", {S()}, [](QImage& img, const QJsonObject& p, const Context& c) {
        const Noise n(seedOf(p));
        const QColor fg = c.foreground, bg = c.background;
        const double base = std::max(c.docSize.width(), c.docSize.height()) / 3.0;
        for (int y = 0; y < img.height(); ++y) {
            QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = 0; x < img.width(); ++x) {
                const float v = std::clamp((n.fractal(x + c.offset.x(), y + c.offset.y(), 8, base) - 0.5f) * 1.6f + 0.5f, 0.f, 1.f);
                const QRgb cl = mixColor(fg, bg, v);
                const int a = qAlpha(o[x]);
                if (!a)
                    continue;
                const QRgb u = qUnpremultiply(o[x]);
                o[x] = qPremultiply(qRgba(std::abs(qRed(u) - qRed(cl)), std::abs(qGreen(u) - qGreen(cl)),
                                          std::abs(qBlue(u) - qBlue(cl)), a));
            }
        }
    }).usesColors = true;
    add("Render", "fibers", "Fibers…", {P("variance", "Variance", 1, 64, 16), P("strength", "Strength", 1, 64, 4), S()},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const Noise n(seedOf(p));
            const double variance = num(p, "variance", 16), strength = num(p, "strength", 4);
            for (int y = 0; y < img.height(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                for (int x = 0; x < img.width(); ++x) {
                    const double fx = (x + c.offset.x()) * strength / 4.0, fy = (y + c.offset.y()) / (strength * 6.0);
                    const float v = std::clamp(n.fractal(fx, fy * 64.0 / variance, 4, 3.0) * 1.4f - 0.2f, 0.f, 1.f);
                    o[x] = mixColor(c.foreground, c.background, v);
                }
            }
        }).usesColors = true;
    add("Render", "lensFlare", "Lens Flare…", {P("brightness", "Brightness", 10, 300, 100, " %"), P("cx", "Flare Center X", 0, 100, 30, " %"),
                                              P("cy", "Flare Center Y", 0, 100, 30, " %"),
                                              C("lens", "Lens Type", {"50-300mm Zoom", "35mm Prime", "105mm Prime", "Movie Prime"})},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const double br = num(p, "brightness", 100) / 100.0;
            const QPointF centre(num(p, "cx", 30) / 100.0 * c.docSize.width() - c.offset.x(),
                                 num(p, "cy", 30) / 100.0 * c.docSize.height() - c.offset.y());
            const QPointF mid(c.docSize.width() / 2.0 - c.offset.x(), c.docSize.height() / 2.0 - c.offset.y());
            const int lens = int(num(p, "lens"));
            const double scale = std::max(c.docSize.width(), c.docSize.height()) / 1000.0;
            QImage flare(img.size(), QImage::Format_ARGB32_Premultiplied);
            flare.fill(Qt::black);
            QPainter pt(&flare);
            pt.setRenderHint(QPainter::Antialiasing);
            pt.setCompositionMode(QPainter::CompositionMode_Plus);
            pt.setPen(Qt::NoPen);
            auto glow = [&](const QPointF& at, double r, QColor col, double a) {
                QRadialGradient g(at, r);
                col.setAlphaF(std::clamp(a * br, 0.0, 1.0));
                g.setColorAt(0, col);
                QColor e = col;
                e.setAlpha(0);
                g.setColorAt(1, e);
                pt.setBrush(g);
                pt.drawEllipse(at, r, r);
            };
            glow(centre, 260 * scale, QColor(255, 230, 190), 0.55);
            glow(centre, 60 * scale, QColor(255, 255, 255), 1.0);
            // Streaks.
            if (lens != 2) {
                for (int i = 0; i < (lens == 3 ? 2 : 6); ++i) {
                    pt.save();
                    pt.translate(centre);
                    pt.rotate(i * (lens == 3 ? 90 : 30) + 15);
                    QLinearGradient g(QPointF(-300 * scale, 0), QPointF(300 * scale, 0));
                    g.setColorAt(0, QColor(255, 255, 255, 0));
                    g.setColorAt(0.5, QColor(255, 255, 240, int(120 * std::min(1.0, br))));
                    g.setColorAt(1, QColor(255, 255, 255, 0));
                    pt.setBrush(g);
                    pt.drawRect(QRectF(-300 * scale, -1.2 * scale, 600 * scale, 2.4 * scale));
                    pt.restore();
                }
            }
            // Ghost rings along the line through the centre of the image.
            const QPointF dir = mid - centre;
            const double ghosts[][3] = {{0.6, 18, 0.25}, {1.1, 40, 0.15}, {1.5, 12, 0.3}, {1.8, 70, 0.12}, {2.2, 30, 0.2}};
            const QColor tint[] = {QColor(120, 255, 160), QColor(120, 160, 255), QColor(255, 170, 120), QColor(200, 120, 255), QColor(255, 255, 140)};
            for (int i = 0; i < 5; ++i)
                glow(centre + dir * ghosts[i][0], ghosts[i][1] * scale, tint[i], ghosts[i][2]);
            pt.end();
            for (int y = 0; y < img.height(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                const QRgb* f = reinterpret_cast<const QRgb*>(flare.constScanLine(y));
                for (int x = 0; x < img.width(); ++x) {
                    const int a = qAlpha(o[x]);
                    if (!a)
                        continue;
                    // Screen blend.
                    auto scr = [a](int base, int add) { const int b = base * 255 / a; return (255 - (255 - b) * (255 - add) / 255) * a / 255; };
                    o[x] = qRgba(scr(qRed(o[x]), qRed(f[x])), scr(qGreen(o[x]), qGreen(f[x])), scr(qBlue(o[x]), qBlue(f[x])), a);
                }
            }
        });
    add("Render", "normalMap", "Normal Map…", {P("strength", "Strength", 0.1, 20, 2, "", 1), P("blur", "Blur Height", 0, 20, 0, " px", 1),
                                              C("format", "Format", {"OpenGL (Y+)", "DirectX (Y-)"}), B("invert", "Invert Height", false)},
        [](QImage& img, const QJsonObject& p, const Context&) {
            // The image's brightness is treated as a height map.
            QImage src = img.copy();
            if (num(p, "blur") > 0) {
                FImg f = toF(src);
                blurF(f, num(p, "blur"));
                fromF(f, src);
            }
            std::vector<float> h = heights(src);
            if (p.value("invert").toBool())
                for (float& v : h)
                    v = 1 - v;
            const float s = float(num(p, "strength", 2));
            const bool dx = int(num(p, "format")) == 1;
            const int w = img.width(), hh = img.height();
            auto H = [&](int x, int y) { return h[size_t(std::clamp(y, 0, hh - 1)) * w + size_t(std::clamp(x, 0, w - 1))]; };
            for (int y = 0; y < hh; ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                for (int x = 0; x < w; ++x) {
                    // Sobel slopes.
                    const float gx = (H(x + 1, y - 1) + 2 * H(x + 1, y) + H(x + 1, y + 1)) - (H(x - 1, y - 1) + 2 * H(x - 1, y) + H(x - 1, y + 1));
                    const float gy = (H(x - 1, y + 1) + 2 * H(x, y + 1) + H(x + 1, y + 1)) - (H(x - 1, y - 1) + 2 * H(x, y - 1) + H(x + 1, y - 1));
                    float nx = -gx * s, ny = gy * s, nz = 1.f;
                    if (dx)
                        ny = -ny;
                    const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
                    nx /= len; ny /= len; nz /= len;
                    const int a = qAlpha(o[x]) ? 255 : 0;
                    if (!a) continue;
                    o[x] = qRgb(to8(nx * 0.5f + 0.5f), to8(ny * 0.5f + 0.5f), to8(nz * 0.5f + 0.5f));
                }
            }
        });
    // Filter > 3D: turn a picture into texture maps for 3D programs and games.
    add("3D", "generateBumpMap", "Generate Bump (Height) Map…",
        {P("blur", "Blur", 0, 20, 1, " px", 1), P("detail", "Detail Scale", 0, 100, 50, " %"),
         P("contrast", "Contrast", -100, 100, 0, " %"), B("invert", "Invert Height", false)},
        [](QImage& img, const QJsonObject& p, const Context&) {
            std::vector<float> h = heights(img);
            const int w = img.width(), hh = img.height();
            FImg f = toF(img);
            for (size_t i = 0; i < h.size(); ++i)
                { f.d[i * 4] = f.d[i * 4 + 1] = f.d[i * 4 + 2] = h[i]; f.d[i * 4 + 3] = 1.f; }
            FImg smooth = f;
            if (num(p, "blur") > 0)
                blurF(smooth, num(p, "blur"));
            // Detail: bring back fine structure lost to the blur and to large-scale shading.
            FImg broad = f;
            blurF(broad, std::max(2.0, std::min(w, hh) / 40.0));
            const float detail = float(num(p, "detail", 50) / 100.0);
            const float contrast = float(1.0 + num(p, "contrast") / 100.0);
            const bool inv = p.value("invert").toBool();
            for (int y = 0; y < hh; ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                for (int x = 0; x < w; ++x) {
                    const size_t i = (size_t(y) * w + x) * 4;
                    float v = smooth.d[i] + (f.d[i] - broad.d[i]) * detail;
                    v = (v - 0.5f) * contrast + 0.5f;
                    if (inv)
                        v = 1 - v;
                    const int a = qAlpha(o[x]);
                    if (!a)
                        continue;
                    const int g = to8(v);
                    o[x] = qRgb(g, g, g);
                }
            }
        });
    add("3D", "generateNormalMap", "Generate Normal Map…",
        {P("blur", "Blur", 0, 20, 1, " px", 1), P("detail", "Detail Scale", 1, 100, 50, " %"),
         C("format", "Format", {"OpenGL (Y+)", "DirectX (Y-)"}), B("invert", "Invert Height", false)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            QJsonObject q;
            q["strength"] = num(p, "detail", 50) / 10.0;
            q["blur"] = num(p, "blur", 1);
            q["format"] = num(p, "format");
            q["invert"] = p.value("invert").toBool();
            Filters::run("normalMap", img, q, c);
        });
    add("Render", "bumpMap", "Bump Map Lighting…", {A("angle", "Light Angle", 135), P("elevation", "Light Elevation", 5, 90, 45, "°"),
                                                   P("depth", "Depth", 1, 50, 8), P("blur", "Blur Height", 0, 20, 1, " px", 1),
                                                   P("ambient", "Ambient", 0, 100, 40, " %")},
        [](QImage& img, const QJsonObject& p, const Context&) {
            // Lights the image as if its brightness were bumps on the surface.
            QImage src = img.copy();
            FImg f = toF(src);
            blurF(f, num(p, "blur", 1));
            fromF(f, src);
            const std::vector<float> h = heights(src);
            const double ang = num(p, "angle", 135) * kPi / 180, el = num(p, "elevation", 45) * kPi / 180;
            const float lx = float(std::cos(ang) * std::cos(el)), ly = float(-std::sin(ang) * std::cos(el)), lz = float(std::sin(el));
            const float depth = float(num(p, "depth", 8)), amb = float(num(p, "ambient", 40) / 100.0);
            const int w = img.width(), hh = img.height();
            auto H = [&](int x, int y) { return h[size_t(std::clamp(y, 0, hh - 1)) * w + size_t(std::clamp(x, 0, w - 1))]; };
            perPixel(img, [&](float& r, float& g, float& b, int x, int y) {
                const float gx = (H(x + 1, y) - H(x - 1, y)) * depth, gy = (H(x, y + 1) - H(x, y - 1)) * depth;
                float nx = -gx, ny = -gy, nz = 1;
                const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
                const float d = std::max(0.f, (nx * lx + ny * ly + nz * lz) / len);
                const float k = amb + (1 - amb) * d / std::max(0.05f, lz);
                r *= k;
                g *= k;
                b *= k;
            });
        });

    // ---- Sharpen
    add("Sharpen", "sharpen", "Sharpen", {}, [](QImage& img, const QJsonObject&, const Context&) {
        const float k[9] = {0, -0.25f, 0, -0.25f, 2.f, -0.25f, 0, -0.25f, 0};
        convolve3(img, k);
    });
    add("Sharpen", "sharpenEdges", "Sharpen Edges", {}, [](QImage& img, const QJsonObject&, const Context&) { unsharp(img, 0.6, 1.0, 8); });
    add("Sharpen", "sharpenMore", "Sharpen More", {}, [](QImage& img, const QJsonObject&, const Context&) {
        const float k[9] = {-0.25f, -0.5f, -0.25f, -0.5f, 4.f, -0.5f, -0.25f, -0.5f, -0.25f};
        convolve3(img, k);
    });
    add("Sharpen", "smartSharpen", "Smart Sharpen…", {P("amount", "Amount", 1, 500, 200, " %"), P("radius", "Radius", 0.1, 64, 1, " px", 1),
                                                     P("noise", "Reduce Noise", 0, 100, 10, " %")},
        [](QImage& img, const QJsonObject& p, const Context&) {
            if (num(p, "noise", 10) > 0) {
                FImg f = toF(img);
                FImg b = f;
                blurF(b, 0.6);
                const float k = float(num(p, "noise", 10) / 100.0);
                for (size_t i = 0; i < f.d.size(); ++i)
                    f.d[i] = f.d[i] * (1 - k) + b.d[i] * k;
                fromF(f, img);
            }
            unsharp(img, num(p, "amount", 200) / 100.0, num(p, "radius", 1) * 0.7, 0);
        });
    add("Sharpen", "unsharpMask", "Unsharp Mask…", {P("amount", "Amount", 1, 500, 100, " %"), P("radius", "Radius", 0.1, 250, 1, " px", 1),
                                                   P("threshold", "Threshold", 0, 255, 0, " levels")},
        [](QImage& img, const QJsonObject& p, const Context&) {
            unsharp(img, num(p, "amount", 100) / 100.0, num(p, "radius", 1), int(num(p, "threshold")));
        });

    add("Sharpen", "waveletSharpen", "Wavelet Sharpen…",
        {P("fine", "Fine Detail", 0, 300, 100, " %"), P("medium", "Medium Detail", 0, 300, 60, " %"),
         P("coarse", "Coarse Detail", 0, 300, 20, " %"), P("radius", "Base Radius", 0.5, 8, 1, " px", 1),
         P("threshold", "Noise Threshold", 0, 50, 2, " levels")},
        [](QImage& img, const QJsonObject& p, const Context&) {
            // Splits the picture into detail layers at three sizes (each blur twice the last) and
            // adds each back with its own strength; tiny differences (noise) are left alone.
            FImg f = toF(img);
            const double r0 = num(p, "radius", 1);
            const float amounts[3] = {float(num(p, "fine", 100) / 100.0), float(num(p, "medium", 60) / 100.0),
                                      float(num(p, "coarse", 20) / 100.0)};
            const float thr = float(num(p, "threshold", 2) / 255.0);
            FImg prev = f;
            std::vector<float> add(f.d.size(), 0.f);
            for (int level = 0; level < 3; ++level) {
                FImg next = prev;
                blurF(next, r0 * double(1 << level));
                const float k = amounts[level];
                for (size_t i = 0; i < f.d.size(); ++i) {
                    if (i % 4 == 3)
                        continue; // leave alpha
                    float detail = prev.d[i] - next.d[i];
                    // Soft threshold: shrink small details towards zero.
                    const float a = std::fabs(detail);
                    detail = a <= thr ? 0.f : (detail > 0 ? a - thr : thr - a);
                    add[i] += detail * k;
                }
                prev = std::move(next);
            }
            for (size_t i = 0; i < f.d.size(); ++i)
                if (i % 4 != 3)
                    f.d[i] = std::clamp(f.d[i] + add[i], 0.f, f.d[i - i % 4 + 3]); // premultiplied: never above alpha
            fromF(f, img);
        });

    // ---- Stylize
    add("Stylize", "diffuse", "Diffuse…", {C("mode", "Mode", {"Normal", "Darken Only", "Lighten Only"}), S()},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const QImage src = img.copy();
            const int mode = int(num(p, "mode"));
            const quint32 seed = seedOf(p);
            for (int y = 0; y < img.height(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                for (int x = 0; x < img.width(); ++x) {
                    Rng rng(seed, x + c.offset.x(), y + c.offset.y());
                    const int dx = int(rng() % 5) - 2, dy = int(rng() % 5) - 2;
                    const QRgb q = src.pixel(std::clamp(x + dx, 0, img.width() - 1), std::clamp(y + dy, 0, img.height() - 1));
                    if (mode == 0 || (mode == 1 && qGray(q) < qGray(o[x])) || (mode == 2 && qGray(q) > qGray(o[x])))
                        o[x] = q;
                }
            }
        });
    add("Stylize", "emboss", "Emboss…", {A("angle", "Angle", 135), P("height", "Height", 1, 10, 3, " px"), P("amount", "Amount", 1, 500, 100, " %")},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const double ang = num(p, "angle", 135) * kPi / 180;
            const double hgt = num(p, "height", 3), amt = num(p, "amount", 100) / 100.0;
            const FImg src = toF(img);
            FImg dst = src;
            const double dx = std::cos(ang) * hgt, dy = -std::sin(ang) * hgt;
            parallelRows(src.h, [&](int y) {
                for (int x = 0; x < src.w; ++x) {
                    float a[4], b[4];
                    sampleF(src, x + 0.5 + dx, y + 0.5 + dy, a, 1);
                    sampleF(src, x + 0.5 - dx, y + 0.5 - dy, b, 1);
                    const float v = std::clamp(0.5f + (lumf(a[0], a[1], a[2]) - lumf(b[0], b[1], b[2])) * float(amt), 0.f, 1.f);
                    float* o = dst.px(x, y);
                    o[0] = o[1] = o[2] = v * o[3];
                }
            });
            fromF(dst, img);
        });
    add("Stylize", "findEdges", "Find Edges", {}, [](QImage& img, const QJsonObject&, const Context&) {
        const FImg src = toF(img);
        FImg dst = src;
        parallelRows(src.h, [&](int y) {
            for (int x = 0; x < src.w; ++x) {
                float* o = dst.px(x, y);
                for (int c = 0; c < 3; ++c) {
                    auto v = [&](int i, int j) {
                        const float* q = src.px(std::clamp(x + i, 0, src.w - 1), std::clamp(y + j, 0, src.h - 1));
                        return q[3] > 0 ? q[c] / q[3] : 1.f;
                    };
                    const float gx = v(1, -1) + 2 * v(1, 0) + v(1, 1) - v(-1, -1) - 2 * v(-1, 0) - v(-1, 1);
                    const float gy = v(-1, 1) + 2 * v(0, 1) + v(1, 1) - v(-1, -1) - 2 * v(0, -1) - v(1, -1);
                    o[c] = std::clamp(1.f - std::sqrt(gx * gx + gy * gy) * 0.5f, 0.f, 1.f) * o[3];
                }
            }
        });
        fromF(dst, img);
    });
    add("Stylize", "oilPaint", "Oil Paint…", {P("radius", "Stylization", 1, 10, 4), P("detail", "Cleanliness", 0, 10, 5)},
        [](QImage& img, const QJsonObject& p, const Context&) {
            // Kuwahara: each pixel takes the calmest of four neighbouring quadrants.
            const int r = int(num(p, "radius", 4));
            const FImg src = toF(img);
            FImg dst = src;
            parallelRows(src.h, [&](int y) {
                for (int x = 0; x < src.w; ++x) {
                    float best = 1e9f;
                    float mean[4] = {0, 0, 0, 0};
                    for (int q = 0; q < 4; ++q) {
                        const int x0 = q & 1 ? x : x - r, y0 = q & 2 ? y : y - r;
                        float s[4] = {0, 0, 0, 0}, s2 = 0;
                        int n = 0;
                        for (int j = 0; j <= r; ++j)
                            for (int i = 0; i <= r; ++i) {
                                const float* c = src.px(std::clamp(x0 + i, 0, src.w - 1), std::clamp(y0 + j, 0, src.h - 1));
                                for (int k = 0; k < 4; ++k)
                                    s[k] += c[k];
                                const float l = lumf(c[0], c[1], c[2]);
                                s2 += l * l;
                                ++n;
                            }
                        const float ml = lumf(s[0], s[1], s[2]) / n;
                        const float var = s2 / n - ml * ml;
                        if (var < best) {
                            best = var;
                            for (int k = 0; k < 4; ++k)
                                mean[k] = s[k] / n;
                        }
                    }
                    std::copy(mean, mean + 4, dst.px(x, y));
                }
            });
            fromF(dst, img);
            if (num(p, "detail", 5) > 0)
                unsharp(img, num(p, "detail", 5) / 10.0, 1.0, 0);
        });
    add("Stylize", "solarize", "Solarize", {}, [](QImage& img, const QJsonObject&, const Context&) {
        perPixel(img, [](float& r, float& g, float& b, int, int) {
            r = r > 0.5f ? 1 - r : r;
            g = g > 0.5f ? 1 - g : g;
            b = b > 0.5f ? 1 - b : b;
        });
    });
    add("Stylize", "tiles", "Tiles…", {P("number", "Number of Tiles", 1, 99, 10), P("offset", "Maximum Offset", 1, 99, 10, " %"),
                                      C("fill", "Fill Empty Area With", {"Background Color", "Foreground Color", "Inverse Image", "Unaltered Image"}), S()},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const QImage src = img.copy();
            const int count = int(num(p, "number", 10));
            const int tile = std::max(2, std::min(c.docSize.width(), c.docSize.height()) / count);
            const int maxOff = std::max(1, tile * int(num(p, "offset", 10)) / 100);
            const int fill = int(num(p, "fill"));
            const quint32 seed = seedOf(p);
            QPainter pt(&img);
            if (fill == 0 || fill == 1) {
                const QColor col = fill == 0 ? c.background : c.foreground;
                pt.setCompositionMode(QPainter::CompositionMode_SourceAtop);
                pt.fillRect(img.rect(), col);
            } else if (fill == 2) {
                QImage inv = src.copy();
                inv.invertPixels(QImage::InvertRgb);
                for (int y = 0; y < inv.height(); ++y) {
                    QRgb* l = reinterpret_cast<QRgb*>(inv.scanLine(y));
                    for (int x = 0; x < inv.width(); ++x) {
                        const int a = qAlpha(l[x]);
                        l[x] = qRgba(std::min(qRed(l[x]), a), std::min(qGreen(l[x]), a), std::min(qBlue(l[x]), a), a);
                    }
                }
                pt.setCompositionMode(QPainter::CompositionMode_Source);
                pt.drawImage(0, 0, inv);
            }
            pt.setCompositionMode(QPainter::CompositionMode_SourceOver);
            const int ox = ((c.offset.x() % tile) + tile) % tile, oy = ((c.offset.y() % tile) + tile) % tile;
            for (int ty = -oy; ty < img.height(); ty += tile)
                for (int tx = -ox; tx < img.width(); tx += tile) {
                    Rng rng(seed, tx + c.offset.x(), ty + c.offset.y());
                    const int dx = int(rng() % quint32(2 * maxOff + 1)) - maxOff, dy = int(rng() % quint32(2 * maxOff + 1)) - maxOff;
                    pt.drawImage(QPoint(tx + dx, ty + dy), src, QRect(tx, ty, tile, tile));
                }
        }).usesColors = true;
    add("Stylize", "traceContour", "Trace Contour…", {P("level", "Level", 0, 255, 128), C("edge", "Edge", {"Lower", "Upper"})},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const QImage src = img.copy();
            const int level = int(num(p, "level", 128));
            const bool upper = int(num(p, "edge")) == 1;
            for (int y = 0; y < img.height(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                for (int x = 0; x < img.width(); ++x) {
                    const QRgb a = qUnpremultiply(src.pixel(x, y));
                    const QRgb b = qUnpremultiply(src.pixel(std::min(x + 1, img.width() - 1), std::min(y + 1, img.height() - 1)));
                    int ch[3];
                    for (int c = 0; c < 3; ++c) {
                        const int va = c == 0 ? qRed(a) : c == 1 ? qGreen(a) : qBlue(a);
                        const int vb = c == 0 ? qRed(b) : c == 1 ? qGreen(b) : qBlue(b);
                        const bool edge = upper ? (va > level) != (vb > level) : (va < level) != (vb < level);
                        ch[c] = edge ? 0 : 255;
                    }
                    const int al = qAlpha(o[x]);
                    o[x] = qRgba(ch[0] * al / 255, ch[1] * al / 255, ch[2] * al / 255, al);
                }
            }
        });
    add("Stylize", "wind", "Wind…", {C("method", "Method", {"Wind", "Blast", "Stagger"}), C("direction", "Direction", {"From the Right", "From the Left"}), S()},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const int method = int(num(p, "method"));
            const bool fromRight = int(num(p, "direction")) == 0;
            const int maxLen = method == 1 ? 60 : method == 2 ? 30 : 20;
            const quint32 seed = seedOf(p);
            const QImage src = img.copy();
            const int w = img.width();
            for (int y = 0; y < img.height(); ++y) {
                const QRgb* s = reinterpret_cast<const QRgb*>(src.constScanLine(y));
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                Rng rng(seed, y + c.offset.y());
                for (int i = 1; i < w; ++i) {
                    const int x = fromRight ? w - 1 - i : i;
                    const int prev = fromRight ? x + 1 : x - 1;
                    // Streaks start at edges (big brightness changes) and fade out.
                    if (std::abs(qGray(s[x]) - qGray(s[prev])) > 30 && (rng() % 3) == 0) {
                        const int len = 2 + int(rng() % quint32(maxLen));
                        const QRgb from = s[prev];
                        for (int k = 0; k < len; ++k) {
                            const int xx = fromRight ? x - k : x + k;
                            if (xx < 0 || xx >= w)
                                break;
                            const float t = 1.f - k / float(len);
                            const QRgb cur = o[xx];
                            o[xx] = qRgba(int(qRed(cur) + (qRed(from) - qRed(cur)) * t * 0.7f), int(qGreen(cur) + (qGreen(from) - qGreen(cur)) * t * 0.7f),
                                          int(qBlue(cur) + (qBlue(from) - qBlue(cur)) * t * 0.7f), qAlpha(cur));
                            if (qRed(o[xx]) > qAlpha(o[xx]) || qGreen(o[xx]) > qAlpha(o[xx]) || qBlue(o[xx]) > qAlpha(o[xx]))
                                o[xx] = qRgba(std::min(qRed(o[xx]), qAlpha(o[xx])), std::min(qGreen(o[xx]), qAlpha(o[xx])),
                                              std::min(qBlue(o[xx]), qAlpha(o[xx])), qAlpha(o[xx]));
                        }
                    }
                }
            }
        });

    // ---- Other
    add("Other", "highPass", "High Pass…", {P("radius", "Radius", 0.1, 250, 10, " px", 1)},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const FImg orig = toF(img);
            FImg bl = orig;
            smartBlur(bl, num(p, "radius", 10) * 2);
            FImg out = orig;
            for (size_t i = 0; i < out.d.size(); i += 4) {
                const float a = orig.d[i + 3];
                for (int c = 0; c < 3; ++c)
                    out.d[i + c] = std::clamp(0.5f * a + (orig.d[i + c] - bl.d[i + c]), 0.f, a);
            }
            fromF(out, img);
        });
    add("Other", "maximum", "Maximum…", {P("radius", "Radius", 1, 100, 1, " px")},
        [](QImage& img, const QJsonObject& p, const Context&) { rankFilter(img, int(num(p, "radius", 1)), 2); });
    add("Other", "minimum", "Minimum…", {P("radius", "Radius", 1, 100, 1, " px")},
        [](QImage& img, const QJsonObject& p, const Context&) { rankFilter(img, int(num(p, "radius", 1)), 1); });
    add("Other", "offset", "Offset…", {P("h", "Horizontal", -30000, 30000, 0, " px right"), P("v", "Vertical", -30000, 30000, 0, " px down"),
                                      C("edge", "Undefined Areas", {"Set to Transparent", "Repeat Edge Pixels", "Wrap Around"}, 2)},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const int dx = int(num(p, "h")), dy = int(num(p, "v"));
            const int edge = int(num(p, "edge", 2));
            const QImage src = img.copy();
            const int w = img.width(), h = img.height();
            for (int y = 0; y < h; ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                for (int x = 0; x < w; ++x) {
                    int sx = x - dx, sy = y - dy;
                    if (sx < 0 || sy < 0 || sx >= w || sy >= h) {
                        if (edge == 0) {
                            o[x] = 0;
                            continue;
                        }
                        if (edge == 1) {
                            sx = std::clamp(sx, 0, w - 1);
                            sy = std::clamp(sy, 0, h - 1);
                        } else {
                            sx = ((sx % w) + w) % w;
                            sy = ((sy % h) + h) % h;
                        }
                    }
                    o[x] = src.pixel(sx, sy);
                }
            }
        });
    addGalleryFilters(v);
    addMoreFilters(v);
    addCorrectionFilters(v);
    addRemoveFilters(v);
    return v;
}

} // namespace

const std::vector<Def>& all()
{
    static const std::vector<Def> defs = build();
    return defs;
}

namespace {
std::vector<Def>& externalDefs()
{
    static std::vector<Def> defs;
    return defs;
}
} // namespace

void registerExternal(std::vector<Def> defs)
{
    externalDefs() = std::move(defs);
}

void addExternal(std::vector<Def> defs)
{
    for (Def& d : defs)
        externalDefs().push_back(std::move(d));
}

const std::vector<Def>& external()
{
    return externalDefs();
}

const Def* find(const QString& id)
{
    for (const Def& d : all())
        if (d.id == id)
            return &d;
    for (const Def& d : externalDefs())
        if (d.id == id)
            return &d;
    if (id.startsWith("py:"))
        return PyPlugins::filterDef(id);
    return nullptr;
}

QStringList menus()
{
    return {"3D", "Blur", "Blur Gallery", "Distort", "Noise", "Pixelate", "Render", "Sharpen", "Stylize", "Video", "Other"};
}

QJsonObject defaults(const Def& d)
{
    QJsonObject o;
    for (const Param& p : d.params) {
        if (p.type == Param::Bool)
            o[p.key] = p.def != 0;
        else if (p.type == Param::Color)
            o[p.key] = QColor::fromRgba(quint32(p.def)).name();
        else if (p.type == Param::Text || p.type == Param::File || p.type == Param::Folder)
            o[p.key] = p.text;
        else
            o[p.key] = p.def;
    }
    return o;
}

void run(const QString& id, QImage& img, const QJsonObject& params, const Context& c)
{
    const Def* d = find(id);
    if (!d || img.isNull())
        return;
    if (img.format() != QImage::Format_ARGB32_Premultiplied)
        img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QJsonObject p = defaults(*d);
    for (auto it = params.begin(); it != params.end(); ++it)
        p[it.key()] = it.value();
    d->run(img, p, c);
}

QJsonObject smartEntry(const Def& d, const QJsonObject& params, const Context& c)
{
    QJsonObject f;
    f["id"] = d.id;
    f["name"] = QString(d.name).remove("…");
    QJsonObject p = params;
    if (d.usesColors) {
        p["_fg"] = c.foreground.name();
        p["_bg"] = c.background.name();
    }
    p["_docW"] = c.docSize.width();
    p["_docH"] = c.docSize.height();
    f["params"] = p;
    f["enabled"] = true;
    f["opacity"] = 100;
    return f;
}

void installSmartFilterRunner()
{
    SmartObjects::setFilterRunner([](QImage& img, const QPoint& offset, const QJsonObject& filter) {
        const QJsonObject p = filter.value("params").toObject();
        Context c;
        c.offset = offset;
        c.docSize = QSize(int(p.value("_docW").toDouble(img.width())), int(p.value("_docH").toDouble(img.height())));
        if (p.contains("_fg"))
            c.foreground = QColor(p.value("_fg").toString());
        if (p.contains("_bg"))
            c.background = QColor(p.value("_bg").toString());
        run(filter.value("id").toString(), img, p, c);
    });
}

void gaussianBlur(QImage& img, double radius)
{
    run("gaussianBlur", img, QJsonObject{{"radius", radius}}, Context{img.size(), QPoint(), Qt::black, Qt::white});
}

QRgb sampleBilinear(const QImage& img, double x, double y, int edge)
{
    const FImg f = toF(img.copy(QRect(int(x) - 1, int(y) - 1, 3, 3)));
    float out[4];
    sampleF(f, x - (int(x) - 1), y - (int(y) - 1), out, edge);
    return qRgba(to8(out[0]), to8(out[1]), to8(out[2]), to8(out[3]));
}

} // namespace Filters
