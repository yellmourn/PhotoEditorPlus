#include "ColorHarmony.h"

#include <algorithm>
#include <cmath>

namespace ColorHarmony {
namespace {
// Pairs of the same color on both wheels, every 60 degrees of the painter's one:
// red, orange, yellow, green, blue, violet.
constexpr double kPaint[7] = {0, 60, 120, 180, 240, 300, 360};
constexpr double kScreen[7] = {0, 32, 58, 125, 215, 280, 360};

double through(double h, const double* from, const double* to)
{
    h = std::fmod(std::fmod(h, 360.0) + 360.0, 360.0);
    int i = 0;
    while (i < 5 && h >= from[i + 1])
        ++i;
    return to[i] + (to[i + 1] - to[i]) * (h - from[i]) / (from[i + 1] - from[i]);
}
} // namespace

double toPainter(double h) { return through(h, kScreen, kPaint); }
double fromPainter(double h) { return through(h, kPaint, kScreen); }

QStringList names()
{
    return {"One Color", "Opposite", "Split Opposite", "Neighbors", "Three Apart", "Four Apart", "Two Pairs", "Shades"};
}

QString tip(int rule)
{
    static const char* t[RuleCount] = {
        "Just the color itself", "The color across the wheel: the strongest contrast", "Contrast that is a little softer: the two beside the opposite color",
        "Colors next to each other: calm and natural", "Three colors spread evenly: lively", "Four colors spread evenly: very colorful, let one lead",
        "Two pairs of opposite colors", "The same color lighter and darker"};
    return rule >= 0 && rule < RuleCount ? t[rule] : "";
}

QList<QColor> colors(const QColor& base, int rule, bool painter, double spread)
{
    float h, s, v;
    base.getHsvF(&h, &s, &v);
    if (h < 0)
        h = 0;
    QList<QColor> out{base};
    const double at = painter ? toPainter(h * 360.0) : h * 360.0;
    auto turn = [&](double by) {
        double t = std::fmod(at + by + 720.0, 360.0);
        if (painter)
            t = fromPainter(t);
        out << QColor::fromHsvF(float(std::fmod(t, 360.0) / 360.0), s, v);
    };
    switch (rule) {
    case Complementary: turn(180); break;
    case SplitComplementary: turn(180 - spread); turn(180 + spread); break;
    case Analogous: turn(-spread); turn(spread); turn(-2 * spread); turn(2 * spread); break;
    case Triad: turn(120); turn(240); break;
    case Square: turn(90); turn(180); turn(270); break;
    case Rectangle: turn(2 * spread); turn(180); turn(180 + 2 * spread); break;
    case Shades:
        for (const auto& [ds, dv] : {std::pair(0.45, 1.25), std::pair(0.75, 1.1), std::pair(1.1, 0.7), std::pair(1.15, 0.45)})
            out << QColor::fromHsvF(h, float(std::clamp(s * ds, 0.0, 1.0)), float(std::clamp(std::max(double(v), 0.15) * dv, 0.0, 1.0)));
        break;
    default: break;
    }
    return out;
}

} // namespace ColorHarmony
