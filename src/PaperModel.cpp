#include "PaperModel.h"

#include "CraftPattern.h"
#include "FilterUtil.h"
#include "PaperModelData.h"
#include "SafeFile.h"
#include "Sticker.h"
#include "model/ModelGeometry.h"
#include "model/ModelRender.h"

#include <QFont>
#include <QFontMetricsF>
#include <QHash>
#include <QJsonArray>
#include <QLocale>
#include <QPageSize>
#include <QPainter>
#include <QPainterPath>
#include <QPdfWriter>
#include <QSet>
#include <QTransform>

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <numeric>
#include <queue>

using Filters::util::parallelRows;

namespace PaperModel {

namespace {

constexpr double kTouch = 0.05;           // mm: so far paper may overlap before it counts
constexpr double kBleed = 0.8;            // mm: the paint goes on past the cut lines
constexpr double kGap = 3;                // mm between parts on a page
constexpr int kMostFaces = 20000;


quint64 pairOf(int a, int b) { return quint64(quint32(a)) << 32 | quint32(b); }

} // namespace

std::vector<int> twinsOf(std::vector<Face>& faces, bool turn, std::vector<char>* turned)
{
    const int n = int(faces.size());
    if (turn) {
        QHash<quint64, QVector<int>> around;
        around.reserve(n * 2);
        for (int f = 0; f < n; ++f)
            for (int k = 0; k < 3; ++k) {
                const int a = faces[size_t(f)].v[k], b = faces[size_t(f)].v[(k + 1) % 3];
                around[pairOf(std::min(a, b), std::max(a, b))] << f * 3 + k;
            }
        std::vector<char> seen(size_t(n), 0), over(size_t(n), 0);
        for (int start = 0; start < n; ++start) {
            if (seen[size_t(start)])
                continue;
            std::vector<int> stack = {start}, all;
            seen[size_t(start)] = 1;
            size_t wrong = 0;
            while (!stack.empty()) {
                const int f = stack.back();
                stack.pop_back();
                all.push_back(f);
                wrong += size_t(over[size_t(f)]);
                for (int k = 0; k < 3; ++k) {
                    const int a = faces[size_t(f)].v[k], b = faces[size_t(f)].v[(k + 1) % 3];
                    const QVector<int>& there = *around.constFind(pairOf(std::min(a, b), std::max(a, b)));
                    if (there.size() != 2)
                        continue;
                    const int other = there[0] / 3 == f ? there[1] : there[0], g = other / 3;
                    if (seen[size_t(g)])
                        continue;
                    seen[size_t(g)] = 1;
                    over[size_t(g)] = char(over[size_t(f)] ^ (faces[size_t(g)].v[other % 3] == a ? 1 : 0));
                    stack.push_back(g);
                }
            }
            // (Most of them are right.)
            for (int f : all)
                if (over[size_t(f)] != (wrong * 2 > all.size() ? 1 : 0)) {
                    Face& t = faces[size_t(f)];
                    std::swap(t.v[1], t.v[2]);
                    std::swap(t.at[1], t.at[2]);
                    if (turned)
                        (*turned)[size_t(f)] ^= 1;
                }
        }
    }
    std::vector<int> twin(size_t(n) * 3, -1);
    QHash<quint64, int> open;
    open.reserve(n * 2);
    for (int f = 0; f < n; ++f)
        for (int k = 0; k < 3; ++k) {
            const int a = faces[size_t(f)].v[k], b = faces[size_t(f)].v[(k + 1) % 3];
            if (const auto it = open.find(pairOf(b, a)); it != open.end()) {
                twin[size_t(f * 3 + k)] = *it;
                twin[size_t(*it)] = f * 3 + k;
                open.erase(it);
            } else {
                open.insert(pairOf(a, b), f * 3 + k); // (a third face on an edge stays open)
            }
        }
    return twin;
}

namespace {

// ------------------------------------------------------------------ fewer faces

// How far a place is from the planes of the faces around it (Garland and Heckbert).
struct Quadric {
    double a[10] = {};
    void add(const Vec& n, double d, double weight)
    {
        const double v[4] = {n.x, n.y, n.z, d};
        for (int i = 0, at = 0; i < 4; ++i)
            for (int k = i; k < 4; ++k)
                a[at++] += v[i] * v[k] * weight;
    }
    Quadric operator+(const Quadric& o) const
    {
        Quadric q = *this;
        for (int i = 0; i < 10; ++i)
            q.a[i] += o.a[i];
        return q;
    }
    double at(const Vec& p) const
    {
        return a[0] * p.x * p.x + 2 * a[1] * p.x * p.y + 2 * a[2] * p.x * p.z + 2 * a[3] * p.x + a[4] * p.y * p.y + 2 * a[5] * p.y * p.z + 2 * a[6] * p.y + a[7] * p.z * p.z
            + 2 * a[8] * p.z + a[9];
    }
    bool best(Vec* p) const
    {
        const double c00 = a[4] * a[7] - a[5] * a[5], c01 = a[2] * a[5] - a[1] * a[7], c02 = a[1] * a[5] - a[2] * a[4];
        const double det = a[0] * c00 + a[1] * c01 + a[2] * c02, size = std::abs(a[0]) + std::abs(a[4]) + std::abs(a[7]);
        if (std::abs(det) < 1e-5 * size * size * size)
            return false;
        const double c11 = a[0] * a[7] - a[2] * a[2], c12 = a[1] * a[2] - a[0] * a[5], c22 = a[0] * a[4] - a[1] * a[1];
        *p = Vec(-(c00 * a[3] + c01 * a[6] + c02 * a[8]) / det, -(c01 * a[3] + c11 * a[6] + c12 * a[8]) / det, -(c02 * a[3] + c12 * a[6] + c22 * a[8]) / det);
        return true;
    }
};

// Collapses edges, the least visible ones first, until `target` faces are left. Every piece stays in one piece.
bool reduce(Mesh& mesh, int target, const Progress& progress)
{
    std::vector<Vec>& p = mesh.points;
    std::vector<Face>& t = mesh.faces;
    Vec low(1e300, 1e300, 1e300), high = low * -1;
    for (const Face& f : t)
        for (int v : f.v) {
            const Vec& q = p[size_t(v)];
            low = {std::min(low.x, q.x), std::min(low.y, q.y), std::min(low.z, q.z)};
            high = {std::max(high.x, q.x), std::max(high.y, q.y), std::max(high.z, q.z)};
        }
    const Vec middle = (low + high) * 0.5;
    const double radius = std::max(1e-12, (high - low).length() / 2);
    for (Vec& q : p)
        q = (q - middle) * (1 / radius);

    std::vector<std::vector<int>> at(p.size());
    std::vector<Quadric> q(p.size());
    std::vector<char> gone(t.size(), 0);
    std::vector<unsigned> stamp(p.size(), 0);
    {
        const std::vector<int> twin = twinsOf(t, false);
        for (size_t f = 0; f < t.size(); ++f) {
            const Vec a = p[size_t(t[f].v[0])], n = (p[size_t(t[f].v[1])] - a).cross(p[size_t(t[f].v[2])] - a);
            const double area = n.length() / 2;
            const Vec u = n.unit();
            for (int k = 0; k < 3; ++k) {
                at[size_t(t[f].v[k])].push_back(int(f));
                q[size_t(t[f].v[k])].add(u, -u.dot(a), area / 3 + 1e-9);
                if (twin[f * 3 + size_t(k)] < 0) { // the rim of an open surface keeps its shape
                    const int v0 = t[f].v[k], v1 = t[f].v[(k + 1) % 3];
                    const Vec e = p[size_t(v1)] - p[size_t(v0)], m = e.cross(u).unit();
                    const double w = e.dot(e) * 3;
                    q[size_t(v0)].add(m, -m.dot(p[size_t(v0)]), w);
                    q[size_t(v1)].add(m, -m.dot(p[size_t(v0)]), w);
                }
            }
        }
    }
    struct Step {
        double cost;
        int a, b;
        unsigned sa, sb;
        Vec to;
        bool operator<(const Step& o) const { return cost > o.cost; }
    };
    std::priority_queue<Step> queue;
    auto offer = [&](int a, int b) {
        const Quadric s = q[size_t(a)] + q[size_t(b)];
        const Vec &pa = p[size_t(a)], &pb = p[size_t(b)];
        const Vec mid = (pa + pb) * 0.5;
        const double length = (pb - pa).length();
        Vec to;
        double cost;
        if (Vec best; s.best(&best) && (best - mid).length() < length * 1.5) {
            to = best;
            cost = s.at(to);
        } else {
            to = mid;
            cost = s.at(mid);
            for (const Vec& c : {pa, pb})
                if (const double v = s.at(c); v < cost - 1e-15) {
                    cost = v;
                    to = c;
                }
        }
        queue.push({std::max(0., cost) + 1e-7 * length * length, a, b, stamp[size_t(a)], stamp[size_t(b)], to});
    };
    std::vector<int> ring, other;
    auto neighbors = [&](int v, std::vector<int>& out) {
        out.clear();
        for (int f : at[size_t(v)])
            for (int w : t[size_t(f)].v)
                if (w != v)
                    out.push_back(w);
        std::sort(out.begin(), out.end());
    };
    int left = int(t.size());
    const int first = left;
    for (int round = 0; round < 4 && left > target; ++round) {
        const int before = left;
        queue = {};
        for (size_t f = 0; f < t.size(); ++f)
            if (!gone[f])
                for (int k = 0; k < 3; ++k) {
                    const int a = t[f].v[k], b = t[f].v[(k + 1) % 3];
                    if (a < b)
                        offer(a, b);
                    else if (std::none_of(at[size_t(a)].begin(), at[size_t(a)].end(), [&](int g) {
                                 const int* v = t[size_t(g)].v;
                                 return (v[0] == b && v[1] == a) || (v[1] == b && v[2] == a) || (v[2] == b && v[0] == a);
                             }))
                        offer(b, a);
                }
        int count = 0;
        while (left > target && !queue.empty()) {
            const Step s = queue.top();
            queue.pop();
            if (s.sa != stamp[size_t(s.a)] || s.sb != stamp[size_t(s.b)])
                continue;
            if ((++count & 4095) == 0 && progress && !progress(int(100.0 * (first - left) / std::max(1, first - target))))
                return false;
            // The faces on the edge, and the points both ends know: only those of these faces, or the surface would pinch.
            neighbors(s.a, ring);
            neighbors(s.b, other);
            const bool openA = std::adjacent_find(ring.begin(), ring.end()) == ring.end() || [&] {
                for (size_t i = 0; i < ring.size();) {
                    size_t k = i;
                    while (k < ring.size() && ring[k] == ring[i])
                        ++k;
                    if (k - i == 1)
                        return true;
                    i = k;
                }
                return false;
            }();
            const bool openB = [&] {
                for (size_t i = 0; i < other.size();) {
                    size_t k = i;
                    while (k < other.size() && other[k] == other[i])
                        ++k;
                    if (k - i == 1)
                        return true;
                    i = k;
                }
                return false;
            }();
            ring.erase(std::unique(ring.begin(), ring.end()), ring.end());
            other.erase(std::unique(other.begin(), other.end()), other.end());
            std::vector<int> both;
            std::set_intersection(ring.begin(), ring.end(), other.begin(), other.end(), std::back_inserter(both));
            int on = 0;
            for (int f : at[size_t(s.a)])
                on += std::count(t[size_t(f)].v, t[size_t(f)].v + 3, s.b) > 0;
            if (on == 0 || on > 2 || int(both.size()) != on || (openA && openB && on != 1))
                continue;
            bool fine = true;
            for (int end = 0; end < 2 && fine; ++end) {
                const int me = end ? s.b : s.a, you = end ? s.a : s.b;
                for (int f : at[size_t(me)]) {
                    const int* v = t[size_t(f)].v;
                    if (v[0] == you || v[1] == you || v[2] == you)
                        continue;
                    Vec was[3], now[3];
                    std::array<int, 3> name{};
                    for (int k = 0; k < 3; ++k) {
                        was[k] = p[size_t(v[k])];
                        now[k] = v[k] == me ? s.to : was[k];
                        name[size_t(k)] = v[k] == me ? you : v[k];
                    }
                    const Vec n0 = (was[1] - was[0]).cross(was[2] - was[0]), n1 = (now[1] - now[0]).cross(now[2] - now[0]);
                    const double longest = std::max({(now[1] - now[0]).length(), (now[2] - now[1]).length(), (now[0] - now[2]).length()});
                    const double l1 = n1.length(), worst = std::max({(was[1] - was[0]).length(), (was[2] - was[1]).length(), (was[0] - was[2]).length()});
                    // Not turned over, and no thinner needle than there was.
                    if (n0.length() > 1e-12 && n0.unit().dot(n1.unit()) < 0.25)
                        fine = false;
                    else if (l1 < longest * longest * 0.12 && l1 / (longest * longest) < 0.8 * n0.length() / std::max(1e-30, worst * worst))
                        fine = false;
                    else {
                        std::sort(name.begin(), name.end());
                        for (int g : at[size_t(you)]) {
                            std::array<int, 3> o = {t[size_t(g)].v[0], t[size_t(g)].v[1], t[size_t(g)].v[2]};
                            std::sort(o.begin(), o.end());
                            fine = fine && o != name;
                        }
                    }
                    if (!fine)
                        break;
                }
            }
            if (!fine)
                continue;
            p[size_t(s.a)] = s.to;
            q[size_t(s.a)] = q[size_t(s.a)] + q[size_t(s.b)];
            ++stamp[size_t(s.a)];
            ++stamp[size_t(s.b)];
            for (int f : at[size_t(s.b)]) {
                Face& g = t[size_t(f)];
                if (g.v[0] == s.a || g.v[1] == s.a || g.v[2] == s.a) {
                    gone[size_t(f)] = 1;
                    --left;
                    for (int v : g.v)
                        if (v != s.b)
                            at[size_t(v)].erase(std::remove(at[size_t(v)].begin(), at[size_t(v)].end(), f), at[size_t(v)].end());
                } else {
                    for (int& v : g.v)
                        if (v == s.b)
                            v = s.a;
                    at[size_t(s.a)].push_back(f);
                }
            }
            at[size_t(s.b)].clear();
            neighbors(s.a, ring);
            ring.erase(std::unique(ring.begin(), ring.end()), ring.end());
            for (int w : ring)
                offer(std::min(s.a, w), std::max(s.a, w));
        }
        if (left == before)
            break;
    }
    std::vector<Face> keep;
    for (size_t f = 0; f < t.size(); ++f)
        if (!gone[f]) {
            keep.push_back(t[f]);
            keep.back().orig = -1;
        }
    t = std::move(keep);
    for (Vec& v : p)
        v = v * radius + middle;
    mesh.reduced = true;
    return true;
}

// ------------------------------------------------------------------ flat shapes

double cross(const QPointF& a, const QPointF& b) { return a.x() * b.y() - a.y() * b.x(); }
double dot(const QPointF& a, const QPointF& b) { return a.x() * b.x() + a.y() * b.y(); }
double length(const QPointF& a) { return std::hypot(a.x(), a.y()); }

// Whether two convex shapes lie over each other by more than `eps`.
bool overlap(const QPointF* a, int na, const QPointF* b, int nb, double eps)
{
    for (int side = 0; side < 2; ++side) {
        const QPointF* s = side ? b : a;
        const int n = side ? nb : na;
        for (int i = 0; i < n; ++i) {
            const QPointF e = s[(i + 1) % n] - s[i];
            const double l = length(e);
            if (l < 1e-9)
                continue;
            const QPointF axis(-e.y() / l, e.x() / l);
            double a0 = 1e300, a1 = -1e300, b0 = 1e300, b1 = -1e300;
            for (int k = 0; k < na; ++k) {
                const double v = dot(axis, a[k]);
                a0 = std::min(a0, v);
                a1 = std::max(a1, v);
            }
            for (int k = 0; k < nb; ++k) {
                const double v = dot(axis, b[k]);
                b0 = std::min(b0, v);
                b1 = std::max(b1, v);
            }
            if (std::min(a1, b1) - std::max(a0, b0) <= eps)
                return false;
        }
    }
    return true;
}

QRectF boundsOf(const QPointF* p, int n)
{
    double l = p[0].x(), r = l, t = p[0].y(), b = t;
    for (int i = 1; i < n; ++i) {
        l = std::min(l, p[i].x());
        r = std::max(r, p[i].x());
        t = std::min(t, p[i].y());
        b = std::max(b, p[i].y());
    }
    return QRectF(QPointF(l, t), QPointF(r, b));
}

// How wide and high the points are when they are turned by this angle.
QSizeF turnedSize(const std::vector<QPointF>& p, double angle)
{
    const double c = std::cos(angle), s = std::sin(angle);
    double l = 1e300, r = -1e300, t = 1e300, b = -1e300;
    for (const QPointF& q : p) {
        const double x = q.x() * c - q.y() * s, y = q.x() * s + q.y() * c;
        l = std::min(l, x);
        r = std::max(r, x);
        t = std::min(t, y);
        b = std::max(b, y);
    }
    return {r - l, b - t};
}
bool fits(const std::vector<QPointF>& p, const QSizeF& room)
{
    for (int i = 0; i < 18; ++i) {
        const QSizeF s = turnedSize(p, i * kPi / 18);
        if (s.width() <= room.width() && s.height() <= room.height())
            return true;
    }
    return false;
}

QPainterPath textPath(const QString& text, double height)
{
    static const QFont font = [] {
        QFont f("Arial");
        f.setStyleHint(QFont::SansSerif);
        f.setPixelSize(100);
        return f;
    }();
    QPainterPath p;
    p.addText(0, 0, font, text);
    const QRectF b = p.boundingRect();
    QPainterPath digit;
    digit.addText(0, 0, font, "0");
    const double k = height / std::max(1., digit.boundingRect().height());
    return QTransform::fromScale(k, k).map(p.translated(-b.center()));
}

double texelLevel(const Model3d& m, int triangle, const QSize& size)
{
    const int* v = m.triangles[triangle].v;
    const QVector2D *u = m.uvs.constData() + qsizetype(triangle) * 3, a = u[1] - u[0], b = u[2] - u[0];
    const double flat = std::abs(double(a.x()) * b.y() - double(a.y()) * b.x()) * size.width() * size.height();
    const double real = QVector3D::crossProduct(m.points[v[1]] - m.points[v[0]], m.points[v[2]] - m.points[v[0]]).length();
    return real > 1e-30 ? std::sqrt(flat / real) : 0; // texels for each unit of length
}

} // namespace

// ------------------------------------------------------------------ the model


Source::Source(const ModelPtr& model, const std::vector<QImage>& colors) : m(std::make_unique<Data>())
{
    m->model = model;
    m->geometry = ModelGeometry::of(model);
    const Model3d& in = *model;
    m->colors.resize(size_t(in.materials.size()));
    for (size_t i = 0; i < m->colors.size() && i < colors.size(); ++i)
        if (!colors[i].isNull() && in.materials[int(i)].hasUv)
            m->colors[i].set(colors[i]);
    const int n = int(in.triangles.size());
    m->density.assign(size_t(n), 0);
    m->empty.assign(size_t(n), 0);
    for (int t = 0; t < n; ++t) {
        const int mat = in.triangles[t].material;
        if (mat < 0 || size_t(mat) >= m->colors.size() || m->colors[size_t(mat)].isNull())
            continue;
        const MipImage& img = m->colors[size_t(mat)];
        m->density[size_t(t)] = texelLevel(in, t, img.size());
        if (in.pixelated && !in.materials[mat].solid && img.level(0).hasAlphaChannel()) {
            bool any = false;
            for (int i = 0; i <= 24 && !any; ++i)
                for (int k = 0; k <= 24 - i && !any; ++k)
                    any = qAlpha(m->colorAt(t, (i + 0.33f) / 25, (k + 0.33f) / 25, 0)) > 127;
            m->empty[size_t(t)] = !any;
        }
    }
    const QVector3D box = in.high - in.low;
    m->longest = std::max({double(box.x()), double(box.y()), double(box.z()), 1e-12});

    // Faces without area and those that are there twice are no use for paper.
    QSet<QPair<int, QPair<int, int>>> seen;
    std::vector<int> from;
    for (int t = 0; t < n; ++t) {
        if (m->empty[size_t(t)])
            continue;
        Face f;
        for (int k = 0; k < 3; ++k)
            f.v[k] = m->geometry->welded(in.triangles[t].v[k]);
        if (f.v[0] == f.v[1] || f.v[1] == f.v[2] || f.v[2] == f.v[0])
            continue;
        int s[3] = {f.v[0], f.v[1], f.v[2]};
        std::sort(s, s + 3);
        const QPair<int, QPair<int, int>> key(s[0], {s[1], s[2]});
        if (seen.contains(key))
            continue;
        seen.insert(key);
        f.orig = t;
        f.at[1][0] = f.at[2][1] = 1;
        m->faces.push_back(f);
    }
    std::vector<char> over(m->faces.size(), 0);
    const std::vector<int> twin = twinsOf(m->faces, true, &over);
    m->turned.assign(size_t(n), 0);
    for (size_t f = 0; f < over.size(); ++f)
        m->turned[size_t(m->faces[f].orig)] = over[f];
    m->piece.assign(m->faces.size(), -1);
    std::vector<int> stack;
    for (size_t f = 0; f < m->faces.size(); ++f) {
        if (m->piece[f] >= 0)
            continue;
        m->piece[f] = m->pieces;
        stack = {int(f)};
        while (!stack.empty()) {
            const int g = stack.back();
            stack.pop_back();
            for (int k = 0; k < 3; ++k)
                if (const int o = twin[size_t(g * 3 + k)]; o >= 0 && m->piece[size_t(o / 3)] < 0) {
                    m->piece[size_t(o / 3)] = m->pieces;
                    stack.push_back(o / 3);
                }
        }
        ++m->pieces;
    }
}
Source::~Source() = default;

QRgb Source::Data::colorAt(int t, float b, float c, double unitsPerPixel) const
{
    const int mat = model->triangles[t].material;
    if (mat < 0 || mat >= model->materials.size())
        return qRgb(204, 204, 204);
    const MipImage& tex = colors[size_t(mat)];
    if (tex.isNull())
        return model->materials[mat].color.rgb();
    const QVector2D* u = model->uvs.constData() + qsizetype(t) * 3;
    const QVector2D at = u[0] * (1 - b - c) + u[1] * b + u[2] * c;
    const double fu = at.x() - std::floor(at.x()), fv = at.y() - std::floor(at.y());
    if (model->pixelated) {
        const QImage& img = tex.level(0);
        return reinterpret_cast<const QRgb*>(img.constScanLine(std::min(img.height() - 1, int(fv * img.height()))))[std::min(img.width() - 1, int(fu * img.width()))];
    }
    int level = 0;
    for (double d = density[size_t(t)] * unitsPerPixel * 0.7071; d >= 1 && level + 1 < tex.levels(); d /= 2)
        ++level;
    const QImage& img = tex.level(level);
    const int w = img.width(), h = img.height();
    const double x = fu * w - 0.5, y = fv * h - 0.5;
    const int xi = int(std::floor(x)), yi = int(std::floor(y));
    const double fx = x - xi, fy = y - yi;
    const int x0 = (xi + w) % w, x1 = (xi + 1) % w, y0 = (yi + h) % h, y1 = (yi + 1) % h;
    const QRgb *r0 = reinterpret_cast<const QRgb*>(img.constScanLine(y0)), *r1 = reinterpret_cast<const QRgb*>(img.constScanLine(y1));
    const QRgb p[4] = {r0[x0], r0[x1], r1[x0], r1[x1]};
    const double k[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
    double o[4] = {0.5, 0.5, 0.5, 0.5};
    const bool alpha = img.format() != QImage::Format_RGB32;
    for (int i = 0; i < 4; ++i) {
        o[0] += k[i] * qRed(p[i]);
        o[1] += k[i] * qGreen(p[i]);
        o[2] += k[i] * qBlue(p[i]);
        o[3] += k[i] * (alpha ? qAlpha(p[i]) : 255);
    }
    return qRgba(int(o[0]), int(o[1]), int(o[2]), std::min(255, int(o[3])));
}

// Pieces of the model that can't be seen from anywhere outside, such as an engine or the inside of a head.
const std::vector<char>& Source::Data::hiddenPieces() const // (with the lock)
{
    if (!hidden.empty() || pieces == 0)
        return hidden;
    hidden.assign(size_t(pieces), 0);
    if (model->pixelated || pieces == 1)
        return hidden; // (what is empty there would have to let the light through)
    std::vector<std::vector<int>> of(static_cast<size_t>(pieces));
    for (size_t f = 0; f < faces.size(); ++f)
        of[size_t(piece[f])].push_back(int(f));
    const float reach = model->radius() * 4, step = model->radius() * 1e-4f;
    parallelRows(pieces, [&](int c) {
        const std::vector<int>& mine = of[size_t(c)];
        const size_t stride = std::max<size_t>(1, mine.size() / 60);
        bool out = false;
        for (size_t i = 0; i < mine.size() && !out; i += stride) {
            const Face& f = faces[size_t(mine[i])];
            const QVector3D a = model->points[f.v[0]], b = model->points[f.v[1]], d = model->points[f.v[2]];
            const QVector3D n = (Vec(b) - Vec(a)).cross(Vec(d) - Vec(a)).unit().q(), from = (a + b + d) / 3 + n * step;
            for (int r = 0; r < 48 && !out; ++r) { // evenly over the sphere
                const double z = 1 - (2 * r + 1) / 48., w = std::sqrt(1 - z * z), turn = r * 2.399963;
                const QVector3D way(float(w * std::cos(turn)), float(w * std::sin(turn)), float(z));
                out = QVector3D::dotProduct(way, n) > 0.05f && !geometry->ray(from, way, reach, true).valid();
            }
        }
        hidden[size_t(c)] = !out;
    });
    if (std::all_of(hidden.begin(), hidden.end(), [](char h) { return h; }))
        hidden.assign(size_t(pieces), 0);
    return hidden;
}

std::shared_ptr<const Mesh> Source::Data::mesh(int most, double small, bool leaveHidden, const Progress& progress) const
{
    const std::lock_guard<std::mutex> hold(lock);
    std::vector<char> leave(size_t(pieces), 0);
    int tooSmall = 0, inside = 0;
    if (leaveHidden)
        leave = hiddenPieces();
    inside = int(std::count(leave.begin(), leave.end(), 1));
    {
        std::vector<QVector3D> low(size_t(pieces), QVector3D(1e30f, 1e30f, 1e30f)), high(size_t(pieces), QVector3D(-1e30f, -1e30f, -1e30f));
        for (size_t f = 0; f < faces.size(); ++f)
            for (int v : faces[f].v)
                for (int a = 0; a < 3; ++a) {
                    low[size_t(piece[f])][a] = std::min(low[size_t(piece[f])][a], model->points[v][a]);
                    high[size_t(piece[f])][a] = std::max(high[size_t(piece[f])][a], model->points[v][a]);
                }
        for (size_t c = 0; c < leave.size(); ++c)
            if (!leave[c] && (high[c] - low[c]).length() < small) {
                leave[c] = 1;
                ++tooSmall;
            }
        if (std::all_of(leave.begin(), leave.end(), [](char h) { return h; })) {
            leave.assign(size_t(pieces), 0);
            tooSmall = inside = 0;
        }
    }
    const QByteArray key = QByteArray::number(most) + ' ' + QByteArray(leave.data(), qsizetype(leave.size()));
    for (const auto& k : kept)
        if (k.first == key)
            return k.second;
    auto out = std::make_shared<Mesh>();
    out->pieces = int(std::count(leave.begin(), leave.end(), 0));
    out->tooSmall = tooSmall;
    out->inside = inside;
    std::vector<int> name(size_t(model->points.size()), -1);
    for (size_t f = 0; f < faces.size(); ++f) {
        if (leave[size_t(piece[f])])
            continue;
        Face g = faces[f];
        for (int& v : g.v) {
            if (name[size_t(v)] < 0) {
                name[size_t(v)] = int(out->points.size());
                out->points.push_back(Vec(model->points[v]));
            }
            v = name[size_t(v)];
        }
        out->faces.push_back(g);
    }
    if (int(out->faces.size()) > most && !reduce(*out, most, progress))
        return nullptr;
    kept.insert(kept.begin(), {key, out});
    if (kept.size() > 6)
        kept.pop_back();
    return out;
}

// ------------------------------------------------------------------ the plan

Plan::Plan() : m(std::make_unique<Data>()) {}
Plan::~Plan() = default;
int Plan::sheets() const { return m->sheets; }

QRgb Plan::Data::paint(int f, double b, double c, double mmPerPixel, Finder& finder) const
{
    const Source::Data& s = source->data();
    const Face& face = faces[size_t(f)];
    const double a = 1 - b - c, unit = mmPerPixel / scale;
    QRgb k;
    if (face.orig >= 0) {
        const float u = float(face.at[0][0] * a + face.at[1][0] * b + face.at[2][0] * c), v = float(face.at[0][1] * a + face.at[1][1] * b + face.at[2][1] * c);
        k = s.colorAt(face.orig, u, v, unit);
    } else {
        const Vec p = points[size_t(face.v[0])] * a + points[size_t(face.v[1])] * b + points[size_t(face.v[2])] * c;
        const QVector3D at = p.q(), n = normals[size_t(f)].q();
        // Only places that look the same way: the other side of something thin has other paint.
        auto same = [&](int t) { return !s.empty[size_t(t)] && QVector3D::dotProduct(s.geometry->faceNormal(t), n) * (s.turned[size_t(t)] ? -1 : 1) > 0.1f; };
        ModelGeometry::Hit hit;
        if (finder.last >= 0) // (it can't be much farther than for the pixel next to it)
            hit = s.geometry->nearest(at, finder.last + float(unit) * 2, same);
        if (!hit.valid()) {
            const ModelGeometry::Hit any = s.geometry->nearest(at);
            hit = s.geometry->nearest(at, any.distance * 3 + s.model->radius() * 0.02f, same);
            if (!hit.valid())
                hit = any;
        }
        if (!hit.valid())
            return qRgb(255, 255, 255);
        finder.last = hit.distance;
        k = s.colorAt(hit.triangle, hit.b, hit.c, unit);
    }
    const int white = 255 - qAlpha(k); // paper shows where nothing is painted
    return white ? qRgb(std::min(255, qRed(k) + white), std::min(255, qGreen(k) + white), std::min(255, qBlue(k) + white)) : k;
}

void Plan::Data::paintPage(QImage& img, int page, double dpi) const
{
    const double k = dpi / 25.4, reach = kBleed + 1 / k;
    struct Near {
        float away = 1e9f;
        int face = -1;
    };
    const int w = img.width(), h = img.height();
    std::vector<Near> closestTo(size_t(w) * size_t(h));
    auto closest = [&](int f, const QPointF& p, double* b, double* c) { // the place of the triangle next to p, and how far
        const std::array<QPointF, 3>& t = flat[size_t(f)];
        const QPointF ab = t[1] - t[0], ac = t[2] - t[0], ap = p - t[0];
        const double d = cross(ab, ac);
        if (std::abs(d) > 1e-12) {
            *b = cross(ap, ac) / d;
            *c = cross(ab, ap) / d;
            if (*b >= 0 && *c >= 0 && *b + *c <= 1)
                return 0.;
        }
        double best = 1e300;
        for (int i = 0; i < 3; ++i) {
            const QPointF e = t[size_t((i + 1) % 3)] - t[size_t(i)];
            const double u = std::clamp(dot(p - t[size_t(i)], e) / std::max(1e-12, dot(e, e)), 0., 1.), away = length(p - t[size_t(i)] - e * u);
            if (away < best) {
                best = away;
                *b = i == 0 ? u : i == 1 ? 1 - u : 0;
                *c = i == 1 ? u : i == 2 ? 1 - u : 0;
            }
        }
        return best;
    };
    std::vector<int> mine;
    for (size_t f = 0; f < faces.size(); ++f)
        if (pieces[size_t(pieceOf[f])].page == page)
            mine.push_back(int(f));
    for (int f : mine) {
        const QRectF r = boundsOf(flat[size_t(f)].data(), 3).adjusted(-reach, -reach, reach, reach);
        const int x0 = std::max(0, int(r.left() * k)), x1 = std::min(w - 1, int(r.right() * k) + 1), y0 = std::max(0, int(r.top() * k)), y1 = std::min(h - 1, int(r.bottom() * k) + 1);
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                double b = 0, c = 0;
                const float away = float(closest(f, {(x + 0.5) / k, (y + 0.5) / k}, &b, &c));
                Near& n = closestTo[size_t(y) * size_t(w) + size_t(x)];
                if (away < n.away && away < reach)
                    n = {away, f};
            }
    }
    parallelRows(h, [&](int y) {
        QRgb* out = reinterpret_cast<QRgb*>(img.scanLine(y));
        Finder finder;
        int last = -1;
        for (int x = 0; x < w; ++x) {
            const Near& n = closestTo[size_t(y) * size_t(w) + size_t(x)];
            if (n.face < 0) {
                last = -1;
                continue;
            }
            if (last < 0 || pieceOf[size_t(last)] != pieceOf[size_t(n.face)])
                finder.last = -1;
            last = n.face;
            double b = 0, c = 0;
            closest(n.face, {(x + 0.5) / k, (y + 0.5) / k}, &b, &c);
            const QRgb p = paint(n.face, b, c, 1 / k, finder);
            const double cover = std::clamp((kBleed - n.away) * k + 0.5, 0., 1.);
            out[x] = cover >= 1 ? p | 0xff000000u : qPremultiply(qRgba(qRed(p), qGreen(p), qBlue(p), int(cover * 255)));
        }
    });
}

// ------------------------------------------------------------------ making it

class Maker {
public:
    Maker(Plan& plan, const QJsonObject& s, const Progress& progress) : m_plan(plan), d(*plan.m), m_s(s), m_progress(progress) {}
    bool run(const SourcePtr& source);
    static Plan* blank() { return new Plan; }

private:
    bool step(int v) const { return !m_progress || m_progress(v); }
    void splitLarge();
    void measure();
    void lay();
    bool join(int edge, bool level);
    bool coincide(int edge) const;
    void number();
    void glue();
    void outline();
    void label();
    bool pack();
    void move(Piece& p, const QTransform& t);
    double flatAngle(int face, int corner, bool forward) const;

    Plan& m_plan;
    Plan::Data& d;
    QJsonObject m_s;
    Progress m_progress;
    QSizeF m_room;   // for the parts on a page
    double m_tab = 6;
    int m_partFaces = 0;
    std::vector<QRectF> m_box; // of the pieces while they grow
    std::vector<QRectF> m_faceBox;
};

bool Maker::run(const SourcePtr& source)
{
    const Source::Data& in = source->data();
    d.source = source;
    d.title = m_s.value("title").toString();
    d.margin = std::clamp(m_s.value("margin").toDouble(10), 3., 40.);
    d.showFolds = m_s.value("folds").toBool(true);
    d.tabs = m_s.value("tabs").toBool(true);
    d.guide = m_s.value("guide").toBool(true);
    m_tab = d.tabs ? std::clamp(m_s.value("tab").toDouble(6), 2., 20.) : 0;
    m_partFaces = m_s.value("partFaces").toInt(0);
    const auto& papers = Craft::papers();
    const Craft::PaperSize& sheet = papers[size_t(std::clamp(m_s.value("paper").toInt(Craft::usualPaper()), 0, int(papers.size()) - 1))];
    m_plan.paper = m_s.value("lying").toBool() ? QSizeF(sheet.h, sheet.w) : QSizeF(sheet.w, sheet.h);
    m_room = QSizeF(m_plan.paper.width() - 2 * d.margin, m_plan.paper.height() - 2 * d.margin);
    d.scale = std::clamp(m_s.value("size").toDouble(200), 20., 3000.) / in.longest;

    const std::shared_ptr<const Mesh> mesh = in.mesh(std::clamp(m_s.value("faces").toInt(200), 8, 5000), m_s.value("small").toDouble(5) / d.scale, m_s.value("hidden").toBool(true),
                                                     [this](int v) { return step(v / 2); });
    if (!mesh || mesh->faces.empty() || !step(50))
        return false;
    d.points = mesh->points;
    d.faces = mesh->faces;
    m_plan.reduced = mesh->reduced;
    m_plan.pieces = mesh->pieces;
    m_plan.tooSmall = mesh->tooSmall;
    m_plan.inside = mesh->inside;
    m_plan.modelFaces = int(in.model->triangles.size());
    splitLarge();
    measure();
    lay();
    if (!step(70))
        return false;
    number();
    glue();
    outline();
    label();
    if (!step(75) || !pack())
        return false;

    // Now everything is where it stays.
    for (size_t e = 0; e < d.twin.size(); ++e)
        if (d.fold[e] && int(e) < d.twin[e])
            d.folds.push_back({QLineF(d.from(int(e)), d.to(int(e))), d.crease(int(e)), d.pieceOf[e / 3]});
    auto solid = std::make_shared<Model3d>();
    solid->materials.resize(1);
    solid->low = QVector3D(1e30f, 1e30f, 1e30f);
    solid->high = -solid->low;
    for (const Vec& p : d.points)
        solid->points << (p * d.scale).q();
    for (size_t f = 0; f < d.faces.size(); ++f) {
        Model3d::Triangle t;
        for (int k = 0; k < 3; ++k) {
            t.v[k] = d.faces[f].v[k];
            const QVector3D& p = solid->points[t.v[k]];
            for (int a = 0; a < 3; ++a) {
                solid->low[a] = std::min(solid->low[a], p[a]);
                solid->high[a] = std::max(solid->high[a], p[a]);
            }
            solid->normals << d.normals[f].q();
            solid->uvs << QVector2D(0, 0);
        }
        solid->triangles << t;
    }
    d.solid = solid;
    const QVector3D box = solid->high - solid->low;
    m_plan.size[0] = box.x();
    m_plan.size[1] = box.y();
    m_plan.size[2] = box.z();
    m_plan.parts = int(d.pieces.size());
    m_plan.pages = d.sheets + (d.guide ? 1 : 0);
    return step(100);
}

// A face larger than the paper is cut in two, together with the one on the other side of the cut.
void Maker::splitLarge()
{
    const QSizeF room(m_room.width() - 2 * m_tab - 1, m_room.height() - 2 * m_tab - 1);
    for (int round = 0; round < 40; ++round) {
        const std::vector<int> twin = twinsOf(d.faces, false);
        const size_t n = d.faces.size();
        std::vector<char> busy(n, 0);
        bool any = false;
        for (size_t f = 0; f < n && d.faces.size() < size_t(kMostFaces); ++f) {
            if (busy[f])
                continue;
            const Face t = d.faces[f];
            double l[3];
            for (int k = 0; k < 3; ++k)
                l[k] = (d.points[size_t(t.v[(k + 1) % 3])] - d.points[size_t(t.v[k])]).length() * d.scale;
            const int k = int(std::max_element(l, l + 3) - l);
            if (l[k] < std::min(room.width(), room.height()))
                continue;
            const double x = (l[k] * l[k] + l[(k + 2) % 3] * l[(k + 2) % 3] - l[(k + 1) % 3] * l[(k + 1) % 3]) / (2 * l[k]);
            const double y = std::sqrt(std::max(0., l[(k + 2) % 3] * l[(k + 2) % 3] - x * x));
            if (fits({{0, 0}, {l[k], 0}, {x, y}}, room))
                continue;
            const int other = twin[f * 3 + size_t(k)];
            any = true;
            if (other >= 0 && busy[size_t(other / 3)])
                continue; // (next time)
            const int mid = int(d.points.size());
            d.points.push_back((d.points[size_t(t.v[k])] + d.points[size_t(t.v[(k + 1) % 3])]) * 0.5);
            for (const int e : {int(f) * 3 + k, other}) {
                if (e < 0)
                    continue;
                Face &a = d.faces[size_t(e / 3)], b = a;
                const int i = e % 3, j = (i + 1) % 3;
                a.v[j] = b.v[i] = mid;
                for (int c = 0; c < 2; ++c)
                    a.at[j][c] = b.at[i][c] = (a.at[i][c] + b.at[j][c]) / 2;
                busy[size_t(e / 3)] = 1;
                d.faces.push_back(b);
            }
        }
        if (!any)
            break;
    }
}

void Maker::measure()
{
    const size_t n = d.faces.size();
    d.twin = twinsOf(d.faces, false);
    d.normals.resize(n);
    for (size_t f = 0; f < n; ++f) {
        const Vec a = d.points[size_t(d.faces[f].v[0])];
        d.normals[f] = (d.points[size_t(d.faces[f].v[1])] - a).cross(d.points[size_t(d.faces[f].v[2])] - a).unit();
    }
    d.bend.assign(n * 3, 0);
    d.fold.assign(n * 3, 0);
    for (size_t e = 0; e < n * 3; ++e) {
        const int o = d.twin[e];
        if (o < 0)
            continue;
        const Vec &a = d.normals[e / 3], &b = d.normals[size_t(o / 3)];
        const Vec along = (d.points[size_t(d.faces[e / 3].v[(e % 3 + 1) % 3])] - d.points[size_t(d.faces[e / 3].v[e % 3])]).unit();
        d.bend[e] = std::atan2(a.cross(b).dot(along), a.dot(b));
    }
    // Flat faces, as they are seen: what lies in one plane is one.
    std::vector<char> seen(n, 0);
    for (size_t f = 0; f < n; ++f) {
        if (seen[f])
            continue;
        ++m_plan.faces;
        std::vector<int> stack = {int(f)};
        seen[f] = 1;
        while (!stack.empty()) {
            const int g = stack.back();
            stack.pop_back();
            for (int k = 0; k < 3; ++k)
                if (const int o = d.twin[size_t(g * 3 + k)]; o >= 0 && !seen[size_t(o / 3)] && d.normals[f].dot(d.normals[size_t(o / 3)]) > std::cos(kFlat)) {
                    seen[size_t(o / 3)] = 1;
                    stack.push_back(o / 3);
                }
        }
    }
    quint64 h = 1469598103934665603ull;
    auto mix = [&h](quint64 v) { h = (h ^ v) * 1099511628211ull; };
    for (const Face& f : d.faces)
        for (int v : f.v)
            mix(quint64(v));
    for (const Vec& p : d.points)
        for (double v : {p.x, p.y, p.z})
            mix(quint64(std::llround(v * 1000 / d.source->data().longest)));
    m_plan.shape = h & 0xffffffffffffull; // (so that a number in JSON can hold it)
}

// Joins the two parts on both sides of an edge, if they lie flat beside each other then and still fit on the paper.
bool Maker::join(int e, bool level)
{
    const int o = d.twin[size_t(e)];
    if (o < 0)
        return false;
    int a = d.pieceOf[size_t(e / 3)], b = d.pieceOf[size_t(o / 3)];
    if (a == b)
        return false;
    int ea = e, eb = o;
    if (d.pieces[size_t(a)].faces.size() < d.pieces[size_t(b)].faces.size()) {
        std::swap(a, b);
        std::swap(ea, eb);
    }
    Piece &pa = d.pieces[size_t(a)], &pb = d.pieces[size_t(b)];
    // b's edge runs the other way on the same line.
    const QPointF to = d.to(ea), was = d.from(eb), way = d.from(ea) - to, old = d.to(eb) - was;
    const double l = std::max(1e-12, length(way) * length(old)), c = dot(old, way) / l, s = cross(old, way) / l;
    auto place = [&](const QPointF& p) {
        const QPointF q = p - was;
        return to + QPointF(q.x() * c - q.y() * s, q.x() * s + q.y() * c);
    };
    std::vector<std::array<QPointF, 3>> moved(pb.faces.size());
    std::vector<QRectF> boxes(pb.faces.size());
    QRectF all;
    for (size_t i = 0; i < pb.faces.size(); ++i) {
        for (size_t k = 0; k < 3; ++k)
            moved[i][k] = place(d.flat[size_t(pb.faces[i])][k]);
        boxes[i] = boundsOf(moved[i].data(), 3);
        all = i ? all.united(boxes[i]) : boxes[i];
    }
    const QRectF both = all.united(m_box[size_t(a)]);
    const QSizeF room(m_room.width() - 2 * m_tab, m_room.height() - 2 * m_tab);
    if (both.width() > room.width() || both.height() > room.height()) {
        std::vector<QPointF> points;
        points.reserve((pa.faces.size() + pb.faces.size()) * 3);
        for (int f : pa.faces)
            points.insert(points.end(), d.flat[size_t(f)].begin(), d.flat[size_t(f)].end());
        for (const auto& t : moved)
            points.insert(points.end(), t.begin(), t.end());
        if (!fits(points, room))
            return false;
    }
    const double e2 = kTouch;
    for (int f : pa.faces) {
        const QRectF& r = m_faceBox[size_t(f)];
        if (r.right() < all.left() || r.left() > all.right() || r.bottom() < all.top() || r.top() > all.bottom())
            continue;
        for (size_t i = 0; i < moved.size(); ++i) {
            const QRectF& q = boxes[i];
            if (r.right() - e2 < q.left() || r.left() + e2 > q.right() || r.bottom() - e2 < q.top() || r.top() + e2 > q.bottom())
                continue;
            if (overlap(d.flat[size_t(f)].data(), 3, moved[i].data(), 3, e2))
                return false;
        }
    }
    for (size_t i = 0; i < pb.faces.size(); ++i) {
        const int f = pb.faces[i];
        d.flat[size_t(f)] = moved[i];
        m_faceBox[size_t(f)] = boxes[i];
        d.pieceOf[size_t(f)] = a;
        pa.faces.push_back(f);
    }
    m_box[size_t(a)] = both;
    pa.flats += pb.flats - (level ? 1 : 0);
    pb.faces.clear();
    d.fold[size_t(e)] = d.fold[size_t(o)] = 1;
    return true;
}

bool Maker::coincide(int e) const
{
    const int o = d.twin[size_t(e)];
    return o >= 0 && d.pieceOf[size_t(e / 3)] == d.pieceOf[size_t(o / 3)] && length(d.from(e) - d.to(o)) < kTouch && length(d.to(e) - d.from(o)) < kTouch;
}

void Maker::lay()
{
    const int n = int(d.faces.size());
    d.flat.resize(size_t(n));
    d.pieceOf.resize(size_t(n));
    d.pieces.resize(size_t(n));
    m_box.resize(size_t(n));
    m_faceBox.resize(size_t(n));
    for (int f = 0; f < n; ++f) {
        const Vec a = d.points[size_t(d.faces[size_t(f)].v[0])], b = (d.points[size_t(d.faces[size_t(f)].v[1])] - a) * d.scale, c = (d.points[size_t(d.faces[size_t(f)].v[2])] - a) * d.scale;
        const double l = b.length(), x = l > 1e-12 ? c.dot(b) / l : 0, y = std::sqrt(std::max(0., c.dot(c) - x * x));
        d.flat[size_t(f)] = {QPointF(0, 0), QPointF(l, 0), QPointF(x, -y)}; // seen from outside; y goes down on paper
        d.pieceOf[size_t(f)] = f;
        d.pieces[size_t(f)].faces = {f};
        m_box[size_t(f)] = m_faceBox[size_t(f)] = boundsOf(d.flat[size_t(f)].data(), 3);
    }
    std::vector<char> never(size_t(n) * 3, 0);
    const bool byHand = m_s.contains("joins") && quint64(m_s.value("shape").toDouble()) == m_plan.shape;
    if (byHand) {
        for (const QJsonValue& v : m_s.value("cuts").toArray())
            if (const int e = v.toInt(-1); e >= 0 && e < n * 3 && d.twin[size_t(e)] >= 0) {
                never[size_t(e)] = never[size_t(d.twin[size_t(e)])] = 1;
                d.cutByHand.push_back(e);
            }
        std::vector<int> wait;
        for (const QJsonValue& v : m_s.value("joins").toArray())
            if (const int e = v.toInt(-1); e >= 0 && e < n * 3 && !join(e, d.crease(e) == Level) && !coincide(e))
                wait.push_back(e);
        for (int e : wait)
            m_plan.refused += !coincide(e);
    } else {
        // What lies in one plane first, then the longest edges, rather those that are hardly bent: they are the easiest to
        // fold, and cutting there would show the most.
        struct Edge {
            double worth;
            int e;
            bool level;
        };
        std::vector<Edge> edges;
        double sum = 0;
        for (int e = 0; e < n * 3; ++e)
            if (d.twin[size_t(e)] > e)
                edges.push_back({length(d.to(e) - d.from(e)), e, d.crease(e) == Level});
        for (const Edge& e : edges)
            sum += e.worth;
        const double mean = std::max(1e-9, sum / std::max<size_t>(1, edges.size()));
        for (Edge& e : edges)
            e.worth = e.worth / mean - 0.6 * std::abs(d.bend[size_t(e.e)]) / kPi + (e.level ? 1e6 : 0);
        std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b) { return a.worth != b.worth ? a.worth > b.worth : a.e < b.e; });
        for (const Edge& e : edges) {
            const Piece &a = d.pieces[size_t(d.pieceOf[size_t(e.e / 3)])], &b = d.pieces[size_t(d.pieceOf[size_t(d.twin[size_t(e.e)] / 3)])];
            if (e.level || m_partFaces <= 0 || a.flats + b.flats <= m_partFaces)
                join(e.e, e.level);
        }
    }
    // Neighbors that came to lie side by side without being joined need no cut either.
    for (int e = 0; e < n * 3; ++e)
        if (!d.fold[size_t(e)] && !never[size_t(e)] && coincide(e))
            d.fold[size_t(e)] = d.fold[size_t(d.twin[size_t(e)])] = 1;
    for (int e = 0; e < n * 3; ++e)
        if (never[size_t(e)])
            d.fold[size_t(e)] = 0;
    std::vector<Piece> keep;
    for (Piece& p : d.pieces)
        if (!p.faces.empty()) {
            std::sort(p.faces.begin(), p.faces.end());
            for (int f : p.faces)
                d.pieceOf[size_t(f)] = int(keep.size());
            keep.push_back(std::move(p));
        }
    d.pieces = std::move(keep);
}

// The largest part is number 1, and every next one is glued to those before it.
void Maker::number()
{
    const size_t n = d.pieces.size();
    std::vector<double> area(n, 0), contact(n, 0);
    for (size_t f = 0; f < d.faces.size(); ++f)
        area[size_t(d.pieceOf[f])] += std::abs(cross(d.flat[f][1] - d.flat[f][0], d.flat[f][2] - d.flat[f][0])) / 2;
    std::vector<char> done(n, 0);
    std::vector<int> order;
    for (size_t i = 0; i < n; ++i) {
        size_t best = n;
        for (size_t c = 0; c < n; ++c)
            if (!done[c] && (best == n || std::make_pair(contact[c], area[c]) > std::make_pair(contact[best], area[best])))
                best = c;
        done[best] = 1;
        order.push_back(int(best));
        for (int f : d.pieces[best].faces)
            for (int k = 0; k < 3; ++k)
                if (const int o = d.twin[size_t(f * 3 + k)]; o >= 0)
                    contact[size_t(d.pieceOf[size_t(o / 3)])] += length(d.to(f * 3 + k) - d.from(f * 3 + k));
    }
    std::vector<Piece> sorted(n);
    for (size_t i = 0; i < n; ++i) {
        sorted[i] = std::move(d.pieces[size_t(order[i])]);
        sorted[i].number = int(i) + 1;
        for (int f : sorted[i].faces)
            d.pieceOf[size_t(f)] = int(i);
    }
    d.pieces = std::move(sorted);
}

// How wide the surface goes on in one plane at a corner, starting at the edge that leaves it (forward) or arrives there.
double Maker::flatAngle(int f, int corner, bool forward) const
{
    double sum = 0;
    for (int i = 0; i < 12; ++i) {
        const auto& t = d.flat[size_t(f)];
        const QPointF a = t[size_t((corner + 1) % 3)] - t[size_t(corner)], b = t[size_t((corner + 2) % 3)] - t[size_t(corner)];
        sum += std::abs(std::atan2(cross(a, b), dot(a, b)));
        const int e = f * 3 + (forward ? (corner + 2) % 3 : corner), o = d.twin[size_t(e)];
        if (o < 0 || d.crease(e) != Level)
            break;
        f = o / 3;
        corner = forward ? o % 3 : (o % 3 + 1) % 3;
    }
    return sum;
}

// Glue tabs: every cut edge gets one, on the side where more of it finds room, and a number on both sides.
void Maker::glue()
{
    struct Pair {
        double length;
        int e;
    };
    std::vector<Pair> pairs;
    for (size_t e = 0; e < d.twin.size(); ++e)
        if (d.twin[e] > int(e) && !d.fold[e])
            pairs.push_back({length(d.to(int(e)) - d.from(int(e))), int(e)});
    m_plan.glued = int(pairs.size());
    if (!d.tabs)
        return;
    std::sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) { return a.length != b.length ? a.length > b.length : a.e < b.e; });
    auto tabFor = [&](int e, Tab* out) { // how much paper it gets, mm²; 0 = no room
        const int o = d.twin[size_t(e)];
        const Piece& mine = d.pieces[size_t(d.pieceOf[size_t(e / 3)])];
        const QPointF p = d.from(e), q = d.to(e), u = (q - p) / std::max(1e-9, length(q - p)), n(-u.y(), u.x());
        const double l = length(q - p);
        if (l < 2)
            return 0.;
        // It must hide behind the face it is glued to.
        const double narrow = 3 * kPi / 180, usual = 50 * kPi / 180;
        const double wideP = std::min(usual, flatAngle(o / 3, (o % 3 + 1) % 3, false) - narrow), wideQ = std::min(usual, flatAngle(o / 3, o % 3, true) - narrow);
        if (wideP < 0.09 || wideQ < 0.09)
            return 0.;
        double deep = 0;
        {
            const auto& t = d.flat[size_t(o / 3)];
            const QPointF a = d.from(o), b = d.to(o);
            std::vector<int> group = {o / 3};
            std::vector<std::array<QPointF, 3>> at = {t};
            for (size_t i = 0; i < group.size() && group.size() < 24; ++i)
                for (int k = 0; k < 3; ++k) {
                    const int s = group[i] * 3 + k, w = d.twin[size_t(s)];
                    if (w >= 0 && d.crease(s) == Level && std::find(group.begin(), group.end(), w / 3) == group.end() && d.fold[size_t(s)]) {
                        group.push_back(w / 3);
                        at.push_back(d.flat[size_t(w / 3)]);
                    }
                }
            for (const auto& g : at)
                for (const QPointF& c : g)
                    deep = std::max(deep, std::abs(cross(b - a, c - a)) / std::max(1e-9, l));
        }
        double best = 0;
        for (const double size : {1., 0.75, 0.55, 0.38})
            for (const double steep : {1., 0.6, 0.35}) {
                const double ap = wideP * steep, aq = wideQ * steep, inset = 1 / std::tan(ap) + 1 / std::tan(aq);
                const double h = std::min({m_tab * size, deep * 0.85, l * 0.8 / inset});
                const double area = h * (l - h * inset / 2);
                if (h < 1.5 || area <= best)
                    continue;
                Tab t;
                t.edge = e;
                t.crease = d.crease(e);
                t.p[0] = p;
                t.p[1] = p + u * (h / std::tan(ap)) + n * h;
                t.p[2] = q - u * (h / std::tan(aq)) + n * h;
                t.p[3] = q;
                const QRectF r = boundsOf(t.p, 4);
                bool free = true;
                for (int f : mine.faces) {
                    if (m_faceBox[size_t(f)].intersects(r) && overlap(t.p, 4, d.flat[size_t(f)].data(), 3, kTouch)) {
                        free = false;
                        break;
                    }
                }
                for (size_t i = 0; i < mine.tabs.size() && free; ++i)
                    free = !overlap(t.p, 4, mine.tabs[i].p, 4, kTouch);
                if (free) {
                    best = area;
                    *out = t;
                }
            }
        return best;
    };
    for (const Pair& p : pairs) {
        const int o = d.twin[size_t(p.e)];
        Tab a, b;
        const double va = tabFor(p.e, &a), vb = tabFor(o, &b);
        if (va <= 0 && vb <= 0)
            continue;
        Piece &pa = d.pieces[size_t(d.pieceOf[size_t(p.e / 3)])], &pb = d.pieces[size_t(d.pieceOf[size_t(o / 3)])];
        const bool first = std::abs(va - vb) < 0.02 * std::max(va, vb) ? pa.number <= pb.number : va > vb;
        (first ? pa : pb).tabs.push_back(first ? a : b);
    }
}

// The lines to cut, once around every part.
void Maker::outline()
{
    const int n = int(d.twin.size());
    std::vector<char> done(size_t(n), 0);
    std::vector<const Tab*> tab(size_t(n), nullptr);
    for (const Piece& p : d.pieces)
        for (const Tab& t : p.tabs)
            tab[size_t(t.edge)] = &t;
    for (int e = 0; e < n; ++e) {
        if (d.fold[size_t(e)] || done[size_t(e)])
            continue;
        QPolygonF line;
        int at = e, guard = 0;
        do {
            done[size_t(at)] = 1;
            line << d.from(at);
            if (const Tab* t = tab[size_t(at)])
                line << t->p[1] << t->p[2];
            at = at / 3 * 3 + (at % 3 + 1) % 3;
            while (d.fold[size_t(at)] && ++guard < n * 2) {
                at = d.twin[size_t(at)];
                at = at / 3 * 3 + (at % 3 + 1) % 3;
            }
        } while (at != e && !done[size_t(at)] && ++guard < n * 2);
        d.pieces[size_t(d.pieceOf[size_t(e / 3)])].cuts.push_back(line);
    }
}

void Maker::label()
{
    const int how = m_s.value("numbers").toInt(0);
    std::vector<const Tab*> tab(d.twin.size(), nullptr);
    for (const Piece& p : d.pieces)
        for (const Tab& t : p.tabs)
            tab[size_t(t.edge)] = &t;
    auto dark = [&](int f, const QPointF& at) {
        const auto& t = d.flat[size_t(f)];
        const double a = cross(t[1] - t[0], t[2] - t[0]);
        if (std::abs(a) < 1e-9)
            return false;
        Plan::Data::Finder finder;
        const QRgb k = d.paint(f, std::clamp(cross(at - t[0], t[2] - t[0]) / a, 0., 1.), std::clamp(cross(t[1] - t[0], at - t[0]) / a, 0., 1.), 1.5, finder);
        return qGray(k) < 110;
    };
    auto free = [&](const Piece& p, const QPointF* box, int n) {
        const QRectF r = boundsOf(box, n);
        for (int f : p.faces)
            if (m_faceBox[size_t(f)].intersects(r) && overlap(box, n, d.flat[size_t(f)].data(), 3, 0.01))
                return false;
        for (const Tab& t : p.tabs)
            if (overlap(box, n, t.p, 4, 0.01))
                return false;
        return true;
    };
    if (how != 2) {
        int next = 0;
        std::vector<int> name(d.twin.size(), 0);
        for (Piece& p : d.pieces)
            for (int f : p.faces)
                for (int k = 0; k < 3; ++k) {
                    const int e = f * 3 + k, o = d.twin[size_t(e)];
                    if (o < 0 || d.fold[size_t(e)])
                        continue;
                    if (!name[size_t(e)])
                        name[size_t(e)] = name[size_t(o)] = ++next;
                    Mark m;
                    m.text = QString::number(name[size_t(e)]);
                    const QPointF a = d.from(e), b = d.to(e), u = (b - a) / std::max(1e-9, length(b - a)), out(-u.y(), u.x()), mid = (a + b) / 2;
                    const double l = length(b - a), wide = 0.85 * m.text.size(); // for each mm of height
                    m.angle = std::atan2(u.y(), u.x());
                    if (const Tab* t = tab[size_t(e)]) {
                        const double h = cross(u, t->p[1] - t->p[0]), top = length(t->p[2] - t->p[1]);
                        m.height = std::min({2.6, h * 0.62, (top + l) / 2 * 0.8 / wide});
                        m.at = (t->p[0] + t->p[1] + t->p[2] + t->p[3]) / 4 + out * (kBleed * 0.3);
                    } else {
                        m.height = std::min(2.2, l * 0.6 / wide);
                        const QPointF beside = mid + out * (m.height / 2 + 0.7 + (how == 1 ? kBleed : 0));
                        const QPointF w = u * (m.height * wide / 2 + 0.2), h = out * (m.height / 2 + 0.2);
                        const QPointF box[4] = {beside - w - h, beside + w - h, beside + w + h, beside - w + h};
                        if (how == 1 && free(p, box, 4)) {
                            m.at = beside;
                        } else {
                            // Inside, where the triangle is wide enough.
                            const double tall = std::abs(cross(b - a, d.flat[size_t(f)][size_t((k + 2) % 3)] - a)) / std::max(1e-9, l);
                            const double most = l > 0 && tall > 0 ? (l - 1) / (wide + l / tall * 1.25) : 0;
                            m.height = std::min(2.2, most);
                            const QPointF apex = d.flat[size_t(f)][size_t((k + 2) % 3)];
                            const double up = 0.5 + m.height / 2;
                            m.at = mid + (apex - mid) * (up / std::max(1e-9, tall));
                            m.over = f;
                            m.light = m.height > 1 && dark(f, m.at);
                        }
                    }
                    if (m.height < 1)
                        continue;
                    p.marks.push_back(m);
                }
    }
    // The number of the part stands beside it, where there is room close by.
    for (Piece& p : d.pieces) {
        Mark m;
        m.part = true;
        m.text = QString::number(p.number);
        m.height = 3;
        const double w = 2.6 + 1.3 * m.text.size(), h = 3;
        double best = 1e300;
        for (const QPolygonF& line : p.cuts)
            for (int i = 0; i < line.size(); ++i) {
                const QPointF a = line[i], b = line[(i + 1) % line.size()], u = (b - a) / std::max(1e-9, length(b - a)), out(-u.y(), u.x());
                for (const double t : {0.5, 0.15, 0.85})
                    for (const double away : {std::max(w, h) + kBleed + 0.3, std::max(w, h) + kBleed + 5}) {
                        const QPointF at = a + (b - a) * t + out * away;
                        const QPointF box[4] = {at + QPointF(-w, -w), at + QPointF(w, -w), at + QPointF(w, w), at + QPointF(-w, w)}; // (turned later)
                        // Rather in a gap of the part than sticking out.
                        const QRectF all = boundsOf(line.constData(), int(line.size())), with = all.united(boundsOf(box, 4));
                        const double worse = with.width() * with.height() - all.width() * all.height() + away;
                        if (worse < best && free(p, box, 4)) {
                            best = worse;
                            m.at = at;
                        }
                    }
            }
        if (best < 1e300)
            p.marks.push_back(m);
    }
}

void Maker::move(Piece& p, const QTransform& t)
{
    const double turn = std::atan2(t.m12(), t.m11());
    for (int f : p.faces)
        for (QPointF& q : d.flat[size_t(f)])
            q = t.map(q);
    for (Tab& b : p.tabs)
        for (QPointF& q : b.p)
            q = t.map(q);
    for (QPolygonF& line : p.cuts)
        line = t.map(line);
    for (Mark& m : p.marks) {
        m.at = t.map(m.at);
        m.angle = m.part ? 0 : m.angle + turn;
        // Never upside down.
        while (m.angle > kPi / 2 + 0.01)
            m.angle -= kPi;
        while (m.angle < -kPi / 2 + 0.01)
            m.angle += kPi;
    }
    p.box = t.map(QPolygonF(p.box)).boundingRect();
}

// Lays the parts out on pages: each goes to the first gap where its real outline finds room, the largest ones first.
bool Maker::pack()
{
    const double cell = std::max(1.5, std::max(m_room.width(), m_room.height()) / 250);
    constexpr int kWords = 5;
    using Row = std::array<quint64, kWords>;
    const int wide = std::min(kWords * 64, int(m_room.width() / cell)), high = int(m_room.height() / cell);
    struct Shape {
        std::vector<Row> rows;
        int w = 0, h = 0;
        double angle = 0;
        QPointF corner; // of the turned part, in mm
        qint64 cells = 0;
    };
    struct Page {
        std::vector<Row> rows;
        qint64 left = 0;
        double used = 0;
    };
    std::vector<Page> pages;
    std::vector<double> area(d.pieces.size(), 0);
    std::vector<std::vector<QPolygonF>> outer(d.pieces.size());
    for (size_t i = 0; i < d.pieces.size(); ++i) {
        const Piece& p = d.pieces[i];
        for (const QPolygonF& c : p.cuts)
            outer[i].push_back(c);
        for (const Mark& m : p.marks)
            if (m.part || m.over < 0) {
                const double r = m.part ? 2.6 + 1.3 * m.text.size() : m.height * 0.5 * std::max(1., 0.8 * m.text.size());
                outer[i].push_back(QPolygonF(QVector<QPointF>{m.at + QPointF(-r, -r), m.at + QPointF(r, -r), m.at + QPointF(r, r), m.at + QPointF(-r, r)}));
            }
        std::vector<QPointF> all;
        for (const QPolygonF& c : outer[i])
            all.insert(all.end(), c.begin(), c.end());
        const QSizeF s = turnedSize(all, 0);
        area[i] = s.width() * s.height();
    }
    std::vector<int> order(d.pieces.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return area[size_t(a)] > area[size_t(b)]; });
    int done = 0;
    for (int i : order) {
        if (!step(75 + 24 * done++ / int(order.size())))
            return false;
        Piece& p = d.pieces[size_t(i)];
        std::vector<QPointF> all;
        for (const QPolygonF& c : outer[size_t(i)])
            all.insert(all.end(), c.begin(), c.end());
        // Upright boxes that are small, and four ways to put each.
        std::vector<std::pair<double, double>> ways;
        for (int a = 0; a < 36; ++a) {
            const double angle = a * kPi / 36;
            const QSizeF s = turnedSize(all, angle);
            ways.push_back({s.width() * s.height(), angle});
        }
        std::sort(ways.begin(), ways.end());
        std::vector<Shape> shapes;
        for (const auto& [box, way] : ways) {
            if (shapes.size() >= 4)
                break;
            for (int q = 0; q < 4; ++q) {
                const double angle = way + q * kPi / 2;
                const QSizeF s = turnedSize(all, angle);
                if (s.width() > m_room.width() + 0.01 || s.height() > m_room.height() + 0.01)
                    continue;
                Shape o;
                o.angle = angle;
                const QTransform t = QTransform().rotateRadians(angle);
                QPainterPath path;
                path.setFillRule(Qt::WindingFill);
                for (const QPolygonF& c : outer[size_t(i)]) {
                    path.addPolygon(t.map(c));
                    path.closeSubpath();
                }
                o.corner = path.boundingRect().topLeft();
                o.w = std::min(wide, int(std::ceil(s.width() / cell)));
                o.h = std::min(high, int(std::ceil(s.height() / cell)));
                QImage mask(o.w, o.h, QImage::Format_Grayscale8);
                mask.fill(0);
                {
                    QPainter paint(&mask);
                    paint.setPen(QPen(Qt::white, (kGap + cell * 1.5) / cell));
                    paint.setBrush(Qt::white);
                    paint.scale(o.w / (s.width() / cell), o.h / (s.height() / cell));
                    paint.drawPath(QTransform().scale(1 / cell, 1 / cell).map(path.translated(-o.corner)));
                }
                o.rows.assign(size_t(o.h), Row{});
                for (int y = 0; y < o.h; ++y)
                    for (int x = 0; x < o.w; ++x)
                        if (mask.constScanLine(y)[x]) {
                            o.rows[size_t(y)][size_t(x / 64)] |= quint64(1) << (x % 64);
                            ++o.cells;
                        }
                shapes.push_back(std::move(o));
            }
        }
        if (shapes.empty()) { // its number stands in the way, or a tab: then without them it fits
            if (std::any_of(p.marks.begin(), p.marks.end(), [](const Mark& m) { return m.part; })) {
                p.marks.erase(std::remove_if(p.marks.begin(), p.marks.end(), [](const Mark& m) { return m.part; }), p.marks.end());
                outer[size_t(i)].resize(p.cuts.size());
                // (Once more, as the only one of its kind.)
                Shape o;
                double least = 1e300;
                std::vector<QPointF> rest;
                for (const QPolygonF& c : outer[size_t(i)])
                    rest.insert(rest.end(), c.begin(), c.end());
                for (int a = 0; a < 72; ++a) {
                    const QSizeF s = turnedSize(rest, a * kPi / 72);
                    const double over = std::max(s.width() - m_room.width(), s.height() - m_room.height());
                    if (over < least) {
                        least = over;
                        o.angle = a * kPi / 72;
                    }
                }
                const QTransform t = QTransform().rotateRadians(o.angle);
                QRectF b;
                for (const QPolygonF& c : outer[size_t(i)])
                    b = b.united(t.map(c).boundingRect());
                o.corner = b.topLeft();
                o.w = wide;
                o.h = high;
                Row full;
                full.fill(~quint64(0));
                o.rows.assign(size_t(high), full);
                o.cells = qint64(wide) * high;
                shapes.push_back(std::move(o));
            }
        }
        if (shapes.empty())
            continue;
        int bestPage = -1, bx = 0, by = 0;
        const Shape* best = nullptr;
        for (size_t g = 0; g <= pages.size() && !best; ++g) {
            if (g == pages.size())
                pages.push_back({std::vector<Row>(size_t(high), Row{}), qint64(wide) * high, 0});
            const Page& page = pages[g];
            if (page.left < shapes.front().cells / 2)
                continue;
            int lowest = 1 << 30;
            for (const Shape& s : shapes) {
                bool found = false;
                for (int y = 0; y + s.h <= high && !found && (y + s.h) * 1000 <= lowest; ++y)
                    for (int x = 0; x + s.w <= wide; ++x) {
                        const int word = x / 64, bit = x % 64;
                        bool hit = false;
                        for (int r = 0; r < s.h && !hit; ++r) {
                            const Row &a = page.rows[size_t(y + r)], &b = s.rows[size_t(r)];
                            for (int k = 0; k * 64 < s.w && !hit; ++k) {
                                quint64 there = k + word < kWords ? a[size_t(k + word)] >> bit : 0;
                                if (bit && k + word + 1 < kWords)
                                    there |= a[size_t(k + word + 1)] << (64 - bit);
                                hit = there & b[size_t(k)];
                            }
                        }
                        if (hit)
                            continue;
                        found = true;
                        if (const int v = (y + s.h) * 1000 + x + s.w; v < lowest) {
                            lowest = v;
                            best = &s;
                            bestPage = int(g);
                            bx = x;
                            by = y;
                        }
                        break;
                    }
            }
            if (!best && page.left == qint64(wide) * high)
                break; // (doesn't happen: it fits on an empty page)
        }
        if (!best)
            continue;
        Page& page = pages[size_t(bestPage)];
        for (int r = 0; r < best->h; ++r)
            for (int k = 0; k * 64 < best->w; ++k) {
                const quint64 v = best->rows[size_t(r)][size_t(k)];
                const int word = bx / 64, bit = bx % 64;
                if (k + word < kWords)
                    page.rows[size_t(by + r)][size_t(k + word)] |= v << bit;
                if (bit && k + word + 1 < kWords)
                    page.rows[size_t(by + r)][size_t(k + word + 1)] |= v >> (64 - bit);
            }
        page.left -= best->cells;
        page.used = std::max(page.used, (by + best->h) * cell);
        p.page = bestPage;
        const double free = std::max(0., m_room.width() - best->w * cell), spare = std::max(0., m_room.height() - best->h * cell);
        const QPointF to(d.margin + std::min(bx * cell, free), d.margin + std::min(by * cell, spare));
        move(p, QTransform().rotateRadians(best->angle) * QTransform::fromTranslate(to.x() - best->corner.x(), to.y() - best->corner.y()));
    }
    // Pages in the order in which their parts are needed.
    std::vector<int> first(pages.size(), 1 << 30), rank(pages.size()), place(pages.size());
    for (const Piece& p : d.pieces)
        if (p.page >= 0)
            first[size_t(p.page)] = std::min(first[size_t(p.page)], p.number);
    std::iota(rank.begin(), rank.end(), 0);
    std::sort(rank.begin(), rank.end(), [&](int a, int b) { return first[size_t(a)] < first[size_t(b)]; });
    for (size_t i = 0; i < rank.size(); ++i)
        place[size_t(rank[i])] = int(i);
    for (Piece& p : d.pieces)
        if (p.page >= 0)
            p.page = place[size_t(p.page)];
    d.sheets = int(pages.size());
    return true;
}

// ------------------------------------------------------------------ drawing it

namespace {

constexpr QRgb kInk = 0xff202020;

void drawPath(QPainter& p, const QPainterPath& path, const QColor& color, bool halo, bool lightHalo = true)
{
    if (halo) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(lightHalo ? QColor(255, 255, 255, 150) : QColor(0, 0, 0, 90), 0.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);
    }
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawPath(path);
}

void drawCrease(QPainter& p, const QLineF& line, int crease)
{
    const double l = line.length();
    if (l < 0.3)
        return;
    // Dashes are laid out by hand, so that every line starts and ends with one.
    const std::vector<double> pattern = crease == Away ? std::vector<double>{2.2, 1.1} : std::vector<double>{3, 0.9, 0.35, 0.9};
    double period = 0;
    for (double v : pattern)
        period += v;
    const double k = l > pattern[0] ? (l - pattern[0]) / (std::max(1., std::round((l - pattern[0]) / period)) * period) : 1;
    for (int pass = 0; pass < 2; ++pass) { // light below, so that it shows on dark paint too
        p.setPen(QPen(pass ? QColor(kInk) : QColor(255, 255, 255, 130), pass ? 0.18 : 0.42, Qt::SolidLine, Qt::FlatCap));
        double at = 0;
        for (size_t i = 0; at < l - 1e-6; i = (i + 1) % pattern.size()) {
            const double to = std::min(l, at + pattern[i] * k);
            if (i % 2 == 0)
                p.drawLine(line.pointAt(at / l), line.pointAt(to / l));
            at = to;
        }
    }
}

QColor partColor(int number)
{
    const double hue = std::fmod(number * 0.61803398875, 1.0);
    return QColor::fromHsvF(float(hue), number % 3 == 0 ? 0.32f : number % 3 == 1 ? 0.48f : 0.62f, number % 2 ? 0.96f : 0.86f);
}

} // namespace

void Plan::draw(QPainter& p, int page, int layers, double dpi) const
{
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    if (isGuide(page)) {
        if (layers & Lines)
            m->drawGuide(p, *this);
        return;
    }
    if (layers & Colors) {
        QImage img(int(std::lround(paper.width() * dpi / 25.4)), int(std::lround(paper.height() * dpi / 25.4)), QImage::Format_ARGB32_Premultiplied);
        img.fill(0);
        m->paintPage(img, page, dpi);
        // In a PDF one plain picture is much smaller than one with see-through parts.
        if (layers == All && p.device() && p.device()->devType() != QInternal::Image) {
            QImage flat(img.size(), QImage::Format_RGB32);
            flat.fill(Qt::white);
            QPainter(&flat).drawImage(0, 0, img);
            img = flat;
        }
        p.drawImage(QRectF(QPointF(0, 0), paper), img);
    }
    if (layers & Lines) {
        for (const Piece& c : m->pieces)
            if (c.page == page)
                for (const QPolygonF& line : c.cuts) {
                    p.setBrush(Qt::NoBrush);
                    p.setPen(QPen(QColor(kInk), 0.22, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                    p.drawPolygon(line);
                }
    }
    if ((layers & Folds) && m->showFolds) {
        for (const Crossing& c : m->folds)
            if (m->pieces[size_t(c.piece)].page == page && c.crease != Level)
                drawCrease(p, c.line, c.crease);
        for (const Piece& c : m->pieces)
            if (c.page == page)
                for (const Tab& t : c.tabs) {
                    if (t.crease != Level) {
                        drawCrease(p, QLineF(t.p[0], t.p[3]), t.crease);
                    } else {
                        p.setPen(QPen(QColor(150, 150, 150), 0.15));
                        p.drawLine(t.p[0], t.p[3]);
                    }
                }
    }
    if (layers & Marks)
        for (const Piece& c : m->pieces)
            if (c.page == page)
                for (const Mark& k : c.marks) {
                    p.save();
                    p.translate(k.at);
                    p.rotate(k.angle * 180 / kPi);
                    if (k.part) {
                        const double r = 1.7 + 1.1 * k.text.size();
                        p.setPen(Qt::NoPen);
                        p.setBrush(QColor(60, 60, 60));
                        p.drawEllipse(QPointF(0, 0), r, r);
                        drawPath(p, textPath(k.text, k.height), Qt::white, false);
                    } else if (k.over >= 0) {
                        drawPath(p, textPath(k.text, k.height), k.light ? QColor(255, 255, 255, 215) : QColor(0, 0, 0, 190), true, !k.light);
                    } else {
                        drawPath(p, textPath(k.text, k.height), QColor(70, 70, 70), false);
                    }
                    p.restore();
                }
}

QImage Plan::render(int page, double dpi, int layers) const
{
    const double k = dpi / 25.4;
    QImage img(std::max(1, int(std::lround(paper.width() * k))), std::max(1, int(std::lround(paper.height() * k))), QImage::Format_ARGB32_Premultiplied);
    img.fill(layers == All ? Qt::white : Qt::transparent);
    QPainter p(&img);
    p.scale(k, k);
    draw(p, page, layers, dpi);
    return img;
}

QImage Plan::picture(View view, double yaw, double pitch, const QSize& size, bool closeUp) const
{
    ModelCamera camera;
    camera.yaw = yaw;
    camera.pitch = pitch;
    camera.flat = closeUp;
    camera.frame(*m->solid);
    if (closeUp)
        for (int round = 0; round < 3; ++round) { // the model fills the picture
            const ModelProjection look(camera, size);
            QPolygonF seen;
            for (const Face& f : m->faces)
                for (int v : f.v)
                    seen << look.point(m->solid->points[v]);
            const QRectF r = seen.boundingRect();
            const double unit = camera.distance * std::tan(camera.fov * kPi / 360) * 2 / size.height();
            const QPointF off = r.center() - QPointF(size.width() / 2., size.height() / 2.);
            camera.target += camera.right() * float(off.x() * unit) - camera.up() * float(off.y() * unit);
            camera.distance *= std::max(r.width() / size.width(), r.height() / size.height()) / 0.94;
        }
    ModelRender render;
    render.setModel(m->solid);
    render.trace(ModelProjection(camera, size));
    QImage out(size, QImage::Format_ARGB32_Premultiplied);
    const QVector3D eye = camera.direction(), lamp = (eye + camera.right() * -0.45f + camera.up() * 0.6f).normalized();
    const int w = size.width(), h = size.height();
    const double unit = camera.distance * std::tan(camera.fov * kPi / 360) * 2 / std::max(1, h); // mm for each pixel
    parallelRows(h, [&](int y) {
        QRgb* line = reinterpret_cast<QRgb*>(out.scanLine(y));
        Data::Finder finder;
        int before = -1;
        for (int x = 0; x < w; ++x) {
            const ModelRender::Pixel& px = render.at(x, y);
            if (px.triangle < 0) {
                line[x] = qRgb(255, 255, 255);
                before = -1;
                continue;
            }
            const size_t f = size_t(px.triangle);
            const int piece = m->pieceOf[f];
            if (before != piece)
                finder.last = -1;
            before = piece;
            const float facing = QVector3D::dotProduct(m->normals[f].q(), eye);
            const double light = 0.62 + 0.4 * std::max(0.f, QVector3D::dotProduct(m->normals[f].q() * (facing < 0 ? -1.f : 1.f), lamp));
            QRgb k = view == Parts ? partColor(m->pieces[size_t(piece)].number).rgb() : m->paint(int(f), px.b, px.c, unit, finder);
            if (facing < 0) // the back of the paper
                k = qRgb(235, 235, 235);
            auto lit = [&](int v) { return std::clamp(int(v * light + 0.5), 0, 255); };
            line[x] = qRgb(lit(qRed(k)), lit(qGreen(k)), lit(qBlue(k)));
        }
    });
    if (view != Parts)
        return out;
    // Where one part ends and the next one starts, and the fold lines.
    auto at = [&](int x, int y) { return render.at(x, y).triangle; };
    const int thick = std::max(1, h / 700);
    QImage lines = out;
    lines.detach(); // (before the threads write into it)
    parallelRows(h - thick, [&](int y) {
        QRgb* line = reinterpret_cast<QRgb*>(lines.scanLine(y));
        for (int x = 0; x + thick < w; ++x) {
            const int a = at(x, y);
            for (const int b : {at(x + thick, y), at(x, y + thick)}) {
                if (a == b)
                    continue;
                if (a < 0 || b < 0 || m->pieceOf[size_t(a)] != m->pieceOf[size_t(b)])
                    line[x] = qRgb(40, 40, 40);
                else if (m->normals[size_t(a)].dot(m->normals[size_t(b)]) < std::cos(kFlat) && line[x] != qRgb(40, 40, 40))
                    line[x] = qRgb(qRed(line[x]) * 3 / 4, qGreen(line[x]) * 3 / 4, qBlue(line[x]) * 3 / 4);
            }
        }
    });
    // Numbers, on the parts that show enough of themselves.
    struct Seen {
        double x = 0, y = 0;
        int count = 0;
    };
    std::vector<Seen> seen(m->pieces.size());
    for (int y = 0; y < h; y += 2)
        for (int x = 0; x < w; x += 2)
            if (const int f = at(x, y); f >= 0 && QVector3D::dotProduct(m->normals[size_t(f)].q(), eye) > 0) {
                Seen& s = seen[size_t(m->pieceOf[size_t(f)])];
                s.x += x;
                s.y += y;
                ++s.count;
            }
    std::vector<double> close(seen.size(), 1e300);
    std::vector<QPointF> spot(seen.size());
    for (int y = 0; y < h; y += 2)
        for (int x = 0; x < w; x += 2)
            if (const int f = at(x, y); f >= 0) {
                const size_t c = size_t(m->pieceOf[size_t(f)]);
                if (const Seen& s = seen[c]; s.count) {
                    const double v = std::hypot(x - s.x / s.count, y - s.y / s.count);
                    if (v < close[c]) {
                        close[c] = v;
                        spot[c] = {double(x), double(y)};
                    }
                }
            }
    std::vector<int> order(seen.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return seen[size_t(a)].count > seen[size_t(b)].count; });
    QPainter p(&lines);
    p.setRenderHint(QPainter::Antialiasing);
    const double tall = h / 48.;
    std::vector<QRectF> taken;
    for (int i : order) {
        if (seen[size_t(i)].count * 4 < tall * tall * 1.6)
            break;
        const QString text = QString::number(m->pieces[size_t(i)].number);
        const double half = tall * (0.45 + 0.38 * text.size());
        const QRectF box(spot[size_t(i)] - QPointF(half, tall * 0.8), QSizeF(half * 2, tall * 1.6));
        if (std::any_of(taken.begin(), taken.end(), [&](const QRectF& r) { return r.intersects(box); }))
            continue;
        taken.push_back(box);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 215));
        p.drawRoundedRect(box, tall * 0.4, tall * 0.4);
        p.setBrush(QColor(20, 20, 20));
        p.drawPath(textPath(text, tall).translated(spot[size_t(i)]));
    }
    return lines;
}

// The page that shows where every part goes, and what the lines mean.
void Plan::Data::drawGuide(QPainter& p, const Plan& plan) const
{
    std::call_once(once, [&] {
        const double angles[4][2] = {{28, 18}, {208, 18}, {118, -28}, {298, 62}};
        for (int i = 0; i < 4; ++i)
            views[size_t(i)] = plan.picture(Parts, angles[i][0], angles[i][1], QSize(1300, 1300), true);
    });
    const QRectF all = QRectF(QPointF(0, 0), plan.paper).adjusted(margin, margin, -margin, -margin);
    const bool wide = all.width() > all.height();
    const double k = std::min(all.width(), all.height()) / 190; // for paper of every size
    auto write = [&](const QPointF& at, const QString& text, double height, bool bold = false, double width = 0) {
        QFont f("Arial");
        f.setStyleHint(QFont::SansSerif);
        f.setPixelSize(100);
        f.setBold(bold);
        const double s = height / 72;
        p.save();
        p.translate(at);
        p.scale(s, s);
        p.setFont(f);
        p.setPen(QColor(kInk));
        const QRectF room(0, 0, (width > 0 ? width : 1000) / s, 1e5);
        QRectF used;
        p.drawText(room, Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, text, &used);
        p.restore();
        return used.height() * s;
    };
    double y = all.top();
    y += write({all.left(), y}, title.isEmpty() ? QString("Paper model") : title, 5 * k, true, all.width()) + 1 * k;
    const bool inch = Craft::inches();
    const QLocale loc;
    auto measure = [&](double mm) { return loc.toString(mm / (inch ? 25.4 : 10), 'f', 1); };
    y += write({all.left(), y}, QString::fromUtf8("%1 parts on %2 pages. Finished: %3 × %4 × %5 %6 (width, height, depth).")
                                    .arg(plan.parts).arg(sheets).arg(measure(plan.size[0]), measure(plan.size[1]), measure(plan.size[2]), inch ? "in" : "cm"),
               2.6 * k, false, all.width()) + 3 * k;
    const double below = 58 * k, side = wide ? 85 * k : 0;
    const QRectF pics(all.left(), y, all.width() - side, all.bottom() - y - (wide ? 0 : below));
    const double cell = std::min(pics.width() / 2, pics.height() / 2);
    const double left = pics.left() + (pics.width() - cell * 2) / 2;
    for (int i = 0; i < 4; ++i)
        p.drawImage(QRectF(left + (i % 2) * cell, y + (i / 2) * cell, cell, cell).adjusted(1, 1, -1, -1), views[size_t(i)]);
    // What the lines mean
    QPointF at = wide ? QPointF(all.right() - side + 5 * k, y) : QPointF(all.left(), y + cell * 2 + 4 * k);
    const double column = wide ? side - 5 * k : all.width() * 0.4;
    auto sample = [&](const QString& text, const std::function<void(const QLineF&)>& line) {
        line(QLineF(at + QPointF(0, 2 * k), at + QPointF(16 * k, 2 * k)));
        at.ry() += std::max(5 * k, write(at + QPointF(19 * k, 0.4 * k), text, 2.4 * k, false, column - 19 * k) + 1.5 * k);
    };
    sample("Cut", [&](const QLineF& l) {
        p.setPen(QPen(QColor(kInk), 0.3));
        p.drawLine(l);
    });
    if (showFolds) {
        sample("Fold away from you (the line ends up on a ridge)", [&](const QLineF& l) { drawCrease(p, l, Away); });
        sample("Fold toward you (the line ends up in a valley)", [&](const QLineF& l) { drawCrease(p, l, Toward); });
    }
    const QStringList steps = {
        "Print at 100 % (\"actual size\"), on heavy paper if your printer takes it (120 to 200 grams).",
        "Score the fold lines with a ruler and an empty pen before you cut. Then they fold cleanly.",
        "Cut out one part at a time and fold it.",
        tabs ? "Glue the edges with the same number together. The tab goes behind the other edge." : "Tape the edges with the same number together, from behind.",
        "Go by the numbers of the parts, 1, 2, 3 and so on: each one goes onto those before it."};
    if (wide)
        at.ry() += 4 * k;
    else
        at = QPointF(all.left() + column + 6 * k, y + cell * 2 + 4 * k);
    const double room = wide ? column : all.width() - column - 6 * k;
    for (int i = 0; i < steps.size(); ++i) {
        write(at, QString::number(i + 1) + ".", 2.4 * k, true, 6 * k);
        at.ry() += write(at + QPointF(5 * k, 0), steps[i], 2.4 * k, false, room - 5 * k) + 1.5 * k;
    }
}

// ------------------------------------------------------------------ changing it by hand

int Plan::edgeAt(int page, const QPointF& at, double reach) const
{
    int best = -1;
    for (size_t e = 0; e < m->twin.size(); ++e) {
        if (m->pieces[size_t(m->pieceOf[e / 3])].page != page || (m->fold[e] && m->crease(int(e)) == Level))
            continue;
        const QPointF a = m->from(int(e)), d = m->to(int(e)) - a;
        const double u = std::clamp(dot(at - a, d) / std::max(1e-12, dot(d, d)), 0., 1.), away = length(at - a - d * u);
        if (away < reach) {
            reach = away;
            best = int(e);
        }
    }
    return best;
}
bool Plan::isFold(int e) const { return e >= 0 && size_t(e) < m->fold.size() && m->fold[size_t(e)]; }
bool Plan::isOpen(int e) const { return e >= 0 && size_t(e) < m->twin.size() && m->twin[size_t(e)] < 0; }
std::vector<QLineF> Plan::edgeOn(int page, int e) const
{
    std::vector<QLineF> out;
    if (e < 0 || size_t(e) >= m->twin.size())
        return out;
    for (const int s : {e, m->twin[size_t(e)]})
        if (s >= 0 && m->pieces[size_t(m->pieceOf[size_t(s / 3)])].page == page)
            out.push_back(QLineF(m->from(s), m->to(s)));
    return out;
}

QJsonObject Plan::changed(int edge) const
{
    QJsonArray joins, cuts;
    const int n = int(m->twin.size()), other = edge >= 0 && edge < n ? m->twin[size_t(edge)] : -1;
    const bool cut = isFold(edge);
    for (int e = 0; e < n; ++e)
        if (m->fold[size_t(e)] && m->twin[size_t(e)] > e && !(cut && (e == edge || e == other)))
            joins << e;
    for (int e : m->cutByHand)
        if (e != edge && e != other)
            cuts << e;
    if (other >= 0) {
        if (cut)
            cuts << edge;
        else
            joins << edge;
    }
    return {{"joins", joins}, {"cuts", cuts}, {"shape", double(shape)}};
}

// ------------------------------------------------------------------ files

bool Plan::writePdf(const QString& path, QString* why, const Progress& progress) const
{
    bool stopped = false;
    const bool ok = SafeFile::replace(path, [&](const QString& file) {
        QPdfWriter pdf(file);
        pdf.setResolution(1200);
        pdf.setPageSize(QPageSize(paper, QPageSize::Millimeter, QString(), QPageSize::ExactMatch));
        pdf.setPageMargins(QMarginsF(0, 0, 0, 0));
        pdf.setCreator("PhotoEditorPlus");
        pdf.setTitle(m->title);
        QPainter p;
        if (!p.begin(&pdf)) {
            if (why)
                *why = "Couldn't create the PDF file.";
            return false;
        }
        p.scale(1200 / 25.4, 1200 / 25.4);
        for (int i = 0; i < pages; ++i) {
            if (progress && !progress(100 * i / pages)) {
                stopped = true;
                p.end();
                return false;
            }
            if (i)
                pdf.newPage();
            draw(p, i, All, 300);
        }
        return p.end();
    }, why);
    if (stopped && why)
        why->clear();
    return ok;
}

QByteArray Plan::cutFile(int page, const QString& ending) const
{
    std::vector<VectorPath> cuts;
    std::vector<QLineF> folds;
    for (const Piece& c : m->pieces) {
        if (c.page != page)
            continue;
        VectorPath path;
        for (const QPolygonF& line : c.cuts) {
            SubPath s;
            s.closed = true;
            for (const QPointF& q : line)
                s.pts.push_back({q, q, q});
            path.subs.push_back(s);
        }
        cuts.push_back(path);
        for (const Tab& t : c.tabs)
            if (t.crease != Level)
                folds.push_back(QLineF(t.p[0], t.p[3]));
    }
    for (const Crossing& f : m->folds)
        if (m->pieces[size_t(f.piece)].page == page && f.crease != Level)
            folds.push_back(f.line);
    const QRectF frame(QPointF(0, 0), paper);
    return ending == "dxf" ? Sticker::dxf(cuts, frame, folds) : Sticker::svg(cuts, frame, folds);
}

PlanPtr make(const SourcePtr& source, const QJsonObject& settings, const Progress& progress)
{
    if (!source || source->data().faces.empty())
        return nullptr;
    std::shared_ptr<Plan> plan(Maker::blank());
    return Maker(*plan, settings, progress).run(source) ? plan : nullptr;
}

} // namespace PaperModel
