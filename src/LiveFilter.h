#pragma once

#include "Layer.h"

#include <QImage>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <array>
#include <memory>
#include <vector>

struct AdjustmentData;
class Document;

// Live filter layers: an adjustment layer (AdjKind::LiveFilter) that runs a filter from the Filter menu on
// everything below it. Settings: {"filter": id, "params": {...}}. The compositor keeps the filtered picture
// (Layer::live) and works it out again when something below changes.
namespace LiveFilter {

struct Choice {
    QString id, menu, name;
};
// The filters offered as live layers, grouped by their menu.
const std::vector<Choice>& choices();
std::shared_ptr<const AdjustmentData> make(const QString& id, const QJsonObject& params, const QColor& fg, const QColor& bg);
QString id(const AdjustmentData& d);
QString name(const AdjustmentData& d); // "Gaussian Blur"
QJsonObject params(const AdjustmentData& d);
bool isBlur(const AdjustmentData& d); // one that softens (its result has no holes where the picture has none)
// How far (pixels) one changed pixel can show; -1 = anywhere.
int reach(const AdjustmentData& d);
// Runs the filter. `img` sits at `offset` in a document of `docSize`; `deep` (may be null) = the same as floats.
void run(const AdjustmentData& d, QImage& img, QImage* deep, const QPoint& offset, const QSize& docSize);

} // namespace LiveFilter

// Live mask: a layer mask worked out from the picture itself (brightness, color, fine detail). It follows
// every change below the layer (or in the layer) and works together with the painted mask.
struct LiveMask {
    bool enabled = true;
    int source = 0;      // 0 everything below the layer, 1 the layer itself
    bool invert = false;
    double smooth = 0;   // blur of the finished mask, px
    // Brightness, 0..255 with soft ends (like Blend If): 0 below [0], full from [1] to [2], 0 above [3].
    bool lumOn = true;
    std::array<int, 4> lum{{128, 192, 255, 255}};
    // Color: hue in degrees, how far it may differ, how soft that ends, and how colorful it has to be.
    bool hueOn = false;
    double hue = 210, hueWidth = 30, hueSoft = 20, minSat = 10;
    // Detail: how much fine structure (up to `detailSize` px) there is, `detailLevel` % = sensitivity.
    bool detailOn = false;
    double detailSize = 4, detailLevel = 50;

    int reach() const;
    QJsonObject toJson() const;
    static LiveMask fromJson(const QJsonObject& o);
    static LiveMask shadows();
    static LiveMask midtones();
    static LiveMask highlights();
    // The mask (Grayscale16) of a premultiplied picture (ARGB32 or RGBA32FPx4).
    QImage compute(const QImage& pic) const;
};
using LiveMaskPtr = std::shared_ptr<const LiveMask>;

namespace LiveMasks {
// The painted mask and the live mask as one plain mask (document-sized).
LayerMask baked(const Layer& l, const QSize& docSize);
}
