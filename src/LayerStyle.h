#pragma once

#include "Layer.h"

#include <QByteArray>
#include <QColor>
#include <QGradientStops>
#include <QImage>
#include <QJsonObject>

#include <memory>
#include <vector>

// Layer effects (Layer > Layer Style): drop shadow, glows, bevel, overlays, stroke.
struct ShadowFx {
    bool on = false;
    BlendMode blend = BlendMode::Multiply;
    QColor color = Qt::black;
    int opacity = 75;     // %
    double angle = 120;   // degrees, light comes from here
    bool globalLight = true;
    int distance = 5;     // px
    int spread = 0;       // % (choke for inner shadow)
    int size = 5;         // px
    bool knockout = true; // drop shadow: hidden where the layer is
    int contour = 0;      // LayerStyles::contourNames() index (0 linear)
    bool antiAliased = false;
    int noise = 0;        // %
};

struct GlowFx {
    bool on = false;
    BlendMode blend = BlendMode::Screen;
    QColor color = QColor(255, 255, 190);
    int opacity = 75;
    int spread = 0;       // % (choke for inner glow)
    int size = 5;
    bool fromCenter = false; // inner glow source: centre instead of edge
    int contour = 0;
    bool antiAliased = false;
    int noise = 0;        // %
    int range = 50;       // % of the contour used
};

struct BevelFx {
    bool on = false;
    int style = 1;        // 0 outer bevel, 1 inner bevel, 2 emboss, 3 pillow emboss, 4 stroke emboss
    int technique = 0;    // 0 smooth, 1 chisel hard, 2 chisel soft
    int depth = 100;      // %
    bool up = true;
    int size = 5;
    int soften = 0;
    double angle = 120;
    bool globalLight = true;
    double altitude = 30;
    BlendMode highlightBlend = BlendMode::Screen;
    QColor highlightColor = Qt::white;
    int highlightOpacity = 75;
    BlendMode shadowBlend = BlendMode::Multiply;
    QColor shadowColor = Qt::black;
    int shadowOpacity = 75;
    int glossContour = 0;     // shapes the lighting
    bool glossAntiAliased = false;
    // Contour sub-effect: reshapes the bevel's profile.
    bool contourOn = false;
    int contour = 0;
    bool contourAntiAliased = false;
    int contourRange = 50;    // %
    // Texture sub-effect: a pattern pressed into the surface.
    bool textureOn = false;
    QImage texture;           // tile
    QString textureName;
    QString textureId;        // the pattern's id inside a PSD file
    int textureScale = 100;   // %
    int textureDepth = 100;   // -1000..1000 %
    bool textureInvert = false;
    bool textureLink = true;
};

struct SatinFx {
    bool on = false;
    BlendMode blend = BlendMode::Multiply;
    QColor color = Qt::black;
    int opacity = 50;
    double angle = 19;
    int distance = 11;
    int size = 14;
    bool invert = true;
    int contour = 0;
    bool antiAliased = false;
};

struct OverlayFx {
    bool on = false;
    BlendMode blend = BlendMode::Normal;
    int opacity = 100;
    FillData fill;        // colour, gradient or pattern
};

struct StrokeFx {
    bool on = false;
    int size = 3;
    int position = 0;     // 0 outside, 1 inside, 2 centre
    BlendMode blend = BlendMode::Normal;
    int opacity = 100;
    FillData fill;        // usually a solid colour
};

struct LayerStyle {
    Serial serial;
    bool enabled = true;
    double globalAngle = 120;
    double globalAltitude = 30;
    ShadowFx dropShadow, innerShadow;
    GlowFx outerGlow, innerGlow;
    BevelFx bevel;
    SatinFx satin;
    OverlayFx colorOverlay, gradientOverlay, patternOverlay;
    StrokeFx stroke;
    // Extra copies of the effects that can be added more than once (the + buttons), drawn above the first.
    std::vector<ShadowFx> moreDropShadows, moreInnerShadows;
    std::vector<OverlayFx> moreColorOverlays, moreGradientOverlays;
    std::vector<StrokeFx> moreStrokes;

    LayerStyle();
    bool any() const;            // at least one effect on
    bool anyMore() const;        // one of the extra copies is on
    QStringList activeNames() const;
    QJsonObject toJson() const;
    static LayerStyle fromJson(const QJsonObject& o);
    // The same style with its sizes and distances multiplied by k (Scale Effects, Image Size).
    LayerStyle scaled(double k) const;
};

namespace LayerStyles {

// One rendered effect, in document coordinates.
struct EffectImage {
    QImage image;          // ARGB32 premultiplied
    QPoint offset;
    BlendMode blend = BlendMode::Normal;
    bool behind = false;   // drawn under the layer (shadow, outer glow)
};

struct Rendered {
    std::vector<EffectImage> effects; // in drawing order
    QRect bounds;                     // everything the effects cover
};

// Builds (or reuses) the effect images of a layer. Call before drawing, from one thread.
void prepare(const Layer& layer, const QSize& docSize);
// Effects prepared for this layer (nullptr when none).
std::shared_ptr<const Rendered> rendered(const Layer& layer);
// How far the effects reach outside the layer's pixels.
int extent(const LayerStyle& s);

// Contours (the curve presets used by shadows, glows, satin and bevels).
QStringList contourNames();
double contour(int index, double t); // t and result in 0..1
QImage contourIcon(int index, int size);

// Photoshop "lfx2" block (or "lmfx", which lists effects used more than once).
bool fromPsd(const QByteArray& lfx2, LayerStyle& out);
// Patterns in effects start at the layer's top left corner here and are counted from the canvas' corner in PSD files.
QPoint shapeOrigin(const Layer& layer);
LayerStyle withPatternsAt(const LayerStyle& s, const QPointF& move);
void movePatterns(Layer& layer, bool toCanvas);
bool fromDescriptor(const QVariantMap& effects, LayerStyle& out); // the same, already taken apart (styles files, actions)
// `all` = with the extra copies of effects (the "lmfx" block); otherwise the first of each.
QByteArray toPsd(const LayerStyle& s, bool all = false);
// A gradient with its angle, style, scale... from a Photoshop descriptor. False when it holds none.
bool gradientFromPsd(const QVariantMap& m, FillData& f);
BlendMode blendFromDescriptor(const QString& id, bool* known = nullptr); // "Mltp", "linearBurn"...

} // namespace LayerStyles
