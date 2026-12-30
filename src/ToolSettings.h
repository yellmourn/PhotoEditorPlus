#pragma once

#include <QColor>
#include <QPointF>
#include <QGradient>
#include <QImage>
#include <QString>
#include <QJsonObject>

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

// How a texture or the second tip of a dual brush is mixed into the paint (Brush Settings > Mode).
enum class TipMix { Multiply, Subtract, Darken, Overlay, ColorDodge, ColorBurn, LinearBurn, HardMix, LinearHeight, Height, Count };

// Brush Settings panel: how each dab varies along the stroke. New int and bool settings also go into
// PEP_DYN_FIELDS, which saves them with presets.
struct BrushDynamics {
    bool shapeOn = false;
    int sizeJitter = 0, minDiameter = 0, angleJitter = 0, roundnessJitter = 0, minRoundness = 25;
    int sizeControl = 1;    // 0 off, 1 pen pressure, 2 fade, 3 pen tilt, 4 stylus wheel
    int angleControl = 0;   // 0 off, 1 pen pressure, 2 fade, 3 pen tilt, 4 rotation, 5 initial direction, 6 direction
    int roundnessControl = 0; // 0 off, 1 pen pressure, 2 fade, 3 pen tilt, 4 stylus wheel, 5 rotation
    bool flipXJitter = false, flipYJitter = false;
    int opacityControl = 0; // Transfer: 0 off, 1 pen pressure, 2 fade, 3 pen tilt, 4 stylus wheel
    int flowControl = 0;
    int minOpacity = 0, minFlow = 0; // %, what the controls above leave at least
    int fadeSteps = 25;
    bool scatterOn = false;
    int scatter = 0, count = 1, countJitter = 0;
    int scatterControl = 0, countControl = 0; // like sizeControl
    bool bothAxes = false;
    bool textureOn = false;
    int textureScale = 100, textureDepth = 100, pattern = 0;
    bool textureInvert = false;
    int textureMode = 0;                      // TipMix
    int textureBrightness = 0, textureContrast = 0; // -150..150, -50..100
    bool textureEachTip = false;              // else the texture is laid over the whole stroke
    int textureMinDepth = 0, textureDepthJitter = 0, textureDepthControl = 0; // with textureEachTip
    bool dualOn = false;
    int dualSize = 25;                        // % of the main tip
    int dualSpacing = 25, dualScatter = 0, dualCount = 1;
    bool dualBothAxes = false;
    int dualMode = 0;                         // TipMix
    int dualHardness = 100, dualAngle = 0, dualRoundness = 100;
    QImage dualTip;                           // Grayscale8, null = round
    bool colorOn = false;
    int fgBgJitter = 0, fgBgControl = 0, hueJitter = 0, satJitter = 0, brightJitter = 0, purity = 0;
    bool colorPerTip = true;                  // else one colour for the whole stroke
    bool transferOn = false;
    int opacityJitter = 0, flowJitter = 0;
    bool noise = false, wetEdges = false, buildup = false, smoothingOn = true;
    int smoothing = 10;     // %
    // Smoothing options: pulled string (the brush only moves when the string is taut), finish the
    // stroke at the pointer on release, and a string length that follows the zoom.
    bool pulledString = false, catchUp = true, smoothZoom = true;
    // Natural media (Brush Settings > Oil and Watercolor): how the paint itself behaves.
    int media = 0;                            // 0 plain paint, 1 oil, 2 watercolor
    int oilBristles = 60, oilThickness = 50, oilLoad = 70, oilMix = 40;            // %
    int waterWetness = 60, waterPigment = 60, waterEdges = 60, waterGrain = 35;    // %
};

#define PEP_DYN_FIELDS(X) \
    X(shapeOn) X(sizeJitter) X(minDiameter) X(angleJitter) X(roundnessJitter) X(minRoundness) X(sizeControl) \
    X(angleControl) X(roundnessControl) X(flipXJitter) X(flipYJitter) X(opacityControl) X(flowControl) X(minOpacity) \
    X(minFlow) X(fadeSteps) X(scatterOn) X(scatter) X(count) X(countJitter) X(scatterControl) X(countControl) X(bothAxes) \
    X(textureOn) X(textureScale) X(textureDepth) X(pattern) X(textureInvert) X(textureMode) X(textureBrightness) \
    X(textureContrast) X(textureEachTip) X(textureMinDepth) X(textureDepthJitter) X(textureDepthControl) X(dualOn) \
    X(dualSize) X(dualSpacing) X(dualScatter) X(dualCount) X(dualBothAxes) X(dualMode) X(dualHardness) X(dualAngle) \
    X(dualRoundness) X(colorOn) X(fgBgJitter) X(fgBgControl) X(hueJitter) X(satJitter) X(brightJitter) X(purity) \
    X(colorPerTip) X(transferOn) X(opacityJitter) X(flowJitter) X(noise) X(wetEdges) X(buildup) X(smoothingOn) \
    X(smoothing) X(pulledString) X(catchUp) X(smoothZoom) X(media) X(oilBristles) X(oilThickness) X(oilLoad) X(oilMix) \
    X(waterWetness) X(waterPigment) X(waterEdges) X(waterGrain)

QJsonObject dynToJson(const BrushDynamics& d);
// Settings missing in `o` stay as they are in `d`.
void dynFromJson(const QJsonObject& o, BrushDynamics& d);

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
    bool photoTextFont = true; // Edit Photo Text: looks for the font of the words
    bool photoTextSoft = true; // ... and makes the new letters as soft as the photo
    bool objectFinder = true;  // Object Selection lights up what's under the pointer (offline AI)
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
    // What brush presets with settings of their own replaced; back when a plain brush is picked (BrushLibrary::apply).
    struct { int opacity = -1, flow = -1, pressureSize = -1, pressureOpacity = -1; } beforePreset;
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

    // Clone Source panel: five source slots, each with its own scale, angle and flips.
    struct CloneSlot {
        QPointF point{-1e9, -1e9};
        bool set = false;
        double w = 100, h = 100, angle = 0;  // % and degrees
        bool flipH = false, flipV = false;
        bool identity() const { return w == 100 && h == 100 && angle == 0 && !flipH && !flipV; }
    };
    CloneSlot cloneSlots[5];
    // Painting on 3D models: the material in hand (model/SurfaceMaterial.h); empty = the foreground color.
    QJsonObject paintMaterial;
    int cloneSlot = 0;
    bool cloneOverlay = false;
    int cloneOverlayOpacity = 70;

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
    int caMoveMode = 0;          // content-aware move: 0 move, 1 extend
    int caMoveStructure = 4;     // 1..7, how strictly the shape is kept
    int caMoveColor = 3;         // 0..10 colour adaptation
    int puppetMode = 1;          // Puppet Warp: 0 rigid, 1 normal, 2 distort
    int puppetDensity = 1;       // 0 fewer points, 1 normal, 2 more points
    int puppetExpansion = 2;     // px
    bool puppetShowMesh = true;
    QJsonObject relight;             // Relight on the canvas: the filter's settings
    bool cageClearOriginal = false; // Cage Warp: clear the area inside the original cage
    // Blur Gallery on the canvas
    int blurKind = 0;            // pin added by a click: 0 field, 1 iris, 2 tilt-shift, 3 path, 4 spin
    int blurValue = 15;          // selected pin: blur px (spin: degrees, path: speed)
    int blurBokeh = 0, blurRange = 75, blurNoise = 0; // %
    bool blurPreview = true;
    bool blurShowPins = true;
    int redEyePupil = 50, redEyeDarken = 50;
    int wireSize = 30, wireColor = 0, wireSensitivity = 60, wireFill = 0; // Remove Wire brush
    int pattern = 0;             // pattern stamp / fill
    bool patternAligned = true;

    bool cropDeletePixels = true;
    bool moveAutoSelect = false;
    // Pen / shapes
    int penVariant = 0;          // 0 pen, 1 freeform pen, 2 add anchor, 3 delete anchor, 4 convert point
    int pathSelectVariant = 0;   // 0 path selection, 1 direct selection
    int shapeKind = 1;           // 1 rectangle, 2 ellipse, 3 triangle, 4 polygon, 5 line, 6 custom shape
    int shapeMode = 0;           // 0 shape layer, 1 path, 2 pixels
    int pathOp = 0;              // new sub-paths: 0 add, 1 subtract, 2 intersect, 3 exclude (0 = new shape layer in shape mode)
    bool shapeFillEnabled = true;
    QColor shapeFill;            // invalid = use the foreground colour
    bool shapeStrokeEnabled = false;
    QColor shapeStroke = Qt::black;
    int shapeStrokeWidth = 3;
    int shapeStrokeAlign = 0;    // 0 inside, 1 center, 2 outside
    int shapeRadius = 0;
    int polygonSides = 5;
    int starRatio = 100;
    int lineWeight = 3;
    int customShape = 0;
    bool penRubberBand = true;   // Move tool: click picks the layer under the cursor (Ctrl flips it)
    bool moveShowTransform = false;
    int frameShape = 0;             // Frame tool: 0 rectangle, 1 ellipse
    int artStyle = 0;               // Art History Brush stroke style
    int artArea = 50;               // px
    int artTolerance = 0;           // %
    int selBrushMode = 0;           // Selection Brush: 0 adds to the selection, 1 takes away (Alt flips)
    int adjBrushKind = 0;           // Adjustment Brush: index into AdjustmentBrushTool::kinds()
    bool adjBrushOverlay = true;    // Adjustment Brush: show where it applies in red
    bool adjBrushNew = false;       // Adjustment Brush: the next stroke starts a new adjustment layer
    bool adjBrushPixels = false;    // Adjustment Brush: paint the adjustment straight into the layer's pixels
    QJsonObject adjBrushPixelParams; // ... with these settings per kind ("<AdjKind>": params)
    double toneArea = 60;           // Tone Brush: how far around each point it looks, px
    int toneMatch = 1;              // Tone Brush: 0 light only, 1 light and color
    bool tonePixels = false;        // Tone Brush: into the layer's pixels instead of a "Tone Match" layer
    int samplerSize = 0;            // Color Sampler: 0 point, 1 3x3, 2 5x5 average
    bool rulerUseScale = false;
    QString noteAuthor;
    int sliceStyle = 0;             // Slice tool: 0 normal, 1 fixed aspect ratio, 2 fixed size
    int sliceW = 1, sliceH = 1;
    int artboardW = 1080, artboardH = 1920; // Artboard tool: size of the active / next artboard
    int artboardColor = 0;          // 0 white, 1 black, 2 transparent
    QColor noteColor{0xff, 0xd6, 0x3c};
    int sampleRadius = 0;
    // Brush / Pencil blend mode (BlendMode value; Behind and Clear are painting-only, see PaintModes).
    int paintMode = 1;
    // Paint Symmetry: 0 off, 1 vertical, 2 horizontal, 3 dual axis, 4 diagonal, 5 wavy (vertical),
    // 6 circle, 7 spiral, 8 parallel lines, 9 radial, 10 mandala. Axis through the canvas centre.
    int symmetry = 0;
    int symmetrySegments = 6;  // radial / mandala
    // Marquee style: 0 normal, 1 fixed ratio, 2 fixed size.
    int marqueeStyle = 0;
    double marqueeW = 1, marqueeH = 1;  // ratio parts, or pixels for a fixed size
    // Eyedropper: 0 all layers, 1 current layer.
    int sampleLayers = 0;
    // Gradient: 0 linear, 1 radial, 2 angle, 3 reflected, 4 diamond; dither.
    int gradientStyle = 0;
    bool gradientDither = true;
    int gradientMode = 1;           // BlendMode for the Gradient tool
    int gradientIndex = 0;          // GradientLibrary preset (0 = foreground to background)
    // Paint bucket: 0 foreground, 1 pattern; blend mode (BlendMode value).
    int bucketSource = 0;
    int bucketMode = 1;
    bool bucketAntiAlias = true;
    int bucketGap = 0;              // Close Gaps: openings in the lines up to this many pixels don't let the fill out
    int bucketGrow = 0;             // Grow: the fill goes on this many pixels under the lines
    int autoColorLines = 50;        // Auto Color: how readily something counts as a line, 0..100
    int autoColorGap = 20;          // ... openings up to this many pixels count as closed
    bool autoColorEmpty = false;    // ... strokes keep their area empty
    bool autoColorShow = true;      // ... show the strokes
    QString myPaintBrush = "Deevad/2B pencil"; // MyPaint Brush: MyPaint::Preset::id()
    bool myPaintErase = false;      // ... takes paint away
    bool pixelPerfect = false;      // Pencil: thin lines without corners
    std::vector<quint32> tiles{1};  // Tile Map: what it puts down, row by row (PixelArt cells)
    int tilesWide = 1;
    int tileMode = 0;               // ... 0 stamp, 1 fill, 2 erase
    bool tileGrid = true;
    bool smartShape = true;         // Brush, Pencil, Eraser: hold still at the end of a stroke for a clean shape
    int balloonStyle = 0;           // Speech Balloon: Balloon::Style
    int balloonLine = 4;            // ... outline, px
    QColor balloonFill = Qt::white, balloonInk = Qt::black;
    int meshRows = 3, meshColumns = 3; // Gradient Mesh: squares of a new one
    bool meshFromPicture = true;    // ... its colors come from the picture (otherwise the foreground color)
    QColor meshColor = Qt::white;   // ... color and opacity of the chosen points
    int meshOpacity = 100;
    int moveX = 0, moveY = 0, moveSize = 100, moveTurn = 0, moveOpacity = 100; // Animate: at the playhead
    int moveEase = 0;               // ... Video::Ease
    int comicLayout = 4;            // Comic Panel: Comic::layouts()
    int comicGutter = 24, comicMargin = 60, comicBorder = 6; // px
    int guideKind = 0;              // Drawing Guide: DrawGuides::Kind of the next one
    // Move tool: auto-select 0 layer, 1 group.
    int moveAutoSelectGroup = 0;
    // Crop: 0 ratio, 1 W x H x resolution; values (0 = free); content-aware fill of new areas.
    int cropRatioMode = 0;
    double cropW = 0, cropH = 0;
    bool cropContentAware = false;
    // Zoom tool: zoom out by default.
    bool zoomOut = false;
};

// Painting-only blend modes for the Brush/Pencil Mode menu (after the layer modes).
namespace PaintModes {
constexpr int Behind = 1000;
constexpr int Clear = 1001;
}
