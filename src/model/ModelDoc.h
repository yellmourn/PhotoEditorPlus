#pragma once

#include "Model3d.h"

#include <QImage>
#include <QJsonObject>

#include <functional>

class Document;
struct DocPage;
struct PageSet;

// A document that is the paint of a 3D model. Each picture of each material ("Body: Color", "Body: Roughness") is a page
// of the document, with layers of its own; a page knows what it is for from its meta()["model"] = {material, map}.
namespace ModelDoc {

struct Options {
    int size = 2048; // pixels on a side, for pictures that start empty
    bool ownSize = true; // materials that come with a picture keep the size of that
    bool paintLayer = true; // an empty layer above the picture that was there
};
// The page a picture of a material starts with.
std::shared_ptr<DocPage> startPage(const Model3d& model, int material, int map, quint64 id, int size, bool ownSize, bool paintLayer);
QJsonObject note(int material, int map); // what a page's meta()["model"] says
// A document made of these pages; the first one is shown.
Document* fromPages(const ModelPtr& model, const std::shared_ptr<PageSet>& set);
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
// For changes to several pictures at once: the pages as they are now, ready to be changed, and one more for this picture when it
// isn't there yet (in its place among the others). Document::setPages() then makes it one step.
std::shared_ptr<PageSet> editable(const Document* d);
Place placeOf(const Document* d, const DocPage& page);
quint64 ensure(const Document* d, PageSet& set, int material, int map, bool paintLayer = true);
// The picture that goes with a material as it is now; null when nothing was painted or came with the model.
QImage texture(const Document* d, int material, int map);
// Something that changes when that picture does (without working it out).
qint64 textureKey(const Document* d, int material, int map);

} // namespace ModelDoc
