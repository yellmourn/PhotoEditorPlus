#include "GradientDef.h"

#include <QJsonArray>
#include <QRandomGenerator>

#include <algorithm>
#include <array>
#include <cmath>

namespace {

double clamp01(double v) { return std::clamp(v, 0.0, 1.0); }

// Position between two stops, bent so that it is 0.5 at the midpoint.
double bend(double f, double mid)
{
    mid = std::clamp(mid, 0.01, 0.99);
    return f < mid ? 0.5 * f / mid : 0.5 + 0.5 * (f - mid) / (1 - mid);
}

// Values at the stops joined by straight lines or, with smoothness, by a curve that never overshoots.
struct Track {
    std::vector<double> x, y, mid, slope;

    void finish()
    {
        const size_t n = x.size();
        slope.assign(n, 0);
        if (n < 3)
            return;
        std::vector<double> d(n - 1);
        for (size_t i = 0; i + 1 < n; ++i)
            d[i] = (y[i + 1] - y[i]) / std::max(1e-6, x[i + 1] - x[i]);
        slope.front() = d.front();
        slope.back() = d.back();
        for (size_t i = 1; i + 1 < n; ++i)
            slope[i] = d[i - 1] * d[i] <= 0 ? 0 : 2 * d[i - 1] * d[i] / (d[i - 1] + d[i]);
    }

    double at(double t, double smooth) const
    {
        if (t <= x.front())
            return y.front();
        if (t >= x.back())
            return y.back();
        size_t i = 0;
        while (i + 2 < x.size() && t > x[i + 1])
            ++i;
        const double w = std::max(1e-6, x[i + 1] - x[i]);
        const double f = bend(clamp01((t - x[i]) / w), mid[i]);
        const double line = y[i] + (y[i + 1] - y[i]) * f;
        if (smooth <= 0 || x.size() < 3)
            return line;
        const double f2 = f * f, f3 = f2 * f;
        const double curve = (2 * f3 - 3 * f2 + 1) * y[i] + (f3 - 2 * f2 + f) * w * slope[i] + (3 * f2 - 2 * f3) * y[i + 1] +
                             (f3 - f2) * w * slope[i + 1];
        return line + (std::clamp(curve, std::min(y[i], y[i + 1]), std::max(y[i], y[i + 1])) - line) * smooth;
    }
};

// Random curve over 0..1 with 0..1 values: broad waves, with more and more fine ones as roughness goes up.
std::vector<double> wander(QRandomGenerator& rng, double roughness, int n)
{
    std::vector<double> out(size_t(n), 0.0);
    double weight = 1, total = 0;
    for (int knots = 4; knots <= 128; knots *= 2) {
        std::vector<double> k(size_t(knots) + 1);
        for (double& v : k)
            v = rng.generateDouble();
        for (int i = 0; i < n; ++i) {
            const double p = double(i) / (n - 1) * knots;
            const int a = std::min(int(p), knots - 1);
            double f = p - a;
            f = f * f * (3 - 2 * f);
            out[size_t(i)] += weight * (k[size_t(a)] + (k[size_t(a) + 1] - k[size_t(a)]) * f);
        }
        total += weight;
        weight *= 0.15 + 0.85 * roughness;
        if (roughness < 0.02)
            break;
    }
    // Use the full range.
    const auto [lo, hi] = std::minmax_element(out.begin(), out.end());
    const double a = *lo, w = std::max(1e-6, *hi - a);
    for (double& v : out)
        v = (v - a) / w;
    Q_UNUSED(total);
    return out;
}

QColor fromLab(double L, double a, double b) // 0..1 each (a and b: 0.5 = none)
{
    const double fy = (L * 100 + 16) / 116, fx = fy + (a - 0.5) * 255 / 500, fz = fy - (b - 0.5) * 255 / 200;
    auto inv = [](double f) { return f > 6.0 / 29 ? f * f * f : 3 * (6.0 / 29) * (6.0 / 29) * (f - 4.0 / 29); };
    const double X = 0.9505 * inv(fx), Y = inv(fy), Z = 1.089 * inv(fz);
    auto gamma = [](double v) { return clamp01(v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - 0.055); };
    return QColor::fromRgbF(float(gamma(3.2406 * X - 1.5372 * Y - 0.4986 * Z)), float(gamma(-0.9689 * X + 1.8758 * Y + 0.0415 * Z)),
                            float(gamma(0.0557 * X - 0.2040 * Y + 1.0570 * Z)));
}

} // namespace

void GradientDef::sort()
{
    std::stable_sort(colors.begin(), colors.end(), [](const ColorStop& a, const ColorStop& b) { return a.pos < b.pos; });
    std::stable_sort(alphas.begin(), alphas.end(), [](const AlphaStop& a, const AlphaStop& b) { return a.pos < b.pos; });
}

GradientDef GradientDef::fixedTo(const QColor& fg, const QColor& bg) const
{
    GradientDef d = *this;
    for (ColorStop& c : d.colors) {
        if (c.source != Fixed) {
            const int a = c.source == Foreground ? 0 : 1;
            c.color = QColor::fromRgb((a ? bg : fg).rgb());
            c.source = Fixed;
        }
    }
    return d;
}

QGradientStops GradientDef::stops(const QColor& fg, const QColor& bg) const
{
    QGradientStops out;
    if (noise) {
        constexpr int n = 192;
        QRandomGenerator rng(seed);
        std::vector<double> ch[4];
        for (auto& c : ch)
            c = wander(rng, roughness, n);
        for (int i = 0; i < n; ++i) {
            double v[3];
            for (int k = 0; k < 3; ++k)
                v[k] = clamp01(low[k] + (high[k] - low[k]) * ch[k][size_t(i)]);
            QColor c = model == 1   ? QColor::fromHsvF(float(std::min(v[0], 0.9999)), float(v[1]), float(v[2]))
                       : model == 2 ? fromLab(v[0], v[1], v[2])
                                    : QColor::fromRgbF(float(v[0]), float(v[1]), float(v[2]));
            if (restrictColors) {
                float h, s, b;
                c.getHsvF(&h, &s, &b);
                c = QColor::fromHsvF(std::max(0.f, h), std::min(s, 0.75f), std::min(b, 0.95f));
            }
            if (transparency)
                c.setAlphaF(float(ch[3][size_t(i)]));
            out.push_back({double(i) / (n - 1), QColor::fromRgba(c.rgba())});
        }
        return out;
    }

    GradientDef d = fixedTo(fg, bg);
    d.sort();
    if (d.colors.isEmpty())
        d.colors = {{0, Qt::black, 0.5, Fixed}};
    if (d.alphas.isEmpty())
        d.alphas = {{0, 1, 0.5}};
    Track t[4];
    for (const ColorStop& c : d.colors) {
        const double v[3] = {c.color.redF(), c.color.greenF(), c.color.blueF()};
        for (int k = 0; k < 3; ++k) {
            t[k].x.push_back(clamp01(c.pos));
            t[k].y.push_back(v[k]);
            t[k].mid.push_back(c.mid);
        }
    }
    for (const AlphaStop& a : d.alphas) {
        t[3].x.push_back(clamp01(a.pos));
        t[3].y.push_back(clamp01(a.alpha));
        t[3].mid.push_back(a.mid);
    }
    for (Track& k : t)
        k.finish();
    // Two stops at one place are a hard edge: both sides are written out.
    std::vector<double> at{0, 1};
    std::vector<double> edges;
    auto collect = [&](const Track& k) {
        for (size_t i = 0; i < k.x.size(); ++i) {
            at.push_back(k.x[i]);
            if (i + 1 < k.x.size()) {
                const double w = k.x[i + 1] - k.x[i];
                if (w < 1e-6) {
                    edges.push_back(k.x[i]);
                    continue;
                }
                at.push_back(k.x[i] + w * std::clamp(k.mid[i], 0.01, 0.99));
                if (smoothness > 0 && k.x.size() > 2)
                    for (int s = 1; s < 16; ++s)
                        at.push_back(k.x[i] + w * s / 16);
            }
        }
    };
    collect(t[0]);
    collect(t[3]);
    std::sort(at.begin(), at.end());
    at.erase(std::unique(at.begin(), at.end(), [](double a, double b) { return b - a < 1e-6; }), at.end());
    auto color = [&](double p) {
        return QColor::fromRgba(qRgba(qRound(t[0].at(p, smoothness) * 255), qRound(t[1].at(p, smoothness) * 255),
                                      qRound(t[2].at(p, smoothness) * 255), qRound(t[3].at(p, smoothness) * 255)));
    };
    for (double p : at) {
        const bool edge = std::any_of(edges.begin(), edges.end(), [&](double e) { return std::abs(e - p) < 1e-6; });
        if (edge) {
            out.push_back({p, color(p - 1e-5)});
            out.push_back({p, color(p + 1e-5)});
        } else {
            out.push_back({p, color(p)});
        }
    }
    return out;
}

QJsonObject GradientDef::toJson() const
{
    QJsonObject o;
    if (noise) {
        o["noise"] = true;
        o["rough"] = roughness;
        o["model"] = model;
        o["low"] = QJsonArray{low[0], low[1], low[2]};
        o["high"] = QJsonArray{high[0], high[1], high[2]};
        o["restrict"] = restrictColors;
        o["alpha"] = transparency;
        o["seed"] = double(seed);
    }
    QJsonArray c, a;
    for (const ColorStop& s : colors)
        c.append(QJsonArray{s.pos, s.color.name(QColor::HexRgb), s.mid, s.source});
    for (const AlphaStop& s : alphas)
        a.append(QJsonArray{s.pos, s.alpha, s.mid});
    o["colors"] = c;
    o["alphas"] = a;
    o["smooth"] = smoothness;
    return o;
}

GradientDef GradientDef::fromJson(const QJsonObject& o)
{
    GradientDef d;
    d.noise = o["noise"].toBool();
    d.roughness = clamp01(o["rough"].toDouble(0.5));
    d.model = std::clamp(o["model"].toInt(), 0, 2);
    for (int i = 0; i < 3; ++i) {
        d.low[i] = clamp01(o["low"].toArray().at(i).toDouble(0));
        d.high[i] = clamp01(o["high"].toArray().at(i).toDouble(1));
    }
    d.restrictColors = o["restrict"].toBool(true);
    d.transparency = o["alpha"].toBool();
    d.seed = quint32(o["seed"].toDouble(1));
    d.smoothness = clamp01(o["smooth"].toDouble(1));
    if (o.contains("colors")) {
        d.colors.clear();
        for (const QJsonValue& v : o["colors"].toArray()) {
            const QJsonArray s = v.toArray();
            const QColor c(s.at(1).toString());
            d.colors.push_back({clamp01(s.at(0).toDouble()), c.isValid() ? c : QColor(Qt::black), clamp01(s.at(2).toDouble(0.5)),
                                std::clamp(s.at(3).toInt(), 0, 2)});
        }
    }
    if (o.contains("alphas")) {
        d.alphas.clear();
        for (const QJsonValue& v : o["alphas"].toArray()) {
            const QJsonArray s = v.toArray();
            d.alphas.push_back({clamp01(s.at(0).toDouble()), clamp01(s.at(1).toDouble(1)), clamp01(s.at(2).toDouble(0.5))});
        }
    }
    if (d.colors.isEmpty() || d.alphas.isEmpty())
        d = GradientDef();
    d.sort();
    return d;
}

GradientDef GradientDef::fromStops(const QGradientStops& stops)
{
    GradientDef d;
    d.smoothness = 0;
    if (stops.isEmpty())
        return d;
    d.colors.clear();
    d.alphas.clear();
    bool plain = true;
    for (const auto& s : stops)
        plain &= s.second.alpha() == stops.first().second.alpha();
    for (const auto& s : stops) {
        d.colors.push_back({s.first, QColor::fromRgb(s.second.rgb()), 0.5, Fixed});
        if (!plain)
            d.alphas.push_back({s.first, s.second.alphaF(), 0.5});
    }
    if (plain)
        d.alphas = {{0, stops.first().second.alphaF(), 0.5}, {1, stops.first().second.alphaF(), 0.5}};
    return d;
}
