// Batch D filters: Blur Gallery, Shape/Smart Blur, Shake Reduction, Adaptive Wide Angle, Lighting Effects,
// Displace, Shear, Flame/Tree/Picture Frame, Extrude, Facet, Custom, HSB/HSL and the Video filters.
#include "FilterUtil.h"
#include "Patterns.h"
#include "BlurGallery.h"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace Filters {

using namespace util;

namespace {

Param Col(const QString& key, const QString& label, QRgb def)
{
    Param p;
    p.key = key;
    p.label = label;
    p.type = Param::Color;
    p.def = double(def);
    return p;
}

QColor colorParam(const QJsonObject& p, const char* key, QRgb def)
{
    const QJsonValue v = p.value(key);
    if (v.isString())
        return QColor(v.toString());
    if (v.isDouble())
        return QColor::fromRgba(quint32(v.toDouble()));
    return QColor::fromRgba(def);
}

// Document-relative point given in percent, in image coordinates.
QPointF pctPoint(const QJsonObject& p, const char* kx, const char* ky, double dx, double dy, const Context& c)
{
    return {num(p, kx, dx) / 100.0 * c.docSize.width() - c.offset.x(), num(p, ky, dy) / 100.0 * c.docSize.height() - c.offset.y()};
}

// Blur that changes strength across the picture: radius(x, y) in pixels (0 = sharp).
// A handful of Gaussian levels are made once and mixed per pixel. bokeh brightens highlights in blurred areas.
void variableBlur(QImage& img, double maxRadius, const std::function<double(int x, int y)>& radius, double bokeh = 0,
                  double bokehRange = 0.75)
{
    if (maxRadius < 0.5)
        return;
    FImg base = toF(img);
    FImg lit = base;
    if (bokeh > 0) {
        // Push bright pixels up before blurring so they bloom into discs of light.
        for (size_t i = 0; i < lit.d.size(); i += 4) {
            const float a = lit.d[i + 3];
            if (a <= 0)
                continue;
            const float l = lumf(lit.d[i], lit.d[i + 1], lit.d[i + 2]) / a;
            if (l > bokehRange) {
                const float k = 1.f + float(bokeh) * 6.f * (l - float(bokehRange)) / float(1.0 - bokehRange + 1e-3);
                for (int c = 0; c < 3; ++c)
                    lit.d[i + c] *= k;
            }
        }
    }
    const int levels = 6;
    std::vector<FImg> stack(levels);
    std::vector<double> radii(levels);
    stack[0] = base;
    for (int k = 1; k < levels; ++k) {
        radii[size_t(k)] = maxRadius * std::pow(double(k) / (levels - 1), 1.5);
        stack[size_t(k)] = lit;
        blurF(stack[size_t(k)], radii[size_t(k)] / 2.0);
    }
    FImg out = base;
    parallelRows(base.h, [&](int y) {
        for (int x = 0; x < base.w; ++x) {
            const double r = std::clamp(radius(x, y), 0.0, maxRadius);
            int k = 1;
            while (k < levels - 1 && radii[size_t(k)] < r)
                ++k;
            const double r0 = radii[size_t(k - 1)], r1 = radii[size_t(k)];
            const float t = float(r1 > r0 ? (r - r0) / (r1 - r0) : 0.0);
            const float* a = stack[size_t(k - 1)].px(x, y);
            const float* b = stack[size_t(k)].px(x, y);
            float* o = out.px(x, y);
            for (int c = 0; c < 4; ++c)
                o[c] = a[c] * (1 - t) + b[c] * t;
            if (o[3] > 0)
                for (int c = 0; c < 3; ++c)
                    o[c] = std::min(o[c], o[3]);
        }
    });
    fromF(out, img);
}

double smoothstep(double e0, double e1, double x)
{
    const double t = std::clamp((x - e0) / std::max(1e-9, e1 - e0), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

// Shape kernels for Shape Blur (offsets inside the shape, unit radius).
bool inShape(int shape, double x, double y)
{
    switch (shape) {
    case 1: { const double r = std::hypot(x, y); return r <= 1 && r >= 0.6; }               // ring
    case 2: return std::fabs(x) <= 0.8 && std::fabs(y) <= 0.8;                               // square
    case 3: return std::fabs(x) + std::fabs(y) <= 1;                                          // diamond
    case 4: {                                                                                  // star
        const double a = std::atan2(y, x), r = std::hypot(x, y);
        const double lim = 0.45 + 0.55 * std::pow(std::fabs(std::cos(2.5 * a)), 3);
        return r <= lim;
    }
    case 5: {                                                                                  // heart
        const double hx = x * 1.2, hy = -y * 1.2 + 0.25;
        const double q = hx * hx + hy * hy - 1;
        return q * q * q - hx * hx * hy * hy * hy <= 0;
    }
    case 6: return y <= 0.75 && y >= -0.9 + 1.65 * std::fabs(x);                              // triangle
    case 7: return std::fabs(y) <= 0.12 || std::fabs(x) <= 0.12;                              // cross
    default: return x * x + y * y <= 1;                                                       // circle
    }
}

void flameColor(float t, float& r, float& g, float& b)
{
    // black -> deep red -> orange -> yellow -> white
    r = std::clamp(t * 2.2f, 0.f, 1.f);
    g = std::clamp((t - 0.35f) * 1.9f, 0.f, 1.f);
    b = std::clamp((t - 0.75f) * 3.5f, 0.f, 1.f);
}

void drawBranch(QPainter& p, Rng& rng, QPointF at, double angle, double len, double width, int depth, int type,
                const QColor& wood, const QColor& leaf, double leaves, double leafSize, std::vector<QPointF>& tips)
{
    if (depth == 0 || len < 2) {
        tips.push_back(at);
        return;
    }
    const double bend = (rng.uni() - 0.5) * 0.25;
    const QPointF end = at + QPointF(std::cos(angle + bend), std::sin(angle + bend)) * len;
    p.setPen(QPen(wood, std::max(0.6, width), Qt::SolidLine, Qt::RoundCap));
    QPainterPath path(at);
    path.quadTo((at + end) / 2 + QPointF(bend * len * 0.6, 0), end);
    p.drawPath(path);
    if (type == 1) {
        // Conifer: a straight trunk with short side branches that shrink towards the top.
        if (depth > 6) {
            for (int s : {-1, 1}) {
                const double side = angle + s * (1.25 + rng.uni() * 0.2);
                drawBranch(p, rng, end, side, len * 1.6 * (depth / 14.0), width * 0.35, 2, 5, wood, leaf, leaves, leafSize, tips);
            }
            drawBranch(p, rng, end, angle, len * 0.93, width * 0.9, depth - 1, type, wood, leaf, leaves, leafSize, tips);
        } else {
            tips.push_back(end);
        }
        return;
    }
    if (type == 4 && depth > 1) {
        // Palm: one tall curved trunk, fronds at the top.
        drawBranch(p, rng, end, angle + 0.05, len * 0.97, width * 0.95, depth - 1, type, wood, leaf, leaves, leafSize, tips);
        return;
    }
    const int kids = type == 3 ? 3 : 2;
    for (int i = 0; i < kids; ++i) {
        double spread = type == 2 ? 0.55 : 0.45;
        double a = angle + (i - (kids - 1) / 2.0) * spread * 2 / std::max(1, kids - 1) + (rng.uni() - 0.5) * 0.3;
        if (type == 2 && depth < 4)
            a = a * 0.4 + (kPi / 2) * 0.6; // weeping: tips hang down
        drawBranch(p, rng, end, a, len * (0.68 + rng.uni() * 0.12), width * 0.68, depth - 1, type, wood, leaf, leaves, leafSize, tips);
    }
}

} // namespace

// Used by the on-canvas Blur Gallery (BlurGallery.cpp).
void variableBlurMap(QImage& img, double maxRadius, const std::function<double(int x, int y)>& radius, double bokeh,
                     double bokehRange)
{
    variableBlur(img, maxRadius, radius, bokeh, bokehRange);
}

void addMoreFilters(std::vector<Def>& v)
{
    auto add = [&v](const QString& menu, const QString& id, const QString& name, std::vector<Param> params,
                    std::function<void(QImage&, const QJsonObject&, const Context&)> fn, const QString& shortcut = {}) {
        Def d;
        d.menu = menu;
        d.id = id;
        d.name = name;
        d.params = std::move(params);
        d.run = std::move(fn);
        d.shortcut = shortcut;
        v.push_back(d);
    };

    // ================================================================ Blur
    add("Blur", "shapeBlur", "Shape Blur…",
        {P("radius", "Radius", 1, 200, 10, " px"),
         C("shape", "Shape", {"Circle", "Ring", "Square", "Diamond", "Star", "Heart", "Triangle", "Cross"})},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const double r = num(p, "radius", 10);
            const int shape = int(num(p, "shape"));
            // Large radii work on a smaller copy so the shape kernel stays quick.
            const double s = std::max(1.0, r / 40.0);
            const QSize small(std::max(1, int(img.width() / s)), std::max(1, int(img.height() / s)));
            QImage work = s > 1 ? img.scaled(small, Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : img;
            const double kr = r / s;
            // The shape as horizontal runs per row, summed with running totals along each row.
            const int ir = int(std::ceil(kr));
            struct Run { int dy, x0, x1; };
            std::vector<Run> runs;
            long count = 0;
            for (int y = -ir; y <= ir; ++y) {
                int start = INT32_MIN;
                for (int x = -ir; x <= ir + 1; ++x) {
                    const bool in = x <= ir && inShape(shape, x / std::max(0.5, kr), y / std::max(0.5, kr));
                    if (in && start == INT32_MIN)
                        start = x;
                    if (!in && start != INT32_MIN) {
                        runs.push_back({y, start, x - 1});
                        count += x - start;
                        start = INT32_MIN;
                    }
                }
            }
            if (runs.empty()) {
                runs.push_back({0, 0, 0});
                count = 1;
            }
            const FImg src = toF(work);
            FImg dst = src;
            const int W = src.w, Hh = src.h, pad = ir + 1;
            // Prefix sums of each row padded with repeated edge pixels.
            const int PW = W + 2 * pad + 1;
            std::vector<double> pre(size_t(Hh) * PW * 4);
            parallelRows(Hh, [&](int y) {
                double acc[4] = {0, 0, 0, 0};
                double* row = pre.data() + size_t(y) * PW * 4;
                for (int c = 0; c < 4; ++c)
                    row[c] = 0;
                for (int i = 1; i < PW; ++i) {
                    const float* q = src.px(std::clamp(i - 1 - pad, 0, W - 1), y);
                    for (int c = 0; c < 4; ++c) {
                        acc[c] += q[c];
                        row[size_t(i) * 4 + c] = acc[c];
                    }
                }
            });
            parallelRows(Hh, [&](int y) {
                for (int x = 0; x < W; ++x) {
                    double acc[4] = {0, 0, 0, 0};
                    for (const Run& r : runs) {
                        const double* row = pre.data() + size_t(std::clamp(y + r.dy, 0, Hh - 1)) * PW * 4;
                        const size_t i1 = size_t(x + r.x1 + pad + 1) * 4, i0 = size_t(x + r.x0 + pad) * 4;
                        for (int c = 0; c < 4; ++c)
                            acc[c] += row[i1 + c] - row[i0 + c];
                    }
                    float* d = dst.px(x, y);
                    for (int c = 0; c < 4; ++c)
                        d[c] = float(acc[c] / count);
                }
            });
            fromF(dst, work);
            img = s > 1 ? work.scaled(img.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                              .convertToFormat(QImage::Format_ARGB32_Premultiplied)
                        : work;
        });
    add("Blur", "smartBlur", "Smart Blur…",
        {P("radius", "Radius", 0.1, 100, 3, "", 1), P("threshold", "Threshold", 0.1, 100, 25, "", 1),
         C("quality", "Quality", {"Low", "Medium", "High"}, 1), C("mode", "Mode", {"Normal", "Edge Only", "Overlay Edge"})},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const double radius = num(p, "radius", 3);
            const float thr = float(num(p, "threshold", 25) / 255.0);
            const int quality = int(num(p, "quality", 1));
            const int mode = int(num(p, "mode"));
            const FImg src = toF(img);
            FImg dst = src;
            const int ir = std::max(1, int(std::round(radius)));
            const int step = std::max(1, ir / (quality == 2 ? 12 : quality == 1 ? 7 : 4));
            parallelRows(src.h, [&](int y) {
                for (int x = 0; x < src.w; ++x) {
                    const float* c0 = src.px(x, y);
                    float r0, g0, b0;
                    unpre(c0, r0, g0, b0);
                    const float l0 = lumf(r0, g0, b0);
                    float* d = dst.px(x, y);
                    if (mode > 0) {
                        // Edges: a neighbour differs by more than the threshold.
                        bool edge = false;
                        for (int k = 0; k < 4 && !edge; ++k) {
                            const int nx = std::clamp(x + (k == 0) - (k == 1), 0, src.w - 1);
                            const int ny = std::clamp(y + (k == 2) - (k == 3), 0, src.h - 1);
                            float r, g, b;
                            unpre(src.px(nx, ny), r, g, b);
                            edge = std::fabs(lumf(r, g, b) - l0) > thr && l0 > lumf(r, g, b);
                        }
                        if (mode == 1) {
                            const float v = edge ? 1.f : 0.f;
                            d[0] = d[1] = d[2] = v * c0[3];
                            d[3] = c0[3];
                        } else if (edge) {
                            d[0] = d[1] = d[2] = c0[3];
                        }
                        continue;
                    }
                    float acc[4] = {0, 0, 0, 0};
                    float n = 0;
                    for (int dy = -ir; dy <= ir; dy += step)
                        for (int dx = -ir; dx <= ir; dx += step) {
                            if (dx * dx + dy * dy > ir * ir)
                                continue;
                            const float* q = src.px(std::clamp(x + dx, 0, src.w - 1), std::clamp(y + dy, 0, src.h - 1));
                            float r, g, b;
                            unpre(q, r, g, b);
                            if (std::fabs(lumf(r, g, b) - l0) > thr)
                                continue;
                            for (int c = 0; c < 4; ++c)
                                acc[c] += q[c];
                            n += 1;
                        }
                    if (n > 0)
                        for (int c = 0; c < 4; ++c)
                            d[c] = acc[c] / n;
                }
            });
            fromF(dst, img);
        });

    // ================================================================ Blur Gallery
    // The on-canvas Blur Gallery (any mix of pins; see BlurGallery.h).
    add("Hidden", "blurGallery", "Blur Gallery", {}, [](QImage& img, const QJsonObject& p, const Context& c) {
        std::vector<BlurGallery::Pin> pins;
        BlurGallery::Effects fx;
        BlurGallery::fromJson(p, pins, fx);
        BlurGallery::render(img, pins, fx, c.offset, 1.0);
    });
    add("Blur Gallery", "fieldBlur", "Field Blur…",
        {P("blur1", "Pin 1 Blur", 0, 500, 15, " px"), P("x1", "Pin 1 X", 0, 100, 30, " %"), P("y1", "Pin 1 Y", 0, 100, 50, " %"),
         P("blur2", "Pin 2 Blur", 0, 500, 0, " px"), P("x2", "Pin 2 X", 0, 100, 70, " %"), P("y2", "Pin 2 Y", 0, 100, 50, " %"),
         P("bokeh", "Light Bokeh", 0, 100, 0, " %"), P("range", "Light Range", 50, 99, 75, " %")},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const QPointF a = pctPoint(p, "x1", "y1", 30, 50, c), b = pctPoint(p, "x2", "y2", 70, 50, c);
            const double ba = num(p, "blur1", 15), bb = num(p, "blur2", 0);
            variableBlur(img, std::max(ba, bb), [&](int x, int y) {
                const double da = std::hypot(x - a.x(), y - a.y()) + 1e-3, db = std::hypot(x - b.x(), y - b.y()) + 1e-3;
                const double wa = 1 / (da * da), wb = 1 / (db * db);
                return (ba * wa + bb * wb) / (wa + wb);
            }, num(p, "bokeh") / 100.0, num(p, "range", 75) / 100.0);
        });
    add("Blur Gallery", "irisBlur", "Iris Blur…",
        {P("blur", "Blur", 0, 500, 15, " px"), P("cx", "Center X", 0, 100, 50, " %"), P("cy", "Center Y", 0, 100, 50, " %"),
         P("rx", "Radius X", 1, 100, 25, " %"), P("ry", "Radius Y", 1, 100, 25, " %"), A("angle", "Angle", 0),
         P("feather", "Sharp Area", 0, 100, 50, " %"), P("bokeh", "Light Bokeh", 0, 100, 0, " %"),
         P("range", "Light Range", 50, 99, 75, " %")},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const QPointF ctr = pctPoint(p, "cx", "cy", 50, 50, c);
            const double rx = std::max(1.0, num(p, "rx", 25) / 100.0 * c.docSize.width());
            const double ry = std::max(1.0, num(p, "ry", 25) / 100.0 * c.docSize.height());
            const double ang = num(p, "angle") * kPi / 180.0, ca = std::cos(ang), sa = std::sin(ang);
            const double inner = num(p, "feather", 50) / 100.0, blur = num(p, "blur", 15);
            variableBlur(img, blur, [&](int x, int y) {
                const double dx = x - ctr.x(), dy = y - ctr.y();
                const double u = (dx * ca + dy * sa) / rx, w = (-dx * sa + dy * ca) / ry;
                return blur * smoothstep(inner, 1.0, std::hypot(u, w));
            }, num(p, "bokeh") / 100.0, num(p, "range", 75) / 100.0);
        });
    add("Blur Gallery", "tiltShift", "Tilt-Shift…",
        {P("blur", "Blur", 0, 500, 15, " px"), P("cy", "Center Y", 0, 100, 50, " %"), A("angle", "Angle", 0),
         P("focus", "Sharp Band", 0, 100, 10, " %"), P("transition", "Transition", 1, 100, 20, " %"),
         C("sides", "Blur Sides", {"Both", "Top Only", "Bottom Only"}), P("bokeh", "Light Bokeh", 0, 100, 0, " %"),
         P("range", "Light Range", 50, 99, 75, " %")},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const QPointF ctr = pctPoint(p, "cy", "cy", 50, 50, c);
            const double cy = ctr.y(), cx = c.docSize.width() / 2.0 - c.offset.x();
            const double ang = num(p, "angle") * kPi / 180.0, ca = std::cos(ang), sa = std::sin(ang);
            const double h = c.docSize.height();
            const double focus = num(p, "focus", 10) / 100.0 * h, trans = num(p, "transition", 20) / 100.0 * h;
            const double blur = num(p, "blur", 15);
            const int sides = int(num(p, "sides"));
            variableBlur(img, blur, [&](int x, int y) {
                const double d = -(x - cx) * sa + (y - cy) * ca;
                if ((sides == 1 && d > 0) || (sides == 2 && d < 0))
                    return 0.0;
                return blur * smoothstep(focus, focus + trans, std::fabs(d));
            }, num(p, "bokeh") / 100.0, num(p, "range", 75) / 100.0);
        });
    add("Blur Gallery", "pathBlur", "Path Blur…",
        {P("speed", "Speed", 0, 500, 50, " px"), P("x1", "Start X", 0, 100, 20, " %"), P("y1", "Start Y", 0, 100, 50, " %"),
         P("x2", "End X", 0, 100, 80, " %"), P("y2", "End Y", 0, 100, 50, " %"), P("taper", "Taper", 0, 100, 0, " %"),
         B("centered", "Centered Blur", true)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const QPointF a = pctPoint(p, "x1", "y1", 20, 50, c), b = pctPoint(p, "x2", "y2", 80, 50, c);
            QPointF dir = b - a;
            const double len = std::hypot(dir.x(), dir.y());
            if (len < 1e-6)
                return;
            dir /= len;
            const double speed = num(p, "speed", 50), taper = num(p, "taper") / 100.0;
            const bool centred = p.value("centered").toBool(true);
            const FImg src = toF(img);
            FImg dst = src;
            parallelRows(src.h, [&](int y) {
                for (int x = 0; x < src.w; ++x) {
                    // Strength fades towards the path's end with Taper.
                    const double t = std::clamp(((x - a.x()) * dir.x() + (y - a.y()) * dir.y()) / len, 0.0, 1.0);
                    const double L = speed * (1 - taper * t);
                    const int steps = std::clamp(int(L), 1, 96);
                    float acc[4] = {0, 0, 0, 0}, s[4];
                    for (int i = 0; i < steps; ++i) {
                        const double k = steps == 1 ? 0 : (centred ? i / double(steps - 1) - 0.5 : -i / double(steps - 1)) * L;
                        sampleF(src, x + 0.5 + dir.x() * k, y + 0.5 + dir.y() * k, s, 1);
                        for (int q = 0; q < 4; ++q)
                            acc[q] += s[q];
                    }
                    float* d = dst.px(x, y);
                    for (int q = 0; q < 4; ++q)
                        d[q] = acc[q] / steps;
                }
            });
            fromF(dst, img);
        });
    add("Blur Gallery", "spinBlur", "Spin Blur…",
        {P("angle", "Blur Angle", 0, 360, 15, "°"), P("cx", "Center X", 0, 100, 50, " %"), P("cy", "Center Y", 0, 100, 50, " %"),
         P("rx", "Radius X", 1, 100, 20, " %"), P("ry", "Radius Y", 1, 100, 20, " %"), P("feather", "Edge Softness", 0, 100, 20, " %")},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const QPointF ctr = pctPoint(p, "cx", "cy", 50, 50, c);
            const double rx = std::max(1.0, num(p, "rx", 20) / 100.0 * c.docSize.width());
            const double ry = std::max(1.0, num(p, "ry", 20) / 100.0 * c.docSize.height());
            const double total = num(p, "angle", 15) * kPi / 180.0, feather = num(p, "feather", 20) / 100.0;
            const FImg src = toF(img);
            FImg dst = src;
            parallelRows(src.h, [&](int y) {
                for (int x = 0; x < src.w; ++x) {
                    const double dx = x + 0.5 - ctr.x(), dy = y + 0.5 - ctr.y();
                    const double e = std::hypot(dx / rx, dy / ry);
                    const double k = 1 - smoothstep(1 - feather, 1, e);
                    if (k <= 0)
                        continue;
                    const double arc = std::hypot(dx, dy) * total * k;
                    const int steps = std::clamp(int(arc), 2, 128);
                    float acc[4] = {0, 0, 0, 0}, s[4];
                    for (int i = 0; i < steps; ++i) {
                        const double a = (i / double(steps - 1) - 0.5) * total * k;
                        sampleF(src, ctr.x() + dx * std::cos(a) - dy * std::sin(a), ctr.y() + dx * std::sin(a) + dy * std::cos(a), s, 1);
                        for (int q = 0; q < 4; ++q)
                            acc[q] += s[q];
                    }
                    float* d = dst.px(x, y);
                    for (int q = 0; q < 4; ++q)
                        d[q] = acc[q] / steps;
                }
            });
            fromF(dst, img);
        });

    // ================================================================ Sharpen
    add("Sharpen", "shakeReduction", "Shake Reduction…",
        {P("length", "Blur Trace Bounds", 1, 199, 10, " px"), B("auto", "Find Blur Direction Automatically", true),
         A("angle", "Blur Direction", 0), P("smoothing", "Smoothing", 0, 100, 30, " %"),
         P("artifacts", "Artifact Suppression", 0, 100, 50, " %"), P("iterations", "Detail", 2, 40, 8)},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const FImg src = toF(img);
            const int L = std::max(1, int(num(p, "length", 10)));
            double ang = num(p, "angle") * kPi / 180.0;
            if (p.value("auto").toBool(true)) {
                // A shake smears detail along its direction, so gradients there are weakest.
                double sxx = 0, syy = 0, sxy = 0;
                for (int y = 1; y < src.h - 1; y += 2)
                    for (int x = 1; x < src.w - 1; x += 2) {
                        const float gx = lumf(src.px(x + 1, y)[0], src.px(x + 1, y)[1], src.px(x + 1, y)[2]) -
                                         lumf(src.px(x - 1, y)[0], src.px(x - 1, y)[1], src.px(x - 1, y)[2]);
                        const float gy = lumf(src.px(x, y + 1)[0], src.px(x, y + 1)[1], src.px(x, y + 1)[2]) -
                                         lumf(src.px(x, y - 1)[0], src.px(x, y - 1)[1], src.px(x, y - 1)[2]);
                        sxx += gx * gx;
                        syy += gy * gy;
                        sxy += gx * gy;
                    }
                // Direction of least gradient energy.
                ang = 0.5 * std::atan2(2 * sxy, sxx - syy) + kPi / 2;
            }
            // Straight-line blur kernel.
            std::vector<QPointF> ker;
            for (int i = 0; i < L; ++i) {
                const double t = L == 1 ? 0 : i / double(L - 1) - 0.5;
                ker.push_back({std::cos(ang) * t * L, std::sin(ang) * t * L});
            }
            auto conv = [&](const FImg& in) {
                FImg out = in;
                parallelRows(in.h, [&](int y) {
                    float s[4];
                    for (int x = 0; x < in.w; ++x) {
                        float acc[4] = {0, 0, 0, 0};
                        for (const QPointF& k : ker) {
                            sampleF(in, x + 0.5 + k.x(), y + 0.5 + k.y(), s, 1);
                            for (int c = 0; c < 4; ++c)
                                acc[c] += s[c];
                        }
                        float* o = out.px(x, y);
                        for (int c = 0; c < 4; ++c)
                            o[c] = acc[c] / float(ker.size());
                    }
                });
                return out;
            };
            // Richardson-Lucy deconvolution (the kernel is symmetric, so it is its own mirror).
            FImg est = src;
            const int iters = int(num(p, "iterations", 8));
            for (int it = 0; it < iters; ++it) {
                FImg blurred = conv(est);
                for (size_t i = 0; i < blurred.d.size(); ++i)
                    if ((i & 3) != 3)
                        blurred.d[i] = src.d[i] / std::max(1e-4f, blurred.d[i]);
                    else
                        blurred.d[i] = 1.f;
                const FImg ratio = conv(blurred);
                for (size_t i = 0; i < est.d.size(); ++i)
                    if ((i & 3) != 3)
                        est.d[i] = std::clamp(est.d[i] * ratio.d[i], 0.f, est.d[i - (i & 3) + 3]);
            }
            // Artifact suppression keeps the result near the local range of the original.
            const float sup = float(num(p, "artifacts", 50) / 100.0);
            FImg lo = src, hi = src;
            {
                QImage a = img.copy(), b = img.copy();
                rankFilter(a, 1, 1);
                rankFilter(b, 1, 2);
                lo = toF(a);
                hi = toF(b);
            }
            for (size_t i = 0; i < est.d.size(); ++i) {
                if ((i & 3) == 3)
                    continue;
                const float m = 0.08f * (1 - sup) + 0.005f;
                const float c = std::clamp(est.d[i], lo.d[i] - m, hi.d[i] + m);
                est.d[i] = est.d[i] * (1 - sup) + c * sup;
            }
            const double smooth = num(p, "smoothing", 30) / 100.0;
            if (smooth > 0)
                blurF(est, smooth * 1.2);
            fromF(est, img);
        });

    // ================================================================ Distort
    add("Distort", "displace", "Displace…",
        {P("hscale", "Horizontal Scale", -999, 999, 10, " %"), P("vscale", "Vertical Scale", -999, 999, 10, " %"),
         C("map", "Displacement Map", {"Image Brightness", "Clouds", "Pattern"}), P("pattern", "Pattern Number", 1, 99, 1),
         C("fit", "Map Fit", {"Stretch to Fit", "Tile"}), C("edge", "Undefined Areas", {"Repeat Edge Pixels", "Wrap Around"}), S()},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const int kind = int(num(p, "map"));
            QImage map;
            if (kind == 0) {
                map = img.copy();
            } else if (kind == 1) {
                map = QImage(c.docSize.isEmpty() ? img.size() : c.docSize, QImage::Format_ARGB32_Premultiplied);
                const Noise nz(seedOf(p));
                const Noise nz2(seedOf(p) + 7);
                for (int y = 0; y < map.height(); ++y) {
                    QRgb* o = reinterpret_cast<QRgb*>(map.scanLine(y));
                    for (int x = 0; x < map.width(); ++x)
                        o[x] = qRgb(to8(nz.fractal(x, y, 5, 64)), to8(nz2.fractal(x, y, 5, 64)), 128);
                }
            } else {
                map = Patterns::at(int(num(p, "pattern", 1)) - 1).image;
            }
            if (map.isNull())
                return;
            map = map.convertToFormat(QImage::Format_RGB32);
            const bool tile = int(num(p, "fit")) == 1;
            if (!tile)
                map = map.scaled(c.docSize.isEmpty() ? img.size() : c.docSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            const double hs = num(p, "hscale", 10) / 100.0 * 128, vs = num(p, "vscale", 10) / 100.0 * 128;
            const QPoint off = kind == 0 ? QPoint() : c.offset;
            displace(img, [&](double x, double y, double& sx, double& sy) {
                int mx = int(x) + off.x(), my = int(y) + off.y();
                mx = ((mx % map.width()) + map.width()) % map.width();
                my = ((my % map.height()) + map.height()) % map.height();
                const QRgb m = map.pixel(mx, my);
                const bool gray = kind == 0;
                const double dh = (qRed(m) - 128) / 128.0, dv = ((gray ? qRed(m) : qGreen(m)) - 128) / 128.0;
                sx = x - dh * hs;
                sy = y - dv * vs;
                return true;
            }, int(num(p, "edge")) == 1 ? 2 : 1);
        });
    add("Distort", "shear", "Shear…",
        {P("top", "Top Offset", -100, 100, 30, " %"), P("middle", "Middle Offset", -100, 100, 0, " %"),
         P("bottom", "Bottom Offset", -100, 100, -30, " %"), C("edge", "Undefined Areas", {"Wrap Around", "Repeat Edge Pixels"})},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const double t = num(p, "top", 30) / 100.0, m = num(p, "middle") / 100.0, b = num(p, "bottom", -30) / 100.0;
            const double w4 = img.width() / 4.0;
            displace(img, [&](double x, double y, double& sx, double& sy) {
                const double u = y / std::max(1, img.height() - 1);
                // Curve through the three offsets.
                const double off = t * (1 - u) * (1 - 2 * u) + m * 4 * u * (1 - u) + b * u * (2 * u - 1);
                sx = x - off * w4;
                sy = y;
                return true;
            }, int(num(p, "edge")) == 0 ? 2 : 1);
        });

    // ================================================================ Adaptive Wide Angle (top of the menu)
    add("Top", "adaptiveWideAngle", "Adaptive Wide Angle…",
        {C("type", "Correction", {"Fisheye", "Perspective", "Full Spherical"}), P("focal", "Focal Length", 2, 40, 12, " mm", 1),
         P("crop", "Crop Factor", 0.5, 4, 1.5, "", 2), P("scale", "Scale", 50, 150, 100, " %")},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const int type = int(num(p, "type"));
            const double w = img.width(), h = img.height();
            const double diag = std::hypot(w, h) / 2;
            // Focal length in pixels for a sensor whose diagonal maps to the image diagonal.
            const double f = num(p, "focal", 12) * num(p, "crop", 1.5) / 43.27 * diag * 2;
            const double scale = num(p, "scale", 100) / 100.0;
            displace(img, [&](double x, double y, double& sx, double& sy) {
                const double dx = (x - w / 2) / scale, dy = (y - h / 2) / scale;
                const double r = std::hypot(dx, dy);
                if (type == 2) {
                    // Equirectangular panorama to a straight view.
                    const double lon = std::atan2(dx, f), lat = std::atan2(dy, std::hypot(dx, f));
                    sx = w / 2 + lon / kPi * w / 2;
                    sy = h / 2 + lat / (kPi / 2) * h / 2;
                    return true;
                }
                if (r < 1e-6) {
                    sx = x;
                    sy = y;
                    return true;
                }
                const double theta = std::atan(r / f);
                // Fisheye lenses spread angles evenly (r = f * theta); Perspective is a gentler mix.
                const double rd = type == 0 ? f * theta : r * (0.5 + 0.5 * f * theta / r);
                sx = w / 2 + dx / r * rd;
                sy = h / 2 + dy / r * rd;
                return true;
            }, 0);
        }, "Alt+Shift+Ctrl+A");

    // ================================================================ Camera Raw Filter (top of the menu)
    add("Top", "cameraRaw", "Camera Raw Filter…",
        {P("temp", "Temperature", -100, 100, 0), P("tint", "Tint", -100, 100, 0), P("exposure", "Exposure", -5, 5, 0, "", 2),
         P("contrast", "Contrast", -100, 100, 0), P("highlights", "Highlights", -100, 100, 0), P("shadows", "Shadows", -100, 100, 0),
         P("whites", "Whites", -100, 100, 0), P("blacks", "Blacks", -100, 100, 0), P("texture", "Texture", -100, 100, 0),
         P("clarity", "Clarity", -100, 100, 0), P("dehaze", "Dehaze", -100, 100, 0), P("vibrance", "Vibrance", -100, 100, 0),
         P("saturation", "Saturation", -100, 100, 0), P("sharpen", "Sharpening", 0, 150, 0), P("noise", "Noise Reduction", 0, 100, 0),
         P("vignette", "Vignette", -100, 100, 0), P("grain", "Grain", 0, 100, 0), S()},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const double temp = num(p, "temp") / 100.0, tint = num(p, "tint") / 100.0;
            const double expo = std::pow(2.0, num(p, "exposure"));
            const double contrast = num(p, "contrast") / 100.0, hi = num(p, "highlights") / 100.0, sh = num(p, "shadows") / 100.0;
            const double wh = num(p, "whites") / 100.0, bl = num(p, "blacks") / 100.0;
            const double vib = num(p, "vibrance") / 100.0, sat = num(p, "saturation") / 100.0;
            const double clarity = num(p, "clarity") / 100.0, texture = num(p, "texture") / 100.0, dehaze = num(p, "dehaze") / 100.0;
            // Noise reduction first, so later sharpening doesn't boost the noise.
            if (num(p, "noise") > 0) {
                FImg f = toF(img);
                FImg b = f;
                blurF(b, num(p, "noise") / 40.0 + 0.3);
                const float k = float(num(p, "noise") / 100.0);
                for (size_t i = 0; i < f.d.size(); ++i)
                    f.d[i] = f.d[i] * (1 - k) + b.d[i] * k;
                fromF(f, img);
            }
            // Local contrast (clarity = large radius, texture = small radius) from a blurred copy.
            std::vector<float> baseLum, broad, fine;
            const bool local = clarity != 0 || texture != 0 || dehaze != 0;
            if (local) {
                baseLum = heights(img);
                FImg l;
                l.w = img.width();
                l.h = img.height();
                l.d.resize(size_t(l.w) * l.h * 4);
                for (size_t i = 0; i < baseLum.size(); ++i)
                    l.d[i * 4] = l.d[i * 4 + 1] = l.d[i * 4 + 2] = baseLum[i], l.d[i * 4 + 3] = 1;
                FImg a = l, b = l;
                blurF(a, std::max(4.0, std::min(l.w, l.h) / 60.0));
                blurF(b, 2.0);
                broad.resize(baseLum.size());
                fine.resize(baseLum.size());
                for (size_t i = 0; i < baseLum.size(); ++i) {
                    broad[i] = a.d[i * 4];
                    fine[i] = b.d[i * 4];
                }
            }
            // Dehaze: estimate the haze as the darkest channel, nearby.
            float airlight = 1.f;
            perPixel(img, [&](float& r, float& g, float& b, int x, int y) {
                const size_t i = size_t(y) * img.width() + x;
                // White balance: temperature warms (more red, less blue), tint adds magenta.
                r *= float(1 + temp * 0.25 + tint * 0.08);
                g *= float(1 - tint * 0.18);
                b *= float(1 - temp * 0.25 + tint * 0.08);
                r *= float(expo); g *= float(expo); b *= float(expo);
                float L = lumf(r, g, b);
                if (local) {
                    const float detailBroad = baseLum[i] - broad[i], detailFine = baseLum[i] - fine[i];
                    const float add = float(clarity * 0.8) * detailBroad + float(texture * 1.5) * detailFine;
                    r += add; g += add; b += add;
                    if (dehaze != 0) {
                        const float dark = std::min({r, g, b});
                        const float t = std::clamp(1.f - float(dehaze) * 0.85f * dark, 0.15f, 1.6f);
                        r = (r - airlight * (1 - t)) / t * 0.5f + r * 0.5f;
                        g = (g - airlight * (1 - t)) / t * 0.5f + g * 0.5f;
                        b = (b - airlight * (1 - t)) / t * 0.5f + b * 0.5f;
                    }
                    L = lumf(r, g, b);
                }
                // Tone: highlights/shadows act on their ranges, whites/blacks on the ends, contrast around the middle.
                auto tone = [&](float v) {
                    float o = v;
                    o += float(hi) * 0.35f * std::max(0.f, v - 0.5f) * 2 * (1 - v) * 2;
                    o += float(sh) * 0.35f * std::max(0.f, 0.5f - v) * 2 * v * 2;
                    o += float(wh) * 0.25f * v * v;
                    o += float(bl) * 0.25f * (1 - v) * (1 - v);
                    o = 0.5f + (o - 0.5f) * float(1 + contrast * 0.7);
                    return o;
                };
                if (L > 1e-5f) {
                    const float nl = tone(std::clamp(L, 0.f, 1.5f));
                    const float k = nl / L;
                    r *= k; g *= k; b *= k;
                    L = nl;
                }
                // Vibrance boosts dull colours more than strong ones; saturation boosts all.
                const float mx = std::max({r, g, b}), mn = std::min({r, g, b});
                const float s = mx > 1e-5f ? (mx - mn) / mx : 0.f;
                const float boost = float(1 + sat + vib * (1 - s) * 1.2);
                r = L + (r - L) * boost;
                g = L + (g - L) * boost;
                b = L + (b - L) * boost;
                r = std::clamp(r, 0.f, 1.f); g = std::clamp(g, 0.f, 1.f); b = std::clamp(b, 0.f, 1.f);
            });
            if (num(p, "sharpen") > 0)
                unsharp(img, num(p, "sharpen") / 100.0, 1.0, 2);
            const double vig = num(p, "vignette") / 100.0;
            const double grain = num(p, "grain") / 100.0;
            if (vig != 0 || grain > 0) {
                const double cx = c.docSize.width() / 2.0 - c.offset.x(), cy = c.docSize.height() / 2.0 - c.offset.y();
                const double rr = std::hypot(c.docSize.width() / 2.0, c.docSize.height() / 2.0);
                const quint32 seed = seedOf(p);
                perPixel(img, [&](float& r, float& g, float& b, int x, int y) {
                    if (vig != 0) {
                        const double d = std::hypot(x - cx, y - cy) / rr;
                        const float k = float(1 + vig * 0.8 * smoothstep(0.35, 1.0, d));
                        r = std::clamp(r * k, 0.f, 1.f); g = std::clamp(g * k, 0.f, 1.f); b = std::clamp(b * k, 0.f, 1.f);
                    }
                    if (grain > 0) {
                        Rng rng(seed, x + c.offset.x(), y + c.offset.y());
                        const float n = rng.gauss() * float(grain) * 0.12f;
                        r = std::clamp(r + n, 0.f, 1.f); g = std::clamp(g + n, 0.f, 1.f); b = std::clamp(b + n, 0.f, 1.f);
                    }
                });
            }
        }, "Shift+Ctrl+A");

    // ================================================================ Render
    add("Render", "lightingEffects", "Lighting Effects…",
        {C("light", "Light Type", {"Spot", "Point", "Infinite"}), P("lx", "Light X", 0, 100, 35, " %"), P("ly", "Light Y", 0, 100, 30, " %"),
         Col("color", "Light Color", qRgb(255, 255, 255)), P("intensity", "Intensity", 0, 100, 75), P("hotspot", "Hotspot", 1, 100, 45, " %"),
         A("angle", "Direction", -45), P("elevation", "Elevation", 5, 90, 45, "°"), P("ambience", "Ambience", -100, 100, 20),
         P("gloss", "Gloss", -100, 100, 0), P("metallic", "Metallic", -100, 100, 0), P("exposure", "Exposure", -100, 100, 0),
         C("texture", "Texture", {"None", "Brightness", "Red", "Green", "Blue"}), P("height", "Height", 0, 100, 25)},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const int type = int(num(p, "light"));
            const QPointF lp = pctPoint(p, "lx", "ly", 35, 30, c);
            const QColor lc = colorParam(p, "color", qRgb(255, 255, 255));
            const float lr = float(lc.redF()), lg = float(lc.greenF()), lb = float(lc.blueF());
            const double intensity = num(p, "intensity", 75) / 50.0;
            const double hot = num(p, "hotspot", 45) / 100.0;
            const double ang = num(p, "angle", -45) * kPi / 180.0, elev = num(p, "elevation", 45) * kPi / 180.0;
            const double ambience = num(p, "ambience", 20) / 100.0;
            const double gloss = (num(p, "gloss") + 100) / 200.0, metallic = (num(p, "metallic") + 100) / 200.0;
            const double exposure = std::pow(2.0, num(p, "exposure") / 50.0);
            const int texture = int(num(p, "texture"));
            const double height = num(p, "height", 25) / 10.0;
            const double reach = std::hypot(c.docSize.width(), c.docSize.height()) * (0.25 + hot * 0.75);
            const FImg src = toF(img);
            std::vector<float> hm;
            if (texture > 0) {
                hm.resize(size_t(src.w) * src.h);
                for (int y = 0; y < src.h; ++y)
                    for (int x = 0; x < src.w; ++x) {
                        float r, g, b;
                        unpre(src.px(x, y), r, g, b);
                        hm[size_t(y) * src.w + x] = texture == 1 ? lumf(r, g, b) : texture == 2 ? r : texture == 3 ? g : b;
                    }
            }
            FImg dst = src;
            const double lz = reach * std::sin(elev) * 0.6;
            parallelRows(src.h, [&](int y) {
                for (int x = 0; x < src.w; ++x) {
                    const float* s = src.px(x, y);
                    if (s[3] <= 0)
                        continue;
                    double nx = 0, ny = 0, nz = 1;
                    if (!hm.empty()) {
                        auto H = [&](int xx, int yy) { return hm[size_t(std::clamp(yy, 0, src.h - 1)) * src.w + size_t(std::clamp(xx, 0, src.w - 1))]; };
                        nx = -(H(x + 1, y) - H(x - 1, y)) * height;
                        ny = -(H(x, y + 1) - H(x, y - 1)) * height;
                        const double l = std::sqrt(nx * nx + ny * ny + 1);
                        nx /= l; ny /= l; nz = 1 / l;
                    }
                    double lx, ly, lzv, fall = 1;
                    if (type == 2) {
                        lx = std::cos(ang) * std::cos(elev);
                        ly = std::sin(ang) * std::cos(elev);
                        lzv = std::sin(elev);
                    } else {
                        lx = lp.x() - x;
                        ly = lp.y() - y;
                        lzv = lz;
                        const double d = std::sqrt(lx * lx + ly * ly + lzv * lzv);
                        lx /= d; ly /= d; lzv /= d;
                        const double dist = std::hypot(lp.x() - x, lp.y() - y);
                        fall = std::max(0.0, 1 - dist / reach);
                        if (type == 0) {
                            // Spot: an oval pool of light pointing along the direction.
                            const double ex = std::cos(ang), ey = std::sin(ang);
                            const double along = (x - lp.x()) * ex + (y - lp.y()) * ey;
                            const double across = -(x - lp.x()) * ey + (y - lp.y()) * ex;
                            const double e = std::hypot(along / (reach * 0.8), across / (reach * 0.45 * (0.3 + hot)));
                            fall = std::max(0.0, 1 - e * e);
                        }
                        fall = fall * fall * (3 - 2 * fall);
                    }
                    const double diff = std::max(0.0, nx * lx + ny * ly + nz * lzv) * fall * intensity;
                    // Gloss: a highlight where the light bounces straight up.
                    const double hz = lzv + 1, hl = std::sqrt(lx * lx + ly * ly + hz * hz);
                    const double spec = std::pow(std::max(0.0, (nx * lx + ny * ly + nz * hz) / hl), 4 + gloss * 60) * fall * intensity * gloss;
                    float r, g, b;
                    unpre(s, r, g, b);
                    const float sr = float(spec * (metallic * r + (1 - metallic))), sg = float(spec * (metallic * g + (1 - metallic))),
                                sb = float(spec * (metallic * b + (1 - metallic)));
                    float* o = dst.px(x, y);
                    const float k = float(exposure);
                    o[0] = std::clamp((r * float(ambience + diff) * lr + sr) * k, 0.f, 1.f) * s[3];
                    o[1] = std::clamp((g * float(ambience + diff) * lg + sg) * k, 0.f, 1.f) * s[3];
                    o[2] = std::clamp((b * float(ambience + diff) * lb + sb) * k, 0.f, 1.f) * s[3];
                }
            });
            fromF(dst, img);
        });
    add("Render", "flame", "Flame…",
        {C("type", "Flame Type", {"One Large Flame", "Multiple Flames Along Bottom", "Candle Light"}),
         P("length", "Length", 5, 100, 45, " %"), P("width", "Width", 2, 100, 30, " %"), P("count", "Number of Flames", 1, 40, 8),
         P("turbulence", "Turbulence", 0, 100, 40), C("color", "Color", {"Natural", "Blue", "Green", "Purple"}), S()},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const int type = int(num(p, "type"));
            const double W = c.docSize.width(), H = c.docSize.height();
            const double len = num(p, "length", 45) / 100.0 * H, width = num(p, "width", 30) / 100.0 * W;
            const int count = type == 1 ? int(num(p, "count", 8)) : 1;
            const double turb = num(p, "turbulence", 40) / 100.0;
            const int palette = int(num(p, "color"));
            const Noise nz(seedOf(p));
            Rng rng(seedOf(p), 3);
            std::vector<double> cx(static_cast<size_t>(count)), hs(static_cast<size_t>(count));
            for (int i = 0; i < count; ++i) {
                cx[size_t(i)] = count == 1 ? W / 2 : W * (i + 0.5) / count + (rng.uni() - 0.5) * W / count * 0.5;
                hs[size_t(i)] = len * (count == 1 ? 1 : 0.6 + rng.uni() * 0.4);
            }
            const double fw = count == 1 ? width : std::max(width / count * 2, 4.0);
            const double baseY = type == 2 ? H * 0.75 : H;
            parallelRows(img.height(), [&](int y) {
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                const double dy = y + c.offset.y();
                for (int x = 0; x < img.width(); ++x) {
                    const double dx = x + c.offset.x();
                    float best = 0;
                    for (int i = 0; i < count; ++i) {
                        const double h = hs[size_t(i)] * (type == 2 ? 0.35 : 1);
                        const double up = (baseY - dy) / h; // 0 at the base, 1 at the tip
                        if (up < -0.1 || up > 1.3)
                            continue;
                        const double n = nz.fractal(dx * 0.6, dy * 0.6 + i * 97, 4, 40) - 0.5;
                        const double sway = n * turb * fw * (0.2 + up);
                        const double half = fw / 2 * (type == 2 ? 0.25 : 1) * std::pow(std::max(0.0, 1 - up), 0.7) * std::min(1.0, (up + 0.1) * 4);
                        const double ax = std::fabs(dx - cx[size_t(i)] - sway);
                        if (half <= 0 || ax > half)
                            continue;
                        const float v = float(std::sqrt(1 - ax / half) * std::pow(1 - std::clamp(up, 0.0, 1.0), 0.6) * (0.85 + n * turb));
                        best = std::max(best, v);
                    }
                    if (best <= 0.01f)
                        continue;
                    float r, g, b;
                    flameColor(std::min(1.f, best * 1.6f), r, g, b);
                    if (palette == 1) std::swap(r, b);
                    else if (palette == 2) std::swap(r, g);
                    else if (palette == 3) b = r * 0.9f;
                    const float a = std::min(1.f, best * 2.2f);
                    // Screen the flame over what is there (premultiplied).
                    const QRgb d = o[x];
                    const float da = qAlpha(d) / 255.f;
                    auto scr = [&](float base, float add) { return base + add * a - base * add * a; };
                    const float na = da + a - da * a;
                    o[x] = qRgba(to8(scr(qRed(d) / 255.f, r)), to8(scr(qGreen(d) / 255.f, g)), to8(scr(qBlue(d) / 255.f, b)), to8(na));
                    // Keep premultiplied colour within alpha.
                    const QRgb q = o[x];
                    o[x] = qRgba(std::min(qRed(q), qAlpha(q)), std::min(qGreen(q), qAlpha(q)), std::min(qBlue(q), qAlpha(q)), qAlpha(q));
                }
            });
        });
    add("Render", "tree", "Tree…",
        {C("type", "Base Tree Type", {"Broadleaf", "Conifer", "Weeping", "Bushy", "Palm"}), P("x", "Position X", 0, 100, 50, " %"),
         P("size", "Size", 10, 100, 60, " %"), P("thickness", "Branch Thickness", 10, 300, 100, " %"),
         P("leaves", "Leaves Amount", 0, 100, 60), P("leafSize", "Leaves Size", 10, 300, 100, " %"),
         Col("wood", "Branch Color", qRgb(0x5a, 0x3d, 0x22)), Col("leaf", "Leaf Color", qRgb(0x3f, 0x8f, 0x2e)), S()},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const int type = int(num(p, "type"));
            const double H = c.docSize.height();
            const double size = num(p, "size", 60) / 100.0 * H;
            const QPointF base(num(p, "x", 50) / 100.0 * c.docSize.width() - c.offset.x(), H - c.offset.y() - 2);
            const QColor wood = colorParam(p, "wood", qRgb(0x5a, 0x3d, 0x22)), leaf = colorParam(p, "leaf", qRgb(0x3f, 0x8f, 0x2e));
            const double leaves = num(p, "leaves", 60) / 100.0, leafSize = num(p, "leafSize", 100) / 100.0;
            Rng rng(seedOf(p), 11);
            QPainter pt(&img);
            pt.setRenderHint(QPainter::Antialiasing);
            std::vector<QPointF> tips;
            const int depth = type == 1 ? 14 : type == 4 ? 8 : type == 3 ? 7 : 8;
            const double first = type == 1 ? size / 14 : type == 4 ? size / 8 : size * 0.3;
            drawBranch(pt, rng, base, -kPi / 2, first, size * 0.045 * num(p, "thickness", 100) / 100.0, depth, type, wood, leaf,
                       leaves, leafSize, tips);
            // Leaves (fronds for the palm).
            pt.setPen(Qt::NoPen);
            const double ls = size * 0.018 * leafSize;
            if (type == 4 && !tips.empty()) {
                const QPointF top = tips.back();
                pt.setPen(QPen(leaf, std::max(1.0, ls * 0.5), Qt::SolidLine, Qt::RoundCap));
                for (int i = 0; i < 9; ++i) {
                    const double a = -kPi / 2 + (i - 4) * 0.42;
                    const QPointF end = top + QPointF(std::cos(a), std::sin(a) * 0.5 + 0.55) * size * 0.32;
                    QPainterPath frond(top);
                    frond.quadTo(top + QPointF(std::cos(a), std::sin(a)) * size * 0.2, end);
                    pt.drawPath(frond);
                }
                return;
            }
            for (const QPointF& t : tips) {
                const int n = int(leaves * 10);
                for (int i = 0; i < n; ++i) {
                    QColor lc = leaf;
                    lc = lc.lighter(85 + int(rng.uni() * 35));
                    pt.setBrush(lc);
                    const QPointF at = t + QPointF((rng.uni() - 0.5) * ls * 4, (rng.uni() - 0.5) * ls * 4);
                    pt.save();
                    pt.translate(at);
                    pt.rotate(rng.uni() * 360);
                    if (type == 1)
                        pt.drawRect(QRectF(-ls * 0.15, -ls * 0.9, ls * 0.3, ls * 1.8)); // needles
                    else
                        pt.drawEllipse(QRectF(-ls * 0.5, -ls, ls, ls * 2));
                    pt.restore();
                }
            }
        });
    add("Render", "pictureFrame", "Picture Frame…",
        {C("style", "Frame", {"Simple Line", "Double Line", "Wood", "Gold", "Vines", "Rounded Mat", "Film Strip"}),
         P("size", "Size", 1, 30, 6, " %"), Col("color", "Color", qRgb(0x30, 0x24, 0x18)), Col("mat", "Mat / Leaf Color", qRgb(0xf2, 0xee, 0xe4)), S()},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const int style = int(num(p, "style"));
            const QRectF r(-c.offset.x(), -c.offset.y(), c.docSize.width(), c.docSize.height());
            const double s = num(p, "size", 6) / 100.0 * std::min(r.width(), r.height());
            const QColor col = colorParam(p, "color", qRgb(0x30, 0x24, 0x18)), mat = colorParam(p, "mat", qRgb(0xf2, 0xee, 0xe4));
            QPainter pt(&img);
            pt.setRenderHint(QPainter::Antialiasing);
            QPainterPath outer, inner;
            outer.addRect(r);
            const QRectF in = r.adjusted(s, s, -s, -s);
            if (style == 5)
                inner.addRoundedRect(in, s * 0.8, s * 0.8);
            else
                inner.addRect(in);
            const QPainterPath ring = outer.subtracted(inner);
            switch (style) {
            case 0:
                pt.fillPath(ring, col);
                break;
            case 1:
                pt.fillPath(ring, mat);
                pt.setPen(QPen(col, std::max(1.0, s * 0.12)));
                pt.drawRect(r.adjusted(s * 0.15, s * 0.15, -s * 0.15, -s * 0.15));
                pt.drawRect(in.adjusted(-s * 0.2, -s * 0.2, s * 0.2, s * 0.2));
                break;
            case 2:
            case 3: {
                // Bevelled moulding: lighter top/left, darker bottom/right.
                const QColor b = style == 3 ? QColor(0xc8, 0x9a, 0x2e) : col.lighter(150);
                const QPointF o[4] = {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
                const QPointF i[4] = {in.topLeft(), in.topRight(), in.bottomRight(), in.bottomLeft()};
                const int shade[4] = {130, 105, 70, 90};
                for (int k = 0; k < 4; ++k) {
                    QPainterPath side;
                    side.moveTo(o[k]);
                    side.lineTo(o[(k + 1) % 4]);
                    side.lineTo(i[(k + 1) % 4]);
                    side.lineTo(i[k]);
                    side.closeSubpath();
                    QLinearGradient g(o[k], i[k]);
                    g.setColorAt(0, b.lighter(shade[k]));
                    g.setColorAt(0.5, b.darker(115).lighter(shade[k]));
                    g.setColorAt(1, b.darker(160));
                    pt.fillPath(side, g);
                }
                if (style == 2) {
                    // Wood grain lines.
                    Rng rng(seedOf(p), 5);
                    pt.setClipPath(ring);
                    pt.setPen(QPen(QColor(0, 0, 0, 40), 1));
                    for (int k = 0; k < 120; ++k) {
                        const double t = rng.uni();
                        pt.drawLine(QPointF(r.left(), r.top() + t * r.height()), QPointF(r.right(), r.top() + t * r.height() + (rng.uni() - 0.5) * 6));
                        pt.drawLine(QPointF(r.left() + t * r.width(), r.top()), QPointF(r.left() + t * r.width() + (rng.uni() - 0.5) * 6, r.bottom()));
                    }
                }
                break;
            }
            case 4: {
                // Vines with leaves along the border.
                Rng rng(seedOf(p), 9);
                pt.setPen(QPen(col, std::max(1.0, s * 0.08)));
                QPainterPath vine;
                const QRectF mid = r.adjusted(s / 2, s / 2, -s / 2, -s / 2);
                const double per = 2 * (mid.width() + mid.height());
                const int n = int(per / (s * 0.7));
                auto at = [&](double t) {
                    double d = t * per;
                    if (d < mid.width()) return QPointF(mid.left() + d, mid.top());
                    d -= mid.width();
                    if (d < mid.height()) return QPointF(mid.right(), mid.top() + d);
                    d -= mid.height();
                    if (d < mid.width()) return QPointF(mid.right() - d, mid.bottom());
                    d -= mid.width();
                    return QPointF(mid.left(), mid.bottom() - d);
                };
                for (int k = 0; k <= n; ++k) {
                    const QPointF q = at(double(k) / n) + QPointF(std::sin(k * 1.3) * s * 0.18, std::cos(k * 1.7) * s * 0.18);
                    if (k == 0) vine.moveTo(q); else vine.lineTo(q);
                }
                pt.setBrush(Qt::NoBrush);
                pt.drawPath(vine);
                pt.setPen(Qt::NoPen);
                for (int k = 0; k < n * 2; ++k) {
                    const QPointF q = at(rng.uni());
                    pt.setBrush(mat.value() > 200 ? QColor(0x4c, 0x8c, 0x3a) : mat);
                    pt.save();
                    pt.translate(q + QPointF((rng.uni() - 0.5) * s * 0.5, (rng.uni() - 0.5) * s * 0.5));
                    pt.rotate(rng.uni() * 360);
                    pt.drawEllipse(QRectF(-s * 0.12, -s * 0.25, s * 0.24, s * 0.5));
                    pt.restore();
                }
                break;
            }
            case 5:
                pt.fillPath(ring, mat);
                pt.setPen(QPen(col, std::max(1.0, s * 0.06)));
                pt.setBrush(Qt::NoBrush);
                pt.drawPath(inner);
                pt.fillPath(outer.subtracted([&] { QPainterPath q; q.addRect(r.adjusted(s * 0.25, s * 0.25, -s * 0.25, -s * 0.25)); return q; }()), col);
                break;
            default: {
                pt.fillPath(ring, QColor(0x14, 0x14, 0x14));
                // Sprocket holes along the top and bottom.
                pt.setBrush(mat);
                pt.setPen(Qt::NoPen);
                const double hw = s * 0.35, hh = s * 0.45;
                for (double x = r.left() + hw; x < r.right() - hw; x += hw * 2.2) {
                    pt.drawRoundedRect(QRectF(x, r.top() + (s - hh) / 2, hw, hh), 2, 2);
                    pt.drawRoundedRect(QRectF(x, r.bottom() - (s + hh) / 2, hw, hh), 2, 2);
                }
                break;
            }
            }
        });

    // ================================================================ Stylize / Pixelate / Other / Video
    add("Stylize", "extrude", "Extrude…",
        {C("type", "Type", {"Blocks", "Pyramids"}), P("size", "Size", 2, 255, 30, " px"), P("depth", "Depth", 1, 255, 30),
         C("depthMode", "Depth From", {"Random", "Level-based"}), B("solid", "Solid Front Faces", false),
         B("mask", "Mask Incomplete Blocks", false), S()},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const QImage src = img.copy();
            const int size = std::max(2, int(num(p, "size", 30)));
            const double depth = num(p, "depth", 30);
            const bool pyramids = int(num(p, "type")) == 1, level = int(num(p, "depthMode")) == 1;
            const bool solid = p.value("solid").toBool(), maskInc = p.value("mask").toBool();
            const QPointF ctr(img.width() / 2.0, img.height() / 2.0);
            struct Cell { QRect r; double d; QColor c; };
            std::vector<Cell> cells;
            Rng rng(seedOf(p), 1);
            for (int y = 0; y < img.height(); y += size)
                for (int x = 0; x < img.width(); x += size) {
                    const QRect r(x, y, std::min(size, img.width() - x), std::min(size, img.height() - y));
                    if (maskInc && (r.width() < size || r.height() < size))
                        continue;
                    // Average colour.
                    long sr = 0, sg = 0, sb = 0, sa = 0, n = 0;
                    for (int yy = r.top(); yy <= r.bottom(); yy += 2)
                        for (int xx = r.left(); xx <= r.right(); xx += 2) {
                            const QRgb q = src.pixel(xx, yy);
                            sr += qRed(q); sg += qGreen(q); sb += qBlue(q); sa += qAlpha(q); ++n;
                        }
                    const QColor c = sa ? QColor(int(sr * 255 / sa), int(sg * 255 / sa), int(sb * 255 / sa), int(sa / n)) : QColor(0, 0, 0, 0);
                    const double d = level ? depth * qGray(c.rgb()) / 255.0 : depth * rng.uni();
                    cells.push_back({r, d, c});
                }
            std::sort(cells.begin(), cells.end(), [](const Cell& a, const Cell& b) { return a.d < b.d; });
            img.fill(Qt::black);
            QPainter pt(&img);
            pt.setRenderHint(QPainter::Antialiasing);
            pt.setPen(Qt::NoPen);
            const double k = 1.0 / std::max(img.width(), img.height());
            for (const Cell& cell : cells) {
                const QRectF base(cell.r);
                const double grow = 1 + cell.d * k * 2.2;
                const QPointF fc = ctr + (base.center() - ctr) * grow;
                const QRectF front(fc - QPointF(base.width() / 2, base.height() / 2), base.size());
                if (pyramids) {
                    const QPointF apex = fc;
                    const QPointF b4[4] = {base.topLeft(), base.topRight(), base.bottomRight(), base.bottomLeft()};
                    const int shade[4] = {125, 100, 70, 90};
                    for (int s = 0; s < 4; ++s) {
                        QPainterPath tri;
                        tri.moveTo(b4[s]);
                        tri.lineTo(b4[(s + 1) % 4]);
                        tri.lineTo(apex);
                        tri.closeSubpath();
                        pt.fillPath(tri, cell.c.lighter(shade[s]));
                    }
                    continue;
                }
                const QPointF b4[4] = {base.topLeft(), base.topRight(), base.bottomRight(), base.bottomLeft()};
                const QPointF f4[4] = {front.topLeft(), front.topRight(), front.bottomRight(), front.bottomLeft()};
                for (int s = 0; s < 4; ++s) {
                    QPainterPath side;
                    side.moveTo(b4[s]);
                    side.lineTo(b4[(s + 1) % 4]);
                    side.lineTo(f4[(s + 1) % 4]);
                    side.lineTo(f4[s]);
                    side.closeSubpath();
                    pt.fillPath(side, cell.c.darker(s % 2 ? 160 : 130));
                }
                if (solid)
                    pt.fillRect(front, cell.c);
                else
                    pt.drawImage(front, src, base);
            }
        });
    add("Pixelate", "facet", "Facet",
        {},
        [](QImage& img, const QJsonObject&, const Context&) {
            // Kuwahara: each pixel takes the calmest of four neighbouring squares, giving flat painted facets.
            const FImg src = toF(img);
            FImg dst = src;
            const int r = 2;
            parallelRows(src.h, [&](int y) {
                for (int x = 0; x < src.w; ++x) {
                    float best = 1e9f, out[4] = {0, 0, 0, 0};
                    for (int q = 0; q < 4; ++q) {
                        const int x0 = q & 1 ? x : x - r, y0 = q & 2 ? y : y - r;
                        float m[4] = {0, 0, 0, 0}, l2 = 0, l1 = 0;
                        int n = 0;
                        for (int yy = y0; yy <= y0 + r; ++yy)
                            for (int xx = x0; xx <= x0 + r; ++xx) {
                                const float* s = src.px(std::clamp(xx, 0, src.w - 1), std::clamp(yy, 0, src.h - 1));
                                for (int c = 0; c < 4; ++c)
                                    m[c] += s[c];
                                const float l = lumf(s[0], s[1], s[2]);
                                l1 += l;
                                l2 += l * l;
                                ++n;
                            }
                        const float var = l2 / n - (l1 / n) * (l1 / n);
                        if (var < best) {
                            best = var;
                            for (int c = 0; c < 4; ++c)
                                out[c] = m[c] / n;
                        }
                    }
                    float* d = dst.px(x, y);
                    for (int c = 0; c < 4; ++c)
                        d[c] = out[c];
                }
            });
            fromF(dst, img);
        });
    {
        std::vector<Param> ps;
        for (int i = 0; i < 25; ++i)
            ps.push_back(P(QString("k%1").arg(i), QString("Row %1, Column %2").arg(i / 5 + 1).arg(i % 5 + 1), -999, 999,
                            i == 12 ? 5 : (i == 7 || i == 11 || i == 13 || i == 17) ? -1 : 0));
        ps.push_back(P("scale", "Scale", 1, 9999, 1));
        ps.push_back(P("offset", "Offset", -9999, 9999, 0));
        add("Other", "custom", "Custom…", ps, [](QImage& img, const QJsonObject& p, const Context&) {
            float k[25];
            for (int i = 0; i < 25; ++i)
                k[i] = float(num(p, QString("k%1").arg(i).toLatin1().constData(), i == 12 ? 5 : (i == 7 || i == 11 || i == 13 || i == 17) ? -1 : 0));
            const float scale = float(std::max(1.0, num(p, "scale", 1))), offset = float(num(p, "offset") / 255.0);
            const FImg src = toF(img);
            FImg dst = src;
            parallelRows(src.h, [&](int y) {
                for (int x = 0; x < src.w; ++x) {
                    float acc[3] = {0, 0, 0};
                    for (int j = 0; j < 25; ++j) {
                        if (k[j] == 0)
                            continue;
                        float r, g, b;
                        unpre(src.px(std::clamp(x + j % 5 - 2, 0, src.w - 1), std::clamp(y + j / 5 - 2, 0, src.h - 1)), r, g, b);
                        acc[0] += r * k[j];
                        acc[1] += g * k[j];
                        acc[2] += b * k[j];
                    }
                    float* d = dst.px(x, y);
                    for (int c = 0; c < 3; ++c)
                        d[c] = std::clamp(acc[c] / scale + offset, 0.f, 1.f) * d[3];
                }
            });
            fromF(dst, img);
        });
    }
    add("Other", "hsbHsl", "HSB/HSL…",
        {C("mode", "Conversion", {"RGB to HSB", "RGB to HSL", "HSB to RGB", "HSL to RGB"})},
        [](QImage& img, const QJsonObject& p, const Context&) {
            const int mode = int(num(p, "mode"));
            perPixel(img, [mode](float& r, float& g, float& b, int, int) {
                QColor c;
                if (mode < 2) {
                    c = QColor::fromRgbF(r, g, b);
                    float h, s, v;
                    if (mode == 0) c.getHsvF(&h, &s, &v); else c.getHslF(&h, &s, &v);
                    r = std::max(0.f, h);
                    g = s;
                    b = v;
                } else {
                    c = mode == 2 ? QColor::fromHsvF(std::clamp(r, 0.f, 1.f), g, b) : QColor::fromHslF(std::clamp(r, 0.f, 1.f), g, b);
                    r = float(c.redF());
                    g = float(c.greenF());
                    b = float(c.blueF());
                }
            });
        });
    add("Video", "deinterlace", "De-Interlace…",
        {C("eliminate", "Eliminate", {"Odd Fields", "Even Fields"}), C("create", "Create New Fields by", {"Duplication", "Interpolation"})},
        [](QImage& img, const QJsonObject& p, const Context& c) {
            const int drop = int(num(p, "eliminate"));
            const bool interp = int(num(p, "create")) == 1;
            const QImage src = img.copy();
            for (int y = 0; y < img.height(); ++y) {
                const int dy = y + c.offset.y();
                if ((dy & 1) != (drop == 0 ? 1 : 0))
                    continue;
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                const QRgb* a = reinterpret_cast<const QRgb*>(src.constScanLine(std::max(0, y - 1)));
                const QRgb* b = reinterpret_cast<const QRgb*>(src.constScanLine(std::min(img.height() - 1, y + 1)));
                for (int x = 0; x < img.width(); ++x)
                    o[x] = interp ? qRgba((qRed(a[x]) + qRed(b[x])) / 2, (qGreen(a[x]) + qGreen(b[x])) / 2,
                                          (qBlue(a[x]) + qBlue(b[x])) / 2, (qAlpha(a[x]) + qAlpha(b[x])) / 2)
                                  : (y > 0 ? a[x] : b[x]);
            }
        });
    add("Video", "ntscColors", "NTSC Colors", {}, [](QImage& img, const QJsonObject&, const Context&) {
        // Keep colours inside what broadcast video can carry: limit saturation where it would overload.
        perPixel(img, [](float& r, float& g, float& b, int, int) {
            const float y = 0.299f * r + 0.587f * g + 0.114f * b;
            const float i = 0.596f * r - 0.274f * g - 0.322f * b, q = 0.211f * r - 0.523f * g + 0.312f * b;
            const float chroma = std::sqrt(i * i + q * q);
            const float limit = 1.2f * 0.925f - y; // peak composite level
            float k = 1.f;
            if (chroma > limit && chroma > 1e-5f)
                k = std::max(0.f, limit / chroma);
            if (chroma > 0.5f)
                k = std::min(k, 0.5f / chroma);
            const float ni = i * k, nq = q * k;
            r = std::clamp(y + 0.956f * ni + 0.621f * nq, 0.f, 1.f);
            g = std::clamp(y - 0.272f * ni - 0.647f * nq, 0.f, 1.f);
            b = std::clamp(y - 1.106f * ni + 1.703f * nq, 0.f, 1.f);
        });
    });
}

} // namespace Filters
