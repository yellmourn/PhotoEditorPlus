#pragma once

class Document;
class Layer;

// Clone layers (Layer > New > Clone Layer): a layer that mirrors another layer's pixels and updates
// whenever the source changes, while keeping its own position, mask, opacity, blend mode and effects.
namespace Clones {

// Makes a clone of `source` just above it (one history step). Returns the new layer or null.
Layer* create(Document* doc, Layer* source);
// Copies each source's current pixels into its clones. Called by Document before every history step.
void sync(Document* doc);
// The layer a clone follows, or null (source deleted: the clone keeps its last pixels).
Layer* sourceOf(Document* doc, const Layer* clone);
// Turns a clone into a normal pixel layer (one history step).
void unlink(Document* doc, Layer* clone);

} // namespace Clones
