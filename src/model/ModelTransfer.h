#pragma once

#include "Model3d.h"

#include <functional>

class Document;
struct PageSet;

// Another version of a model, or another texture layout, gets the paint of the old one: every layer and mask is carried over
// through the closest place of the surface, and materials are worked out anew for the new shape.
namespace ModelTransfer {

struct Job {
    ModelPtr old, from, to; // `from` = the old one moved so that it lies on the new one (ModelBake::align)
    QMatrix4x4 fit; // ... by this
    std::shared_ptr<PageSet> pages; // as they were (ModelDoc::editable)
    QVector<QPair<int, int>> places; // what each of them is for: material, map (-1 = something else)
    double dpi = 72;
    int size = 2048; // for materials that are new
    std::shared_ptr<PageSet> made;
    // What happened, for the person
    QStringList left; // materials of the old model that found no place on the new one
    int kept = 0, carried = 0, fresh = 0; // materials whose layout stayed, whose paint was carried over, and new ones
};
Job plan(const Document* d, const ModelPtr& to); // main thread, quick
bool run(Job& job, const std::function<bool(int)>& progress = {}); // any thread; false = stopped
Document* finish(const Job& job); // main thread: a new document

} // namespace ModelTransfer
