#include "DrawGuides.h"

#include "CanvasView.h"
#include "Document.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace DrawGuides {
namespace {

constexpr double kPi = 3.14159265358979323846;
double len(const QPointF& p) { return std::hypot(p.x(), p.y()); }
double dot(const QPointF& a, const QPointF& b) { return a.x() * b.x() + a.y() * b.y(); }

double toSegment(const QPointF& p, const QPointF& a, const QPointF& b)
{
    const QPointF d = b - a;
    const double l = dot(d, d);
    const double t = l > 0 ? std::clamp(dot(p - a, d) / l, 0.0, 1.0) : 0;
    return len(p - a - d * t);
}

QPointF turned(const QPointF& p, double angle)
{
    const double c = std::cos(angle), s = std::sin(angle);
    return {p.x() * c - p.y() * s, p.x() * s + p.y() * c};
}

// Smooth curve through the points.
std::vector<QPointF> spline(const std::vector<QPointF>& p)
{
    std::vector<QPointF> out;
    if (p.size() < 2)
        return p;
    for (size_t i = 0; i + 1 < p.size(); ++i) {
        const QPointF b = p[i], c = p[i + 1];
        const QPointF a = i > 0 ? p[i - 1] : b * 2 - c, d = i + 2 < p.size() ? p[i + 2] : c * 2 - b;
        const int n = std::clamp(int(len(c - b) / 3), 8, 400);
        for (int k = 0; k < n; ++k) {
            const double t = double(k) / n;
            out.push_back((b * 2 + (c - a) * t + (a * 2 - b * 5 + c * 4 - d) * (t * t) + (b * 3 - a - c * 3 + d) * (t * t * t)) * 0.5);
        }
    }
    out.push_back(p.back());
    return out;
}

} // namespace

QStringList names()
{
    return {"Ruler", "Parallel Lines", "Ellipse", "Concentric Ellipses", "Curve", "Isometric Grid", "Fish-Eye"};
}

Set load(const Document* d)
{
    Set s;
    if (!d || !d->meta().contains("drawGuides"))
        return s;
    const QJsonObject o = d->meta().value("drawGuides").toObject();
    s.follow = o["follow"].toBool(true);
    s.opacity = std::clamp(o["opacity"].toInt(75), 5, 100);
    for (const QJsonValue& v : o["list"].toArray()) {
        Guide g;
        g.kind = std::clamp(v["kind"].toInt(), 0, int(KindCount) - 1);
        const QJsonArray a = v["pts"].toArray();
        for (int i = 0; i + 1 < a.size(); i += 2)
            g.pts.push_back({a[i].toDouble(), a[i + 1].toDouble()});
        if (g.pts.size() >= size_t(g.kind == Ellipse || g.kind == Concentric ? 3 : 2))
            s.list.push_back(g);
    }
    return s;
}

void save(Document* d, const Set& s)
{
    if (!d || s == load(d))
        return;
    if (s.list.empty()) {
        d->meta().remove("drawGuides");
    } else {
        QJsonArray list;
        for (const Guide& g : s.list) {
            QJsonArray a;
            for (const QPointF& p : g.pts)
                a << p.x() << p.y();
            list << QJsonObject{{"kind", g.kind}, {"pts", a}};
        }
        d->meta()["drawGuides"] = QJsonObject{{"list", list}, {"follow", s.follow}, {"opacity", s.opacity}};
    }
    d->setModified(true);
    emit d->annotationsChanged();
}

Guide make(int kind, const QPointF& a, const QPointF& b)
{
    Guide g;
    g.kind = kind;
    const QPointF d = b - a, side(-d.y(), d.x());
    switch (kind) {
    case Ellipse:
    case Concentric: {
        // The drag is the box around it.
        const QPointF c = (a + b) / 2;
        g.pts = {c, c + QPointF(std::max(4.0, std::fabs(d.x()) / 2), 0), c + QPointF(0, std::max(4.0, std::fabs(d.y()) / 2))};
        break;
    }
    case Curve: g.pts = {a, (a + b) / 2 - side * 0.2, b}; break;
    case Isometric: g.pts = {a, a + QPointF(std::max(8.0, len(d)), 0)}; break; // level; its point turns it
    case FishEye: g.pts = {a, a + QPointF(std::max(8.0, len(d)), 0)}; break;
    default: g.pts = {a, b}; break;
    }
    return g;
}

void movePoint(Guide& g, int i, const QPointF& to, bool even)
{
    if (i < 0 || size_t(i) >= g.pts.size())
        return;
    if (g.kind == Ellipse || g.kind == Concentric) {
        const QPointF c = g.pts[0];
        if (i == 0) {
            const QPointF by = to - c;
            for (QPointF& p : g.pts)
                p += by;
            return;
        }
        // The other half axis stays square to this one and keeps its length (Shift: a circle).
        const int o = 3 - i;
        const double l = std::max(2.0, len(to - c));
        const double other = even ? l : len(g.pts[size_t(o)] - c);
        g.pts[size_t(i)] = c + (to - c) * (len(to - c) > 0.01 ? l / len(to - c) : 0);
        if (len(to - c) <= 0.01)
            g.pts[size_t(i)] = c + QPointF(l, 0);
        const QPointF u = (g.pts[size_t(i)] - c) / l;
        g.pts[size_t(o)] = c + (i == 1 ? QPointF(-u.y(), u.x()) : QPointF(u.y(), -u.x())) * other;
        return;
    }
    if (even && g.pts.size() == 2) { // steps of 15 degrees
        const QPointF from = g.pts[size_t(1 - i)], d = to - from;
        const double a = std::round(std::atan2(d.y(), d.x()) / (kPi / 12)) * (kPi / 12);
        g.pts[size_t(i)] = from + QPointF(std::cos(a), std::sin(a)) * len(d);
        return;
    }
    g.pts[size_t(i)] = to;
}

std::vector<QPointF> line(const Guide& g)
{
    std::vector<QPointF> out;
    if (g.kind == Curve)
        return spline(g.pts);
    if (g.kind == Ellipse || g.kind == Concentric || g.kind == FishEye) {
        const QPointF c = g.pts[0], u = g.pts[1] - c, v = g.kind == FishEye ? QPointF(-u.y(), u.x()) : g.pts[2] - c;
        for (int i = 0; i <= 180; ++i)
            out.push_back(c + u * std::cos(i * kPi / 90) + v * std::sin(i * kPi / 90));
        return out;
    }
    return g.pts;
}

double distance(const Guide& g, const QPointF& p)
{
    if (g.kind == Isometric)
        return toSegment(p, g.pts[0], g.pts[1]);
    const auto l = line(g);
    double best = 1e18;
    for (size_t i = 0; i + 1 < l.size(); ++i)
        best = std::min(best, toSegment(p, l[i], l[i + 1]));
    return best;
}

void draw(QPainter& p, const CanvasView* view, const Set& s, bool handles, int active, int hot)
{
    if (s.list.empty() || !view->document())
        return;
    const Document* d = view->document();
    const QSizeF size(d->size());
    const double far = std::hypot(size.width(), size.height()) * 2;
    const double zoom = view->zoom();
    auto path = [&](const std::vector<QPointF>& pts) {
        QPainterPath out;
        for (size_t i = 0; i < pts.size(); ++i)
            i ? out.lineTo(view->imageToView(pts[i])) : out.moveTo(view->imageToView(pts[i]));
        return out;
    };
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(Qt::NoBrush);
    for (int n = 0; n < int(s.list.size()); ++n) {
        const Guide& g = s.list[size_t(n)];
        const bool here = handles && n == active;
        QColor col = here ? QColor(0xe8, 0x5d, 0x04) : QColor(0x1c, 0x7e, 0xd6);
        col.setAlphaF(float(s.opacity / 100.0));
        QColor thin = col;
        thin.setAlphaF(float(s.opacity / 100.0 * 0.8));
        const QPointF a = g.pts[0], b = g.pts[1];
        p.save();
        p.setClipRect(QRectF(view->imageToView({0, 0}), view->imageToView({size.width(), size.height()})), Qt::IntersectClip);
        p.setPen(QPen(thin, 1));
        auto rows = [&](const QPointF& dir, double step, const QPointF& from) {
            const QPointF u = dir / len(dir), side(-u.y(), u.x());
            // Never closer than 6 screen pixels.
            while (step * zoom < 6)
                step *= 2;
            // Only the lines that cross the canvas.
            double lo = 1e18, hi = -1e18;
            for (const QPointF& k : {QPointF(0, 0), QPointF(size.width(), 0), QPointF(0, size.height()), QPointF(size.width(), size.height())}) {
                lo = std::min(lo, dot(k - from, side));
                hi = std::max(hi, dot(k - from, side));
            }
            const double mid = dot(QPointF(size.width() / 2, size.height() / 2) - from, u);
            for (double k = std::ceil(lo / step); k * step <= hi; ++k) {
                const QPointF o = from + side * (k * step) + u * mid;
                p.drawLine(view->imageToView(o - u * far), view->imageToView(o + u * far));
            }
        };
        const QPointF dir = len(b - a) > 0.01 ? b - a : QPointF(1, 0);
        switch (g.kind) {
        case Ruler: p.drawLine(view->imageToView(a - dir / len(dir) * far), view->imageToView(a + dir / len(dir) * far)); break;
        case Parallel: rows(dir, std::max(12.0, std::min(size.width(), size.height()) / 16), a); break;
        case Isometric: {
            // Lines at 30 degrees both ways and upright, all through the same crossings.
            const double step = std::max(4.0, len(dir));
            for (double t : {-kPi / 6, kPi / 6, kPi / 2})
                rows(turned(dir, t), step, a);
            break;
        }
        case Concentric: {
            const QPointF u = b - a, v = g.pts[2] - a;
            double reach = 1;
            for (const QPointF& k : {QPointF(0, 0), QPointF(size.width(), 0), QPointF(0, size.height()), QPointF(size.width(), size.height())}) {
                const QPointF q = k - a;
                reach = std::max(reach, std::hypot(dot(q, u) / dot(u, u), dot(q, v) / dot(v, v)));
            }
            double step = 0.25;
            while (step * std::min(len(u), len(v)) * zoom < 6 && step < reach)
                step *= 2;
            for (double k = step; k <= reach; k += step) {
                Guide e = g;
                e.pts = {a, a + u * k, a + v * k};
                p.drawPath(path(line(e)));
            }
            break;
        }
        case FishEye: {
            const QPointF u = b - a, v(-u.y(), u.x());
            for (int i = 0; i < 12; ++i)
                p.drawLine(view->imageToView(a), view->imageToView(a + turned(u, i * kPi / 6)));
            // Arcs from pole to pole, both ways.
            for (int way = 0; way < 2; ++way) {
                const QPointF pole = way ? v : u, side = way ? u : v;
                for (int i = -4; i <= 4; ++i) {
                    const double k = i / 5.0;
                    std::vector<QPointF> pts;
                    if (!i) {
                        pts = {a - pole, a + pole};
                    } else {
                        // Circle through both poles and a + side * k (in units of the radius).
                        const double c = (k * k - 1) / (2 * k), r = std::fabs(k - c);
                        const double half = std::atan2(1.0, std::fabs(c));
                        const double middle = k > 0 ? kPi / 2 : -kPi / 2;
                        for (int j = 0; j <= 40; ++j) {
                            const double t = middle + half * (j / 20.0 - 1);
                            pts.push_back(a + pole * (r * std::cos(t)) + side * (c + r * std::sin(t)));
                        }
                    }
                    p.drawPath(path(pts));
                }
            }
            break;
        }
        default: break;
        }
        p.restore();
        if (g.kind != Isometric && g.kind != Parallel) {
            p.setPen(QPen(QColor(255, 255, 255, int(s.opacity * 1.6)), 3));
            p.drawPath(path(line(g)));
        }
        p.setPen(QPen(col, here ? 2 : 1.6));
        if (g.kind != Isometric || here)
            p.drawPath(path(line(g)));
        if (!handles)
            continue;
        for (int i = 0; i < int(g.pts.size()); ++i) {
            const QPointF c = view->imageToView(g.pts[size_t(i)]);
            p.setPen(QPen(QColor(0, 0, 0, 150), 3.5));
            p.setBrush(here && i == hot ? col : QColor(255, 255, 255, here ? 255 : 120));
            p.drawEllipse(c, 5.5, 5.5);
            p.setPen(QPen(here ? QColor(0xff, 0x8a, 0x3d) : QColor(0x3d, 0xa5, 0xff), 1.8));
            p.drawEllipse(c, 5.5, 5.5);
        }
        p.setBrush(Qt::NoBrush);
    }
    p.restore();
}

// ---------------------------------------------------------------- strokes

Follower::Path Follower::straight(const QPointF& p, const QPointF& dir)
{
    Path o;
    o.type = 0;
    o.c = p;
    o.u = dir / std::max(1e-9, len(dir));
    return o;
}

Follower::Path Follower::round(const QPointF& c, const QPointF& u, const QPointF& v)
{
    Path o;
    o.type = 1;
    o.c = c;
    o.u = u;
    o.v = v;
    return o;
}

Follower::Path Follower::along(const std::vector<QPointF>& pts)
{
    Path o;
    o.type = 2;
    o.pts = pts;
    double l = 0;
    for (size_t i = 0; i < pts.size(); ++i) {
        l += i ? len(pts[i] - pts[i - 1]) : 0;
        o.at.push_back(l);
    }
    return o;
}

Follower::Path Follower::arc(const QPointF& a, const QPointF& b, const QPointF& c)
{
    const QPointF p = b - a, q = c - a;
    const double k = 2 * (p.x() * q.y() - p.y() * q.x());
    if (std::fabs(k) < 1e-3 * std::max(1.0, dot(p, p)))
        return straight(c, p); // on the straight line between the poles
    const double pp = dot(p, p), qq = dot(q, q);
    const QPointF m = a + QPointF(q.y() * pp - p.y() * qq, p.x() * qq - q.x() * pp) / k;
    const double r = len(a - m);
    return round(m, {r, 0}, {0, r});
}

double Follower::Path::nearest(const QPointF& p) const
{
    if (type == 0)
        return dot(p - c, u);
    if (type == 1) {
        // Look around roughly, then closely.
        double best = 0, least = 1e300;
        auto test = [&](double t) {
            const QPointF d = c + u * std::cos(t) + v * std::sin(t) - p;
            const double l = dot(d, d);
            if (l < least)
                least = l, best = t;
        };
        for (int i = 0; i < 64; ++i)
            test(i * kPi / 32);
        for (double step = kPi / 64; step > 1e-6; step /= 2) {
            const double mid = best;
            test(mid - step);
            test(mid + step);
        }
        return best;
    }
    double best = 0, least = 1e300;
    for (size_t i = 0; i + 1 < pts.size(); ++i) {
        const QPointF d = pts[i + 1] - pts[i];
        const double l = dot(d, d), t = l > 0 ? std::clamp(dot(p - pts[i], d) / l, 0.0, 1.0) : 0;
        const QPointF e = pts[i] + d * t - p;
        if (dot(e, e) < least)
            least = dot(e, e), best = at[i] + t * std::sqrt(l);
    }
    return best;
}

QPointF Follower::Path::point(double t) const
{
    if (type == 0)
        return c + u * t;
    if (type == 1)
        return c + u * std::cos(t) + v * std::sin(t);
    size_t i = size_t(std::lower_bound(at.begin(), at.end(), t) - at.begin());
    i = std::clamp(i, size_t(1), pts.size() - 1);
    const double l = at[i] - at[i - 1];
    return pts[i - 1] + (pts[i] - pts[i - 1]) * (l > 0 ? std::clamp((t - at[i - 1]) / l, 0.0, 1.0) : 0);
}

void Follower::take(const Path& p, const QPointF& start)
{
    m_path = p;
    m_t = p.nearest(start);
    m_decided = true;
}

QPointF Follower::begin(const Document* doc, const QPointF& start, double zoom, bool on)
{
    m_on = m_decided = false;
    m_ways.clear();
    m_start = start;
    const Set s = on ? load(doc) : Set();
    if (!s.follow || s.list.empty())
        return start;
    // A ruler, ellipse or curve near the pointer comes first.
    const Guide* near = nullptr;
    double least = 28 / zoom;
    for (const Guide& g : s.list) {
        if (g.kind != Ruler && g.kind != Ellipse && g.kind != Curve)
            continue;
        const double d = g.kind == Ruler && len(g.pts[1] - g.pts[0]) > 0.01
            ? len(start - straight(g.pts[0], g.pts[1] - g.pts[0]).point(dot(start - g.pts[0], (g.pts[1] - g.pts[0]) / len(g.pts[1] - g.pts[0]))))
            : distance(g, start);
        if (d < least)
            least = d, near = &g;
    }
    if (near) {
        m_on = true;
        take(near->kind == Ruler ? straight(near->pts[0], near->pts[1] - near->pts[0])
             : near->kind == Curve ? along(line(*near))
                                   : round(near->pts[0], near->pts[1] - near->pts[0], near->pts[2] - near->pts[0]),
             start);
        return m_path.point(m_t);
    }
    for (const Guide& g : s.list) {
        const QPointF a = g.pts[0], d = g.pts[1] - a;
        if (len(d) < 0.01)
            continue;
        if (g.kind == Parallel) {
            m_ways.push_back(straight(start, d));
        } else if (g.kind == Isometric) {
            for (double t : {-kPi / 6, kPi / 6, kPi / 2})
                m_ways.push_back(straight(start, turned(d, t)));
        } else if (g.kind == Concentric) {
            const QPointF v = g.pts[2] - a, q = start - a;
            const double k = std::hypot(dot(q, d) / dot(d, d), dot(q, v) / dot(v, v));
            if (k > 1e-3)
                m_ways.push_back(round(a, d * k, v * k));
        } else if (g.kind == FishEye) {
            const QPointF v(-d.y(), d.x());
            if (len(start - a) > 1)
                m_ways.push_back(straight(start, start - a));
            m_ways.push_back(arc(a - d, a + d, start));
            m_ways.push_back(arc(a - v, a + v, start));
        }
    }
    m_on = !m_ways.empty();
    if (m_ways.size() == 1)
        take(m_ways[0], start);
    return start;
}

std::vector<QPointF> Follower::to(const QPointF& pos, double zoom)
{
    if (!m_on)
        return {pos};
    if (!m_decided) {
        const QPointF d = pos - m_start;
        if (len(d) * zoom < 7)
            return {};
        const Path* best = nullptr;
        double least = 1e300;
        for (const Path& w : m_ways) {
            const double off = len(w.point(w.nearest(pos)) - pos);
            if (off < least)
                least = off, best = &w;
        }
        take(*best, m_start);
    }
    double t = m_path.nearest(pos);
    std::vector<QPointF> out;
    int n = 1;
    if (m_path.type == 1) { // the short way round
        const double by = std::remainder(t - m_t, 2 * kPi);
        t = m_t + by;
        n = std::clamp(int(std::fabs(by) * std::max(len(m_path.u), len(m_path.v)) / 3), 1, 2000);
    } else if (m_path.type == 2) {
        n = std::clamp(int(std::fabs(t - m_t) / 3), 1, 2000);
    }
    for (int i = 1; i <= n; ++i)
        out.push_back(m_path.point(m_t + (t - m_t) * i / n));
    m_t = t;
    return out;
}

} // namespace DrawGuides
