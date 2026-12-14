#pragma once

#include <QColor>
#include <QImage>
#include <QString>

#include "TextEngine.h"

#include <map>
#include <memory>
#include <vector>

// Settings shown in the options bar, shared by the canvas and the tools.
struct BrushParams {
    int size = 30;       // pixels
    int hardness = 80;   // 0..100
    int opacity = 100;   // 0..100
    int flow = 100;      // 0..100
};

// Shape of the brush tip (Brush Settings > Brush Tip Shape).
struct BrushTip {
    QString name;
    QImage sampled;      // Grayscale8 tip from a .abr file or Define Brush (null = round tip)
    int angle = 0;       // degrees
    int roundness = 100; // %
    int spacing = 25;    // % of the diameter
    bool flipX = false, flipY = false;
};

// Brush Settings panel: how each dab varies along the stroke.
struct BrushDynamics {
    bool shapeOn = false;
    int sizeJitter = 0, minDiameter = 0, angleJitter = 0, roundnessJitter = 0, minRoundness = 25;
    int sizeControl = 1;    // 0 off, 1 pen pressure, 2 fade
    int fadeSteps = 25;
    bool scatterOn = false;
    int scatter = 0, count = 1, countJitter = 0;
    bool bothAxes = false;
    bool textureOn = false;
    int textureScale = 100, textureDepth = 100, pattern = 0;
    bool textureInvert = false;
    bool dualOn = false;
    int dualSize = 25, dualSpacing = 25, dualScatter = 0;
    bool colorOn = false;
    int fgBgJitter = 0, hueJitter = 0, satJitter = 0, brightJitter = 0, purity = 0;
    bool transferOn = false;
    int opacityJitter = 0, flowJitter = 0;
    bool noise = false, wetEdges = false, buildup = false, smoothingOn = true;
    int smoothing = 10;     // %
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
    // Type tools: 0 horizontal, 1 vertical, 2 vertical mask, 3 horizontal mask.
    int typeVariant = 0;
    CharStyle typeStyle;
    ParaStyle typePara;
    int typeAntiAlias = 2;
    int feather = 0;
    bool antiAlias = true;

    // Magnetic Lasso
    int magneticWidth = 10;      // px searched for an edge
    int magneticContrast = 10;   // % edge strength needed
    int magneticFrequency = 57;  // how often anchor points are dropped (0..100)
    // Magic Wand / Quick Selection
    int wandTolerance = 32;
    bool wandContiguous = true;
    bool wandSampleAll = false;
    int quickSelectSize = 25;

    int tolerance = 32;
    bool contiguous = true;
    bool sampleAllLayers = false;
    int fillOpacity = 100;

    GradientShape gradientShape = GradientShape::Linear;
    bool gradientReverse = false;
    int gradientOpacity = 100;

    // Brush tip and dynamics shared by the painting tools (Brush Settings panel).
    BrushTip tip;
    BrushDynamics dyn;
    // Per-tool size/hardness/opacity/flow for the other brush-based tools.
    std::map<int, BrushParams> toolBrushes;
    BrushParams& brushFor(int toolId)
    {
        auto it = toolBrushes.find(toolId);
        if (it == toolBrushes.end())
            it = toolBrushes.emplace(toolId, BrushParams{}).first;
        return it->second;
    }

    // Retouch tools
    bool cloneAligned = true;
    bool cloneSampleAll = false;
    int spotHealType = 0;        // 0 content-aware, 1 proximity match
    int toneRange = 1;           // dodge/burn: 0 shadows, 1 midtones, 2 highlights
    bool protectTones = true;
    int spongeMode = 0;          // 0 desaturate, 1 saturate
    bool fingerPainting = false;
    int replaceMode = 3;         // color replacement: 0 hue, 1 saturation, 2 luminosity, 3 color
    int replaceSampling = 0;     // 0 continuous, 1 once, 2 background swatch
    int replaceTolerance = 30;
    int bgEraseTolerance = 50;
    int bgEraseSampling = 0;     // 0 continuous, 1 once, 2 background swatch
    bool protectForeground = false;
    int mixerWet = 50, mixerLoad = 50, mixerMix = 50;
    bool mixerClean = true, mixerLoadEach = true;
    int patchMode = 0;           // 0 source, 1 destination
    int redEyePupil = 50, redEyeDarken = 50;
    int pattern = 0;             // pattern stamp / fill
    bool patternAligned = true;

    bool cropDeletePixels = true;
    bool moveAutoSelect = false;   // Move tool: click picks the layer under the cursor (Ctrl flips it)
    bool moveShowTransform = false;
    int sampleRadius = 0;
};
