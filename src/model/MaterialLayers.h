#pragma once

#include "SurfaceMaterial.h"

#include "../Layer.h"

#include <QHash>
#include <QMap>

#include <functional>
#include <memory>

class Document;
struct PageSet;

// Materials as layers. A material that lies on the model has one layer on each page it says something about: its color on the color
// page, its roughness on that page and so on. All of them share a mask, which says where on the model it is. A material of several
// coats is a group of layers, whose own masks are the wear. The layers know each other by a name in their recipe:
//   {"kind": "material3d", "uid", "material": {...}}, and for the coats in a group {"kind": "material3dCoat", "coat": n}.
// Whatever is done to one of them (mask, order, visibility, deleting) is done to the others by follow(), which the document
// calls with every change.
namespace MaterialLayers {

bool is(const Layer* l); // the layer or group that stands for a material
Layer* rootOf(Layer* l); // the material this layer belongs to; null = none
QString uid(const Layer* root);
QJsonObject material(const Layer* root);
Layer* find(Layer* tree, const QString& uid);
// The material the active layer belongs to.
Layer* active(const Document* d);

// Working out the coats takes a moment, so it goes in three steps: plan (main thread), run (any thread), finish (main thread).
struct Area {
    int material = 0; // of the model
    QImage cover; // Grayscale8, as big as its color texture; null = all of it
};
struct Work {
    enum What { Put, Change } what = Put;
    ModelPtr model;
    QJsonObject material, before;
    QString step;
    struct Piece {
        int material = 0;
        QImage cover;
        QString uid; // the instance that is changed or gets more area; empty = a new one
        QString fresh; // the name a new one will have
        QVector<QSize> sizes; // of the pages
        QVector<QVector<SurfaceMaterial::Result>> results; // for each size: each coat
        QVector<QVector<QImage>> oldMasks; // Change: the wear before, to find what was painted by hand
    };
    QVector<Piece> pieces;
    bool forPainting = false; // starts with nothing covered; the active layer becomes the mask to paint on
};
using WorkPtr = std::shared_ptr<Work>;

WorkPtr planPut(const Document* d, const QJsonObject& material, const QVector<Area>& areas, const QString& step);
// For a brush: the topmost layer of this material, or a new one that covers nothing yet.
WorkPtr planPaint(const Document* d, const QJsonObject& material, int modelMaterial);
WorkPtr planChange(const Document* d, const Layer* root, const QJsonObject& material, const QString& step);
bool quick(const Work& w); // nothing has to be worked out
bool run(Work& w, const std::function<bool(int)>& progress = {}); // false = stopped
// Makes it one history step. False = the layer it was meant for is gone.
bool finish(Document* d, const Work& w);
// All three at once.
bool put(Document* d, const QJsonObject& material, const QVector<Area>& areas, const QString& step);

// Works a material layer out anew for another shape (model, layout or size): what is in it is replaced, its mask stays. Any thread.
bool rebuild(Layer* root, const ModelPtr& model, int modelMaterial, int map, const QSize& size, const QJsonObject& material);

// Takes every layer of this material (the same in everything) off all pages.
bool removeAll(Document* d, const QJsonObject& material, const QString& step);
// The materials of the model that have a layer of it.
QVector<int> where(const Document* d, const QJsonObject& material);

// For Document: the pages with their layers brought in line with the live page; null when nothing is different.
std::shared_ptr<const PageSet> follow(const Document* d, const Layer* before, const QString& step);

// Puts this mask on all pages of a material of the model (for pages that are not open).
void spread(PageSet& set, const Document* d, int modelMaterial, const QString& uid, const LayerMask& mask, const QSize& size);

// For brushes with a color while a material layer is chosen: a layer above it to paint on (made when there is none).
Layer* paintLayer(Document* d);

} // namespace MaterialLayers
