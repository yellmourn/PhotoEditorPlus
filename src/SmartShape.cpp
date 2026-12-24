#include "SmartShape.h"

#include <QLineF>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <vector>

namespace SmartShape {

namespace {

const double kPi = std::acos(-1.0);

double dist(const QPointF& a, const QPointF& b) { return std::hypot(a.x() - b.x(), a.y() - b.y()); }

double toSegment(const QPointF& p, const QPointF& a, const QPointF& b)
{
    const QPointF d = b - a;
    const double l = QPointF::dotProduct(d, d);
    const double t = l > 0 ? std::clamp(QPointF::dotProduct(p - a, d) / l, 0.0, 1.0) : 0;
    return dist(p, a + d * t);
}

double length(const QPolygonF& p)
{
    double l = 0;
    for (int i = 1; i < p.size(); ++i)
        l += dist(p[i - 1], p[i]);
    return l;
}

QPolygonF resampled(const QPolygonF& p, int n)
{
    const double step = length(p) / (n - 1);
    QPolygonF out{p.first()};
    double need = step;
    for (int i = 1; i < p.size() && step > 0; ++i) {
        const double l = dist(p[i - 1], p[i]);
        double at = 0;
        while (l - at >= need) {
            at += need;
            out << p[i - 1] + (p[i] - p[i - 1]) * (at / l);
            need = step;
        }
        need -= l - at;
    }
    while (out.size() < n)
        out << p.last();
    out.resize(n);
    out[n - 1] = p.last();
    return out;
}

// The points that matter (Ramer-Douglas-Peucker).
void simplify(const QPolygonF& p, int from, int to, double eps, std::vector<int>& keep)
{
    double far = 0;
    int at = -1;
    for (int i = from + 1; i < to; ++i) {
        const double d = toSegment(p[i], p[from], p[to]);
        if (d > far) {
            far = d;
            at = i;
        }
    }
    if (at < 0 || far < eps)
        return;
    simplify(p, from, at, eps, keep);
    keep.push_back(at);
    simplify(p, at, to, eps, keep);
}

double turnAt(const QPointF& a, const QPointF& b, const QPointF& c) // 0 = straight on
{
    const QPointF u = b - a, v = c - b;
    return std::fabs(std::atan2(u.x() * v.y() - u.y() * v.x(), QPointF::dotProduct(u, v)));
}

// The nearest multiple of `step` when it is closer than `near`.
double snapped(double angle, double step, double near)
{
    const double to = std::round(angle / step) * step;
    return std::fabs(angle - to) < near ? to : angle;
}

QPolygonF turned(const QPolygonF& p, const QPointF& about, double angle, double scale = 1)
{
    const double c = std::cos(angle) * scale, s = std::sin(angle) * scale;
    QPolygonF out;
    for (const QPointF& q : p) {
        const QPointF d = q - about;
        out << about + QPointF(d.x() * c - d.y() * s, d.x() * s + d.y() * c);
    }
    return out;
}

QPointF middle(const QPolygonF& p)
{
    QPointF c;
    for (const QPointF& q : p)
        c += q;
    return c / double(p.size());
}

double meanDistance(const QPolygonF& pts, const QPolygonF& corners, bool closed)
{
    double sum = 0;
    for (const QPointF& q : pts) {
        double best = 1e18;
        for (int i = closed ? 0 : 1; i < corners.size(); ++i)
            best = std::min(best, toSegment(q, corners[(i + corners.size() - 1) % corners.size()], corners[i]));
        sum += best;
    }
    return sum / double(pts.size());
}

Shape openShape(const QPolygonF& p, double size)
{
    Shape s;
    const QPointF a = p.first(), b = p.last();
    const double chord = dist(a, b), len = length(p);
    double far = 0;
    for (const QPointF& q : p)
        far = std::max(far, toSegment(q, a, b));
    if (chord > 0.85 * len && far < 0.075 * chord) {
        s.kind = Shape::Line;
        const double angle = snapped(std::atan2(b.y() - a.y(), b.x() - a.x()), kPi / 2, 4 * kPi / 180);
        s.points = {a, a + QPointF(std::cos(angle), std::sin(angle)) * chord};
        return s;
    }
    // Straight pieces with corners between them?
    std::vector<int> keep{0};
    simplify(p, 0, int(p.size()) - 1, size * 0.055, keep);
    keep.push_back(int(p.size()) - 1);
    if (keep.size() <= 9) {
        QPolygonF corners;
        for (int i : keep)
            corners << p[i];
        bool sharp = true;
        for (int i = 1; i + 1 < corners.size(); ++i) {
            // A real corner happens within a short stretch: look a little before and after it.
            const int at = keep[size_t(i)], r = 5;
            sharp &= at >= r && at + r < p.size() && turnAt(p[at - r], p[at], p[at + r]) > 0.62 * turnAt(corners[i - 1], corners[i], corners[i + 1])
                     && turnAt(corners[i - 1], corners[i], corners[i + 1]) > 0.35;
        }
        if (sharp && meanDistance(p, corners, false) < 0.014 * size) {
            s.kind = Shape::Corners;
            s.points = corners;
            return s;
        }
    }
    // A flowing line: the trembling taken out, the ends where they were.
    QPolygonF q = p;
    const int n = int(q.size());
    for (int round = 0; round < 60; ++round) {
        QPolygonF next = q;
        for (int i = 1; i + 1 < n; ++i)
            next[i] = q[i] * 0.5 + (q[i - 1] + q[i + 1]) * 0.25;
        q = next;
    }
    // Smoothing pulls curves flat; push them back out by what they lost on the whole.
    double was = 0, is = 0;
    const QPointF dir = chord > 0 ? (b - a) / chord : QPointF(1, 0), side(-dir.y(), dir.x());
    for (int i = 0; i < n; ++i) {
        was += std::fabs(QPointF::dotProduct(p[i] - a, side));
        is += std::fabs(QPointF::dotProduct(q[i] - a, side));
    }
    if (is > 0 && chord > 0.25 * len) {
        const double k = std::clamp(was / is, 1.0, 1.15);
        for (QPointF& x : q)
            x += side * (QPointF::dotProduct(x - a, side) * (k - 1));
    }
    if (len > 5 * size)
        return s; // a scribble
    s.kind = Shape::Curve;
    s.points = q;
    return s;
}

Shape closedShape(QPolygonF p, double size)
{
    Shape s;
    const int n = int(p.size());
    // As an ellipse: its axes from how the enclosed area spreads.
    QPolygonF ring = p;
    double area = 0, cx = 0, cy = 0;
    for (int i = 0; i < n; ++i) {
        const QPointF a = ring[i], b = ring[(i + 1) % n];
        const double k = a.x() * b.y() - b.x() * a.y();
        area += k;
        cx += (a.x() + b.x()) * k;
        cy += (a.y() + b.y()) * k;
    }
    area /= 2;
    if (std::fabs(area) < 0.02 * size * size)
        return s;
    const QPointF c(cx / (6 * area), cy / (6 * area));
    double xx = 0, yy = 0, xy = 0;
    for (int i = 0; i < n; ++i) {
        const QPointF a = ring[i] - c, b = ring[(i + 1) % n] - c;
        const double k = a.x() * b.y() - b.x() * a.y();
        xx += (a.x() * a.x() + a.x() * b.x() + b.x() * b.x()) * k;
        yy += (a.y() * a.y() + a.y() * b.y() + b.y() * b.y()) * k;
        xy += (a.x() * b.y() + 2 * a.x() * a.y() + 2 * b.x() * b.y() + b.x() * a.y()) * k;
    }
    xx /= 12 * area;
    yy /= 12 * area;
    xy /= 24 * area;
    double angle = 0.5 * std::atan2(2 * xy, xx - yy);
    const double mean = (xx + yy) / 2, diff = std::hypot((xx - yy) / 2, xy);
    double a = 2 * std::sqrt(std::max(0.0, mean + diff)), b = 2 * std::sqrt(std::max(0.0, mean - diff));
    double off = 0;
    for (const QPointF& q : ring) {
        const QPointF d = q - c;
        const double u = d.x() * std::cos(angle) + d.y() * std::sin(angle), v = -d.x() * std::sin(angle) + d.y() * std::cos(angle);
        const double rho = std::hypot(u / std::max(a, 1e-6), v / std::max(b, 1e-6));
        off += std::fabs(rho - 1) * std::hypot(u, v) / std::max(rho, 1e-6);
    }
    off /= n * size;

    // As corners: start at the sharpest one, so that it doesn't get lost.
    int first = 0;
    double sharpest = -1;
    for (int i = 0; i < n; ++i) {
        const double t = turnAt(p[(i + n - 6) % n], p[i], p[(i + 6) % n]);
        if (t > sharpest) {
            sharpest = t;
            first = i;
        }
    }
    std::rotate(p.begin(), p.begin() + first, p.end());
    p << p.first();
    // (the two halves apart: a closed line has no straight way from its start to its end)
    int half = 0;
    for (int i = 0; i < p.size(); ++i)
        if (dist(p[i], p[0]) > dist(p[half], p[0]))
            half = i;
    std::vector<int> keep{0};
    simplify(p, 0, half, size * 0.05, keep);
    keep.push_back(half);
    simplify(p, half, int(p.size()) - 1, size * 0.05, keep);
    QPolygonF corners;
    for (int i : keep)
        if (corners.isEmpty() || (dist(p[i], corners.last()) > 0.11 * size && dist(p[i], corners.first()) > 0.11 * size))
            corners << p[i];
    for (bool again = true; again && corners.size() > 3;) {
        again = false;
        for (int i = 0; i < corners.size(); ++i) {
            const int m = int(corners.size());
            if (turnAt(corners[(i + m - 1) % m], corners[i], corners[(i + 1) % m]) < 0.42) { // hardly a corner
                corners.remove(i);
                again = true;
                break;
            }
        }
    }
    const double straight = corners.size() >= 3 ? meanDistance(p, corners, true) / size : 1;
    const bool polygon = corners.size() >= 3 && corners.size() <= 6 && straight < 0.03 && (off > 0.024 || straight < off * 0.55);
    if (!polygon) {
        if (off > 0.10)
            return s; // something of its own
        if (b > 0.86 * a) {
            a = b = std::sqrt(a * b);
            angle = 0;
        } else {
            angle = snapped(angle, kPi / 2, 9 * kPi / 180);
        }
        s.kind = Shape::Ellipse;
        s.center = c;
        s.a = a;
        s.b = b;
        s.angle = angle;
        return s;
    }
    const int m = int(corners.size());
    if (m == 4) {
        bool square = true;
        for (int i = 0; i < 4; ++i)
            square &= std::fabs(turnAt(corners[(i + 3) % 4], corners[i], corners[(i + 1) % 4]) - kPi / 2) < 0.38;
        if (square) {
            // The common direction of its sides.
            double sx = 0, sy = 0;
            for (int i = 0; i < 4; ++i) {
                const QPointF d = corners[(i + 1) % 4] - corners[i];
                const double t = std::atan2(d.y(), d.x()) * 4, l = std::hypot(d.x(), d.y());
                sx += std::cos(t) * l;
                sy += std::sin(t) * l;
            }
            s.kind = Shape::Rectangle;
            s.angle = snapped(std::atan2(sy, sx) / 4, kPi / 2, 9 * kPi / 180);
            const QPolygonF flat = turned(corners, {0, 0}, -s.angle);
            double lo[2] = {0, 0}, hi[2] = {0, 0}, x[4], y[4];
            for (int i = 0; i < 4; ++i) {
                x[i] = flat[i].x();
                y[i] = flat[i].y();
            }
            std::sort(x, x + 4);
            std::sort(y, y + 4);
            lo[0] = (x[0] + x[1]) / 2;
            hi[0] = (x[2] + x[3]) / 2;
            lo[1] = (y[0] + y[1]) / 2;
            hi[1] = (y[2] + y[3]) / 2;
            s.a = (hi[0] - lo[0]) / 2;
            s.b = (hi[1] - lo[1]) / 2;
            if (std::min(s.a, s.b) > 0.88 * std::max(s.a, s.b))
                s.a = s.b = (s.a + s.b) / 2;
            s.center = turned({QPointF((lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2)}, {0, 0}, s.angle).first();
            return s;
        }
    }
    s.kind = Shape::Polygon;
    const QPointF mid = middle(corners);
    double shortest = 1e18, longest = 0;
    for (int i = 0; i < m; ++i) {
        const double l = dist(corners[i], corners[(i + 1) % m]);
        shortest = std::min(shortest, l);
        longest = std::max(longest, l);
    }
    if ((m == 3 && shortest > 0.86 * longest) || (m > 4 && shortest > 0.68 * longest)) { // all sides alike
        double r = 0, sx = 0, sy = 0;
        const QPointF u = corners[1] - corners[0], v = corners[2] - corners[1];
        const double dir = u.x() * v.y() - u.y() * v.x() > 0 ? 1 : -1;
        for (int i = 0; i < m; ++i) {
            const QPointF d = corners[i] - mid;
            r += std::hypot(d.x(), d.y()) / m;
            const double t = std::atan2(d.y(), d.x()) * m;
            sx += std::cos(t);
            sy += std::sin(t);
        }
        // Standing on a side or on a corner when it nearly does.
        double t = std::atan2(sy, sx) / m;
        t = snapped(t - kPi / 2, kPi / m, 7 * kPi / 180) + kPi / 2;
        QPolygonF even;
        for (int i = 0; i < m; ++i)
            even << mid + QPointF(std::cos(t + dir * 2 * kPi * i / m), std::sin(t + dir * 2 * kPi * i / m)) * r;
        s.points = even;
        return s;
    }
    // Its flattest side level, or an upright one upright.
    double by = 0, nearest = 6 * kPi / 180;
    for (int i = 0; i < m; ++i) {
        const QPointF d = corners[(i + 1) % m] - corners[i];
        const double t = std::atan2(d.y(), d.x()), to = std::round(t / (kPi / 2)) * kPi / 2;
        if (std::fabs(to - t) < nearest) {
            nearest = std::fabs(to - t);
            by = to - t;
        }
    }
    s.points = turned(corners, mid, by);
    return s;
}

} // namespace

QString Shape::name() const
{
    switch (kind) {
    case Line: return "Line";
    case Curve: return "Curve";
    case Corners: return "Straight Lines";
    case Ellipse: return std::fabs(a - b) < 1e-6 * std::max(a, b) ? "Circle" : "Ellipse";
    case Rectangle: return std::fabs(a - b) < 1e-6 * std::max(a, b) ? "Square" : "Rectangle";
    case Polygon: return points.size() == 3 ? "Triangle" : points.size() == 4 ? "Four Corners" : QString("%1 Corners").arg(points.size());
    default: return {};
    }
}

QPolygonF Shape::outline(double step) const
{
    step = std::max(step, 0.25);
    QPolygonF corners;
    if (kind == Ellipse) {
        const int n = std::clamp(int(2 * kPi * std::max(a, b) / step), 48, 4000);
        QPolygonF out;
        for (int i = 0; i <= n; ++i) {
            const double t = 2 * kPi * i / n - kPi / 2;
            out << QPointF(std::cos(t) * a, std::sin(t) * b);
        }
        return turned(out, {0, 0}, angle).translated(center);
    }
    if (kind == Rectangle)
        corners = turned({{-a, -b}, {a, -b}, {a, b}, {-a, b}}, {0, 0}, angle).translated(center);
    else
        corners = points;
    if (closed() && !corners.isEmpty())
        corners << corners.first();
    return corners;
}

Shape recognize(const QPolygonF& stroke, double unit)
{
    if (stroke.size() < 3)
        return {};
    const QRectF box = stroke.boundingRect();
    const double size = std::hypot(box.width(), box.height());
    if (size < 22 * unit)
        return {};
    QPolygonF p = resampled(stroke, 160);
    const double len = length(p);
    // Did it come back to its start? Overlapping ends are cut off where they meet best.
    int from = 0, to = int(p.size()) - 1;
    double best = 1e18;
    for (int i = 0; i < 26; ++i)
        for (int j = int(p.size()) - 26; j < p.size(); ++j) {
            const double d = dist(p[i], p[j]) + (i + int(p.size()) - 1 - j) * len * 0.0004;
            if (d < best) {
                best = d;
                from = i;
                to = j;
            }
        }
    if (dist(p[from], p[to]) < 0.10 * len && len > 2.05 * size) {
        const QPolygonF ring = resampled(QPolygonF(p.mid(from, to - from + 1)) << p[from], 161);
        return closedShape(ring.mid(0, 160), size);
    }
    return openShape(p, size);
}

Shape dragged(const Shape& s, const QPointF& grab, const QPointF& now, bool perfect)
{
    Shape out = s;
    if (s.kind == Shape::Line) {
        const QPointF a = s.points[0], b = s.points[1] + (now - grab);
        QPointF d = b - a;
        const double l = std::hypot(d.x(), d.y());
        double t = std::atan2(d.y(), d.x());
        t = perfect ? std::round(t / (kPi / 4)) * kPi / 4 : snapped(t, kPi / 2, 1.5 * kPi / 180);
        out.points = {a, a + QPointF(std::cos(t), std::sin(t)) * l};
        return out;
    }
    if (perfect && (s.kind == Shape::Ellipse || s.kind == Shape::Rectangle))
        out.a = out.b = std::sqrt(s.a * s.b);
    const QPointF about = s.kind == Shape::Ellipse || s.kind == Shape::Rectangle ? s.center : s.closed() ? middle(s.points) : s.points.first();
    const QPointF u = grab - about, v = now - about;
    const double lu = std::hypot(u.x(), u.y()), lv = std::hypot(v.x(), v.y());
    if (lu < 1e-6)
        return out;
    const double k = std::clamp(lv / lu, 0.02, 50.0);
    double t = lv < 1e-6 ? 0 : std::atan2(u.x() * v.y() - u.y() * v.x(), QPointF::dotProduct(u, v));
    t = perfect ? std::round(t / (kPi / 12)) * kPi / 12 : std::fabs(t) < 4 * kPi / 180 ? 0 : t;
    out.a *= k;
    out.b *= k;
    out.angle += t;
    if (!out.points.isEmpty())
        out.points = turned(s.points, about, t, k);
    return out;
}

} // namespace SmartShape
