#pragma once

#include <QColor>
#include "GradientDef.h"

#include <QGradientStops>
#include <QImage>
#include <QJsonObject>
#include <QPoint>
#include <QRect>
#include <QString>

#include <array>
#include <memory>
#include <vector>

// A number that is new for every object, also for copies: tells settings objects apart even when one is
// deleted and the next lands at the same address (see the compositor's caches).
struct Serial {
    quint64 n;
    Serial() : n(next()) {}
    Serial(const Serial&) : n(next()) {}
    Serial& operator=(const Serial&) { n = next(); return *this; }
    static quint64 next();
};

enum class BlendMode {
    PassThrough,
    Normal, Dissolve,
    Darken, Multiply, ColorBurn, LinearBurn, DarkerColor,
    Lighten, Screen, ColorDodge, LinearDodge, LighterColor,
    Overlay, SoftLight, HardLight, VividLight, LinearLight, PinLight, HardMix,
    Difference, Exclusion, Subtract, Divide,
    Hue, Saturation, Color, Luminosity
};

struct BlendModeInfo {
    BlendMode mode;
    const char* name;
    const char* psdKey;   // 4-character key used inside .psd files
    bool separatorAfter;  // menu grouping, like other pro editors
};

const std::vector<BlendModeInfo>& blendModes();
const BlendModeInfo& blendModeInfo(BlendMode mode);
BlendMode blendModeFromPsdKey(const QByteArray& key, bool* known = nullptr);

// Optional greyscale layer mask: white shows the layer, black hides it.
struct LayerMask {
    QImage image;          // Format_Grayscale8, may be smaller than the document
    QPoint offset;
    uchar defaultColor = 255; // value outside the mask image
    bool enabled = true;
    // Properties panel: Density (255 = the mask as painted, 0 = no effect) and Feather (blur in pixels).
    // The painted mask itself stays as it is.
    uchar density = 255;
    double feather = 0;
    bool isSoft() const { return density != 255 || feather > 0; }
    // The mask as it shows (feathered and thinned), 0..1. Call prepareSoft() first, from one thread.
    void prepareSoft() const;
    float shownAt(int x, int y) const
    {
        float v;
        if (feather > 0 && !m_soft.isNull()) {
            const int lx = x - m_softOffset.x(), ly = y - m_softOffset.y();
            v = lx < 0 || ly < 0 || lx >= m_soft.width() || ly >= m_soft.height() ? defaultColor / 255.f
                                                                                 : m_soft.constScanLine(ly)[lx] / 255.f;
        } else {
            v = valueAt(x, y) / 255.f;
        }
        return density == 255 ? v : 1.f - (1.f - v) * density / 255.f;
    }
    // A plain mask that looks the same (density and feather worked into the pixels).
    LayerMask baked() const;

    bool isNull() const { return image.isNull() && defaultColor == 255; }
    QRect bounds() const { return QRect(offset, image.size()); }
    // Makes the mask image cover `rect` (document coordinates), keeping its values.
    void ensureCovers(const QRect& rect);
    uchar valueAt(int x, int y) const
    {
        const int lx = x - offset.x(), ly = y - offset.y();
        if (lx < 0 || ly < 0 || lx >= image.width() || ly >= image.height())
            return defaultColor;
        return image.constScanLine(ly)[lx];
    }

private:
    mutable QImage m_soft;
    mutable QPoint m_softOffset;
    mutable qint64 m_softKey = 0;
    mutable double m_softFeather = 0;
    mutable uchar m_softDefault = 0;
};

struct TextData;
struct AdjustmentData;
struct LiveMask;
struct LayerStyle;
struct SmartObjectData;
struct ShapeData;
struct VectorMask;
struct PathList;
struct ChannelList;
struct ColorSetup;
struct PsdKeep;
struct SliceList;
namespace PixelArt { struct Data; }
namespace Adjustments { class Processor; }
class Layer;

// Fill layer contents (Layer > New Fill Layer): fills the whole canvas, shaped by the mask.
struct FillData {
    enum Type { Solid, Gradient, Pattern } type = Solid;
    QColor color = Qt::black;
    QGradientStops stops = {{0.0, Qt::black}, {1.0, Qt::white}};
    std::shared_ptr<const GradientDef> gradient; // how `stops` were made (Gradient Editor); null = just the stops
    void setGradient(const GradientDef& def);    // colours must be fixed ones
    GradientDef gradientDef() const;             // for editing
    void setEndColor(bool last, const QColor& c);
    int gradientStyle = 0;      // 0 linear, 1 radial, 2 angle, 3 reflected, 4 diamond
    double angle = 90;          // degrees
    double scale = 100;         // percent
    bool reverse = false;
    bool alignLayer = true;     // gradients stretch across the shape or mask instead of the whole canvas
    QImage pattern;             // tile (ARGB32 premultiplied)
    QString patternName;
    QString patternId;          // the pattern's id inside a PSD file
    QPointF phase;              // pattern overlays: where the tiles start, seen from the layer's top left corner
    Serial serial;
    // Colour at a document position (not premultiplied).
    QRgb colorAt(double x, double y, const QSize& docSize) const { return colorAt(x, y, QRectF(QPointF(0, 0), QSizeF(docSize))); }
    // `area` = what a gradient stretches across (patterns always start at the document's corner).
    QRgb colorAt(double x, double y, const QRectF& area) const;
};
using LayerPtr = std::shared_ptr<Layer>;

class Layer
{
public:
    Layer();

    static LayerPtr createPixelLayer(const QString& name, const QImage& image, const QPoint& offset = {});
    static LayerPtr createGroup(const QString& name);

    quint64 id() const { return m_id; }

    QString name;
    QImage image;               // Format_ARGB32_Premultiplied; empty for groups
    QPoint offset;              // position of image's top-left in the document
    bool visible = true;
    int opacity = 255;          // 0..255
    int fillOpacity = 255;      // 0..255
    BlendMode blend = BlendMode::Normal;
    bool clipped = false;       // clipping mask onto the layer below
    bool linearBlend = false;   // GIMP-style: mixed with what's below in linear light (layers from .xcf files)
    bool isGroup = false;
    bool expanded = true;       // groups: open in the Layers panel
    bool isBackground = false;
    int colorLabel = 0;         // Layers panel colour tag: 0 none, 1 red, 2 orange, 3 yellow, 4 green, 5 blue, 6 violet, 7 gray
    quint64 linkId = 0;         // linked layers share a non-zero id and move together
    // Clone layer: shows another layer's pixels (kept up to date by Clones::sync), with its own
    // position, mask, opacity, blend mode and style. 0 = not a clone.
    quint64 cloneOf = 0;
    QPoint cloneDelta;          // offset from the source layer
    QPoint cloneSeen;           // source offset at the last sync (tells a moved clone from a moved source)
    quint64 masterOf = 0;       // the group that shows a master page's layers on this page (Pages.h): that page's id
    int frameShape = 0;         // Frame tool: 0 not a frame, 1 rectangle, 2 ellipse, 3 the vector mask's path
    QRect frameRect;            // the frame's area (document coordinates)
    LayerMask mask;
    // Locks (Layers panel): bits of LockFlag.
    enum LockFlag { LockTransparency = 1, LockPixels = 2, LockPosition = 4, LockAll = 8 };
    int locks = 0;
    // The lock counts when it is set here, on "lock all", or on a group around the layer.
    bool isLocked(int flag) const;
    QString unsupportedNote;    // e.g. "Adjustment layer" for content we can't edit yet
    std::shared_ptr<const TextData> text; // type layer contents (pixels are the rendered text); null otherwise
    std::shared_ptr<const AdjustmentData> adjustment; // adjustment layer settings; null otherwise
    std::shared_ptr<const FillData> fill;             // fill layer contents; null otherwise
    std::shared_ptr<const LayerStyle> style;          // layer effects (drop shadow, stroke, ...); null = none
    std::shared_ptr<const SmartObjectData> smart;     // smart object source; null otherwise
    std::shared_ptr<const ShapeData> shape;           // shape layer (vector path + fill/stroke); null otherwise
    std::shared_ptr<const VectorMask> vmask;          // vector mask (any layer); null = none
    // Pixels made by one of our tools that can be opened again to change them (Recipe.h): "kind" says which; null otherwise.
    std::shared_ptr<const QJsonObject> recipe;
    std::shared_ptr<const PathList> paths;            // root layer only: the document's paths (Paths panel)
    std::shared_ptr<const ChannelList> channels;      // root layer only: alpha channels (Channels panel)
    std::shared_ptr<const ColorSetup> colorSetup;     // root layer only: colour mode / depth / profile
    std::shared_ptr<const PsdKeep> psdKeep;           // what the layer's PSD record held, for saving it back (PsdKeep.h)
    std::shared_ptr<const SliceList> slices;          // root layer only: web page slices (Slices.h)
    std::shared_ptr<const QJsonObject> anim;          // root layer only: frame animation (Timeline panel)
    std::shared_ptr<const PixelArt::Data> pixelArt;   // root layer only: locked palette and tiles (PixelArt.h)
    // Video timeline: how much of the layer shows at the playhead (0 hidden, <1 fading). Set by
    // Video::apply, not saved and not part of the layer's own settings.
    float timeOpacity = 1.f;
    // Video timeline transitions at the playhead (set by Video::apply, never saved): a wipe or iris
    // that reveals part of the layer, and a tint towards a colour (fade through black/white/colour).
    struct TimeFx {
        int wipe = 0;          // 0 none, 1 from left, 2 from right, 3 from top, 4 from bottom, 5 iris
        float reveal = 1.f;    // how much of the wipe is open (0..1)
        QSize canvas;          // document size (wipes run across the canvas)
        QRgb tint = 0;
        float tintAmount = 0.f; // 0 = the layer's own colours, 1 = all tint colour
        bool active() const { return (wipe != 0 && reveal < 1.f) || tintAmount > 0.f; }
        bool operator==(const TimeFx& o) const
        {
            return wipe == o.wipe && reveal == o.reveal && canvas == o.canvas && tint == o.tint && tintAmount == o.tintAmount;
        }
        bool operator!=(const TimeFx& o) const { return !(*this == o); }
    };
    TimeFx timeFx;
    // Moved, scaled or turned by keyframes at the playhead: a picture of the layer that is drawn in its place (set by
    // Video::apply, never saved), and what it was made from.
    std::shared_ptr<const Layer> timeStand;
    quint64 timeStandKey = 0;
    // 16-bit documents: the pixels at 16 bits per channel (see HighBit.h); null otherwise.
    QImage hi;
    QPoint hiOffset;
    // Prepared adjustment (built by the compositor before drawing; not part of the document).
    mutable std::shared_ptr<const Adjustments::Processor> adjProc;
    mutable quint64 adjProcFor = 0; // that adjustment's serial number
    // Live mask (LiveFilter.h): a mask worked out from the picture; null = none.
    std::shared_ptr<const LiveMask> liveMask;
    // What the compositor worked out for live filters and live masks (not part of the document).
    mutable QImage live;            // live filter: the filtered picture (document-sized)
    mutable quint64 liveKey = 0, liveStructKey = 0;
    mutable QImage liveMaskImage;   // Grayscale16, document-sized
    mutable quint64 liveMaskKey = 0, liveMaskStructKey = 0;
    // Blend If (Layer Style > Blending Options): for grey, red, green and blue, the black low/high and
    // white low/high values (0..255) where this layer, or what's underneath it, shows. Split values fade.
    using BlendRange = std::array<uchar, 4>;
    std::array<BlendRange, 4> blendThis{{{0, 0, 255, 255}, {0, 0, 255, 255}, {0, 0, 255, 255}, {0, 0, 255, 255}}};
    std::array<BlendRange, 4> blendUnder{{{0, 0, 255, 255}, {0, 0, 255, 255}, {0, 0, 255, 255}, {0, 0, 255, 255}}};
    bool blendIfActive() const
    {
        for (int c = 0; c < 4; ++c)
            for (const BlendRange* r : {&blendThis[size_t(c)], &blendUnder[size_t(c)]})
                if ((*r)[0] != 0 || (*r)[1] != 0 || (*r)[2] != 255 || (*r)[3] != 255)
                    return true;
        return false;
    }
    // Clarity: blurred brightness of everything below, at 1/4 size (built by the compositor).
    mutable std::shared_ptr<const std::vector<float>> adjGuide;
    mutable QSize adjGuideSize;
    mutable quint64 adjGuideKey = 0;
    mutable quint64 adjGuideStructKey = 0;                    // the same without pixel contents
    mutable std::shared_ptr<const std::vector<float>> adjGuideRaw; // before blurring (patched in place)

    // Artboards are groups with their own frame: children are cut off at the frame, which is
    // filled with a background colour (alpha 0 = transparent).
    QRect artboard;
    QColor artboardColor = Qt::white;
    bool isArtboard() const { return isGroup && !artboard.isNull(); }

    bool isAdjustment() const { return bool(adjustment); }
    bool isFill() const { return bool(fill); }
    bool isSpecial() const { return adjustment || fill; } // no pixels of its own

    Layer* parent = nullptr;
    std::vector<LayerPtr> children; // index 0 is the bottom-most

    QRect bounds() const { return QRect(offset, image.size()); }
    // What a fill layer's gradient stretches across: the area its mask shows, or the canvas.
    QRectF fillArea(const QSize& docSize) const;
    QRect contentBounds() const; // union with children for groups

    LayerPtr clone() const;     // deep copy (new ids)
    LayerPtr shallowClone() const; // same ids, pixel data shared until changed (for undo)
    int indexInParent() const;
    void addChild(const LayerPtr& child, int index = -1);
    LayerPtr takeChild(Layer* child);
    bool isAncestorOf(const Layer* other) const;

private:
    mutable qint64 m_fillAreaKey = 0; // the mask `m_fillArea` was measured from
    mutable QRect m_fillArea;
    quint64 m_id;
};
