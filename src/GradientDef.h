#pragma once

#include <QColor>
#include <QGradientStops>
#include <QJsonObject>
#include <QVector>

// How a gradient is made up in the Gradient Editor: colour stops and opacity stops with movable midpoints and a
// smoothness, or a noise gradient made of random colours within limits. Everything that draws gradients uses
// plain stops (stops()); the definition is kept beside them so the gradient can be edited again.
struct GradientDef {
    enum Source { Fixed, Foreground, Background }; // the last two follow the tool colours when applied

    struct ColorStop {
        double pos = 0;
        QColor color = Qt::black;
        double mid = 0.5;      // where the blend to the next stop is half way (0..1 of the distance)
        int source = Fixed;
    };
    struct AlphaStop {
        double pos = 0;
        double alpha = 1;      // 0..1
        double mid = 0.5;
    };
    QVector<ColorStop> colors{{0, Qt::black, 0.5, Foreground}, {1, Qt::white, 0.5, Background}};
    QVector<AlphaStop> alphas{{0, 1, 0.5}, {1, 1, 0.5}};
    double smoothness = 1;     // 0 straight blends .. 1 rounded through the stops

    bool noise = false;
    double roughness = 0.5;    // 0..1
    int model = 0;             // 0 RGB, 1 HSB, 2 Lab: what the limits are for
    double low[3] = {0, 0, 0}, high[3] = {1, 1, 1};
    bool restrictColors = true; // nothing too vivid
    bool transparency = false;  // random see-through parts as well
    quint32 seed = 1;

    QGradientStops stops(const QColor& foreground = Qt::black, const QColor& background = Qt::white) const;
    // The colours at the ends when they follow the tools become fixed ones.
    GradientDef fixedTo(const QColor& foreground, const QColor& background) const;
    void sort();

    QJsonObject toJson() const;
    static GradientDef fromJson(const QJsonObject& o);
    static GradientDef fromStops(const QGradientStops& stops); // drawn exactly the same
    // Smooth value between stops a and b at 0..1, given the stops next to them (Photoshop's curve; can overshoot).
    static double curve(double before, double a, double b, double after, double at);
};
