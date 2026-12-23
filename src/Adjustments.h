#pragma once

#include "Layer.h"

#include <QColor>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <array>
#include <memory>
#include <vector>

class Document;
class Layer;

// Colour adjustments shared by Image > Adjustments (changes pixels) and adjustment
// layers (live, re-applied every time the image is drawn).
enum class AdjKind {
    BrightnessContrast,
    Levels,
    Curves,
    Exposure,
    Vibrance,
    HueSaturation,
    ColorBalance,
    BlackWhite,
    PhotoFilter,
    ChannelMixer,
    Invert,
    Posterize,
    Threshold,
    GradientMap,
    SelectiveColor,
    // Below: Image > Adjustments only (they look at neighbouring pixels or the whole image).
    ShadowsHighlights,
    Desaturate,
    Equalize,
    ReplaceColor,
    ColorLookup,  // adjustment layer too (see canBeLayer)
    HDRToning,
    // Adjustment layers too, sharing the Camera Raw maths (RawMath.h).
    ClarityDehaze, // clarity looks at a blurred copy of what's below (see Compositor)
    Grain,         // noise placed by document position
    ColorVibrance, // temperature, tint, vibrance, saturation
    Light,         // exposure, contrast, highlights, shadows, whites, blacks
    LiveFilter,    // a filter over everything below, as a layer (LiveFilter.h; drawn by the Compositor)
    Count
};

struct AdjustmentData {
    AdjKind kind = AdjKind::Levels;
    QJsonObject params;
    Serial serial{};
};
using AdjustmentPtr = std::shared_ptr<const AdjustmentData>;

namespace Adjustments {

QString name(AdjKind k);                // "Brightness/Contrast"
QString psdKey(AdjKind k);              // e.g. "brit"; empty when there is none
bool canBeLayer(AdjKind k);             // available as an adjustment layer
bool hasDialog(AdjKind k);              // needs settings (Invert / Desaturate / Equalize don't)
QJsonObject defaults(AdjKind k);
QString shortcut(AdjKind k);            // menu shortcut, e.g. "Ctrl+L"

// Per-pixel processor built once from the settings (thread safe to use).
class Processor
{
public:
    explicit Processor(const AdjustmentData& d);
    // Colours are 0..1, not premultiplied.
    void apply(float& r, float& g, float& b) const;
    // Kinds that need more than the colour: Grain uses the document position (x, y), Clarity &
    // Dehaze the pixel's brightness minus its blurred neighbourhood (`local`).
    void applyAt(float& r, float& g, float& b, int x, int y, float local) const;
    bool needsPosition() const;
    bool perPixel() const { return m_perPixel; }
    AdjKind kind() const { return m_kind; }
    // Clarity & Dehaze: clarity amount (-1..1). Grain: amount, size, roughness (0..1) and seed.
    float clarityAmount() const { return float(m_a[0]); }
    float grainAmount() const { return float(m_a[0]); }
    float grainSize() const { return float(m_a[1]); }
    float grainRoughness() const { return float(m_a[2]); }
    unsigned grainSeed() const { return unsigned(m_a[3]); }
    // Color Lookup: the table in use (n*n*n RGB entries, red fastest).
    const std::vector<float>& lookupTable() const { return m_lut3; }
    int lookupSize() const { return m_lut3Size; }

    // Nested adjustments ("stack" in the settings): applied in order after this one.
    static bool canNest(AdjKind k);

private:
    void applyOwn(float& r, float& g, float& b) const;
    std::vector<std::shared_ptr<const Processor>> m_stack;
    AdjKind m_kind;
    QJsonObject m_p;
    bool m_perPixel = true;
    std::vector<float> m_lut[3]; // 1024-entry curves for LUT kinds
    bool m_useLut = false;
    // cached numbers
    double m_a[48] = {};
    // Hue/Saturation: hue, saturation, lightness and the four falloff angles of each colour range.
    std::array<std::array<float, 7>, 6> m_hue{};
    bool m_hueRanges = false;
    QColor m_c1, m_c2;
    std::vector<QRgb> m_gradient; // 256 entries
    std::vector<float> m_lut3;    // Color Lookup: n*n*n RGB entries, red fastest
    int m_lut3Size = 0;
};

// Hue/Saturation colour ranges ("reds", "yellows", ...): settings are [hue, saturation, lightness, a, b, c, d],
// full effect between angles b and c, fading out towards a and d.
const QStringList& hueRangeKeys();
QJsonArray hueRangeDefault(int index);
// How strongly a colour range acts on a hue (degrees), 0..1.
float hueRangeWeight(float hue, float a, float b, float c, float d);

// Color Lookup: built-in looks and 3D LUT files.
QStringList lookNames();                       // built-in looks
// Reads a .cube or .3dl file's text into an n*n*n table (red fastest). Returns false if it isn't one.
bool parseLut(const QByteArray& text, std::vector<float>& table, int& size);

// Applies to a layer's pixels (limited to the selection). `docImage` gives whole-image
// statistics for Equalize; pass the layer image when unsure.
QImage apply(const QImage& base, const AdjustmentData& d, const Layer* layer, const Document* doc);

// Three box-blur passes over a float plane (about a Gaussian of `radius`).
void boxBlurPlane(std::vector<float>& plane, int w, int h, int radius);

// Thumbnail-free icon used in the Layers panel for adjustment layers.
QImage layerIcon(AdjKind k, int size);

// PSD adjustment layer blocks.
bool fromPsd(const QByteArray& key, const QByteArray& data, AdjustmentData& out);
// The native block has no room for everything in these settings (or the kind has no native block at all).
bool psdKeepsAll(const AdjustmentData& d);
QByteArray toPsd(const AdjustmentData& d, QByteArray* key); // empty when the kind has no native block

QJsonObject toJson(const AdjustmentData& d);
AdjustmentData fromJson(const QJsonObject& o);

} // namespace Adjustments
