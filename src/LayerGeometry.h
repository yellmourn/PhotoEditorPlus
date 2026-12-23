#pragma once

#include <QRectF>
#include <QTransform>

#include <optional>
#include <vector>

class Document;
class Layer;

// Size, position and angle of layers as numbers (the Transform fields of the Properties panel).
namespace LayerGeometry {

struct Info {
    bool valid = false;
    QRectF box;       // the content before it was turned by `angle` around (0,0)
    double angle = 0; // degrees clockwise; type and smart objects remember it, everything else says 0
    QTransform turn() const { return QTransform().rotate(angle); }
    QRectF bounds() const { return turn().mapRect(box); } // on the canvas
};

// Only the values that change are set. Position is the top-left corner of bounds().
struct Change {
    std::optional<double> x, y, w, h, angle;
};

// `tops`: the selected layers without the ones inside a selected group (Document::selectedTopLayers).
Info measure(const Document* doc, const std::vector<Layer*>& tops);
// Applies a change to layers that measured `from`, without recording a history step. `quick` gives a fast preview.
// Artboards change their frame only; live shapes stay live.
void apply(Document* doc, const std::vector<Layer*>& tops, const Info& from, const Change& change, bool quick);

} // namespace LayerGeometry
