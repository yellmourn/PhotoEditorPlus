#pragma once

#include <QColor>

// Settings shown in the options bar, shared by the canvas and the tools.
struct BrushParams {
    int size = 30;       // pixels
    int hardness = 80;   // 0..100
    int opacity = 100;   // 0..100
    int flow = 100;      // 0..100
};

enum class SelectionMode { New, Add, Subtract, Intersect };
enum class MarqueeShape { Rectangle, Ellipse, SingleRow, SingleColumn };
enum class GradientShape { Linear, Radial };

struct ToolSettings {
    QColor foreground = Qt::black;
    QColor background = Qt::white;

    BrushParams brush;
    BrushParams eraser{30, 80, 100, 100};
    bool pressureSize = true;
    bool pressureOpacity = false;

    SelectionMode selectionMode = SelectionMode::New;
    MarqueeShape marqueeShape = MarqueeShape::Rectangle;
    int feather = 0;
    bool antiAlias = true;

    int tolerance = 32;
    bool contiguous = true;
    bool sampleAllLayers = false;
    int fillOpacity = 100;

    GradientShape gradientShape = GradientShape::Linear;
    bool gradientReverse = false;
    int gradientOpacity = 100;

    bool cropDeletePixels = true;
    int sampleRadius = 0;
};
