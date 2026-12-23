#pragma once

#include <QColor>
#include <QList>
#include <QStringList>

// Colors that go well together, found by turning around the color wheel.
namespace ColorHarmony {

enum Rule { Single, Complementary, SplitComplementary, Analogous, Triad, Square, Rectangle, Shades, RuleCount };
QStringList names();
QString tip(int rule);

// Painters use another wheel than screens: red stands across from green, blue across from orange.
double toPainter(double hue);       // 0..360 on the screen's wheel -> the painter's
double fromPainter(double hue);

// The first color is `base` itself.
QList<QColor> colors(const QColor& base, int rule, bool painter, double spread = 30);

} // namespace ColorHarmony
