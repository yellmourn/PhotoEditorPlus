// Layer > Clean Up Layers: better names for layers that still have their automatic ones, and the empty ones
// taken out. Works without AI (type, adjustments, plain colours); pictures get names from the AI helper.
#pragma once

#include <QImage>
#include <QList>
#include <QString>

#include <functional>

class Document;
class Layer;

namespace LayerCleanup {

struct Item {
    quint64 layer = 0;
    enum Kind { Rename, RemoveEmpty } kind = Rename;
    QString was, now;
    QString reason;      // "Shows a cat", "Nothing on it"
};
struct Options {
    bool rename = true;
    bool allNames = false;      // also layers someone has named
    bool removeEmpty = true;    // empty pixel layers and groups
};
// Says what a layer's picture shows ("Coffee Cup"), or nothing when unsure. The picture has a transparent background.
using Namer = std::function<QString(const QImage& picture)>;

// A name the program (or another one) gave by itself: "Layer 12", "Group 3 copy", "Rectangle 1"...
bool automaticName(const Layer& l);
QList<Item> plan(const Document* d, const Options& o, const Namer& namer);
// Does the ticked things as one history step. Returns how many layers changed.
int apply(Document* d, const QList<Item>& items);

} // namespace LayerCleanup
