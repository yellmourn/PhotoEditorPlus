#include "Balloon.h"

#include "Document.h"
#include "Layer.h"
#include "TextEngine.h"
#include "VectorPath.h"
#include "tools/TextTool.h"

#include <QJsonArray>
#include <QLineF>

#include <algorithm>
#include <cmath>
#include <functional>

namespace Balloon {

namespace {

const double kPi = std::acos(-1.0);

// Between an ellipse and a box: words fit better into it than into an ellipse.
QPointF onBody(const QRectF& r, double angle, double power)
{
    const double c = std::cos(angle), s = std::sin(angle);
    const double x = std::copysign(std::pow(std::fabs(c), 2 / power), c), y = std::copysign(std::pow(std::fabs(s), 2 / power), s);
    return r.center() + QPointF(x * r.width() / 2, y * r.height() / 2);
}

QPainterPath roundBody(const QRectF& r, double power)
{
    // Four curves per quarter are plenty: smooth points with handles along the outline.
    const int n = 16;
    std::vector<QPointF> p;
    for (int i = 0; i < n; ++i)
        p.push_back(onBody(r, 2 * kPi * i / n, power));
    QPainterPath out(p[0]);
    for (int i = 0; i < n; ++i) {
        const QPointF a = p[size_t(i)], b = p[size_t((i + 1) % n)];
        const QPointF ta = b - p[size_t((i + n - 1) % n)], tb = p[size_t((i + 2) % n)] - a;
        out.cubicTo(a + ta / 6, b - tb / 6, b);
    }
    out.closeSubpath();
    return out;
}

// Always the same "random" numbers for the same spike.
double wobble(int i)
{
    const double v = std::sin(i * 127.1 + 311.7) * 43758.5453;
    return v - std::floor(v);
}

struct TailShape {
    QPointF from, tip, control; // from = in the body
    double half = 0;            // half its width at the body
    QPointF side;
};

TailShape tailShape(const Data& d, const Tail& t)
{
    TailShape s;
    const QPointF c = d.rect.center();
    s.tip = t.tip;
    QPointF dir = t.tip - c;
    double len = std::hypot(dir.x(), dir.y());
    if (len < 1) {
        dir = {0, 1};
        len = 1;
    }
    dir /= len;
    // Where it leaves the body (seen as an ellipse), a little inside.
    const double k = 1 / std::sqrt(std::pow(dir.x() / std::max(1.0, d.rect.width() / 2), 2) + std::pow(dir.y() / std::max(1.0, d.rect.height() / 2), 2));
    s.from = c + dir * k * (d.style == Shout ? 0.55 : 0.78);
    const QPointF along = s.tip - s.from;
    const double l = std::max(1.0, std::hypot(along.x(), along.y()));
    s.side = QPointF(-along.y(), along.x()) / l;
    s.half = std::clamp(std::min(d.rect.width(), d.rect.height()) * 0.13, 3.0, std::max(3.0, l * 0.5));
    s.control = (s.from + s.tip) / 2 + s.side * t.bend * l;
    return s;
}

QPointF along(const TailShape& s, double t)
{
    return s.from * (1 - t) * (1 - t) + s.control * 2 * t * (1 - t) + s.tip * t * t;
}

QPainterPath tailPath(const Data& d, const Tail& t)
{
    const TailShape s = tailShape(d, t);
    QPainterPath p;
    if (d.style == Radio) { // a flash of lightning
        const QPointF a = along(s, 0.52), b = along(s, 0.42);
        const double h = s.half;
        p.moveTo(s.from + s.side * h);
        p.lineTo(a + s.side * h * 1.1);
        p.lineTo(a + s.side * h * 0.1);
        p.lineTo(s.tip);
        p.lineTo(b - s.side * h * 1.1);
        p.lineTo(b - s.side * h * 0.1);
        p.lineTo(s.from - s.side * h);
        p.closeSubpath();
        return p;
    }
    p.moveTo(s.from + s.side * s.half);
    p.quadTo(s.control + s.side * s.half * 0.5, s.tip);
    p.quadTo(s.control - s.side * s.half * 0.5, s.from - s.side * s.half);
    p.closeSubpath();
    return p;
}

// Bubbles that get smaller towards the one who thinks.
QPainterPath bubbles(const Data& d, const Tail& t)
{
    const TailShape s = tailShape(d, t);
    const QPainterPath b = body(d);
    double start = 0;
    while (start < 0.9 && b.contains(along(s, start)))
        start += 0.02;
    QPainterPath out;
    const double r = std::clamp(std::min(d.rect.width(), d.rect.height()) * 0.09, 2.0, 400.0);
    const double way = QLineF(along(s, start), s.tip).length();
    const int n = std::clamp(int(way / (r * 1.7)), 2, 6);
    for (int i = 0; i < n; ++i) {
        const double p = n == 1 ? 1 : double(i) / (n - 1);
        const double k = r * (1 - 0.62 * p);
        QPainterPath one;
        one.addEllipse(along(s, start + (1 - start) * (0.16 + 0.84 * p)), k * 1.15, k);
        out = out.united(one);
    }
    return out;
}

// How much of the body the words can use.
QSizeF inner(int style)
{
    switch (style) {
    case Speech: case Whisper: return {0.76, 0.70};
    case Box: return {0.88, 0.80};
    case Thought: return {0.74, 0.66};
    case Shout: return {0.62, 0.56};
    case Caption: return {0.92, 0.84};
    default: return {0.76, 0.68};
    }
}

} // namespace

QStringList styleNames()
{
    return {"Speech", "Rounded Box", "Thought", "Shout", "Whisper", "Caption", "Radio"};
}

QJsonObject Data::toJson() const
{
    QJsonArray t;
    for (const Tail& x : tails)
        t << QJsonArray{x.tip.x(), x.tip.y(), x.bend};
    return {{"kind", "balloon"}, {"style", style}, {"rect", QJsonArray{rect.x(), rect.y(), rect.width(), rect.height()}}, {"tails", t},
            {"line", line}, {"fill", fill.name()}, {"ink", ink.name()}};
}

Data Data::fromJson(const QJsonObject& o)
{
    Data d;
    d.style = std::clamp(o.value("style").toInt(), 0, int(StyleCount) - 1);
    const QJsonArray r = o.value("rect").toArray();
    d.rect = QRectF(r.at(0).toDouble(), r.at(1).toDouble(), std::max(1.0, r.at(2).toDouble()), std::max(1.0, r.at(3).toDouble()));
    for (const QJsonValue& v : o.value("tails").toArray())
        d.tails.push_back({{v.toArray().at(0).toDouble(), v.toArray().at(1).toDouble()}, std::clamp(v.toArray().at(2).toDouble(), -3.0, 3.0)});
    d.line = std::clamp(o.value("line").toDouble(4), 0.0, 1000.0);
    d.fill = QColor(o.value("fill").toString("#ffffff"));
    d.ink = QColor(o.value("ink").toString("#000000"));
    return d;
}

QPainterPath body(const Data& d)
{
    const QRectF r = d.rect;
    const double w = r.width(), h = r.height(), around = kPi * (3 * (w + h) - std::sqrt((3 * w + h) * (w + 3 * h))) / 2;
    QPainterPath p;
    switch (d.style) {
    case Box: {
        const double k = std::min(w, h) * 0.24;
        p.addRoundedRect(r, k, k);
        return p;
    }
    case Caption:
        p.addRect(r);
        return p;
    case Thought: {
        const int n = std::clamp(int(std::lround(around / (std::min(w, h) * 0.42))), 7, 22);
        const double bump = around / n * 0.60;
        const QRectF in = r.adjusted(bump * 0.8, bump * 0.8, -bump * 0.8, -bump * 0.8);
        p = roundBody(in, 2.4);
        for (int i = 0; i < n; ++i) {
            const double k = bump * (0.88 + 0.24 * wobble(i));
            QPainterPath c;
            c.addEllipse(onBody(in, 2 * kPi * i / n, 2.2), k, k);
            p = p.united(c);
        }
        return p;
    }
    case Shout:
    case Radio: {
        const bool shout = d.style == Shout;
        const int n = std::clamp(int(std::lround(around / (std::min(w, h) * (shout ? 0.30 : 0.16)))), 10, 60);
        for (int i = 0; i < n; ++i) {
            const double a = 2 * kPi * i / n;
            const QPointF c = r.center(), out = onBody(r, a, 2.3), in = onBody(r, a + kPi / n, 2.3);
            const double reach = shout ? 0.86 + 0.20 * wobble(i) : 1.0, dent = shout ? 0.70 + 0.06 * wobble(i + 50) : 0.90;
            const QPointF tip = c + (out - c) * reach, low = c + (in - c) * dent;
            i == 0 ? p.moveTo(tip) : p.lineTo(tip);
            p.lineTo(low);
        }
        p.closeSubpath();
        return p;
    }
    default:
        return roundBody(r, 2.4);
    }
}

QPainterPath outline(const Data& d)
{
    QPainterPath p = body(d);
    if (d.style == Caption)
        return p;
    for (const Tail& t : d.tails)
        p = p.united(d.style == Thought ? bubbles(d, t) : tailPath(d, t));
    return p;
}

QPointF bendPoint(const Data& d, size_t tail)
{
    return along(tailShape(d, d.tails[tail]), 0.5);
}

double bendFor(const Data& d, size_t tail, const QPointF& handle)
{
    Tail straight = d.tails[tail];
    straight.bend = 0;
    const TailShape s = tailShape(d, straight);
    const double l = std::max(1.0, QLineF(s.from, s.tip).length());
    // The middle of the curve goes half as far out as its control point.
    return std::clamp(2 * QPointF::dotProduct(handle - (s.from + s.tip) / 2, s.side) / l, -1.5, 1.5);
}

QRectF textRect(const Data& d)
{
    const QSizeF k = inner(d.style);
    QRectF r(0, 0, d.rect.width() * k.width(), d.rect.height() * k.height());
    r.moveCenter(d.rect.center());
    return r;
}

Layer* shapeOf(Layer* any)
{
    auto is = [](const Layer* l) { return l->shape && l->recipe && l->recipe->value("kind").toString() == "balloon"; };
    if (!any || is(any))
        return any;
    Layer* group = any->isGroup ? any : any->parent;
    if (!group || !group->parent)
        return nullptr;
    Layer* found = nullptr;
    for (const auto& c : group->children)
        if (is(c.get())) {
            if (found)
                return nullptr; // several balloons in one group: not clear which
            found = c.get();
        }
    return found;
}

Layer* textOf(const Layer* shape)
{
    if (!shape || !shape->parent)
        return nullptr;
    for (const auto& c : shape->parent->children)
        if (c->text && c->indexInParent() > shape->indexInParent())
            return c.get();
    return nullptr;
}

std::vector<Layer*> all(const Document* doc)
{
    std::vector<Layer*> out;
    const std::function<void(Layer*)> walk = [&](Layer* g) {
        for (const auto& c : g->children) {
            if (c->isGroup)
                walk(c.get());
            else if (shapeOf(c.get()) == c.get())
                out.push_back(c.get());
        }
    };
    walk(doc->root());
    return out;
}

Data data(const Layer* shape)
{
    Data d = Data::fromJson(*shape->recipe);
    // Moved, scaled or stretched since: the outline tells how.
    const QRectF was = outline(d).boundingRect(), now = Shapes::current(*shape).path.bounds();
    if (was.width() < 1 || was.height() < 1 || now.width() < 1 || now.height() < 1)
        return d;
    const double kx = now.width() / was.width(), ky = now.height() / was.height();
    const bool scaled = std::fabs(kx - 1) > 0.01 || std::fabs(ky - 1) > 0.01;
    QTransform t;
    if (scaled) {
        t.translate(now.left(), now.top());
        t.scale(kx, ky);
        t.translate(-was.left(), -was.top());
        d.line *= std::sqrt(kx * ky);
    } else {
        t.translate(now.center().x() - was.center().x(), now.center().y() - was.center().y());
    }
    d.rect = t.mapRect(d.rect);
    for (Tail& x : d.tails)
        x.tip = t.map(x.tip);
    return d;
}

namespace {

// The words in the middle of the room there is.
void placeText(Document* doc, Layer* shape, const Data& d)
{
    Layer* l = textOf(shape);
    if (!l)
        return;
    TextData t = TextTool::currentData(l);
    const QRectF room = textRect(d);
    t.boxText = true;
    t.box = room.size();
    t.inShape = false;
    const TextLayout layout(t, doc->dpi());
    const double lines = std::max(1.0, layout.selection(0, int(t.text.size())).boundingRect().height());
    // (a box that is too low hides the last lines)
    t.box.setHeight(std::max(room.height(), std::ceil(lines * 1.05)));
    QTransform place;
    place.translate(room.left(), room.center().y() - lines / 2 + layout.boxLift());
    t.transform = place;
    TextTool::renderInto(doc, l, t);
    l->text = std::make_shared<TextData>(t);
}

double linesHeight(const Document* doc, TextData t, double width)
{
    t.boxText = true;
    t.box = QSizeF(width, 1e5);
    const TextLayout layout(t, doc->dpi());
    return std::max(1.0, layout.selection(0, int(t.text.size())).boundingRect().height());
}

} // namespace

void apply(Document* doc, Layer* shape, const Data& d)
{
    ShapeData s = shape->shape ? *shape->shape : ShapeData();
    s.kind = 0;
    s.path = VectorPath::fromPainterPath(outline(d));
    s.fillEnabled = true;
    s.fill.type = FillData::Solid;
    s.fill.color = d.fill;
    s.stroke.enabled = d.line > 0;
    s.stroke.width = d.line;
    s.stroke.color = d.ink;
    s.stroke.align = 1;
    s.stroke.join = d.style == Shout || d.style == Radio || d.style == Caption ? 0 : 1;
    s.stroke.cap = d.style == Whisper ? 1 : 0;
    s.stroke.dash = d.style == Whisper ? QVector<qreal>{2.2, 2.4} : QVector<qreal>{};
    Shapes::render(shape, s, doc->size());
    shape->recipe = std::make_shared<const QJsonObject>(d.toJson());
    placeText(doc, shape, d);
}

Layer* add(Document* doc, const Data& d, const QString& words, const CharStyle& look)
{
    LayerPtr g = Layer::createGroup("Speech Balloon");
    g->expanded = false;
    auto shape = Layer::createPixelLayer("Balloon", QImage());
    shape->shape = std::make_shared<ShapeData>();
    shape->recipe = std::make_shared<const QJsonObject>(d.toJson());
    auto type = Layer::createPixelLayer("Text", QImage());
    TextData t;
    t.boxText = true;
    t.box = textRect(d).size();
    t.typingStyle = look;
    t.normalize();
    t.insert(0, words, look);
    for (ParaStyle& p : t.paras)
        p.align = 1;
    type->text = std::make_shared<TextData>(t);
    g->addChild(shape);
    g->addChild(type);
    Layer* s = shape.get();
    doc->insertLayer(g);
    apply(doc, s, d);
    doc->setActiveLayer(s);
    return s;
}

QString text(const Layer* shape)
{
    const Layer* l = textOf(shape);
    return l ? l->text->text : QString();
}

void setText(Document* doc, Layer* shape, const QString& words, const CharStyle& look)
{
    Layer* l = textOf(shape);
    if (!l) {
        if (!shape->parent)
            return;
        auto type = Layer::createPixelLayer("Text", QImage());
        TextData t;
        t.boxText = true;
        t.typingStyle = look;
        t.normalize();
        t.paras[0].align = 1;
        type->text = std::make_shared<TextData>(t);
        shape->parent->addChild(type, shape->indexInParent() + 1);
        l = type.get();
    }
    TextData t = TextTool::currentData(l);
    const CharStyle style = t.text.isEmpty() ? t.typingStyle : t.styleAt(0);
    const int align = t.paras.empty() ? 1 : t.paras.front().align;
    t.remove(0, int(t.text.size()));
    t.insert(0, words, style);
    t.normalize();
    for (ParaStyle& p : t.paras)
        p.align = align;
    l->text = std::make_shared<TextData>(t);
    placeText(doc, shape, data(shape));
}

bool fits(const Document* doc, const Layer* shape)
{
    const Layer* l = textOf(shape);
    if (!l || l->text->text.isEmpty())
        return true;
    const QRectF room = textRect(data(shape));
    return linesHeight(doc, *l->text, room.width()) <= room.height() * 1.04;
}

void fitToText(Document* doc, Layer* shape)
{
    const Layer* l = textOf(shape);
    if (!l || l->text->text.trimmed().isEmpty())
        return;
    TextData t = *l->text;
    Data d = data(shape);
    TextData one = t;
    one.boxText = false;
    const double longest = TextLayout(one, doc->dpi()).frame().width(); // on lines of their own length
    // The width that gives a balloon a good deal wider than high.
    const double lineHeight = linesHeight(doc, one, 1e5) / std::max(1, int(t.text.count('\n')) + 1);
    double best = longest;
    for (double w = longest; w > lineHeight; w *= 0.93) {
        const double h = linesHeight(doc, t, w);
        if (w / h < 1.75)
            break;
        best = w;
    }
    best = std::ceil(best + lineHeight * 0.35);
    const double h = linesHeight(doc, t, best);
    const QSizeF k = inner(d.style);
    const QPointF c = d.rect.center();
    d.rect.setSize(QSizeF(std::max(best / k.width(), lineHeight * 2), std::max(h / k.height(), lineHeight * 1.8)));
    const QRectF old = data(shape).rect;
    d.rect.moveCenter(c);
    // A tail that the bigger balloon would swallow goes outwards with the edge.
    const QRectF close = d.rect.adjusted(-d.rect.width() * 0.12, -d.rect.height() * 0.3, d.rect.width() * 0.12, d.rect.height() * 0.3);
    for (Tail& x : d.tails)
        if (close.contains(x.tip)) {
            if (x.tip.y() >= old.bottom())
                x.tip.ry() += std::max(0.0, d.rect.bottom() - old.bottom());
            else if (x.tip.y() <= old.top())
                x.tip.ry() -= std::max(0.0, old.top() - d.rect.top());
            if (x.tip.x() >= old.right())
                x.tip.rx() += std::max(0.0, d.rect.right() - old.right());
            else if (x.tip.x() <= old.left())
                x.tip.rx() -= std::max(0.0, old.left() - d.rect.left());
        }
    apply(doc, shape, d);
}

} // namespace Balloon
