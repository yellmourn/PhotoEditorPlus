// Editor-side offline AI commands. Each one uses the AI helper when its model is installed and the
// classic (non-AI) way otherwise, and always puts its result in a new layer, a mask or the selection.
#pragma once

#include <QImage>
#include <QList>
#include <QPointF>
#include <QRect>
#include <QString>
#include <QStringList>

class Document;
class QWidget;

namespace AiEdit {

// Document-sized Grayscale8 mask of the main subject (null + *why when it can't).
QImage subjectMask(Document* d, QWidget* parent, QString* why);
// The same for any picture; picture-sized.
QImage subjectMask(const QImage& picture, QWidget* parent, QString* why);
// The picture without its noise (same size and format; 16-bit pictures keep their fine steps).
QImage denoise(const QImage& picture, QWidget* parent, QString* why);
// Document-sized mask of the object in `box` and/or at the points (label 1 = include, 0 = exclude).
// Without the AI model a colour-based guess inside the box is used.
QImage objectMask(Document* d, const QRect& box, const QList<QPointF>& points, const QList<int>& labels, QWidget* parent,
                  QString* why, bool* usedAi = nullptr);
// Classic object finder: separates the box's contents from colours along its edge.
QImage classicObjectMask(const QImage& image, const QRect& box);

// Everything the AI recognises in a picture.
struct Thing {
    int id = 0;          // its number in Scene::map
    QString name;        // "Person", "Car", "Tree"
    bool thing = false;  // something you could pick up or point at (not surroundings)
    bool sky = false;
    double score = 0, area = 0; // area: share of the picture, 0..1
    QRect box;           // picture coordinates
};
struct Scene {
    QImage map;          // Grayscale8, usually smaller than the picture: Thing::id per pixel
    QList<Thing> things;
    QSize size;          // of the picture
    // Picture-sized soft mask of these things; `picture` sharpens the outline (may be null).
    QImage mask(const QList<int>& ids, const QImage& picture) const;
};
bool sceneThings(const QImage& picture, const QString& title, QWidget* parent, Scene* out, QString* why);
// The sky: from the AI, or by colour and place without it. Null + *why when there is none.
QImage skyMask(const QImage& picture, QWidget* parent, QString* why, bool* usedAi = nullptr);

// Select by Typing. What a person typed, as short names of things: "all the red cars and a dog" = "red cars", "dog".
QStringList phrases(const QString& typed);
struct Match {
    QString phrase;      // the one it was found for
    double score = 0;    // 0..1, how sure the AI is
    QRectF box;          // shares of the picture, 0..1
    QImage small;        // Grayscale8, the whole picture made small (and square)
};
// Everything in the picture that fits one of the phrases, also what the AI isn't sure about.
bool findByWords(const QImage& picture, const QStringList& phrases, QWidget* parent, QList<Match>* out, QString* why);
// These small masks as one, picture-sized and with the outline fitted to the picture.
QImage fittedMask(const QList<QImage>& small, const QImage& picture);

// New pixels for `hole` (Grayscale8, picture-sized), premultiplied and soft at the edge, to go at rect.
struct Patch {
    QImage image;
    QRect rect;
};
Patch removalPatch(const QImage& picture, const QImage& hole, QWidget* parent, QString* why, bool* usedAi = nullptr);
// Several things taken away one after another, as one history step on a "Remove" layer.
bool removeAreas(Document* d, const QList<QImage>& holes, const QString& step, QWidget* parent, QString* why);

// Removes what's under `hole` (document-sized Grayscale8): the fill goes into a "Remove" layer above the
// active layer (reused when the active layer already is one). Returns false + *why when it can't.
bool removeArea(Document* d, const QImage& hole, QWidget* parent, QString* why, bool* usedAi = nullptr);

// Select > Subject, Layer > Remove Background.
bool selectSubject(Document* d, QWidget* parent);
bool removeBackground(Document* d, QWidget* parent);

} // namespace AiEdit
