#pragma once

#include <QImage>
#include <QRect>
#include <QString>

class Document;

// Edit > Fade: takes back a part of the last filter, adjustment, fill or brush stroke, or mixes its result with
// the picture from before in another blend mode.
namespace Fade {

struct State {
    bool ok = false;
    QString step;       // what is being faded, e.g. "Gaussian Blur"
    quint64 layer = 0;
    bool mask = false;  // the step changed the layer mask, not the pixels
    QImage before, after;             // pixels (8, 16 or 32 bits) or the grey mask, both covering `rect`
    QRect rect;
};

// The last history step, when it changed only the pixels (or mask) of the active layer. `why` says what's wrong otherwise.
State find(Document* doc, QString* why = nullptr);
// The faded pixels: opacity 0..1 and a BlendMode.
QImage mix(const State& s, double opacity, int blendMode);
// Puts mix() on the layer without a history step (a preview).
void show(Document* doc, const State& s, double opacity, int blendMode);

} // namespace Fade
