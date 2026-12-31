#include "ModelGeometry.h"

#include "../Parallel.h"
#include "ModelPaint.h"
#include "TextureWalk.h"

#include <QHash>

#include <atomic>
#include <cmath>
#include <unordered_map>
#include <cstring>

namespace {

constexpr float kPi = 3.14159265f;

// A number in 0..1 that looks random but is always the same for the same place.
inline float scramble(quint32 a, quint32 b)
{
    quint32 h = a * 0x9e3779b1u ^ b * 0x85ebca77u;
    h ^= h >> 15;
    h *= 0xc2b2ae3du;
    h ^= h >> 13;
    h *= 0x27d4eb2fu;
    h ^= h >> 16;
    return float(h >> 8) / 16777216.f;
}

struct CellKey {
    int x, y, z;
    bool operator==(const CellKey& o) const { return x == o.x && y == o.y && z == o.z; }
};
inline size_t qHash(const CellKey& k, size_t seed = 0)
{
    return size_t(quint64(quint32(k.x)) * 73856093u ^ quint64(quint32(k.y)) * 19349663u ^ quint64(quint32(k.z)) * 83492791u) ^ seed;
}
inline CellKey cellOf(const QVector3D& p, float size)
{
    return {int(std::floor(p.x() / size)), int(std::floor(p.y() / size)), int(std::floor(p.z() / size))};
}

} // namespace

std::shared_ptr<const ModelGeometry> ModelGeometry::of(const ModelPtr& model)
{
    static std::mutex lock;
    static QList<std::shared_ptr<const ModelGeometry>> kept;
    if (!model)
        return nullptr;
    const std::lock_guard<std::mutex> guard(lock);
    for (int i = 0; i < kept.size(); ++i)
        if (kept[i]->m_model == model) {
            kept.move(i, 0);
            return kept.first();
        }
    kept.prepend(std::shared_ptr<const ModelGeometry>(new ModelGeometry(model)));
    while (kept.size() > 3)
        kept.removeLast();
    return kept.first();
}

ModelGeometry::ModelGeometry(const ModelPtr& model) : m_model(model) { build(); }

void ModelGeometry::build()
{
    const Model3d& m = *m_model;
    // Points that lie in the same place
    const float grain = std::max(1e-12f, m.radius() * 1e-5f);
    m_weld.resize(m.points.size());
    {
        QHash<CellKey, int> seen;
        seen.reserve(m.points.size());
        for (int i = 0; i < m.points.size(); ++i) {
            const CellKey k = {int(std::lround(double(m.points[i].x()) / grain)), int(std::lround(double(m.points[i].y()) / grain)), int(std::lround(double(m.points[i].z()) / grain))};
            const auto it = seen.constFind(k);
            m_weld[i] = it == seen.constEnd() ? i : *it;
            if (it == seen.constEnd())
                seen.insert(k, i);
        }
    }
    const int n = int(m.triangles.size());
    m_faces.resize(n);
    m_neighbors.fill(-1, qsizetype(n) * 3);
    QHash<QPair<int, int>, int> edges;
    edges.reserve(n * 2);
    for (int t = 0; t < n; ++t) {
        const int* v = m.triangles[t].v;
        // (QVector3D::normalized() gives nothing for very small triangles, and a model in meters can be all of them.)
        const QVector3D across = QVector3D::crossProduct(m.points[v[1]] - m.points[v[0]], m.points[v[2]] - m.points[v[0]]);
        const float size = std::sqrt(QVector3D::dotProduct(across, across));
        m_faces[t] = size > 0 ? across / size : QVector3D();
        for (int k = 0; k < 3; ++k) {
            const int a = m_weld[v[k]], b = m_weld[v[(k + 1) % 3]];
            if (a == b)
                continue;
            const QPair<int, int> key(std::min(a, b), std::max(a, b));
            const auto it = edges.find(key);
            if (it == edges.end()) {
                edges.insert(key, t * 3 + k);
            } else if (*it >= 0 && m_neighbors[*it] < 0) {
                m_neighbors[*it] = t;
                m_neighbors[t * 3 + k] = *it / 3;
            }
        }
    }

    // The tree of boxes, halved at the middle of the longest side
    m_order.resize(n);
    QVector<QVector3D> middle(n);
    for (int t = 0; t < n; ++t) {
        m_order[t] = t;
        const int* v = m.triangles[t].v;
        middle[t] = (m.points[v[0]] + m.points[v[1]] + m.points[v[2]]) / 3;
    }
    m_nodes.reserve(std::max(1, n));
    std::function<int(int, int)> split = [&](int first, int last) {
        const int at = int(m_nodes.size());
        m_nodes.append(Node());
        QVector3D low(1e30f, 1e30f, 1e30f), high = -low, ml = low, mh = high;
        for (int i = first; i < last; ++i) {
            for (int k = 0; k < 3; ++k) {
                const QVector3D& p = m.points[m.triangles[m_order[i]].v[k]];
                for (int a = 0; a < 3; ++a) {
                    low[a] = std::min(low[a], p[a]);
                    high[a] = std::max(high[a], p[a]);
                }
            }
            for (int a = 0; a < 3; ++a) {
                ml[a] = std::min(ml[a], middle[m_order[i]][a]);
                mh[a] = std::max(mh[a], middle[m_order[i]][a]);
            }
        }
        m_nodes[at].low = low;
        m_nodes[at].high = high;
        if (last - first <= 4) {
            m_nodes[at].first = first;
            m_nodes[at].count = last - first;
            return at;
        }
        const QVector3D s = mh - ml;
        const int axis = s.x() >= s.y() && s.x() >= s.z() ? 0 : s.y() >= s.z() ? 1 : 2;
        const int half = (first + last) / 2;
        std::nth_element(m_order.begin() + first, m_order.begin() + half, m_order.begin() + last, [&](int a, int b) { return middle[a][axis] < middle[b][axis]; });
        split(first, half); // (always the next one in the list)
        const int right = split(half, last);
        m_nodes[at].first = right;
        m_nodes[at].count = 0;
        return at;
    };
    if (n)
        split(0, n);
}

ModelGeometry::Hit ModelGeometry::ray(const QVector3D& from, const QVector3D& d, float reach, bool any, int except) const
{
    Hit hit;
    hit.distance = reach;
    if (m_nodes.isEmpty())
        return hit;
    const Model3d& m = *m_model;
    const float inv[3] = {1 / (d.x() ? d.x() : 1e-20f), 1 / (d.y() ? d.y() : 1e-20f), 1 / (d.z() ? d.z() : 1e-20f)};
    auto enters = [&](const Node& n) {
        float t0 = 0, t1 = hit.distance;
        for (int a = 0; a < 3; ++a) {
            float p = (n.low[a] - from[a]) * inv[a], q = (n.high[a] - from[a]) * inv[a];
            if (p > q)
                std::swap(p, q);
            t0 = std::max(t0, p);
            t1 = std::min(t1, q);
        }
        return t0 <= t1 * 1.00001f + 1e-12f ? t0 : -1.f;
    };
    int stack[64], top = 0;
    if (enters(m_nodes[0]) < 0)
        return hit;
    stack[top++] = 0;
    while (top) {
        const int at = stack[--top];
        const Node& n = m_nodes[at];
        if (n.count) {
            for (int i = n.first; i < n.first + n.count; ++i) {
                const int t = m_order[i];
                if (t == except)
                    continue;
                const int* v = m.triangles[t].v;
                const QVector3D a = m.points[v[0]], e1 = m.points[v[1]] - a, e2 = m.points[v[2]] - a;
                const QVector3D p = QVector3D::crossProduct(d, e2);
                const float det = QVector3D::dotProduct(e1, p);
                if (std::abs(det) < 1e-30f)
                    continue;
                const QVector3D s = from - a;
                const float b = QVector3D::dotProduct(s, p) / det;
                if (b < -1e-5f || b > 1.00001f)
                    continue;
                const QVector3D q = QVector3D::crossProduct(s, e1);
                const float c = QVector3D::dotProduct(d, q) / det;
                if (c < -1e-5f || b + c > 1.00001f)
                    continue;
                const float w = QVector3D::dotProduct(e2, q) / det;
                if (w <= 0 || w >= hit.distance)
                    continue;
                hit = {t, w, b, c};
                if (any)
                    return hit;
            }
            continue;
        }
        const int l = at + 1, r = n.first;
        const float dl = enters(m_nodes[l]), dr = enters(m_nodes[r]);
        if (top > 61)
            continue;
        if (dl >= 0 && dr >= 0) {
            stack[top++] = dl < dr ? r : l;
            stack[top++] = dl < dr ? l : r;
        } else if (dl >= 0) {
            stack[top++] = l;
        } else if (dr >= 0) {
            stack[top++] = r;
        }
    }
    return hit;
}

ModelGeometry::Hit ModelGeometry::nearest(const QVector3D& p, float reach, const std::function<bool(int)>& accept) const
{
    Hit hit;
    hit.distance = reach;
    if (m_nodes.isEmpty())
        return hit;
    const Model3d& m = *m_model;
    float best = reach < 1e15f ? reach * reach : 1e30f;
    auto away = [&](const Node& n) {
        float s = 0;
        for (int a = 0; a < 3; ++a) {
            const float d = std::max({n.low[a] - p[a], 0.f, p[a] - n.high[a]});
            s += d * d;
        }
        return s;
    };
    struct Item {
        int node;
        float away;
    };
    Item stack[64];
    int top = 0;
    stack[top++] = {0, away(m_nodes[0])};
    while (top) {
        const Item it = stack[--top];
        if (it.away >= best)
            continue;
        const Node& n = m_nodes[it.node];
        if (n.count) {
            for (int i = n.first; i < n.first + n.count; ++i) {
                const int t = m_order[i];
                if (accept && !accept(t))
                    continue;
                // The closest point of a triangle (Ericson)
                const int* v = m.triangles[t].v;
                const QVector3D a = m.points[v[0]], ab = m.points[v[1]] - a, ac = m.points[v[2]] - a, ap = p - a;
                float b = 0, c = 0;
                const float d1 = QVector3D::dotProduct(ab, ap), d2 = QVector3D::dotProduct(ac, ap);
                const QVector3D bp = ap - ab, cp = ap - ac;
                const float d3 = QVector3D::dotProduct(ab, bp), d4 = QVector3D::dotProduct(ac, bp), d5 = QVector3D::dotProduct(ab, cp), d6 = QVector3D::dotProduct(ac, cp);
                const float vc = d1 * d4 - d3 * d2, vb = d5 * d2 - d1 * d6, va = d3 * d6 - d5 * d4;
                if (d1 <= 0 && d2 <= 0) {
                } else if (d3 >= 0 && d4 <= d3) {
                    b = 1;
                } else if (vc <= 0 && d1 >= 0 && d3 <= 0) {
                    b = d1 - d3 > 0 ? d1 / (d1 - d3) : 0;
                } else if (d6 >= 0 && d5 <= d6) {
                    c = 1;
                } else if (vb <= 0 && d2 >= 0 && d6 <= 0) {
                    c = d2 - d6 > 0 ? d2 / (d2 - d6) : 0;
                } else if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) {
                    c = (d4 - d3) + (d5 - d6) > 0 ? (d4 - d3) / ((d4 - d3) + (d5 - d6)) : 0;
                    b = 1 - c;
                } else {
                    const float sum = va + vb + vc;
                    b = vb / sum;
                    c = vc / sum;
                }
                const float q = (ap - ab * b - ac * c).lengthSquared();
                if (q < best) {
                    best = q;
                    hit = {t, 0, b, c};
                }
            }
            continue;
        }
        const Item l{it.node + 1, away(m_nodes[it.node + 1])}, r{n.first, away(m_nodes[n.first])};
        if (top > 61)
            continue;
        stack[top++] = l.away < r.away ? r : l;
        stack[top++] = l.away < r.away ? l : r;
    }
    hit.distance = std::sqrt(best);
    return hit;
}

QVector<int> ModelGeometry::smoothArea(int triangle, float degrees, bool sameWay) const
{
    QVector<int> out;
    if (triangle < 0 || triangle >= m_faces.size())
        return out;
    const float limit = std::cos(degrees * kPi / 180);
    QVector<uchar> seen(m_faces.size(), 0);
    seen[triangle] = 1;
    out << triangle;
    for (int i = 0; i < out.size(); ++i)
        for (int k = 0; k < 3; ++k) {
            const int o = neighbor(out[i], k);
            if (o < 0 || seen[o])
                continue;
            // (slivers have no direction worth asking for)
            const bool flat = !m_faces[o].isNull() && !m_faces[out[i]].isNull();
            if (flat && QVector3D::dotProduct(m_faces[o], m_faces[sameWay ? triangle : out[i]]) < limit)
                continue;
            seen[o] = 1;
            out << o;
        }
    return out;
}

// ------------------------------------------------------------------ edges, hollows, shade

QSize ModelGeometry::mapSize(const QSize& t)
{
    // Half as fine as the texture is plenty: noise breaks these maps up anyway.
    const int longest = std::max(t.width(), t.height()), want = std::clamp(longest / 2, 256, 1024);
    return longest <= want ? t : QSize(std::max(1, t.width() * want / longest), std::max(1, t.height() * want / longest));
}

bool ModelGeometry::haveMaps(int material, const QSize& texture) const
{
    const QSize s = mapSize(texture);
    const std::lock_guard<std::mutex> guard(m_lock);
    return m_maps.contains({material, {s.width(), s.height()}});
}

ModelGeometry::Maps ModelGeometry::maps(int material, const QSize& texture, const std::function<bool(int)>& progress) const
{
    const QSize s = mapSize(texture);
    const QPair<int, QPair<int, int>> key{material, {s.width(), s.height()}};
    {
        const std::lock_guard<std::mutex> guard(m_lock);
        const auto it = m_maps.constFind(key);
        if (it != m_maps.constEnd())
            return *it;
    }
    const Maps made = work(material, s, progress);
    if (!made.shade.isNull()) {
        const std::lock_guard<std::mutex> guard(m_lock);
        m_maps.insert(key, made);
    }
    return made;
}

namespace {

// How much the surface bends, as little pieces of its edges: every edge counts with its angle and its length.
struct Bends {
    struct Bit {
        QVector3D p, n;
        float w;
    };
    QHash<CellKey, QPair<int, int>> cells; // of the size of the radius: first and count in bits
    QVector<Bit> bits;
    float radius = 0;

    void make(const Model3d& m, const std::function<int(int, int)>& neighbor, const QVector<QVector3D>& faces, float r)
    {
        radius = r;
        const float grain = r / 4;
        struct Sum {
            QVector3D p, n;
            float w = 0, a = 0;
        };
        QHash<CellKey, Sum> sums[2]; // raised and hollow ones apart
        for (int t = 0; t < m.triangles.size(); ++t)
            for (int k = 0; k < 3; ++k) {
                const int o = neighbor(t, k);
                if (o < 0 || o < t)
                    continue;
                const QVector3D &a = m.points[m.triangles[t].v[k]], &b = m.points[m.triangles[t].v[(k + 1) % 3]], &c = m.points[m.triangles[t].v[(k + 2) % 3]];
                const float dot = std::clamp(QVector3D::dotProduct(faces[t], faces[o]), -1.f, 1.f), angle = std::acos(dot);
                if (angle < 0.002f || angle > 3.1f)
                    continue;
                // Raised when the other triangle falls away behind this one.
                const Model3d::Triangle& q = m.triangles[o];
                QVector3D far = m.points[q.v[0]];
                float most = -1;
                for (int j = 0; j < 3; ++j) {
                    const float d = std::abs(QVector3D::dotProduct(m.points[q.v[j]] - a, faces[t]));
                    if (d > most) {
                        most = d;
                        far = m.points[q.v[j]];
                    }
                }
                Q_UNUSED(c)
                const bool raised = QVector3D::dotProduct(far - a, faces[t]) < 0;
                const float length = (b - a).length();
                const int parts = std::clamp(int(std::ceil(length / grain)), 1, 4000);
                const QVector3D n = (faces[t] + faces[o]).normalized();
                for (int i = 0; i < parts; ++i) {
                    const QVector3D p = a + (b - a) * ((float(i) + 0.5f) / float(parts));
                    Sum& s = sums[raised ? 0 : 1][cellOf(p, grain)];
                    const float w = angle * length / float(parts);
                    s.p += p * w;
                    s.n += n * w;
                    s.w += w;
                }
            }
        QHash<CellKey, QVector<Bit>> sorted;
        for (int k = 0; k < 2; ++k)
            for (const Sum& s : std::as_const(sums[k])) {
                const QVector3D p = s.p / s.w;
                sorted[cellOf(p, r)].append({p, s.n.normalized(), k ? -s.w : s.w});
            }
        for (auto it = sorted.constBegin(); it != sorted.constEnd(); ++it) {
            cells.insert(it.key(), {int(bits.size()), int(it->size())});
            bits += *it;
        }
    }
    // 0..1 for raised and hollow; a right angle gives about 0.8 at its edge.
    void at(const QVector3D& p, const QVector3D& n, float* raised, float* hollow) const
    {
        const CellKey c = cellOf(p, radius);
        const float r2 = radius * radius;
        float up = 0, down = 0;
        for (int z = -1; z <= 1; ++z)
            for (int y = -1; y <= 1; ++y)
                for (int x = -1; x <= 1; ++x) {
                    const auto it = cells.constFind({c.x + x, c.y + y, c.z + z});
                    if (it == cells.constEnd())
                        continue;
                    for (int i = it->first; i < it->first + it->second; ++i) {
                        const Bit& b = bits[i];
                        const float d = (b.p - p).lengthSquared() / r2;
                        if (d >= 1 || QVector3D::dotProduct(b.n, n) < 0.2f) // (not through a thin wall)
                            continue;
                        (b.w > 0 ? up : down) += std::abs(b.w) * (1 - d) * (1 - d);
                    }
                }
        const float k = 3 / (2 * kPi * radius);
        *raised = std::min(1.f, up * k);
        *hollow = std::min(1.f, down * k);
    }
};

} // namespace

ModelGeometry::Maps ModelGeometry::work(int material, const QSize& size, const std::function<bool(int)>& progress) const
{
    const Model3d& m = *m_model;
    const int w = size.width(), h = size.height();
    Bends fine, coarse;
    auto beside = [this](int t, int k) { return neighbor(t, k); };
    fine.make(m, beside, m_faces, m.radius() * 0.016f);
    coarse.make(m, beside, m_faces, m.radius() * 0.06f);
    if (progress && !progress(8))
        return {};

    Maps out;
    QImage* all[4] = {&out.fine, &out.coarse, &out.hollow, &out.shade};
    uchar* bits[4];
    qsizetype stride = 0;
    for (int i = 0; i < 4; ++i) {
        *all[i] = QImage(size, QImage::Format_Grayscale8);
        all[i]->fill(i == 3 ? 255 : 0);
        bits[i] = all[i]->bits();
        stride = all[i]->bytesPerLine();
    }
    // Which triangle each texel belongs to, so that texels shared by several are only worked out once
    struct Spot {
        int triangle = -1;
        float b = 0, c = 0;
    };
    QVector<Spot> spots(qsizetype(w) * h);
    Spot* s = spots.data();
    parallelBands(0, h - 1, w * 4, [&](int top, int bottom) {
        for (int t = 0; t < m.triangles.size(); ++t)
            if (m.triangles[t].material == material)
                TextureSpots::walk(m, t, size, top, bottom, [&](int x, int y, float b, float c) { s[qsizetype(y) * w + x] = {t, b, c}; });
    });

    constexpr int kRays = 24;
    const float reach = m.radius() * 0.55f, lift = m.radius() * 2e-4f;
    std::atomic<int> next{0}, done{0};
    std::atomic<bool> stop{false};
    std::mutex talk;
    parallelBands(0, h - 1, w * 4000, [&](int, int) {
        for (int y = next++; y < h && !stop; y = next++) {
            for (int x = 0; x < w; ++x) {
                const Spot& q = s[qsizetype(y) * w + x];
                if (q.triangle < 0)
                    continue;
                const Model3d::Triangle& t = m.triangles[q.triangle];
                const float a = 1 - q.b - q.c;
                const QVector3D p = m.points[t.v[0]] * a + m.points[t.v[1]] * q.b + m.points[t.v[2]] * q.c;
                const QVector3D* n3 = &m.normals[qsizetype(q.triangle) * 3];
                QVector3D n = (n3[0] * a + n3[1] * q.b + n3[2] * q.c).normalized();
                const QVector3D& face = m_faces[q.triangle];
                if (n.isNull())
                    n = face;
                float up = 0, down = 0, wideUp = 0, wideDown = 0;
                fine.at(p, face, &up, &down);
                coarse.at(p, face, &wideUp, &wideDown);
                bits[0][y * stride + x] = uchar(std::lround(255 * up));
                bits[1][y * stride + x] = uchar(std::lround(255 * wideUp));
                bits[2][y * stride + x] = uchar(std::lround(255 * std::min(1.f, std::max(down, wideDown))));
                // Rays in all directions, more of them straight up; the pattern turns from texel to texel.
                const QVector3D side = QVector3D::crossProduct(std::abs(n.y()) < 0.9f ? QVector3D(0, 1, 0) : QVector3D(1, 0, 0), n).normalized(), other = QVector3D::crossProduct(n, side);
                const float turn = scramble(quint32(x), quint32(y)) * 2 * kPi, shift = scramble(quint32(y), quint32(x) + 77);
                const QVector3D from = p + face * lift * (QVector3D::dotProduct(face, n) < 0 ? -1.f : 1.f);
                float open = 0;
                for (int i = 0; i < kRays; ++i) {
                    const float r2 = (float(i) + shift) / kRays, r = std::sqrt(r2), angle = turn + float(i) * 2.3999632f;
                    const QVector3D d = side * (r * std::cos(angle)) + other * (r * std::sin(angle)) + n * std::sqrt(1 - r2);
                    if (QVector3D::dotProduct(d, face) * QVector3D::dotProduct(face, n) <= 0) { // (below its own flat triangle)
                        open += 1;
                        continue;
                    }
                    const Hit hit = ray(from, d, reach, false, q.triangle);
                    open += hit.valid() ? std::min(1.f, hit.distance / reach) * 0.85f : 1.f;
                }
                bits[3][y * stride + x] = uchar(std::lround(255 * open / kRays));
            }
            const int d = ++done;
            if (progress && d % 16 == 0) {
                const std::lock_guard<std::mutex> guard(talk);
                if (!progress(8 + 90 * d / h))
                    stop = true;
            }
        }
    });
    if (stop)
        return {};

    // The shade is a little grainy from so few rays: neighbors on the surface even it out.
    QImage smooth = out.shade.copy();
    uchar* to = smooth.bits();
    parallelBands(0, h - 1, w * 12, [&](int top, int bottom) {
        for (int y = top; y <= bottom; ++y)
            for (int x = 0; x < w; ++x) {
                const Spot& q = s[qsizetype(y) * w + x];
                if (q.triangle < 0)
                    continue;
                int sum = 0, count = 0;
                for (int dy = -2; dy <= 2; ++dy)
                    for (int dx = -2; dx <= 2; ++dx) {
                        const int nx = x + dx, ny = y + dy;
                        if (nx < 0 || ny < 0 || nx >= w || ny >= h)
                            continue;
                        const Spot& o = s[qsizetype(ny) * w + nx];
                        if (o.triangle < 0 || QVector3D::dotProduct(m_faces[o.triangle], m_faces[q.triangle]) < 0.9f)
                            continue;
                        const int k = (3 - std::abs(dx)) * (3 - std::abs(dy));
                        sum += bits[3][ny * stride + nx] * k;
                        count += k;
                    }
                to[y * stride + x] = uchar((sum + count / 2) / std::max(1, count));
            }
    });
    out.shade = smooth;

    TextureSpots seams;
    seams.set(m_model, material, size);
    for (QImage* i : all) {
        uchar* b = i->bits();
        for (const TextureSpots::Seam& e : seams.seams())
            b[(e.to / w) * stride + e.to % w] = b[(e.from / w) * stride + e.from % w];
    }
    if (progress)
        progress(100);
    return out;
}

// ------------------------------------------------------------------ directions for normal maps

const QVector<QVector3D>& ModelGeometry::smoothNormals() const
{
    std::call_once(m_smoothOnce, [this] {
        const Model3d& m = *m_model;
        QVector<QVector3D> sum(m.points.size());
        for (int t = 0; t < m.triangles.size(); ++t) {
            const int* v = m.triangles[t].v;
            for (int k = 0; k < 3; ++k) {
                const QVector3D a = (m.points[v[(k + 1) % 3]] - m.points[v[k]]).normalized(), b = (m.points[v[(k + 2) % 3]] - m.points[v[k]]).normalized();
                sum[m_weld[v[k]]] += m_faces[t] * std::acos(std::clamp(QVector3D::dotProduct(a, b), -1.f, 1.f));
            }
        }
        m_smooth.resize(m.points.size());
        for (int p = 0; p < m.points.size(); ++p)
            m_smooth[p] = sum[m_weld[p]].normalized();
    });
    return m_smooth;
}

const QVector<QVector4D>& ModelGeometry::tangents() const
{
    std::call_once(m_tangentsOnce, [this] {
        const Model3d& m = *m_model;
        m_tangents.resize(m.triangles.size() * 3);
        // Corners that share place, direction, texture place and handedness are averaged.
        struct Key {
            int point, side;
            quint64 normal, uv;
            bool operator==(const Key& o) const { return point == o.point && side == o.side && normal == o.normal && uv == o.uv; }
        };
        struct Hash {
            size_t operator()(const Key& k) const { return size_t(k.point) * 73856093u ^ size_t(k.normal * 19349663ull) ^ size_t(k.uv * 83492791ull) ^ size_t(k.side + 2); }
        };
        std::unordered_map<Key, QVector3D, Hash> sums;
        auto keyOf = [&](int t, int k, int side) {
            const QVector3D& n = m.normals[qsizetype(t) * 3 + k];
            const QVector2D& u = m.uvs[qsizetype(t) * 3 + k];
            auto part = [](float f, float s) { return quint64(qint64(std::lround(f * s)) & 0x1fffff); };
            return Key{m_weld[m.triangles[t].v[k]], side, part(n.x(), 2000) | part(n.y(), 2000) << 21 | part(n.z(), 2000) << 42, part(u.x(), 100000) | part(u.y(), 100000) << 21};
        };
        QVector<signed char> sides(m.triangles.size());
        for (int t = 0; t < m.triangles.size(); ++t) {
            const int* v = m.triangles[t].v;
            const QVector2D* u = &m.uvs[qsizetype(t) * 3];
            const QVector3D e1 = m.points[v[1]] - m.points[v[0]], e2 = m.points[v[2]] - m.points[v[0]];
            const QVector2D d1 = u[1] - u[0], d2 = u[2] - u[0];
            const float det = d1.x() * d2.y() - d1.y() * d2.x();
            // (our v runs down: "up" in the texture is the other way round)
            const int side = det > 0 ? -1 : 1;
            sides[t] = static_cast<signed char>(side);
            if (std::abs(det) < 1e-20f)
                continue;
            const QVector3D right = (e1 * d2.y() - e2 * d1.y()) / det;
            for (int k = 0; k < 3; ++k) {
                const QVector3D& n = m.normals[qsizetype(t) * 3 + k];
                const QVector3D a = (m.points[v[(k + 1) % 3]] - m.points[v[k]]).normalized(), b = (m.points[v[(k + 2) % 3]] - m.points[v[k]]).normalized();
                sums[keyOf(t, k, side)] += (right - n * QVector3D::dotProduct(right, n)).normalized() * std::acos(std::clamp(QVector3D::dotProduct(a, b), -1.f, 1.f));
            }
        }
        for (int t = 0; t < m.triangles.size(); ++t)
            for (int k = 0; k < 3; ++k) {
                const QVector3D& n = m.normals[qsizetype(t) * 3 + k];
                const auto it = sums.find(keyOf(t, k, sides[t]));
                QVector3D way = it == sums.end() ? QVector3D() : it->second;
                way -= n * QVector3D::dotProduct(way, n);
                if (way.lengthSquared() < 1e-20f)
                    way = QVector3D::crossProduct(std::abs(n.x()) < 0.9f ? QVector3D(1, 0, 0) : QVector3D(0, 1, 0), n);
                m_tangents[qsizetype(t) * 3 + k] = QVector4D(way.normalized(), float(sides[t]));
            }
    });
    return m_tangents;
}
