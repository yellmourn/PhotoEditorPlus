#pragma once

#include <functional>

// Splits the rows y0..y1 (inclusive) over the processor's cores when there is enough work to make that
// worthwhile. `fn(first, last)` gets one band of rows; the calling thread works on a band too, and the call
// returns when every band is done. Meant for short jobs that happen all the time, such as brush dabs: it
// keeps its threads between calls, apart from the program's other background work.
void parallelBands(int y0, int y1, int pixelsPerRow, const std::function<void(int, int)>& fn);
