#include "LayerGeometry.h"

#include "Document.h"
#include "Layer.h"
#include "LayerTransform.h"
#include "SmartGuides.h"
#include "SmartObject.h"
#include "TextEngine.h"
#include "VectorPath.h"
#include "tools/TextTool.h"

#include <cmath>

namespace LayerGeometry {
namespace {

// Direction of the layer's own x axis. Flipped content is read the way that gives the smaller angle.
double angleOf(double dx, double dy, bool mirrored)
{
    double a = std::atan2(dy, dx) * 180.0 / 3.14159265358979323846;
    if (mirrored && std::abs(a) > 90)
        a += a > 0 ? -180 : 180;
    return std::abs(a) < 0.005 ? 0 : a;
}

QRectF contentOf(const Layer* l)
{
    if (l->isArtboard())
        return QRectF(l->artboard);
    if (l->isGroup) {
        QRectF r;
        for (const auto& c : l->children)
            r |= contentOf(c.get());
        return r;
    }
    if (l->isSpecial())
        return QRectF(LayerTransform::contentRect(l)); // the painted part of the mask
    if (l->shape) {
        const ShapeData sd = Shapes::current(*l);
        return sd.kind ? sd.box : sd.path.bounds();
    }
    return QRectF(SmartGuides::contentRect(l)); // remembers the answer until the pixels change
}

// The letters of a turned type layer, measured as if it stood straight.
QRectF straightText(const Document* doc, const Layer* l, const QTransform& turn)
{
    TextData d = TextTool::currentData(l);
    d.transform = d.transform * turn.inverted();
    const TextRaster r = TextEngine::rasterize(d, doc->dpi());
    if (r.image.isNull())
        return {};
    return QRectF(LayerTransform::contentRect(Layer::createPixelLayer("t", r.image, r.offset).get()));
}

bool liveBox(const Layer* l, const Info& from)
{
    if (!l->shape || from.angle != 0)
        return false;
    const int kind = l->shape->kind;
    return kind >= 1 && kind <= 4;
}

void resizeLiveShape(Document* doc, Layer* l, const QTransform& t)
{
    LayerTransform::applyMasks(l, t, false, doc->size());
    ShapeData d = Shapes::current(*l);
    d.box = t.mapRect(d.box);
    d.path = d.kind == 1   ? Shapes::rectangle(d.box, d.radius)
             : d.kind == 2 ? Shapes::ellipse(d.box)
             : d.kind == 3 ? Shapes::triangle(d.box)
                           : Shapes::polygon(d.box, d.sides, d.starRatio);
    Shapes::render(l, d, doc->size());
}
} // namespace

Info measure(const Document* doc, const std::vector<Layer*>& tops)
{
    Info g;
    if (tops.size() == 1) {
        const Layer* l = tops.front();
        if (l->text && l->text->transform.isAffine()) {
            const QTransform& t = l->text->transform;
            g.angle = angleOf(t.m11(), t.m12(), t.determinant() < 0);
            if (g.angle != 0)
                g.box = straightText(doc, l, g.turn());
        } else if (l->smart && !l->smart->source.isNull()) {
            const QPolygonF q = l->smart->currentQuad(*l);
            if (q.size() >= 4) {
                const QPointF u = q[1] - q[0], v = q[3] - q[0];
                g.angle = angleOf(u.x(), u.y(), u.x() * v.y() - u.y() * v.x() < 0);
                g.box = g.turn().inverted().map(q).boundingRect();
            }
        }
    }
    if (g.box.isEmpty()) {
        g.angle = 0;
        for (const Layer* l : tops)
            g.box |= contentOf(l);
    }
    g.valid = !g.box.isEmpty();
    return g;
}

void apply(Document* doc, const std::vector<Layer*>& tops, const Info& from, const Change& c, bool quick)
{
    if (!from.valid || tops.empty())
        return;
    const QRectF bounds = from.bounds();
    const double sx = c.w ? std::max(1.0, *c.w) / from.box.width() : 1.0;
    const double sy = c.h ? std::max(1.0, *c.h) / from.box.height() : 1.0;
    Layer* one = tops.size() == 1 ? tops.front() : nullptr;
    if (one && one->isArtboard() && (c.w || c.h)) {
        // An artboard's size is its frame; what lies on it stays as it is.
        one->artboard.setSize(QSize(std::max(1, qRound(from.box.width() * sx)), std::max(1, qRound(from.box.height() * sy))));
        return;
    }
    QTransform t;
    if (c.w || c.h) {
        const QPointF tl = from.box.topLeft();
        const QTransform scale = QTransform::fromTranslate(-tl.x(), -tl.y()) * QTransform::fromScale(sx, sy)
                                 * QTransform::fromTranslate(tl.x(), tl.y());
        t = from.angle != 0 ? from.turn().inverted() * scale * from.turn() : scale;
        // The corner of the visible area stays where it was.
        const QPointF now = from.turn().mapRect(scale.mapRect(from.box)).topLeft();
        t *= QTransform::fromTranslate(bounds.left() - now.x(), bounds.top() - now.y());
    }
    if (c.angle) {
        const QPointF mid = t.map(from.turn().map(from.box.center()));
        t *= QTransform::fromTranslate(-mid.x(), -mid.y()) * QTransform().rotate(*c.angle - from.angle)
             * QTransform::fromTranslate(mid.x(), mid.y());
    }
    if (c.x || c.y)
        t *= QTransform::fromTranslate(c.x ? *c.x - bounds.left() : 0, c.y ? *c.y - bounds.top() : 0);

    if (one && !c.angle && t.type() == QTransform::TxScale && liveBox(one, from)) {
        resizeLiveShape(doc, one, t);
        return;
    }
    LayerTransform::applyAll(doc, LayerTransform::collect(tops), t, quick);

    // Letters are redrawn at their new size and can come out a pixel off: nudge the size to the one asked for.
    for (int round = 0; round < 2 && !quick && one && one->text && (c.w || c.h); ++round) {
        const Info now = measure(doc, tops);
        if (!now.valid)
            break;
        const double w = from.box.width() * sx, h = from.box.height() * sy;
        const double fx = w / now.box.width(), fy = h / now.box.height();
        if (std::abs(now.box.width() - w) < 0.5 && std::abs(now.box.height() - h) < 0.5)
            break;
        const QPointF at = now.box.topLeft();
        const QTransform fix = QTransform::fromTranslate(-at.x(), -at.y()) * QTransform::fromScale(fx, fy)
                               * QTransform::fromTranslate(at.x(), at.y());
        LayerTransform::apply(doc, one, now.angle != 0 ? now.turn().inverted() * fix * now.turn() : fix, false);
    }
}

} // namespace LayerGeometry
