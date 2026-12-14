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
};

struct GlowFx {
    bool on = false;
    BlendMode blend = BlendMode::Screen;
    QColor color = QColor(255, 255, 190);
    int opacity = 75;
    int spread = 0;       // % (choke for inner glow)
    int size = 5;
    bool fromCenter = false; // inner glow source: centre instead of edge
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
    bool enabled = true;
    double globalAngle = 120;
    double globalAltitude = 30;
    ShadowFx dropShadow, innerShadow;
    GlowFx outerGlow, innerGlow;
    BevelFx bevel;
    SatinFx satin;
    OverlayFx colorOverlay, gradientOverlay, patternOverlay;
    StrokeFx stroke;

    LayerStyle();
    bool any() const;            // at least one effect on
    QStringList activeNames() const;
    QJsonObject toJson() const;
    static LayerStyle fromJson(const QJsonObject& o);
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

// Photoshop "lfx2" block.
bool fromPsd(const QByteArray& lfx2, LayerStyle& out);
QByteArray toPsd(const LayerStyle& s);

} // namespace LayerStyles
