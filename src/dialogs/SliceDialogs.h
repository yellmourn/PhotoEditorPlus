#pragma once

#include "Slices.h"

class CanvasView;
class QWidget;

namespace SliceDialogs {

// Web options of one slice (double-click with the Slice Select tool). An automatic slice (minus its number)
// becomes a real one when something is changed.
void options(CanvasView* view, int id);
// Divide Slice: equal parts across and down.
void divide(CanvasView* view);
// Export Slices as Web Page. False when cancelled.
bool exportOptions(QWidget* parent, const Document* doc, bool hasSelected, Slices::WebOptions* o, bool* open);
// Turns automatic slices of the selection into real ones; returns the new selection.
QVector<int> promote(CanvasView* view, SliceList* list);

} // namespace SliceDialogs
