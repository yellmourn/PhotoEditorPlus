#include "LayerAlign.h"

#include "Document.h"
#include "Layer.h"
#include "VectorPath.h"
#include "SmartGuides.h"

#include <algorithm>
#include <functional>

namespace LayerAlign {
namespace {

void shiftLayer(Layer* l, const QPoint& d)
{
    l->offset += d;
    l->mask.offset += d;
    if (l->vmask) {
        VectorPath vp = l->vmask->path;
        vp.translate(QPointF(d));
        l->vmask = VectorMask::make(vp, l->vmask->invert, l->vmask->enabled);
    }
    for (auto& c : l->children)
        shiftLayer(c.get(), d);
}

QRect contentOf(const Layer* l)
{
    if (!l->isGroup)
        return SmartGuides::contentRect(l);
    QRect r;
    for (const auto& c : l->children)
        if (c->visible)
            r |= contentOf(c.get());
    return r;
}

std::vector<Layer*> movable(Document* doc)
{
    std::vector<Layer*> in = doc->selectedLayers(), out;
    for (Layer* l : in) {
        bool inside = false;
        for (Layer* o : in)
            if (o != l && o->isAncestorOf(l))
                inside = true;
        if (!inside && !l->isBackground && !l->isSpecial() && !contentOf(l).isEmpty())
            out.push_back(l);
    }
    return out;
}
} // namespace

bool align(Document* doc, Edge edge)
{
    std::vector<Layer*> layers = movable(doc);
    if (layers.empty())
        return false;
    QRect target;
    if (doc->hasSelection())
        target = doc->selectionBounds();
    else if (layers.size() == 1)
        target = QRect(QPoint(0, 0), doc->size());
    else
        for (Layer* l : layers)
            target |= contentOf(l);
    bool moved = false;
    for (Layer* l : layers) {
        const QRect r = contentOf(l);
        QPoint d;
        switch (edge) {
        case Edge::Left: d.setX(target.left() - r.left()); break;
        case Edge::Right: d.setX(target.right() - r.right()); break;
        case Edge::HCenter: d.setX(qRound((target.left() + target.right() - r.left() - r.right()) / 2.0)); break;
        case Edge::Top: d.setY(target.top() - r.top()); break;
        case Edge::Bottom: d.setY(target.bottom() - r.bottom()); break;
        case Edge::VCenter: d.setY(qRound((target.top() + target.bottom() - r.top() - r.bottom()) / 2.0)); break;
        }
        if (!d.isNull()) {
            shiftLayer(l, d);
            moved = true;
        }
    }
    if (moved)
        doc->commit("Align");
    return moved;
}

bool distribute(Document* doc, Spread how)
{
    std::vector<Layer*> layers = movable(doc);
    if (layers.size() < 3)
        return false;
    const bool horizontal = how == Spread::Lefts || how == Spread::HCenters || how == Spread::Rights || how == Spread::HSpacing;
    auto key = [&](const QRect& r) -> double {
        switch (how) {
        case Spread::Lefts: return r.left();
        case Spread::Rights: return r.right();
        case Spread::HCenters: case Spread::HSpacing: return (r.left() + r.right()) / 2.0;
        case Spread::Tops: return r.top();
        case Spread::Bottoms: return r.bottom();
        case Spread::VCenters: case Spread::VSpacing: return (r.top() + r.bottom()) / 2.0;
        }
        return 0;
    };
    std::sort(layers.begin(), layers.end(), [&](Layer* a, Layer* b) { return key(contentOf(a)) < key(contentOf(b)); });
    const int n = int(layers.size());
    bool moved = false;
    if (how == Spread::HSpacing || how == Spread::VSpacing) {
        // Equal gaps between neighbours, keeping the first and last in place.
        double total = 0;
        for (Layer* l : layers) {
            const QRect r = contentOf(l);
            total += horizontal ? r.width() : r.height();
        }
        const QRect first = contentOf(layers.front()), last = contentOf(layers.back());
        const double span = horizontal ? last.right() + 1 - first.left() : last.bottom() + 1 - first.top();
        const double gap = (span - total) / (n - 1);
        double pos = horizontal ? first.left() : first.top();
        for (Layer* l : layers) {
            const QRect r = contentOf(l);
            const int want = qRound(pos);
            const int d = want - (horizontal ? r.left() : r.top());
            if (d) {
                shiftLayer(l, horizontal ? QPoint(d, 0) : QPoint(0, d));
                moved = true;
            }
            pos += (horizontal ? r.width() : r.height()) + gap;
        }
    } else {
        const double a = key(contentOf(layers.front())), b = key(contentOf(layers.back()));
        for (int i = 1; i < n - 1; ++i) {
            const double want = a + (b - a) * i / (n - 1);
            const int d = qRound(want - key(contentOf(layers[size_t(i)])));
            if (d) {
                shiftLayer(layers[size_t(i)], horizontal ? QPoint(d, 0) : QPoint(0, d));
                moved = true;
            }
        }
    }
    if (moved)
        doc->commit("Distribute");
    return moved;
}

} // namespace LayerAlign
