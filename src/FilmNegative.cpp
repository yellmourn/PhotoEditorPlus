#include "FilmNegative.h"

#include "FilterUtil.h"

#include <QJsonArray>

#include <algorithm>
#include <array>
#include <cmath>

namespace FilmNegative {
namespace {

constexpr float kLeast = 0.0004f;

// Pictures hold gamma-encoded values; density counts light.
float density(float v, float base) { return -std::log10(std::max(kLeast, std::pow(std::max(v, 0.f), 2.2f)) / std::max(kLeast, std::pow(base, 2.2f))); }

QImage small(const QImage& img)
{
    return (std::max(img.width(), img.height()) > 700 ? img.scaled(700, 700, Qt::KeepAspectRatio, Qt::SmoothTransformation) : img).convertToFormat(QImage::Format_RGB32);
}

} // namespace

QColor findBase(const QImage& scan)
{
    const QImage s = small(scan);
    // Small areas, so that dust doesn't count. Pure white is the light box beside the film, not the film.
    struct Cell {
        double lum, r, g, b;
    };
    std::vector<Cell> cells;
    constexpr int n = 6;
    for (int y = 0; y + n <= s.height(); y += n)
        for (int x = 0; x + n <= s.width(); x += n) {
            double r = 0, g = 0, b = 0;
            for (int j = 0; j < n; ++j) {
                const QRgb* l = reinterpret_cast<const QRgb*>(s.constScanLine(y + j)) + x;
                for (int i = 0; i < n; ++i)
                    r += qRed(l[i]), g += qGreen(l[i]), b += qBlue(l[i]);
            }
            r /= n * n, g /= n * n, b /= n * n;
            if (std::min({r, g, b}) > 247)
                continue;
            cells.push_back({r * 0.3 + g * 0.6 + b * 0.1, r, g, b});
        }
    if (cells.empty())
        return QColor(255, 255, 255);
    std::sort(cells.begin(), cells.end(), [](const Cell& a, const Cell& b) { return a.lum > b.lum; });
    const size_t use = std::max<size_t>(1, cells.size() / 100);
    double r = 0, g = 0, b = 0;
    for (size_t i = 0; i < use; ++i)
        r += cells[i].r, g += cells[i].g, b += cells[i].b;
    auto c = [&](double v) { return std::clamp(int(std::lround(v / double(use))), 1, 255); };
    return QColor(c(r), c(g), c(b));
}

QJsonObject measured(const QImage& scan, const QJsonObject& settings, const QRectF& area)
{
    QJsonObject o = settings;
    const QImage s = small(scan);
    const QColor base(settings.value("base").toString("#ffffff"));
    const bool gray = settings.value("kind").toInt() == 1;
    const std::array<float, 3> b{float(base.redF()), float(base.greenF()), float(base.blueF())};
    const QRect r = QRectF(area.x() * s.width(), area.y() * s.height(), area.width() * s.width(), area.height() * s.height()).toRect() & s.rect();
    std::array<std::vector<float>, 3> d;
    for (int y = r.top(); y <= r.bottom(); ++y) {
        const QRgb* l = reinterpret_cast<const QRgb*>(s.constScanLine(y));
        for (int x = r.left(); x <= r.right(); ++x) {
            const std::array<float, 3> v{qRed(l[x]) / 255.f, qGreen(l[x]) / 255.f, qBlue(l[x]) / 255.f};
            if (gray) {
                d[0].push_back(density(Filters::util::lumf(v[0], v[1], v[2]), Filters::util::lumf(b[0], b[1], b[2])));
                continue;
            }
            for (size_t c = 0; c < 3; ++c)
                d[c].push_back(density(v[c], b[c]));
        }
    }
    QJsonArray lo, hi;
    for (size_t c = 0; c < 3; ++c) {
        std::vector<float>& v = d[gray ? 0 : c];
        if (v.empty())
            v.push_back(0);
        std::sort(v.begin(), v.end());
        const float a = v[size_t(double(v.size() - 1) * 0.004)], z = v[size_t(double(v.size() - 1) * 0.996)];
        lo.append(double(a));
        hi.append(double(std::max(z, a + 0.08f)));
    }
    o["low"] = lo;
    o["high"] = hi;
    return o;
}

void run(Filters::util::FImg& f, const QJsonObject& in)
{
    using namespace Filters::util;
    QJsonObject p = in;
    if (!p.contains("base") || p.value("low").toArray().size() != 3 || p.value("high").toArray().size() != 3) {
        QImage img(f.w, f.h, QImage::Format_ARGB32_Premultiplied);
        fromF(f, img);
        if (!p.contains("base"))
            p["base"] = findBase(img).name();
        p = measured(img, p);
    }
    const bool gray = p.value("kind").toInt() == 1;
    const QColor base(p.value("base").toString());
    std::array<float, 3> b{float(base.redF()), float(base.greenF()), float(base.blueF())}, lo, hi;
    for (int c = 0; c < 3; ++c) {
        lo[size_t(c)] = float(p.value("low").toArray().at(c).toDouble());
        hi[size_t(c)] = float(p.value("high").toArray().at(c).toDouble());
    }
    if (gray)
        b[0] = lumf(b[0], b[1], b[2]);
    const float bright = float(p.value("brightness").toDouble() / 100), contrast = float(p.value("contrast").toDouble() / 100),
                warm = float(p.value("warmth").toDouble() / 100), tint = float(p.value("tint").toDouble() / 100), sat = 1 + float(p.value("saturation").toDouble() / 100);
    const std::array<float, 3> gamma{std::exp(-(bright * 0.9f + warm * 0.3f + tint * 0.08f)), std::exp(-(bright * 0.9f - tint * 0.25f)), std::exp(-(bright * 0.9f - warm * 0.35f + tint * 0.08f))};
    const float steep = std::exp(contrast * 0.9f);
    auto curve = [&](float t, size_t c) {
        t = std::clamp(t, 0.f, 1.f);
        // Paper has a soft toe and shoulder.
        const float s = t * t * (3 - 2 * t);
        t += (s - t) * 0.35f;
        t = std::pow(t, 1.05f * gamma[c]);
        if (steep != 1.f)
            t = t < 0.5f ? 0.5f * std::pow(2 * t, steep) : 1 - 0.5f * std::pow(2 * (1 - t), steep);
        return t;
    };
    parallelRows(f.h, [&](int y) {
        for (int x = 0; x < f.w; ++x) {
            float* q = f.px(x, y);
            const float a = q[3];
            if (a <= 0)
                continue;
            float v[3];
            unpre(q, v[0], v[1], v[2]);
            if (gray) {
                const float t = (density(lumf(v[0], v[1], v[2]), b[0]) - lo[0]) / (hi[0] - lo[0]);
                for (size_t c = 0; c < 3; ++c)
                    q[c] = curve(t, c) * a;
                continue;
            }
            for (size_t c = 0; c < 3; ++c)
                v[c] = curve((density(v[c], b[c]) - lo[c]) / (hi[c] - lo[c]), c);
            const float l = lumf(v[0], v[1], v[2]);
            for (size_t c = 0; c < 3; ++c)
                q[c] = std::clamp(l + (v[c] - l) * sat, 0.f, 1.f) * a;
        }
    });
}

bool looksLikeOne(const QImage& img)
{
    const QColor c = findBase(img);
    return c.red() > c.green() * 1.12 && c.green() > c.blue() * 1.12;
}

} // namespace FilmNegative
