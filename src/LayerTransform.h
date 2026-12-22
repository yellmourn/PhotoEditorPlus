#pragma once

#include "Layer.h"

#include <QTransform>
#include <vector>

class Document;

// Moves, scales, rotates or distorts whole layers and groups (Free Transform on several layers, and the final
// step of a transform on one layer). Type, shapes and smart objects stay editable; masks follow along.
namespace LayerTransform {

// What a transform changes on one layer, so it can be put back.
struct Saved {
    quint64 id = 0;
    LayerPtr copy; // shares its pixels with the layer
};

// The layers a transform of `tops` touches: those layers and everything inside their groups.
std::vector<Layer*> collect(const std::vector<Layer*>& tops);
// Where the visible content of a layer (or group) sits, in document pixels. Adjustment and fill layers count
// with the painted part of their mask only.
QRect contentRect(const Layer* l);

Saved save(const Layer* l);
void restore(Layer* l, const Saved& s);

// Applies `t` (document to document) to this one layer, not to its children. `quick` gives a fast preview
// drawn from the layer's current pixels.
void apply(Document* doc, Layer* l, const QTransform& t, bool quick);
// apply() for all of them, keeping clone layers in step with their sources.
void applyAll(Document* doc, const std::vector<Layer*>& layers, const QTransform& t, bool quick);
// Only the layer mask and vector mask.
void applyMasks(Layer* l, const QTransform& t, bool quick, const QSize& canvas);

} // namespace LayerTransform
