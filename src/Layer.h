#pragma once

#include <QImage>
#include <QPoint>
#include <QRect>
#include <QString>

#include <memory>
#include <vector>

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

    bool isNull() const { return image.isNull() && defaultColor == 255; }
    QRect bounds() const { return QRect(offset, image.size()); }
    uchar valueAt(int x, int y) const
    {
        const int lx = x - offset.x(), ly = y - offset.y();
        if (lx < 0 || ly < 0 || lx >= image.width() || ly >= image.height())
            return defaultColor;
        return image.constScanLine(ly)[lx];
    }
};

struct TextData;
class Layer;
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
    bool isGroup = false;
    bool expanded = true;       // groups: open in the Layers panel
    bool isBackground = false;
    LayerMask mask;
    QString unsupportedNote;    // e.g. "Adjustment layer" for content we can't edit yet
    std::shared_ptr<const TextData> text; // type layer contents (pixels are the rendered text); null otherwise

    Layer* parent = nullptr;
    std::vector<LayerPtr> children; // index 0 is the bottom-most

    QRect bounds() const { return QRect(offset, image.size()); }
    QRect contentBounds() const; // union with children for groups

    LayerPtr clone() const;     // deep copy (new ids)
    LayerPtr shallowClone() const; // same ids, pixel data shared until changed (for undo)
    int indexInParent() const;
    void addChild(const LayerPtr& child, int index = -1);
    LayerPtr takeChild(Layer* child);
    bool isAncestorOf(const Layer* other) const;

private:
    quint64 m_id;
};
