#include "VectorPath.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QPainter>
#include <QPainterPathStroker>
#include <QtEndian>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kKappa = 0.5522847498; // circle approximation with cubic curves

QJsonArray pt(const QPointF& p) { return QJsonArray{p.x(), p.y()}; }
QPointF pt(const QJsonValue& v)
{
    const QJsonArray a = v.toArray();
    return QPointF(a.at(0).toDouble(), a.at(1).toDouble());
}

PathPoint corner(const QPointF& p) { return PathPoint{p, p, p, false}; }

void addSub(QPainterPath& path, const SubPath& s)
{
    if (s.pts.empty())
        return;
    path.moveTo(s.pts.front().p);
    const size_t n = s.pts.size();
    const size_t segs = s.closed ? n : n - 1;
    for (size_t i = 0; i < segs; ++i) {
        const PathPoint& a = s.pts[i];
        const PathPoint& b = s.pts[(i + 1) % n];
        if (a.out == a.p && b.in == b.p)
            path.lineTo(b.p);
        else
            path.cubicTo(a.out, b.in, b.p);
    }
    if (s.closed)
        path.closeSubpath();
}

double perpDistance(const QPointF& p, const QPointF& a, const QPointF& b)
{
    const QPointF d = b - a;
    const double len = std::hypot(d.x(), d.y());
    if (len < 1e-9)
        return std::hypot(p.x() - a.x(), p.y() - a.y());
    return std::abs(d.y() * p.x() - d.x() * p.y() + b.x() * a.y() - b.y() * a.x()) / len;
}

void simplify(const QPolygonF& in, int first, int last, double tol, std::vector<bool>& keep)
{
    if (last <= first + 1)
        return;
    double best = -1;
    int index = -1;
    for (int i = first + 1; i < last; ++i) {
        const double d = perpDistance(in[i], in[first], in[last]);
        if (d > best) {
            best = d;
            index = i;
        }
    }
    if (best > tol) {
        keep[size_t(index)] = true;
        simplify(in, first, index, tol, keep);
        simplify(in, index, last, tol, keep);
    }
}
} // namespace

// ------------------------------------------------------------------ VectorPath

bool VectorPath::isEmpty() const
{
    for (const SubPath& s : subs)
        if (!s.pts.empty())
            return false;
    return true;
}

QPainterPath VectorPath::outline(int index) const
{
    QPainterPath p;
    if (index >= 0 && index < int(subs.size()))
        addSub(p, subs[size_t(index)]);
    return p;
}

QPainterPath VectorPath::toPainterPath() const
{
    // Plain "add" sub-paths that don't overlap are simply put together (fast, keeps curves);
    // other operations use boolean path maths.
    bool simple = true, exclude = subs.size() > 1;
    for (size_t i = 1; i < subs.size(); ++i) {
        if (subs[i].op != 0)
            simple = false;
        if (subs[i].op != 3)
            exclude = false;
    }
    QPainterPath result;
    if (exclude) {
        // "Exclude overlapping" all the way through is the even-odd rule (letters turned into shapes).
        result.setFillRule(Qt::OddEvenFill);
        for (const SubPath& s : subs)
            addSub(result, s);
        return result;
    }
    result.setFillRule(Qt::WindingFill);
    if (simple) {
        for (const SubPath& s : subs) {
            // Each closed sub-path drawn with the same winding so overlaps add up instead of cutting holes.
            QPainterPath one;
            addSub(one, s);
            if (s.closed && one.toFillPolygon().size() > 2) {
                const QPolygonF poly = one.toFillPolygon();
                double area = 0;
                for (int i = 0; i < poly.size(); ++i)
                    area += poly[i].x() * poly[(i + 1) % poly.size()].y() - poly[(i + 1) % poly.size()].x() * poly[i].y();
                if (area < 0)
                    one = one.toReversed();
            }
            result.addPath(one);
        }
        return result;
    }
    bool first = true;
    for (const SubPath& s : subs) {
        QPainterPath one;
        addSub(one, s);
        if (first) {
            result = one;
            first = false;
            continue;
        }
        switch (s.op) {
        case 1: result = result.subtracted(one); break;
        case 2: result = result.intersected(one); break;
        case 3: {
            const QPainterPath both = result.intersected(one);
            result = result.united(one).subtracted(both);
            break;
        }
        default: result = result.united(one); break;
        }
    }
    return result;
}

QRectF VectorPath::bounds() const
{
    QRectF r;
    for (const SubPath& s : subs) {
        QPainterPath p;
        addSub(p, s);
        r |= p.controlPointRect();
    }
    return r;
}

void VectorPath::transform(const QTransform& t)
{
    for (SubPath& s : subs)
        for (PathPoint& p : s.pts) {
            p.p = t.map(p.p);
            p.in = t.map(p.in);
            p.out = t.map(p.out);
        }
}

void VectorPath::translate(const QPointF& d)
{
    transform(QTransform::fromTranslate(d.x(), d.y()));
}

QJsonObject VectorPath::toJson() const
{
    QJsonArray a;
    for (const SubPath& s : subs) {
        QJsonArray pts;
        for (const PathPoint& p : s.pts)
            pts.append(QJsonArray{p.p.x(), p.p.y(), p.in.x(), p.in.y(), p.out.x(), p.out.y(), p.smooth ? 1 : 0});
        a.append(QJsonObject{{"pts", pts}, {"closed", s.closed}, {"op", s.op}});
    }
    return QJsonObject{{"subs", a}};
}

VectorPath VectorPath::fromJson(const QJsonObject& o)
{
    VectorPath v;
    for (const QJsonValue& sv : o.value("subs").toArray()) {
        const QJsonObject so = sv.toObject();
        SubPath s;
        s.closed = so.value("closed").toBool();
        s.op = so.value("op").toInt();
        for (const QJsonValue& pv : so.value("pts").toArray()) {
            const QJsonArray a = pv.toArray();
            if (a.size() < 6)
                continue;
            s.pts.push_back(PathPoint{QPointF(a[0].toDouble(), a[1].toDouble()), QPointF(a[2].toDouble(), a[3].toDouble()),
                                      QPointF(a[4].toDouble(), a[5].toDouble()), a.size() > 6 && a[6].toInt() != 0});
        }
        v.subs.push_back(s);
    }
    return v;
}

VectorPath VectorPath::fromPainterPath(const QPainterPath& p)
{
    VectorPath v;
    SubPath s;
    auto flush = [&] {
        if (s.pts.size() > 1 && QLineF(s.pts.front().p, s.pts.back().p).length() < 1e-6) {
            // The outline returns to its start: merge the two end points and close it.
            s.pts.front().in = s.pts.back().in;
            s.pts.pop_back();
            s.closed = true;
        }
        if (!s.pts.empty())
            v.subs.push_back(s);
        s = SubPath();
    };
    for (int i = 0; i < p.elementCount(); ++i) {
        const QPainterPath::Element e = p.elementAt(i);
        const QPointF q(e.x, e.y);
        if (e.isMoveTo()) {
            flush();
            s.pts.push_back(corner(q));
        } else if (e.isLineTo()) {
            if (s.pts.empty() || s.pts.back().p != q)
                s.pts.push_back(corner(q));
        } else if (e.type == QPainterPath::CurveToElement && i + 2 < p.elementCount()) {
            const auto c2 = p.elementAt(i + 1), end = p.elementAt(i + 2);
            if (s.pts.empty())
                s.pts.push_back(corner(q));
            s.pts.back().out = q;
            PathPoint np = corner(QPointF(end.x, end.y));
            np.in = QPointF(c2.x, c2.y);
            s.pts.push_back(np);
            i += 2;
        }
    }
    flush();
    // Mark points whose handles line up as smooth.
    for (SubPath& sp : v.subs)
        for (PathPoint& pt : sp.pts)
            if (pt.in != pt.p && pt.out != pt.p) {
                const QPointF a = pt.p - pt.in, b = pt.out - pt.p;
                pt.smooth = std::abs(a.x() * b.y() - a.y() * b.x()) < 1e-3 * (std::hypot(a.x(), a.y()) * std::hypot(b.x(), b.y()) + 1e-9);
            }
    return v;
}

namespace {
bool edgesCross(const QPolygonF& a, const QPolygonF& b)
{
    if (!a.boundingRect().intersects(b.boundingRect()))
        return false;
    const QRectF rb = b.boundingRect();
    for (int i = 0; i + 1 < a.size(); ++i) {
        const QLineF e(a[i], a[i + 1]);
        if (std::max(e.y1(), e.y2()) < rb.top() || std::min(e.y1(), e.y2()) > rb.bottom() ||
            std::max(e.x1(), e.x2()) < rb.left() || std::min(e.x1(), e.x2()) > rb.right())
            continue;
        for (int j = 0; j + 1 < b.size(); ++j)
            if (e.intersects(QLineF(b[j], b[j + 1]), nullptr) == QLineF::BoundedIntersection)
                return true;
    }
    return false;
}
} // namespace

VectorPath VectorPath::fromGlyphs(const QPainterPath& path)
{
    // Joining overlaps turns curves into many small lines, so it's done only when letters really overlap.
    const QList<QPolygonF> polys = path.toSubpathPolygons();
    bool overlap = false;
    for (int i = 0; i < polys.size() && !overlap; ++i)
        for (int j = i + 1; j < polys.size() && !overlap; ++j)
            overlap = edgesCross(polys[i], polys[j]);
    QPainterPath src = path;
    if (overlap) {
        src.setFillRule(Qt::WindingFill);
        src = src.simplified();
    }
    VectorPath v = fromPainterPath(src);
    std::vector<SubPath> keep;
    for (SubPath& s : v.subs) {
        if (s.pts.size() < 2)
            continue;
        s.closed = true;
        s.op = keep.empty() ? 0 : 3;
        keep.push_back(s);
    }
    v.subs = keep;
    return v;
}

VectorPath VectorPath::fromOutline(const QPainterPath& outline, double tolerance)
{
    VectorPath v;
    for (const QPolygonF& poly : outline.toSubpathPolygons()) {
        if (poly.size() < 3)
            continue;
        QPolygonF p = poly;
        if (p.first() == p.last())
            p.removeLast();
        if (p.size() < 3)
            continue;
        // Split the closed loop at the point furthest from the first one, simplify each half.
        int far = 0;
        double best = -1;
        for (int i = 1; i < p.size(); ++i) {
            const double d = std::hypot(p[i].x() - p[0].x(), p[i].y() - p[0].y());
            if (d > best) {
                best = d;
                far = i;
            }
        }
        QPolygonF loop = p;
        loop.append(p[0]);
        std::vector<bool> keep(size_t(loop.size()), false);
        keep.front() = keep.back() = true;
        keep[size_t(far)] = true;
        simplify(loop, 0, far, tolerance, keep);
        simplify(loop, far, int(loop.size()) - 1, tolerance, keep);
        SubPath s;
        s.closed = true;
        for (int i = 0; i + 1 < loop.size(); ++i)
            if (keep[size_t(i)])
                s.pts.push_back(corner(loop[i]));
        if (s.pts.size() >= 3)
            v.subs.push_back(s);
    }
    return v;
}

VectorPath VectorPath::fromPsdRecords(const QByteArray& data, int offset, const QSize& docSize)
{
    VectorPath v;
    auto i32 = [&](int at) { return qint32(qFromBigEndian<quint32>(reinterpret_cast<const uchar*>(data.constData() + at))); };
    auto fix = [&](int at, bool horizontal) {
        return i32(at) / double(1 << 24) * (horizontal ? docSize.width() : docSize.height());
    };
    SubPath* cur = nullptr;
    int remaining = 0;
    for (int at = offset; at + 26 <= data.size(); at += 26) {
        const int sel = qFromBigEndian<quint16>(reinterpret_cast<const uchar*>(data.constData() + at));
        if (sel == 0 || sel == 3) {
            SubPath s;
            s.closed = sel == 0;
            remaining = qFromBigEndian<quint16>(reinterpret_cast<const uchar*>(data.constData() + at + 2));
            const qint16 op = qint16(qFromBigEndian<quint16>(reinterpret_cast<const uchar*>(data.constData() + at + 4)));
            s.op = op == 2 ? 1 : op == 3 ? 2 : op == 0 ? 3 : 0;
            v.subs.push_back(s);
            cur = &v.subs.back();
        } else if ((sel == 1 || sel == 2 || sel == 4 || sel == 5) && cur && remaining > 0) {
            PathPoint p;
            p.in = QPointF(fix(at + 6, true), fix(at + 2, false));
            p.p = QPointF(fix(at + 14, true), fix(at + 10, false));
            p.out = QPointF(fix(at + 22, true), fix(at + 18, false));
            p.smooth = sel == 1 || sel == 4;
            cur->pts.push_back(p);
            --remaining;
        }
    }
    // Photoshop's first sub-path is applied to an empty surface: treat it as "add".
    if (!v.subs.empty())
        v.subs.front().op = 0;
    v.subs.erase(std::remove_if(v.subs.begin(), v.subs.end(), [](const SubPath& s) { return s.pts.empty(); }), v.subs.end());
    return v;
}

// ------------------------------------------------------------------ styles and shapes

QJsonObject StrokeStyle::toJson() const
{
    QJsonArray d;
    for (qreal x : dash)
        d.append(x);
    return QJsonObject{{"enabled", enabled}, {"color", color.name(QColor::HexArgb)}, {"width", width}, {"align", align},
                       {"cap", cap}, {"join", join}, {"dash", d}};
}

StrokeStyle StrokeStyle::fromJson(const QJsonObject& o)
{
    StrokeStyle s;
    s.enabled = o.value("enabled").toBool();
    s.color = QColor::fromString(o.value("color").toString("#ff000000"));
    s.width = o.value("width").toDouble(3);
    s.align = o.value("align").toInt(1);
    s.cap = o.value("cap").toInt();
    s.join = o.value("join").toInt();
    for (const QJsonValue& v : o.value("dash").toArray())
        s.dash << v.toDouble();
    return s;
}

QJsonObject ShapeData::toJson() const
{
    QJsonObject o;
    o["path"] = path.toJson();
    o["fillEnabled"] = fillEnabled;
    QJsonArray stops;
    for (const auto& st : fill.stops)
        stops.append(QJsonArray{st.first, st.second.name(QColor::HexArgb)});
    o["fill"] = QJsonObject{{"type", int(fill.type)}, {"color", fill.color.name(QColor::HexArgb)}, {"stops", stops},
                            {"style", fill.gradientStyle}, {"angle", fill.angle}, {"scale", fill.scale},
                            {"reverse", fill.reverse}, {"align", fill.alignLayer}, {"pattern", fill.patternName}, {"patternId", fill.patternId}};
    if (fill.gradient) {
        QJsonObject f = o["fill"].toObject();
        f["gradient"] = fill.gradient->toJson();
        o["fill"] = f;
    }
    o["stroke"] = stroke.toJson();
    o["kind"] = kind;
    o["box"] = QJsonArray{box.x(), box.y(), box.width(), box.height()};
    o["radius"] = radius;
    o["sides"] = sides;
    o["star"] = starRatio;
    o["lineWeight"] = lineWeight;
    o["rx"] = rasterOffset.x();
    o["ry"] = rasterOffset.y();
    return o;
}

ShapeData ShapeData::fromJson(const QJsonObject& o)
{
    ShapeData d;
    d.path = VectorPath::fromJson(o.value("path").toObject());
    d.fillEnabled = o.value("fillEnabled").toBool(true);
    const QJsonObject f = o.value("fill").toObject();
    d.fill.type = FillData::Type(f.value("type").toInt());
    d.fill.color = QColor::fromString(f.value("color").toString("#ff000000"));
    const QJsonArray stops = f.value("stops").toArray();
    if (!stops.isEmpty()) {
        d.fill.stops.clear();
        for (const QJsonValue& v : stops)
            d.fill.stops.append({v.toArray().at(0).toDouble(), QColor::fromString(v.toArray().at(1).toString())});
    }
    if (f.contains("gradient"))
        d.fill.setGradient(GradientDef::fromJson(f.value("gradient").toObject()));
    d.fill.gradientStyle = f.value("style").toInt();
    d.fill.angle = f.value("angle").toDouble(90);
    d.fill.scale = f.value("scale").toDouble(100);
    d.fill.reverse = f.value("reverse").toBool();
    d.fill.alignLayer = f.value("align").toBool(false); // (files from before this setting: across the canvas)
    d.fill.patternName = f.value("pattern").toString();
    d.fill.patternId = f.value("patternId").toString();
    d.stroke = StrokeStyle::fromJson(o.value("stroke").toObject());
    d.kind = o.value("kind").toInt();
    const QJsonArray b = o.value("box").toArray();
    if (b.size() == 4)
        d.box = QRectF(b[0].toDouble(), b[1].toDouble(), b[2].toDouble(), b[3].toDouble());
    d.radius = o.value("radius").toDouble();
    d.sides = o.value("sides").toInt(5);
    d.starRatio = o.value("star").toDouble(100);
    d.lineWeight = o.value("lineWeight").toDouble(3);
    d.rasterOffset = QPoint(o.value("rx").toInt(), o.value("ry").toInt());
    return d;
}

QJsonObject PathList::toJson() const
{
    QJsonArray a;
    for (const NamedPath& p : paths)
        a.append(QJsonObject{{"name", p.name}, {"path", p.path.toJson()}});
    return QJsonObject{{"paths", a}, {"work", work}, {"selected", selected}};
}

PathList PathList::fromJson(const QJsonObject& o)
{
    PathList l;
    for (const QJsonValue& v : o.value("paths").toArray())
        l.paths.push_back({v.toObject().value("name").toString(), VectorPath::fromJson(v.toObject().value("path").toObject())});
    l.work = o.value("work").toInt(-1);
    l.selected = o.value("selected").toInt(-1);
    return l;
}

namespace Shapes {

VectorPath rectangle(const QRectF& r0, double radius)
{
    const QRectF r = r0.normalized();
    VectorPath v;
    SubPath s;
    s.closed = true;
    const double rad = std::min({radius, r.width() / 2, r.height() / 2});
    if (rad <= 0.01) {
        s.pts = {corner(r.topLeft()), corner(r.topRight()), corner(r.bottomRight()), corner(r.bottomLeft())};
    } else {
        const double k = rad * kKappa;
        auto pp = [](QPointF p, QPointF in, QPointF out) { return PathPoint{p, in, out, true}; };
        const double l = r.left(), t = r.top(), ri = r.right(), b = r.bottom();
        s.pts = {pp({l + rad, t}, {l + rad - k, t}, {l + rad, t}), pp({ri - rad, t}, {ri - rad, t}, {ri - rad + k, t}),
                 pp({ri, t + rad}, {ri, t + rad - k}, {ri, t + rad}), pp({ri, b - rad}, {ri, b - rad}, {ri, b - rad + k}),
                 pp({ri - rad, b}, {ri - rad + k, b}, {ri - rad, b}), pp({l + rad, b}, {l + rad, b}, {l + rad - k, b}),
                 pp({l, b - rad}, {l, b - rad + k}, {l, b - rad}), pp({l, t + rad}, {l, t + rad}, {l, t + rad - k})};
    }
    v.subs.push_back(s);
    return v;
}

VectorPath ellipse(const QRectF& r0)
{
    const QRectF r = r0.normalized();
    const QPointF c = r.center();
    const double rx = r.width() / 2, ry = r.height() / 2, kx = rx * kKappa, ky = ry * kKappa;
    SubPath s;
    s.closed = true;
    s.pts = {PathPoint{{c.x(), r.top()}, {c.x() - kx, r.top()}, {c.x() + kx, r.top()}, true},
             PathPoint{{r.right(), c.y()}, {r.right(), c.y() - ky}, {r.right(), c.y() + ky}, true},
             PathPoint{{c.x(), r.bottom()}, {c.x() + kx, r.bottom()}, {c.x() - kx, r.bottom()}, true},
             PathPoint{{r.left(), c.y()}, {r.left(), c.y() + ky}, {r.left(), c.y() - ky}, true}};
    VectorPath v;
    v.subs.push_back(s);
    return v;
}

VectorPath polygon(const QRectF& r0, int sides, double starRatio)
{
    const QRectF r = r0.normalized();
    sides = std::clamp(sides, 3, 100);
    const QPointF c = r.center();
    SubPath s;
    s.closed = true;
    const bool star = starRatio < 99.9;
    const int n = star ? sides * 2 : sides;
    for (int i = 0; i < n; ++i) {
        const double a = -kPi / 2 + 2 * kPi * i / n;
        const double k = (star && (i % 2)) ? std::max(1.0, starRatio) / 100.0 : 1.0;
        s.pts.push_back(corner(QPointF(c.x() + std::cos(a) * r.width() / 2 * k, c.y() + std::sin(a) * r.height() / 2 * k)));
    }
    VectorPath v;
    v.subs.push_back(s);
    return v;
}

VectorPath triangle(const QRectF& r0)
{
    const QRectF r = r0.normalized();
    SubPath s;
    s.closed = true;
    s.pts = {corner(QPointF(r.center().x(), r.top())), corner(r.bottomRight()), corner(r.bottomLeft())};
    VectorPath v;
    v.subs.push_back(s);
    return v;
}

VectorPath line(const QPointF& a, const QPointF& b, double weight)
{
    QPointF d = b - a;
    const double len = std::hypot(d.x(), d.y());
    if (len < 1e-6)
        d = QPointF(1, 0);
    else
        d /= len;
    const QPointF n(-d.y() * weight / 2, d.x() * weight / 2);
    SubPath s;
    s.closed = true;
    s.pts = {corner(a + n), corner(b + n), corner(b - n), corner(a - n)};
    VectorPath v;
    v.subs.push_back(s);
    return v;
}

namespace {
constexpr int kBuiltInShapes = 10;

struct UserShape {
    QString name;
    double aspect = 1;
    VectorPath path; // in a 100 x 100 box
};

std::vector<UserShape>& userShapes()
{
    static std::vector<UserShape> list = [] {
        std::vector<UserShape> l;
        for (const QJsonValue& v : QJsonDocument::fromJson(QSettings().value("shapes/user").toByteArray()).array()) {
            const QJsonObject o = v.toObject();
            l.push_back({o.value("name").toString(), o.value("aspect").toDouble(1), VectorPath::fromJson(o.value("path").toObject())});
        }
        return l;
    }();
    return list;
}

void saveUserShapes()
{
    QJsonArray a;
    for (const UserShape& s : userShapes())
        a.append(QJsonObject{{"name", s.name}, {"aspect", s.aspect}, {"path", s.path.toJson()}});
    QSettings().setValue("shapes/user", QJsonDocument(a).toJson(QJsonDocument::Compact));
}

bool appendUserShape(const QString& name, VectorPath path)
{
    const QRectF b = path.toPainterPath().boundingRect();
    if (b.width() < 1e-6 && b.height() < 1e-6)
        return false;
    const double w = std::max(1e-6, b.width()), h = std::max(1e-6, b.height());
    path.transform(QTransform::fromTranslate(-b.left(), -b.top()) * QTransform::fromScale(100 / w, 100 / h));
    userShapes().push_back({name.isEmpty() ? QString("Shape %1").arg(userShapes().size() + 1) : name, w / h, path});
    return true;
}
} // namespace

QStringList customNames()
{
    QStringList l = {"Heart", "Star", "Arrow", "Check Mark", "Speech Bubble", "Cross", "Lightning", "Drop", "Moon", "Puzzle Piece"};
    for (const UserShape& s : userShapes())
        l << s.name;
    return l;
}

bool isUserCustom(int index) { return index >= kBuiltInShapes && index - kBuiltInShapes < int(userShapes().size()); }

double customAspect(int index)
{
    return isUserCustom(index) ? std::max(0.001, userShapes()[size_t(index - kBuiltInShapes)].aspect) : 1.0;
}

int addCustom(const QString& name, const VectorPath& path)
{
    if (!appendUserShape(name, path))
        return -1;
    saveUserShapes();
    return kBuiltInShapes + int(userShapes().size()) - 1;
}

void removeCustom(int index)
{
    if (!isUserCustom(index))
        return;
    userShapes().erase(userShapes().begin() + (index - kBuiltInShapes));
    saveUserShapes();
}

void renameCustom(int index, const QString& name)
{
    if (!isUserCustom(index) || name.isEmpty())
        return;
    userShapes()[size_t(index - kBuiltInShapes)].name = name;
    saveUserShapes();
}

int importCsh(const QString& file, QString* why)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) {
        *why = "The file could not be opened.";
        return 0;
    }
    const QByteArray d = f.readAll();
    qint64 pos = 0;
    auto u32 = [&]() -> quint32 {
        if (pos < 0 || pos + 4 > d.size()) {
            pos = d.size() + 1;
            return 0;
        }
        const quint32 v = qFromBigEndian<quint32>(reinterpret_cast<const uchar*>(d.constData() + pos));
        pos += 4;
        return v;
    };
    if (d.left(4) != "cush") {
        *why = "This is not a Photoshop custom shapes file.";
        return 0;
    }
    pos = 4;
    if (u32() != 2) {
        *why = "This version of custom shapes file isn't supported.";
        return 0;
    }
    const quint32 count = u32();
    int added = 0;
    for (quint32 i = 0; i < count && pos < d.size(); ++i) {
        const quint32 len = u32();
        if (len > 4096 || pos + qint64(len) * 2 > d.size())
            break;
        QString name;
        for (quint32 k = 0; k < len; ++k) {
            const ushort c = qFromBigEndian<quint16>(reinterpret_cast<const uchar*>(d.constData() + pos + k * 2));
            if (c)
                name += QChar(c);
        }
        pos += qint64(len) * 2;
        while (pos % 4)
            ++pos;
        if (u32() != 1)
            break;
        const qint64 size = u32(), end = pos + size;
        if (size <= 0 || end > d.size())
            break;
        pos += 1 + uchar(d[pos]); // the shape's id
        const qint32 top = qint32(u32()), left = qint32(u32()), bottom = qint32(u32()), right = qint32(u32());
        const QSize box(std::max(1, right - left), std::max(1, bottom - top));
        if (pos < end) {
            VectorPath v = VectorPath::fromPsdRecords(d.mid(pos, end - pos), 0, box);
            if (!v.isEmpty() && appendUserShape(name.section('=', -1), v))
                ++added;
        }
        pos = end;
    }
    if (added)
        saveUserShapes();
    else
        *why = "No shapes were found in the file.";
    return added;
}

VectorPath custom(int index, const QRectF& r0)
{
    const QRectF r = r0.normalized();
    if (isUserCustom(index)) {
        VectorPath v = userShapes()[size_t(index - kBuiltInShapes)].path;
        v.transform(QTransform::fromScale(r.width() / 100, r.height() / 100) * QTransform::fromTranslate(r.left(), r.top()));
        return v;
    }
    // Shapes are designed in a 100 x 100 box, then scaled into r.
    QPainterPath p;
    switch (index) {
    case 0: // heart
        p.moveTo(50, 92);
        p.cubicTo(20, 70, 2, 50, 2, 30);
        p.cubicTo(2, 14, 14, 4, 28, 4);
        p.cubicTo(38, 4, 46, 10, 50, 20);
        p.cubicTo(54, 10, 62, 4, 72, 4);
        p.cubicTo(86, 4, 98, 14, 98, 30);
        p.cubicTo(98, 50, 80, 70, 50, 92);
        p.closeSubpath();
        break;
    case 1: { // five-point star
        for (int i = 0; i < 10; ++i) {
            const double a = -kPi / 2 + kPi * i / 5;
            const double k = (i % 2) ? 0.4 : 1.0;
            const QPointF q(50 + std::cos(a) * 50 * k, 52 + std::sin(a) * 50 * k);
            i ? p.lineTo(q) : p.moveTo(q);
        }
        p.closeSubpath();
        break;
    }
    case 2: // arrow
        p.addPolygon(QPolygonF({QPointF(0, 35), QPointF(60, 35), QPointF(60, 10), QPointF(100, 50), QPointF(60, 90),
                                QPointF(60, 65), QPointF(0, 65), QPointF(0, 35)}));
        p.closeSubpath();
        break;
    case 3: // check mark
        p.addPolygon(QPolygonF({QPointF(4, 52), QPointF(18, 38), QPointF(38, 58), QPointF(84, 12), QPointF(98, 26),
                                QPointF(38, 86), QPointF(4, 52)}));
        p.closeSubpath();
        break;
    case 4: // speech bubble
        p.moveTo(50, 6);
        p.cubicTo(78, 6, 98, 22, 98, 42);
        p.cubicTo(98, 62, 78, 78, 50, 78);
        p.cubicTo(44, 78, 38, 77, 33, 76);
        p.lineTo(12, 96);
        p.lineTo(17, 70);
        p.cubicTo(7, 63, 2, 53, 2, 42);
        p.cubicTo(2, 22, 22, 6, 50, 6);
        p.closeSubpath();
        break;
    case 5: // cross
        p.addPolygon(QPolygonF({QPointF(35, 0), QPointF(65, 0), QPointF(65, 35), QPointF(100, 35), QPointF(100, 65),
                                QPointF(65, 65), QPointF(65, 100), QPointF(35, 100), QPointF(35, 65), QPointF(0, 65),
                                QPointF(0, 35), QPointF(35, 35), QPointF(35, 0)}));
        p.closeSubpath();
        break;
    case 6: // lightning
        p.addPolygon(QPolygonF({QPointF(58, 0), QPointF(14, 56), QPointF(46, 56), QPointF(34, 100), QPointF(86, 38),
                                QPointF(54, 38), QPointF(70, 0), QPointF(58, 0)}));
        p.closeSubpath();
        break;
    case 7: // drop
        p.moveTo(50, 0);
        p.cubicTo(62, 22, 86, 46, 86, 64);
        p.cubicTo(86, 85, 70, 100, 50, 100);
        p.cubicTo(30, 100, 14, 85, 14, 64);
        p.cubicTo(14, 46, 38, 22, 50, 0);
        p.closeSubpath();
        break;
    case 8: // moon
        p.moveTo(62, 2);
        p.cubicTo(36, 10, 22, 32, 22, 52);
        p.cubicTo(22, 76, 42, 96, 68, 98);
        p.cubicTo(48, 100, 2, 92, 2, 50);
        p.cubicTo(2, 18, 30, 0, 62, 2);
        p.closeSubpath();
        break;
    default: // puzzle piece
        p.moveTo(10, 20);
        p.lineTo(38, 20);
        p.cubicTo(30, 4, 70, 4, 62, 20);
        p.lineTo(90, 20);
        p.lineTo(90, 46);
        p.cubicTo(106, 38, 106, 78, 90, 70);
        p.lineTo(90, 96);
        p.lineTo(10, 96);
        p.closeSubpath();
        break;
    }
    QTransform t;
    t.translate(r.left(), r.top());
    t.scale(r.width() / 100.0, r.height() / 100.0);
    VectorPath v = VectorPath::fromPainterPath(t.map(p));
    return v;
}

ShapeData current(const Layer& layer)
{
    ShapeData d = *layer.shape;
    const QPoint delta = layer.offset - d.rasterOffset;
    if (!delta.isNull()) {
        d.path.translate(delta);
        d.box.translate(delta);
    }
    return d;
}

void strokePath(QImage& img, const QPoint& imgOffset, const QPainterPath& path, const StrokeStyle& st)
{
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(-imgOffset);
    const double w = st.align == 1 ? st.width : st.width * 2;
    QPen pen(st.color, w);
    pen.setCapStyle(st.cap == 1 ? Qt::RoundCap : st.cap == 2 ? Qt::SquareCap : Qt::FlatCap);
    pen.setJoinStyle(st.join == 1 ? Qt::RoundJoin : st.join == 2 ? Qt::BevelJoin : Qt::MiterJoin);
    if (!st.dash.isEmpty())
        pen.setDashPattern(st.dash);
    if (st.align == 0) {
        p.setClipPath(path);
    } else if (st.align == 2) {
        QPainterPath outside;
        outside.addRect(path.boundingRect().adjusted(-w - 2, -w - 2, w + 2, w + 2));
        p.setClipPath(outside.subtracted(path));
    }
    p.strokePath(path, pen);
}

void fillPath(QImage& img, const QPoint& imgOffset, const QPainterPath& path, const QColor& color, bool antialias)
{
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, antialias);
    p.translate(-imgOffset);
    p.fillPath(path, color);
}

void render(Layer* layer, ShapeData d, const QSize& docSize)
{
    const QPainterPath path = d.path.toPainterPath();
    const double pad = d.stroke.enabled ? d.stroke.width * 2 + 2 : 2;
    QRect out = path.controlPointRect().adjusted(-pad, -pad, pad, pad).toAlignedRect();
    const QRect limit = QRect(QPoint(0, 0), docSize).adjusted(-docSize.width(), -docSize.height(), docSize.width(), docSize.height());
    out = out.intersected(limit);
    if (out.isEmpty()) {
        layer->image = QImage(1, 1, QImage::Format_ARGB32_Premultiplied);
        layer->image.fill(Qt::transparent);
        layer->offset = QPoint();
        d.rasterOffset = layer->offset;
        layer->shape = std::make_shared<ShapeData>(d);
        return;
    }
    QImage img(out.size(), QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    if (d.fillEnabled) {
        if (d.fill.type == FillData::Solid) {
            fillPath(img, out.topLeft(), path, d.fill.color);
        } else {
            // Gradient / pattern: paint the fill everywhere, then keep it inside the shape.
            QImage cover(out.size(), QImage::Format_ARGB32_Premultiplied);
            cover.fill(Qt::transparent);
            fillPath(cover, out.topLeft(), path, Qt::white);
            const QRectF area = d.fill.alignLayer ? path.boundingRect() : QRectF(QPointF(0, 0), QSizeF(docSize));
            for (int y = 0; y < img.height(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                const QRgb* c = reinterpret_cast<const QRgb*>(cover.constScanLine(y));
                for (int x = 0; x < img.width(); ++x) {
                    const int a = qAlpha(c[x]);
                    if (!a)
                        continue;
                    const QRgb f = d.fill.colorAt(x + out.left() + 0.5, y + out.top() + 0.5, area);
                    const int fa = qAlpha(f) * a / 255;
                    o[x] = qRgba(qRed(f) * fa / 255, qGreen(f) * fa / 255, qBlue(f) * fa / 255, fa);
                }
            }
        }
    }
    if (d.stroke.enabled && d.stroke.width > 0)
        strokePath(img, out.topLeft(), path, d.stroke);
    layer->image = img;
    layer->offset = out.topLeft();
    d.rasterOffset = layer->offset;
    layer->shape = std::make_shared<ShapeData>(d);
}

QImage toSelection(const QPainterPath& path, const QSize& docSize, bool antialias)
{
    QImage tmp(docSize, QImage::Format_ARGB32_Premultiplied);
    tmp.fill(Qt::transparent);
    fillPath(tmp, QPoint(), path, Qt::white, antialias);
    QImage sel(docSize, QImage::Format_Grayscale8);
    for (int y = 0; y < docSize.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(tmp.constScanLine(y));
        uchar* o = sel.scanLine(y);
        for (int x = 0; x < docSize.width(); ++x)
            o[x] = uchar(qAlpha(s[x]));
    }
    return sel;
}

} // namespace Shapes

std::shared_ptr<const VectorMask> VectorMask::make(const VectorPath& path, bool invert, bool enabled,
                                                   uchar density, double feather)
{
    auto m = std::make_shared<VectorMask>();
    m->path = path;
    m->invert = invert;
    m->enabled = enabled;
    m->density = density;
    m->feather = feather;
    const QPainterPath pp = path.toPainterPath();
    QRect r = pp.boundingRect().toAlignedRect().adjusted(-1, -1, 1, 1);
    // Keep the coverage image a sane size even for paths far off the canvas.
    r = r.intersected(QRect(-20000, -20000, 40000, 40000));
    if (!path.isEmpty() && r.isValid()) {
        m->rect = r;
        m->raster = QImage(r.size(), QImage::Format_Grayscale8);
        m->raster.fill(0);
        QImage argb(r.size(), QImage::Format_ARGB32_Premultiplied);
        argb.fill(Qt::transparent);
        QPainter p(&argb);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(-r.topLeft());
        p.fillPath(pp, Qt::white);
        p.end();
        for (int y = 0; y < r.height(); ++y) {
            const QRgb* l = reinterpret_cast<const QRgb*>(argb.constScanLine(y));
            uchar* o = m->raster.scanLine(y);
            for (int x = 0; x < r.width(); ++x)
                o[x] = uchar(qAlpha(l[x]));
        }
        if (feather > 0) {
            LayerMask soft;
            soft.image = m->raster;
            soft.offset = r.topLeft();
            soft.defaultColor = 0;
            soft.feather = feather;
            const LayerMask b = soft.baked();
            m->raster = b.image;
            m->rect = b.bounds();
        }
    }
    return m;
}
