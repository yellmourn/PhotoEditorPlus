#include "Comic.h"

#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"
#include "VectorPath.h"

#include <algorithm>
#include <cmath>

namespace Comic {
namespace {

double cross(const QPointF& a, const QPointF& b) { return a.x() * b.y() - a.y() * b.x(); }
double length(const QPointF& a) { return std::hypot(a.x(), a.y()); }

double area(const QPolygonF& p)
{
    double s = 0;
    for (int i = 0; i < p.size(); ++i)
        s += cross(p[i], p[(i + 1) % p.size()]);
    return s / 2;
}

QPolygonF clockwise(QPolygonF p)
{
    if (p.size() > 1 && p.first() == p.last())
        p.removeLast();
    if (area(p) < 0)
        std::reverse(p.begin(), p.end());
    return p;
}

// What lies on the left side of a line (d = direction, everything with cross(d, p - a) >= off).
QPolygonF side(const QPolygonF& p, const QPointF& a, const QPointF& d, double off)
{
    QPolygonF out;
    for (int i = 0; i < p.size(); ++i) {
        const QPointF u = p[i], v = p[(i + 1) % p.size()];
        const double du = cross(d, u - a) - off, dv = cross(d, v - a) - off;
        if (du >= 0)
            out << u;
        if ((du >= 0) != (dv >= 0))
            out << u + (v - u) * (du / (du - dv));
    }
    return out;
}

Layer* child(const Layer* panel, const char* name)
{
    for (const LayerPtr& c : panel->children)
        if (c->name == QLatin1String(name))
            return c.get();
    return nullptr;
}

// The border is a shape layer on top: quick to draw while painting underneath, and editable like any shape.
void setBorder(Layer* panel, double width)
{
    Layer* b = child(panel, "Border");
    if (b && !b->shape)
        return;
    if (width <= 0) {
        if (b)
            panel->takeChild(b);
        return;
    }
    if (!b) {
        auto l = Layer::createPixelLayer("Border", QImage());
        ShapeData d;
        d.fillEnabled = false;
        d.stroke.enabled = true;
        d.stroke.align = 0;
        l->shape = std::make_shared<ShapeData>(d);
        panel->addChild(l);
        b = l.get();
    }
    ShapeData d = *b->shape;
    d.stroke.enabled = true;
    d.stroke.width = width;
    b->shape = std::make_shared<ShapeData>(d);
}

LayerPtr makePanel(const QPolygonF& shape, const Look& look, const QSize& canvas, int number)
{
    LayerPtr g = Layer::createGroup(QString("Panel %1").arg(number));
    auto paper = Layer::createPixelLayer("Paper", QImage());
    FillData f;
    f.color = Qt::white;
    paper->fill = std::make_shared<FillData>(f);
    g->addChild(paper);
    QImage blank(canvas, QImage::Format_ARGB32_Premultiplied);
    blank.fill(Qt::transparent);
    g->addChild(Layer::createPixelLayer("Drawing", blank));
    setBorder(g.get(), look.border);
    g->expanded = false;
    setShape(g.get(), shape);
    return g;
}

int nextNumber(const Document* d)
{
    int n = 0;
    for (Layer* l : panels(d))
        if (l->name.startsWith("Panel "))
            n = std::max(n, l->name.mid(6).toInt());
    return n + 1;
}

} // namespace

QStringList layouts()
{
    return {"One Panel", "2 Rows", "3 Rows", "2 x 2", "2 x 3 (Six Panels)", "3 x 3 (Nine Panels)", "Wide Top, Two Below",
            "Two Above, Wide Bottom", "Tall Left, Two Right", "Newspaper Strip (3)", "Newspaper Strip (4)", "Slanted Action Page",
            "Four Rows (Yonkoma)"};
}

std::vector<QPolygonF> layout(int index, const QSize& page, const Look& k)
{
    // Rows of a height and the widths in them.
    struct Row { double h; std::vector<double> w; };
    static const std::vector<std::vector<Row>> all = {
        {{1, {1}}},
        {{1, {1}}, {1, {1}}},
        {{1, {1}}, {1, {1}}, {1, {1}}},
        {{1, {1, 1}}, {1, {1, 1}}},
        {{1, {1, 1}}, {1, {1, 1}}, {1, {1, 1}}},
        {{1, {1, 1, 1}}, {1, {1, 1, 1}}, {1, {1, 1, 1}}},
        {{1.2, {1}}, {1, {1, 1}}},
        {{1, {1, 1}}, {1.2, {1}}},
        {},
        {{1, {1, 1, 1}}},
        {{1, {1, 1, 1, 1}}},
        {},
        {{1, {1}}, {1, {1}}, {1, {1}}, {1, {1}}},
    };
    const QRectF r = QRectF(QPointF(0, 0), QSizeF(page)).adjusted(k.margin, k.margin, -k.margin, -k.margin);
    std::vector<QPolygonF> out;
    if (r.width() < 10 || r.height() < 10)
        return out;
    auto box = [](const QRectF& b) { return QPolygonF({b.topLeft(), b.topRight(), b.bottomRight(), b.bottomLeft()}); };
    index = std::clamp(index, 0, int(all.size()) - 1);
    if (index == 8 || index == 11) {
        std::vector<QPolygonF> now{box(r)};
        auto cutAll = [&](size_t which, QPointF a, QPointF b) {
            QPolygonF one, two;
            const QPointF pa(r.left() + a.x() * r.width(), r.top() + a.y() * r.height()), pb(r.left() + b.x() * r.width(), r.top() + b.y() * r.height());
            if (split(now[which], pa, pb, k.gutter, &one, &two)) {
                now[which] = two;
                now.insert(now.begin() + long(which) + 1, one);
            }
        };
        if (index == 8) {
            cutAll(0, {0.5, 0}, {0.5, 1});
            // The right half is one of the two; cut that one.
            const size_t right = now[0].boundingRect().center().x() > now[1].boundingRect().center().x() ? 0 : 1;
            cutAll(right, {0, 0.5}, {1, 0.5});
        } else {
            cutAll(0, {0, 0.38}, {1, 0.28});
            const size_t low = now[0].boundingRect().center().y() > now[1].boundingRect().center().y() ? 0 : 1;
            cutAll(low, {0, 0.62}, {1, 0.74});
            size_t mid = 0;
            double best = 1e9;
            for (size_t i = 0; i < now.size(); ++i) {
                const double d = std::fabs(now[i].boundingRect().center().y() - r.center().y());
                if (d < best)
                    best = d, mid = i;
            }
            cutAll(mid, {0.58, 0}, {0.46, 1});
        }
        std::sort(now.begin(), now.end(), [&](const QPolygonF& a, const QPolygonF& b) {
            const QPointF ca = a.boundingRect().center(), cb = b.boundingRect().center();
            return std::fabs(ca.y() - cb.y()) > r.height() * 0.12 ? ca.y() < cb.y() : ca.x() < cb.x();
        });
        return now;
    }
    const auto& rows = all[size_t(index)];
    double total = 0;
    for (const Row& w : rows)
        total += w.h;
    double y = r.top();
    const double high = r.height() - k.gutter * double(rows.size() - 1);
    for (const Row& w : rows) {
        const double h = high * w.h / total;
        double sum = 0, x = r.left();
        for (double v : w.w)
            sum += v;
        const double wide = r.width() - k.gutter * double(w.w.size() - 1);
        for (double v : w.w) {
            out.push_back(box(QRectF(x, y, wide * v / sum, h)));
            x += wide * v / sum + k.gutter;
        }
        y += h + k.gutter;
    }
    return out;
}

Layer* addPage(Document* d, int index, const Look& look)
{
    const auto shapes = layout(index, d->size(), look);
    if (shapes.empty())
        return nullptr;
    LayerPtr page = Layer::createGroup("Comic Page");
    int n = nextNumber(d);
    // The first panel is at the top of the list, as it is read.
    std::vector<LayerPtr> made;
    for (const QPolygonF& s : shapes)
        made.push_back(makePanel(s, look, d->size(), n++));
    for (auto it = made.rbegin(); it != made.rend(); ++it)
        page->addChild(*it);
    Layer* first = made.front().get();
    d->root()->addChild(page, int(d->root()->children.size()));
    d->setActiveLayer(drawing(first));
    d->commit("Comic Page");
    return page.get();
}

Layer* addPanel(Document* d, const QPolygonF& s, const Look& look)
{
    LayerPtr p = makePanel(clockwise(s), look, d->size(), nextNumber(d));
    const auto have = panels(d);
    Layer* parent = have.empty() ? d->root() : have.front()->parent;
    if (parent != d->root() && d->refusesEdit(parent))
        return nullptr;
    parent->addChild(p, int(parent->children.size()));
    d->setActiveLayer(drawing(p.get()));
    d->commit("New Panel");
    return p.get();
}

QPolygonF shape(const Layer* l)
{
    QPolygonF out;
    if (!l || !l->isGroup || l->isArtboard() || !l->vmask || l->vmask->invert || !l->vmask->enabled || l->vmask->path.subs.size() != 1)
        return out;
    const SubPath& s = l->vmask->path.subs[0];
    if (!s.closed || s.op != 0 || s.pts.size() < 3)
        return out;
    for (const PathPoint& p : s.pts) {
        if (length(p.in - p.p) > 0.01 || length(p.out - p.p) > 0.01)
            return {}; // curved by hand: left alone
        out << p.p;
    }
    return clockwise(out);
}

void setShape(Layer* l, const QPolygonF& poly)
{
    VectorPath path;
    SubPath s;
    s.closed = true;
    for (const QPointF& p : clockwise(poly))
        s.pts.push_back({p, p, p, false});
    path.subs.push_back(s);
    l->vmask = l->vmask ? VectorMask::withPath(*l->vmask, path) : VectorMask::make(path, false);
    if (Layer* b = child(l, "Border"); b && b->shape) {
        ShapeData d = *b->shape;
        d.path = path;
        d.rasterOffset = QPoint();
        const QRectF r = path.bounds();
        Shapes::render(b, d, QSize(std::max(1, int(r.right()) + 8), std::max(1, int(r.bottom()) + 8)));
    }
}

std::vector<Layer*> panels(const Document* d)
{
    std::vector<Layer*> out;
    ImageOps::forEachLayer(d->root(), [&](Layer* l) {
        if (!shape(l).isEmpty()) {
            for (const Layer* p = l; p; p = p->parent)
                if (!p->visible)
                    return;
            out.push_back(l);
        }
    });
    return out;
}

Layer* drawing(Layer* panel)
{
    for (auto it = panel->children.rbegin(); it != panel->children.rend(); ++it) {
        Layer* l = it->get();
        if (!l->isGroup && !l->fill && !l->adjustment && !l->text && !l->smart && !l->shape)
            return l;
    }
    return panel;
}

bool setBorder(Document* d, double width)
{
    bool any = false;
    for (Layer* p : panels(d)) {
        if (d->refusesEdit(p))
            continue;
        setBorder(p, width);
        setShape(p, shape(p)); // draws it
        any = true;
    }
    return any;
}

bool split(const QPolygonF& in, const QPointF& a, const QPointF& b, double gutter, QPolygonF* one, QPolygonF* two)
{
    const QPolygonF p = clockwise(in);
    const double len = length(b - a);
    if (len < 1e-6 || p.size() < 3)
        return false;
    const QPointF d = (b - a) / len;
    *one = side(p, a, d, gutter / 2);
    *two = clockwise(side(p, a, -d, gutter / 2));
    // Slivers aren't panels.
    const double least = std::max(64.0, std::fabs(area(p)) * 0.01);
    return one->size() >= 3 && two->size() >= 3 && std::fabs(area(*one)) > least && std::fabs(area(*two)) > least;
}

int cut(Document* d, const std::vector<Layer*>& which, const QPointF& a, const QPointF& b, double gutter)
{
    int done = 0;
    for (Layer* p : which) {
        QPolygonF one, two;
        if (!split(shape(p), a, b, gutter, &one, &two) || d->refusesEdit(p))
            continue;
        // The part further up (or left) keeps the name.
        const QPointF c1 = one.boundingRect().center(), c2 = two.boundingRect().center();
        if (std::fabs(c1.y() - c2.y()) > std::fabs(c1.x() - c2.x()) ? c1.y() > c2.y() : c1.x() > c2.x())
            std::swap(one, two);
        LayerPtr copy = p->clone();
        copy->name = QString("Panel %1").arg(nextNumber(d));
        setShape(p, one);
        setShape(copy.get(), two);
        p->parent->addChild(copy, p->indexInParent());
        ++done;
    }
    return done;
}

void join(Layer* panel, Layer* other)
{
    // The outline around both.
    std::vector<QPointF> pts;
    for (const QPolygonF& s : {shape(panel), shape(other)})
        pts.insert(pts.end(), s.begin(), s.end());
    std::sort(pts.begin(), pts.end(), [](const QPointF& a, const QPointF& b) { return a.x() != b.x() ? a.x() < b.x() : a.y() < b.y(); });
    std::vector<QPointF> hull(pts.size() * 2);
    size_t k = 0;
    for (size_t i = 0; i < pts.size(); ++i) {
        while (k >= 2 && cross(hull[k - 1] - hull[k - 2], pts[i] - hull[k - 1]) <= 1e-6 * length(pts[i] - hull[k - 1]))
            --k;
        hull[k++] = pts[i];
    }
    const size_t low = k + 1;
    for (size_t i = pts.size() - 1; i-- > 0;) {
        while (k >= low && cross(hull[k - 1] - hull[k - 2], pts[i] - hull[k - 1]) <= 1e-6 * length(pts[i] - hull[k - 1]))
            --k;
        hull[k++] = pts[i];
    }
    QPolygonF all;
    for (size_t i = 0; i + 1 < k; ++i)
        all << hull[i];
    const auto kids = other->children;
    for (const LayerPtr& c : kids) {
        if ((c->fill && c->name == "Paper") || (c->shape && c->name == "Border"))
            continue;
        // What each half drew stays inside that half's old outline only as far as the new panel goes.
        const LayerPtr l = other->takeChild(c.get());
        const Layer* border = child(panel, "Border");
        panel->addChild(l, border ? border->indexInParent() : int(panel->children.size()));
    }
    setShape(panel, all);
    other->parent->takeChild(other);
}

std::vector<Edge> facing(const std::vector<Layer*>& all, const Edge& e, double gutter)
{
    // On from every edge found: a tall panel beside two small ones takes both of them along.
    std::vector<Edge> out{e};
    for (size_t n = 0; n < out.size(); ++n) {
        const Edge from = out[n];
        const QPolygonF p = shape(from.panel);
        if (from.index >= p.size())
            continue;
        const QPointF a = p[from.index], b = p[(from.index + 1) % p.size()];
        const double len = length(b - a);
        if (len < 1)
            continue;
        const QPointF d = (b - a) / len;
        for (Layer* o : all) {
            if (std::any_of(out.begin(), out.end(), [&](const Edge& have) { return have.panel == o; }))
                continue;
            const QPolygonF q = shape(o);
            for (int i = 0; i < q.size(); ++i) {
                const QPointF u = q[i], v = q[(i + 1) % q.size()];
                const double l2 = length(v - u);
                if (l2 < 1 || QPointF::dotProduct((v - u) / l2, d) > -0.995)
                    continue;
                const double away = -cross(d, (u + v) / 2 - a); // outside of a clockwise shape is the left side
                const double s = QPointF::dotProduct(u - a, d), t = QPointF::dotProduct(v - a, d);
                const double over = std::min(len, std::max(s, t)) - std::max(0.0, std::min(s, t));
                if (away > -1 && away < gutter * 1.6 + 4 && over > 4) {
                    out.push_back({o, i});
                    break;
                }
            }
        }
    }
    return out;
}

QPolygonF withEdgeMoved(const QPolygonF& p, int edge, double by)
{
    const int n = int(p.size());
    QPolygonF out = p;
    const QPointF a = p[edge], b = p[(edge + 1) % n], before = p[(edge + n - 1) % n], after = p[(edge + 2) % n];
    const double len = length(b - a);
    if (len < 1e-6)
        return out;
    const QPointF d = (b - a) / len, normal(d.y(), -d.x()); // outwards
    const QPointF base = a + normal * by;
    auto slide = [&](const QPointF& corner, const QPointF& other) {
        const QPointF e = corner - other;
        const double c = cross(d, e);
        if (std::fabs(c) < 0.05 * length(e))
            return corner + normal * by;
        return other + e * (cross(d, base - other) / c);
    };
    out[edge] = slide(a, before);
    out[(edge + 1) % n] = slide(b, after);
    // Not further than the panel is big.
    return area(out) > 64 && area(out) < 1e12 && QPointF::dotProduct(out[(edge + 1) % n] - out[edge], d) > 1 ? out : p;
}

} // namespace Comic
