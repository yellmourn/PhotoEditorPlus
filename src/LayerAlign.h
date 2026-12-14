#pragma once

class Document;

// Layer > Align and Layer > Distribute (also the Move tool's options bar buttons).
namespace LayerAlign {

enum class Edge { Left, HCenter, Right, Top, VCenter, Bottom };
enum class Spread { Lefts, HCenters, Rights, Tops, VCenters, Bottoms, HSpacing, VSpacing };

// Lines up the selected layers: to the selection if there is one, otherwise to each other,
// or to the canvas when only one layer is selected. Returns false with nothing to do.
bool align(Document* doc, Edge edge);
// Spaces three or more selected layers evenly.
bool distribute(Document* doc, Spread how);

} // namespace LayerAlign
