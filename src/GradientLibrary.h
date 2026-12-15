#pragma once

#include <QColor>
#include <QGradient>
#include <QImage>
#include <QString>

#include <vector>

// Gradient presets for the Gradient tool, Gradients panel and gradient fills.
// The first presets follow the current foreground/background colours; the user can add their own.
struct GradientPreset {
    QString name;
    int kind = 2;             // 0 foreground to background, 1 foreground to transparent, 2 fixed stops
    QGradientStops stops;     // kind 2 only
    bool builtIn = true;
};

namespace GradientLibrary {
const std::vector<GradientPreset>& all();
QGradientStops resolve(int index, const QColor& fg, const QColor& bg);
QImage swatch(int index, const QSize& size, const QColor& fg, const QColor& bg);
int add(const QString& name, const QGradientStops& stops);
void remove(int index);       // user presets only
void rename(int index, const QString& name);
} // namespace GradientLibrary
