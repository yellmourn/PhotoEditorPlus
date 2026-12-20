#include "BlurGallery.h"

#include "FilterUtil.h"

#include <QJsonArray>
#include <QRandomGenerator>
#include <QSize>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <functional>

namespace Filters {
void variableBlurMap(QImage& img, double maxRadius, const std::function<double(int x, int y)>& radius, double bokeh,
                     double bokehRange);
}

namespace BlurGallery {

using namespace Filters::util;

namespace {
double smooth(double e0, double e1, double x)
{
    const double t = std::clamp((x - e0) / std::max(1e-9, e1 - e0), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

const char* kKindIds[] = {"field", "iris", "tilt", "path", "spin"};

QJsonArray pt(const QPointF& p) { return QJsonArray{p.x(), p.y()}; }
QPointF pt(const QJsonValue& v, const QPointF& def)
{
    const QJsonArray a = v.toArray();
    return a.size() == 2 ? QPointF(a[0].toDouble(), a[1].toDouble()) : def;
}
} // namespace

QString kindName(Kind k)
{
    switch (k) {
    case Kind::Field: return "Field Blur";
    case Kind::Iris: return "Iris Blur";
    case Kind::TiltShift: return "Tilt-Shift";
    case Kind::Path: return "Path Blur";
    case Kind::Spin: return "Spin Blur";
    }
    return QString();
}

QJsonObject toJson(const std::vector<Pin>& pins, const Effects& fx)
{
    QJsonArray arr;
    for (const Pin& p : pins) {
        QJsonObject o;
        o["kind"] = kKindIds[int(p.kind)];
        o["c"] = pt(p.c);
        o["blur"] = p.blur;
        switch (p.kind) {
        case Kind::Field:
            break;
        case Kind::Iris:
        case Kind::Spin:
            o["rx"] = p.rx;
            o["ry"] = p.ry;
            o["angle"] = p.angle;
            o["feather"] = p.feather;
            break;
        case Kind::TiltShift:
            o["angle"] = p.angle;
            o["focus"] = p.focus;
            o["trans"] = p.trans;
            o["sides"] = p.sides;
            break;
        case Kind::Path:
            o["p2"] = pt(p.p2);
            o["ctrl"] = pt(p.ctrl);
            o["taper"] = p.taper;
            o["centered"] = p.centered;
            break;
        }
        arr.append(o);
    }
    QJsonObject o;
    o["pins"] = arr;
    o["bokeh"] = fx.bokeh;
    o["range"] = fx.range;
    o["noise"] = fx.noise;
    o["mono"] = fx.monochrome;
    return o;
}

void fromJson(const QJsonObject& o, std::vector<Pin>& pins, Effects& fx)
{
    pins.clear();
    for (const QJsonValue& v : o.value("pins").toArray()) {
        const QJsonObject q = v.toObject();
        Pin p;
        const QString k = q.value("kind").toString();
        for (int i = 0; i < 5; ++i)
            if (k == kKindIds[i])
                p.kind = Kind(i);
        p.c = pt(q.value("c"), QPointF());
        p.blur = q.value("blur").toDouble(15);
        p.rx = q.value("rx").toDouble(150);
        p.ry = q.value("ry").toDouble(150);
        p.angle = q.value("angle").toDouble(0);
        p.feather = q.value("feather").toDouble(0.5);
        p.focus = q.value("focus").toDouble(60);
        p.trans = q.value("trans").toDouble(120);
        p.sides = q.value("sides").toInt(0);
        p.p2 = pt(q.value("p2"), p.c + QPointF(200, 0));
        p.ctrl = pt(q.value("ctrl"), (p.c + p.p2) / 2);
        p.taper = q.value("taper").toDouble(0);
        p.centered = q.value("centered").toBool(true);
        pins.push_back(p);
    }
    fx.bokeh = o.value("bokeh").toDouble(0);
    fx.range = o.value("range").toDouble(0.75);
    fx.noise = o.value("noise").toDouble(0);
    fx.monochrome = o.value("mono").toBool(true);
}

Pin defaultPin(Kind k, const QPointF& at, const QSize& doc)
{
    Pin p;
    p.kind = k;
    p.c = at;
    const double s = std::max(32, std::min(doc.width(), doc.height()));
    switch (k) {
    case Kind::Field:
        p.blur = 15;
        break;
    case Kind::Iris:
        p.blur = 15;
        p.rx = p.ry = s * 0.22;
        p.feather = 0.5;
        break;
    case Kind::TiltShift:
        p.blur = 15;
        p.focus = s * 0.08;
        p.trans = s * 0.16;
        break;
    case Kind::Spin:
        p.blur = 15; // degrees
        p.rx = p.ry = s * 0.18;
        p.feather = 0.2;
        break;
    case Kind::Path:
        p.blur = 50;
        p.c = at - QPointF(s * 0.2, 0);
        p.p2 = at + QPointF(s * 0.2, 0);
        p.ctrl = at;
        break;
    }
    return p;
}

void render(QImage& img, const std::vector<Pin>& pins, const Effects& fx, const QPoint& offset, double k)
{
    if (img.isNull() || pins.empty())
        return;
    if (img.format() != QImage::Format_ARGB32_Premultiplied)
        img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    // Pin geometry in image pixels.
    auto loc = [&](const QPointF& d) { return QPointF(d.x() * k - offset.x(), d.y() * k - offset.y()); };

    std::vector<const Pin*> field, iris, tilt;
    for (const Pin& p : pins) {
        if (p.kind == Kind::Field)
            field.push_back(&p);
        else if (p.kind == Kind::Iris)
            iris.push_back(&p);
        else if (p.kind == Kind::TiltShift)
            tilt.push_back(&p);
    }

    // 1. Field, Iris and Tilt-Shift together make one blur map (the strongest wins).
    if (!field.empty() || !iris.empty() || !tilt.empty()) {
        double maxBlur = 0;
        for (const Pin& p : pins)
            if (p.kind == Kind::Field || p.kind == Kind::Iris || p.kind == Kind::TiltShift)
                maxBlur = std::max(maxBlur, p.blur * k);
        struct IrisG { QPointF c; double rx, ry, ca, sa, inner, blur; };
        struct TiltG { QPointF c; double ca, sa, focus, trans, blur; int sides; };
        std::vector<IrisG> ig;
        for (const Pin* p : iris) {
            const double a = qDegreesToRadians(p->angle);
            ig.push_back({loc(p->c), std::max(1.0, p->rx * k), std::max(1.0, p->ry * k), std::cos(a), std::sin(a),
                          std::clamp(p->feather, 0.0, 0.99), p->blur * k});
        }
        std::vector<TiltG> tg;
        for (const Pin* p : tilt) {
            const double a = qDegreesToRadians(p->angle);
            tg.push_back({loc(p->c), std::cos(a), std::sin(a), p->focus * k, std::max(1.0, p->trans * k), p->blur * k, p->sides});
        }
        std::vector<std::pair<QPointF, double>> fg;
        for (const Pin* p : field)
            fg.push_back({loc(p->c), p->blur * k});
        Filters::variableBlurMap(img, maxBlur, [&](int x, int y) {
            double r = 0;
            if (!fg.empty()) {
                if (fg.size() == 1) {
                    r = fg[0].second;
                } else {
                    double ws = 0, acc = 0;
                    for (const auto& [c, b] : fg) {
                        const double d2 = (x - c.x()) * (x - c.x()) + (y - c.y()) * (y - c.y()) + 1.0;
                        const double w = 1.0 / d2;
                        ws += w;
                        acc += b * w;
                    }
                    r = acc / ws;
                }
            }
            for (const IrisG& g : ig) {
                const double dx = x - g.c.x(), dy = y - g.c.y();
                const double u = (dx * g.ca + dy * g.sa) / g.rx, w = (-dx * g.sa + dy * g.ca) / g.ry;
                r = std::max(r, g.blur * smooth(g.inner, 1.0, std::hypot(u, w)));
            }
            for (const TiltG& g : tg) {
                const double d = -(x - g.c.x()) * g.sa + (y - g.c.y()) * g.ca;
                if ((g.sides == 1 && d > 0) || (g.sides == 2 && d < 0))
                    continue;
                r = std::max(r, g.blur * smooth(g.focus, g.focus + g.trans, std::fabs(d)));
            }
            return r;
        }, fx.bokeh, fx.range);
    }

    // 2. Spin and Path blurs, one after another.
    for (const Pin& p : pins) {
        if (p.kind == Kind::Spin) {
            const QPointF ctr = loc(p.c);
            const double rx = std::max(1.0, p.rx * k), ry = std::max(1.0, p.ry * k);
            const double a = qDegreesToRadians(p.angle), ca = std::cos(a), sa = std::sin(a);
            const double total = qDegreesToRadians(p.blur), feather = std::clamp(p.feather, 0.0, 1.0);
            const FImg src = toF(img);
            FImg dst = src;
            const int x0 = std::max(0, int(ctr.x() - std::max(rx, ry) - 2)), x1 = std::min(src.w, int(ctr.x() + std::max(rx, ry) + 2));
            const int y0 = std::max(0, int(ctr.y() - std::max(rx, ry) - 2)), y1 = std::min(src.h, int(ctr.y() + std::max(rx, ry) + 2));
            if (x1 <= x0 || y1 <= y0)
                continue;
            parallelRows(y1 - y0, [&](int row) {
                const int y = y0 + row;
                for (int x = x0; x < x1; ++x) {
                    const double dx = x + 0.5 - ctr.x(), dy = y + 0.5 - ctr.y();
                    const double u = (dx * ca + dy * sa) / rx, w = (-dx * sa + dy * ca) / ry;
                    const double e = std::hypot(u, w);
                    const double amt = 1 - smooth(1 - feather, 1, e);
                    if (amt <= 0)
                        continue;
                    const double arc = std::hypot(dx, dy) * total * amt;
                    const int steps = std::clamp(int(arc), 2, 128);
                    float acc[4] = {0, 0, 0, 0}, s[4];
                    for (int i = 0; i < steps; ++i) {
                        const double t = (i / double(steps - 1) - 0.5) * total * amt;
                        sampleF(src, ctr.x() + dx * std::cos(t) - dy * std::sin(t), ctr.y() + dx * std::sin(t) + dy * std::cos(t), s, 1);
                        for (int q = 0; q < 4; ++q)
                            acc[q] += s[q];
                    }
                    float* d = dst.px(x, y);
                    for (int q = 0; q < 4; ++q)
                        d[q] = acc[q] / steps;
                }
            });
            fromF(dst, img);
        } else if (p.kind == Kind::Path) {
            const QPointF a = loc(p.c), b = loc(p.p2), m = loc(p.ctrl);
            const QPointF chord = b - a;
            const double len2 = chord.x() * chord.x() + chord.y() * chord.y();
            if (len2 < 1)
                continue;
            const double speed = p.blur * k, taper = std::clamp(p.taper, 0.0, 1.0);
            const FImg src = toF(img);
            FImg dst = src;
            parallelRows(src.h, [&](int y) {
                for (int x = 0; x < src.w; ++x) {
                    // Direction: the curve's tangent at the point nearest along the chord.
                    const double t = std::clamp(((x - a.x()) * chord.x() + (y - a.y()) * chord.y()) / len2, 0.0, 1.0);
                    QPointF dir = 2 * (1 - t) * (m - a) + 2 * t * (b - m);
                    const double dl = std::hypot(dir.x(), dir.y());
                    if (dl < 1e-6)
                        continue;
                    dir /= dl;
                    const double L = speed * (1 - taper * t);
                    const int steps = std::clamp(int(L), 1, 96);
                    float acc[4] = {0, 0, 0, 0}, s[4];
                    for (int i = 0; i < steps; ++i) {
                        const double q = steps == 1 ? 0 : (p.centered ? i / double(steps - 1) - 0.5 : -i / double(steps - 1)) * L;
                        sampleF(src, x + 0.5 + dir.x() * q, y + 0.5 + dir.y() * q, s, 1);
                        for (int c = 0; c < 4; ++c)
                            acc[c] += s[c];
                    }
                    float* d = dst.px(x, y);
                    for (int c = 0; c < 4; ++c)
                        d[c] = acc[c] / steps;
                }
            });
            fromF(dst, img);
        }
    }

    // 3. Noise: puts back grain that the blur smoothed away.
    if (fx.noise > 0) {
        const float amt = float(fx.noise) * 0.25f;
        for (int y = 0; y < img.height(); ++y) {
            QRandomGenerator rng(quint32(y * 7919 + 17));
            QRgb* row = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = 0; x < img.width(); ++x) {
                const int a = qAlpha(row[x]);
                if (!a)
                    continue;
                auto n = [&] { return float(rng.generateDouble() * 2 - 1) * amt * a; };
                const float g = n();
                const float r = fx.monochrome ? g : n(), gg = fx.monochrome ? g : n(), bb = fx.monochrome ? g : n();
                row[x] = qRgba(std::clamp(int(qRed(row[x]) + r), 0, a), std::clamp(int(qGreen(row[x]) + gg), 0, a),
                               std::clamp(int(qBlue(row[x]) + bb), 0, a), a);
            }
        }
    }
}

} // namespace BlurGallery
