#include "Clones.h"

#include "Document.h"
#include "HighBit.h"
#include "Layer.h"

#include <functional>

namespace Clones {

namespace {
Layer* findId(Layer* g, quint64 id)
{
    for (const auto& c : g->children) {
        if (c->id() == id)
            return c.get();
        if (c->isGroup)
            if (Layer* f = findId(c.get(), id))
                return f;
    }
    return nullptr;
}
} // namespace

Layer* sourceOf(Document* doc, const Layer* clone)
{
    if (!doc || !clone || !clone->cloneOf)
        return nullptr;
    return findId(doc->root(), clone->cloneOf);
}

void sync(Document* doc)
{
    if (!doc)
        return;
    std::function<void(Layer*)> walk = [&](Layer* g) {
        for (const auto& c : g->children) {
            if (c->isGroup) {
                walk(c.get());
                continue;
            }
            if (!c->cloneOf)
                continue;
            Layer* src = findId(doc->root(), c->cloneOf);
            if (!src || src == c.get() || src->isGroup)
                continue;
            // The Move tool moved the clone itself: remember its new place relative to the source.
            if (c->offset != c->cloneSeen + c->cloneDelta)
                c->cloneDelta = c->offset - c->cloneSeen;
            c->image = src->image; // shared until either is painted on
            c->hi = src->hi;
            c->hiOffset = src->hiOffset + c->cloneDelta;
            c->offset = src->offset + c->cloneDelta;
            c->cloneSeen = src->offset;
        }
    };
    walk(doc->root());
}

Layer* create(Document* doc, Layer* source)
{
    if (!doc || !source || source->isGroup || source->isSpecial())
        return nullptr;
    // A clone of a clone follows the original.
    Layer* original = source->cloneOf ? sourceOf(doc, source) : nullptr;
    if (!original)
        original = source;
    auto l = Layer::createPixelLayer(source->name + " clone", original->image, original->offset);
    l->cloneOf = original->id();
    l->cloneSeen = original->offset;
    l->cloneDelta = QPoint();
    l->hi = original->hi;
    l->hiOffset = original->hiOffset;
    l->opacity = source->opacity;
    l->blend = source->blend;
    Layer* parent = source->parent;
    const int at = source->indexInParent() + 1;
    Layer* raw = l.get();
    parent->addChild(l, at);
    doc->setActiveLayer(raw);
    doc->commit("Clone Layer");
    return raw;
}

void unlink(Document* doc, Layer* clone)
{
    if (!clone || !clone->cloneOf)
        return;
    clone->cloneOf = 0;
    clone->image = clone->image.copy();
    doc->commit("Unlink Clone");
}

} // namespace Clones
