#pragma once

#include "GradientDef.h"

#include <QColor>
#include <QGradient>
#include <QImage>
#include <QString>

#include <memory>
#include <utility>
#include <vector>

// Gradient presets for the Gradient tool, Gradients panel and gradient fills.
// The first presets follow the current foreground/background colours; the user can add their own.
struct GradientPreset {
    QString name;
    int kind = 2;             // 0 foreground to background, 1 foreground to transparent, 2 fixed stops
    QGradientStops stops;     // kind 2 only
    bool builtIn = true;
    std::shared_ptr<const GradientDef> def; // midpoints, smoothness, noise; null for plain stops
};

namespace GradientLibrary {
const std::vector<GradientPreset>& all();
QGradientStops resolve(int index, const QColor& fg, const QColor& bg);
QImage swatch(const QGradientStops& stops, const QSize& size);
QImage swatch(int index, const QSize& size, const QColor& fg, const QColor& bg);
int add(const QString& name, const QGradientStops& stops);
int add(const QString& name, const GradientDef& def);
int add(const std::vector<std::pair<QString, GradientDef>>& list); // returns how many weren't there yet
// Index -1 is the gradient last made in the Gradient Editor without saving it as a preset.
constexpr int Custom = -1;
void setCustom(const GradientDef& def);
GradientDef definition(int index);     // for editing
void remove(int index);       // user presets only
void rename(int index, const QString& name);
} // namespace GradientLibrary
