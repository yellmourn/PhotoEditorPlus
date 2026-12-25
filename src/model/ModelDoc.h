#pragma once

#include "Model3d.h"

#include <QImage>

#include <functional>

class Document;

// A document that is the paint of a 3D model. Each picture of each material ("Body: Color", "Body: Roughness") is a page
// of the document, with layers of its own; a page knows what it is for from its meta()["model"] = {material, map}.
namespace ModelDoc {

struct Options {
    int size = 2048; // pixels on a side, for pictures that start empty
    bool ownSize = true; // materials that come with a picture keep the size of that
    bool paintLayer = true; // an empty layer above the picture that was there
};
// `keep` = the pictures of the model are looked at once (they may be big): false stops.
Document* create(const std::shared_ptr<Model3d>& model, const Options& options, const std::function<bool(int)>& progress = {});

// Reads a picture a material came with; null when it is missing.
QImage picture(const Model3d::Picture& p);

struct Place {
    int material = -1, map = -1;
    bool valid() const { return material >= 0 && map >= 0; }
};
Place placeOf(const Document* d, quint64 page);
Place current(const Document* d); // what is being painted
quint64 pageOf(const Document* d, int material, int map); // 0 = there is none (yet)
QString label(const Document* d, quint64 page); // "Body: Color"

// Goes to the page for this picture, and makes it when there is none: with what the model came with, or plain.
void show(Document* d, int material, int map);
// The picture that goes with a material as it is now; null when nothing was painted or came with the model.
QImage texture(const Document* d, int material, int map);
// Something that changes when that picture does (without working it out).
qint64 textureKey(const Document* d, int material, int map);

} // namespace ModelDoc
