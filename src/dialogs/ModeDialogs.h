#pragma once

#include <QByteArray>
#include <QColor>
#include <QString>
#include <QStringList>

#include <vector>

class QWidget;
class Document;
struct DuotoneInk;

// Small dialogs for Image > Mode, Edit > Color Settings / profiles and Select > Save / Load Selection.
namespace ModeDialogs {

struct IndexedOptions {
    int palette = 2;  // 0 exact, 1 uniform (web), 2 local adaptive
    int colors = 256;
    bool dither = true;
};
bool indexed(QWidget* parent, IndexedOptions& o);

// 0 50% threshold, 1 pattern dither, 2 diffusion dither
bool bitmap(QWidget* parent, int& method);
bool duotone(QWidget* parent, std::vector<DuotoneInk>& inks);
bool colorTable(QWidget* parent, std::vector<QRgb>& palette);

struct SaveSelectionOptions {
    int channel = -1;   // -1 new channel, else alpha index
    QString name;
    int op = 0;         // existing channel: 0 replace, 1 add, 2 subtract, 3 intersect
};
bool saveSelection(QWidget* parent, const QStringList& alphaNames, SaveSelectionOptions& o);

struct LoadSelectionOptions {
    int channel = 0;    // index into the list given (alpha channels first, then "Layer Transparency")
    bool invert = false;
    int op = 0;         // 0 new, 1 add, 2 subtract, 3 intersect
};
bool loadSelection(QWidget* parent, const QStringList& sources, bool hasSelection, LoadSelectionOptions& o);

// Image > Mode > 8/16 Bits from 32 bits: how to fit brighter-than-white colours (Exposure and Gamma).
// `startExposure` is the current 32-bit preview exposure.
bool hdrDown(QWidget* parent, int bits, double startExposure, double* exposure, double* gamma);

} // namespace ModeDialogs
