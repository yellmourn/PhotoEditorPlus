// What the newer offline AI tools do between the AI helper and the document: Describe a Change, Harmonize,
// Neural Filters and Rotate Object. Nothing here changes a document; MainWindowNeural.cpp puts the results on layers.
#pragma once

#include "AiClient.h"
#include "AiEdit.h"
#include "LayerSplit.h"

#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QPointF>
#include <QRectF>

#include <array>
#include <functional>
#include <map>
#include <vector>

class Document;
class Layer;

namespace AiMake {

// How a job is run: with a progress window, or quietly for a preview.
using Runner = std::function<AiResult(const QString& task, const QImage& image, const QImage& mask, const QJsonObject& params, const QList<QImage>& extras)>;
Runner withProgress(QWidget* parent, const QString& title);

// Runs jobs for a preview without a window. The caller waits, but its window stays alive; cancel() (from that
// window) ends the wait. The last answers are remembered, so going back to a setting is instant.
class Quiet : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    AiResult run(const QString& task, const QImage& image, const QImage& mask, const QJsonObject& params, const QList<QImage>& extras);
    Runner runner();
    void cancel();
    bool busy() const { return m_job >= 0; }
signals:
    void progress(double v);
private:
    struct Kept {
        QByteArray key;
        AiResult result;
    };
    QList<Kept> m_kept;
    int m_job = -1;
};

// A layer (or group) by itself at the document's size: with its mask, without its effects, opacity and blend mode.
QImage layerAlone(const Document* d, const Layer* l);
// The same at its own size: all of it, also what lies beyond the canvas. Null when there's nothing in it.
QImage wholeLayer(const Document* d, const Layer* l);
// The picture as it is with these layers (or groups) hidden.
QImage pictureWithout(const Document* d, const QList<quint64>& ids);

// ---- Describe a Change
struct Wish {
    QString prompt;
    int size = 768;      // working size: about size x size pixels
    quint32 seed = 1;
    QImage limit;        // Grayscale8, picture-sized: only here (null = anywhere)
    QImage always;       // Grayscale8, picture-sized: take the new picture here, however small the difference is
    bool everywhere = false; // take the whole new picture, not just what changed
    // Pictures the sentence can speak of: "the reference", or with several "reference 1", "reference 2"...
    QList<QImage> references;
};
constexpr int kMostReferences = 3;
extern const char* const kNothingChanged; // what describeChange answers when the picture came back as it was
QString referencePrompt(const QString& prompt, int references); // tells the model which picture is which
AiEdit::Patch describeChange(const QImage& picture, const Wish& wish, const Runner& run, QString* why);
// Where `after` really differs from `before` (same size), soft and a little wide; Grayscale8. The AI redraws the
// whole picture; what it left alone keeps the original pixels. *shift: its overall colour drift, to take off.
QImage changedArea(const QImage& before, const QImage& after, double* share, std::array<int, 3>* shift = nullptr);
QString reflectionPrompt(const QString& glass); // glass: "a shop window", "glasses" (may be empty)

// ---- Split into Layers
struct Split {
    int layers = 4;          // how many the AI draws
    int steps = 0;           // 0 = as the model likes it
    bool quick = false;      // a few big steps: much faster, but rougher
    QString about;           // what the picture shows (may be empty)
    bool separate = true;    // things on one layer that don't touch become layers of their own
    quint32 seed = 1;
};
// The picture taken apart into full-size layers, the bottom one first; stacked up they show it again.
QList<LayerSplit::Piece> splitLayers(const QImage& picture, const Split& s, const Runner& run, QWidget* parent, QString* why);
// What a cut-out shows, in a word or two ("Coffee Cup"); empty when the AI isn't sure or its model isn't there.
QString nameOf(const QImage& cutout, const Runner& run);

// ---- Harmonize: the layer's colours matched to what's around it, to go clipped onto the layer.
AiEdit::Patch harmonize(const Document* d, const Layer* l, const Runner& run, QString* why);

// ---- Faces
struct Face {
    QRectF box;
    std::array<QPointF, 5> points; // eyes, nose, mouth corners (left to right in the picture)
    double score = 0;
    std::vector<QPointF> mesh;     // the outlines (478 points, Portrait.h knows which is which), when asked for
    QJsonArray json() const;
};
QList<Face> findFaces(const QImage& picture, const Runner& run, QString* why, bool outlines = false);
// Evens out skin near the faces; eyes, mouths, hair and everything else stay as they are. Both 0..100.
QImage smoothSkin(const QImage& picture, const QList<Face>& faces, int blur, int smooth);

// ---- Neural Filters
struct Neural {
    enum Kind { Skin, FaceChange, Colorize, Style, Restore } kind = Skin;
    int blur = 50, smooth = 60;                          // Skin
    std::map<int, QJsonObject> faces;                    // FaceChange: face number -> smile, eyes, turn... (-100..100)
    int strength = 100, saturation = 0, warmth = 0;      // Colorize (strength also Style)
    QImage look;                                         // Style
    int strokes = 50;                                    // Style: 0 fine .. 100 broad
    bool keepColors = false;
    int clearFaces = 80, noise = 0, jpeg = 0;            // Restore
    bool alsoColor = false;
    bool idle() const;                                   // these settings change nothing
};
// The picture with the filter on it: same size, same transparency. Null + *why when it can't.
QImage neural(const QImage& picture, const Neural& s, const QList<Face>& faces, const Runner& run, QString* why);

// ---- Rotate Object
// The thing cut out on a transparent square with some room around it, as the 3D model wants it.
struct Solid {
    QImage square;       // ARGB32_Premultiplied
    QRect box;           // the thing, in the picture
    QRectF place;        // the square, in the picture
    QRectF seen;         // where the model draws the thing from the front, 0..1 of its picture
};
Solid cutSquare(const QImage& alone);
bool prepare(Solid* s, const Runner& run, QString* why); // builds the 3D model and finds `seen`
struct Turn {
    double turn = 0, tilt = 0, lean = 0; // degrees
};
// The thing from another side; *place says where that picture goes.
QImage turned(const Solid& s, const Turn& t, int size, const Runner& run, QRectF* place, QString* why);
// The same drawn cleanly by the generative model, from the rough view and the original.
QImage cutLike(const QImage& clean, const QImage& rough, QWidget* parent); // `clean` without its background; rough: where it is
QImage redrawn(const Solid& s, const QImage& rough, int size, quint32 seed, const Runner& run, QString* why);

} // namespace AiMake
