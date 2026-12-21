#pragma once

#include <QByteArray>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QPolygonF>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>

class Layer;
class Document;

// A smart object keeps its original contents (an embedded PSD or image file) and draws them
// through a transform, so scaling it down and back up again loses nothing. Smart filters are
// applied on top, in order, and stay editable.
struct SmartObjectData {
    QString uid;                 // links copies that share the same contents
    QString fileName;            // e.g. "Layer 1.psb" or "photo.jpg"
    QByteArray contents;         // the file itself
    QImage source;               // contents as pixels (ARGB32 premultiplied), cached
    QPolygonF quad;              // where the source's corners sit (TL, TR, BR, BL), document coords
    QPolygonF mesh;              // optional warp: 16 Bezier control points in source pixel coords, empty = none
    QPoint renderedOffset;       // layer offset when the pixels were last drawn (Move tool shifts it)
    QJsonArray filters;          // smart filters: {id, name, params, enabled, opacity, blend}
    bool filtersEnabled = true;
    QImage filterMask;           // optional smart filter mask (document sized, grayscale); null = none
    QString linkedPath;          // linked smart object: the original file (contents are a cached copy); empty = embedded
    qint64 linkedTime = 0;       // that file's modification time (ms since epoch) when it was last read

    QPolygonF currentQuad(const Layer& layer) const;
};

namespace SmartObjects {

// Smart filters are run through this hook (installed by the filter module).
// It changes `img` (ARGB32 premultiplied, positioned at `offset` in the document) in place.
using FilterRunner = std::function<void(QImage& img, const QPoint& offset, const QJsonObject& filter)>;
void setFilterRunner(FilterRunner runner);
bool hasFilterRunner();

// Smart Filter Inspector: called after each smart filter while a smart object is drawn on this
// thread (index into data.filters, the picture so far, and how long that filter took). Empty = off.
using StepHook = std::function<void(int index, const QImage& afterStep, qint64 ms)>;
void setStepHook(StepHook hook);

// Filter blend modes (QPainter composition modes), by the names saved in each filter's "blend".
QStringList filterBlendModes();

// Decodes `contents` (PSD/PSB or any image format Qt reads) into pixels.
QImage decode(const QByteArray& contents, const QString& fileName);

// Draws the smart object (transform `data.quad`, plus filters) into the layer's pixels and offset.
void renderInto(Layer* layer, const SmartObjectData& data, const QSize& docSize);
// renderInto, then stores `d` on the layer (remembering the offset it was drawn at).
void apply(Layer* layer, const std::shared_ptr<SmartObjectData>& d, const QSize& docSize);
// Redraws a smart object layer from its contents (after a move, or filter changes).
void refresh(Layer* layer, const QSize& docSize);

// Layer > Smart Objects > Convert to Smart Object. Pixel and type layers keep their look;
// the contents become a one-layer PSB. Returns false with a reason.
bool convert(Document* doc, Layer* layer, QString* why);

// Place a file (File > Place Embedded) as a smart object layer centred on the canvas.
// linked = File > Place Linked (the layer follows the file on disk).
bool placeFile(Document* doc, const QString& path, QString* why, bool linked = false);

// Linked smart objects: 0 up to date, 1 the file changed, 2 the file is missing, -1 not linked.
int linkStatus(const SmartObjectData& d);
// Re-reads linked files that changed (or every linked file when `all`; only `only` when given).
// Returns how many layers were updated; the caller commits.
int updateLinked(Document* doc, bool all = false, Layer* only = nullptr);
// Points a linked (or embedded) smart object, and its copies, at another file. Returns false with a reason.
bool relink(Document* doc, Layer* layer, const QString& path, QString* why);

// Contents written as a temporary file for Edit Contents. Returns the path or empty.
QString writeContentsFile(const SmartObjectData& data);

// Replace the contents (after Edit Contents was saved, or Replace Contents).
std::shared_ptr<SmartObjectData> withContents(const SmartObjectData& old, const QByteArray& bytes,
                                              const QString& fileName, bool keepSize);

QJsonObject toJson(const SmartObjectData& d, bool withContents = true);
std::shared_ptr<SmartObjectData> fromJson(const QJsonObject& o);

} // namespace SmartObjects
