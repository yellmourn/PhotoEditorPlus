#include "SurfaceLines.h"

#include "../Parallel.h"
#include "TextureWalk.h"

#include <QColor>
#include <QHash>
#include <QJsonArray>
#include <QRandomGenerator>

#include <cmath>

namespace SurfaceLines {
namespace {

struct Cell {
    int x, y, z;
    bool operator==(const Cell& o) const { return x == o.x && y == o.y && z == o.z; }
};
size_t qHash(const Cell& k, size_t seed = 0)
{
    return size_t(quint64(quint32(k.x)) * 73856093u ^ quint64(quint32(k.y)) * 19349663u ^ quint64(quint32(k.z)) * 83492791u) ^ seed;
}

} // namespace

void walk(const ModelPtr& model, int material, const QSize& size, const QVector<Path>& paths, const std::function<void(int, int, const Spot&)>& spot)
{
    struct Piece {
        int path, dot;
    };
    float widest = 0, longest = 0;
    for (const Path& p : paths)
        for (int i = 0; i < p.size(); ++i) {
            widest = std::max(widest, p[i].width);
            if (i)
                longest = std::max(longest, (p[i].place - p[i - 1].place).length());
        }
    if (widest <= 0)
        return;
    const float cell = std::max(widest * 2, longest);
    QHash<Cell, QVector<Piece>> grid;
    for (int k = 0; k < paths.size(); ++k)
        for (int i = 1; i < paths[k].size(); ++i) {
            const Dot &a = paths[k][i - 1], &b = paths[k][i];
            const float r = std::max(a.width, b.width);
            int low[3], high[3];
            for (int q = 0; q < 3; ++q) {
                low[q] = int(std::floor((std::min(a.place[q], b.place[q]) - r) / cell));
                high[q] = int(std::floor((std::max(a.place[q], b.place[q]) + r) / cell));
            }
            for (int z = low[2]; z <= high[2]; ++z)
                for (int y = low[1]; y <= high[1]; ++y)
                    for (int x = low[0]; x <= high[0]; ++x)
                        grid[{x, y, z}].append({k, i});
        }
    const Model3d& m = *model;
    // Triangles that are nowhere near are left out right away.
    QVector<int> near;
    for (int t = 0; t < m.triangles.size(); ++t) {
        if (m.triangles[t].material != material)
            continue;
        int low[3], high[3];
        for (int q = 0; q < 3; ++q) {
            const float a = m.points[m.triangles[t].v[0]][q], b = m.points[m.triangles[t].v[1]][q], c = m.points[m.triangles[t].v[2]][q];
            low[q] = int(std::floor(std::min({a, b, c}) / cell));
            high[q] = int(std::floor(std::max({a, b, c}) / cell));
        }
        bool any = qint64(high[0] - low[0] + 1) * (high[1] - low[1] + 1) * (high[2] - low[2] + 1) > 300;
        for (int z = low[2]; !any && z <= high[2]; ++z)
            for (int y = low[1]; !any && y <= high[1]; ++y)
                for (int x = low[0]; !any && x <= high[0]; ++x)
                    any = grid.contains({x, y, z});
        if (any)
            near << t;
    }
    parallelBands(0, size.height() - 1, size.width() * 8, [&](int top, int bottom) {
        for (int t : near) {
            const Model3d::Triangle& tri = m.triangles[t];
            const QVector3D &p0 = m.points[tri.v[0]], &p1 = m.points[tri.v[1]], &p2 = m.points[tri.v[2]];
            const QVector3D face = QVector3D::crossProduct(p1 - p0, p2 - p0).normalized();
            TextureSpots::walk(m, t, size, top, bottom, [&](int x, int y, float b, float c) {
                const QVector3D p = p0 * (1 - b - c) + p1 * b + p2 * c;
                const auto it = grid.constFind({int(std::floor(p.x() / cell)), int(std::floor(p.y() / cell)), int(std::floor(p.z() / cell))});
                if (it == grid.constEnd())
                    return;
                float best = 1;
                Spot s{-1, 0, 0, 0, 0, 0};
                for (const Piece& e : *it) {
                    const Dot &d0 = paths[e.path][e.dot - 1], &d1 = paths[e.path][e.dot];
                    const QVector3D way = d1.place - d0.place;
                    const float l2 = way.lengthSquared();
                    if (l2 <= 0)
                        continue;
                    const float k = std::clamp(QVector3D::dotProduct(p - d0.place, way) / l2, 0.f, 1.f);
                    const float width = d0.width + (d1.width - d0.width) * k;
                    if (width <= 0)
                        continue;
                    const QVector3D off = p - (d0.place + way * k), n = d0.normal + (d1.normal - d0.normal) * k;
                    const float distance = off.length() / width;
                    if (distance >= best || QVector3D::dotProduct(n, face) < -0.2f)
                        continue;
                    best = distance;
                    const float side = QVector3D::dotProduct(off, QVector3D::crossProduct(n, way));
                    s = {e.path, d0.along + (d1.along - d0.along) * k, side < 0 ? -distance : distance, width, d0.alpha + (d1.alpha - d0.alpha) * k, paths[e.path].last().along};
                }
                if (s.path >= 0)
                    spot(x, y, s);
            });
        }
    });
}

Path through(const ModelGeometry& shape, const QVector<QVector3D>& places, float width, bool closed, bool corners)
{
    Path out;
    const int n = int(places.size());
    if (n < 2)
        return out;
    const float grain = std::max(shape.model().radius() * 0.004f, width * 0.3f);
    QVector<QVector3D> line;
    const int pieces = closed ? n : n - 1;
    auto at = [&](int i) { return closed ? places[(i % n + n) % n] : places[std::clamp(i, 0, n - 1)]; };
    for (int i = 0; i < pieces; ++i) {
        const QVector3D a = at(i - 1), b = at(i), c = at(i + 1), d = at(i + 2);
        const int steps = std::clamp(int(std::ceil((c - b).length() / grain)), 1, 2000);
        for (int k = 0; k < steps; ++k) {
            const float t = float(k) / float(steps), t2 = t * t, t3 = t2 * t;
            line << (corners ? b + (c - b) * t : ((b * 2) + (c - a) * t + (a * 2 - b * 5 + c * 4 - d) * t2 + (b * 3 - a - c * 3 + d) * t3) * 0.5f);
        }
    }
    line << at(pieces);
    QVector3D before;
    for (const QVector3D& p : std::as_const(line)) {
        // (the side that was followed until now, not the back of a thin wall)
        const ModelGeometry::Hit hit = shape.nearest(p, 1e30f, before.isNull() ? std::function<bool(int)>() : [&](int t) { return QVector3D::dotProduct(shape.faceNormal(t), before) > -0.3f; });
        if (!hit.valid())
            continue;
        const Model3d::Triangle& t = shape.model().triangles[hit.triangle];
        const QVector3D* n3 = &shape.model().normals[qsizetype(hit.triangle) * 3];
        Dot d;
        d.place = shape.model().points[t.v[0]] * (1 - hit.b - hit.c) + shape.model().points[t.v[1]] * hit.b + shape.model().points[t.v[2]] * hit.c;
        d.normal = (n3[0] * (1 - hit.b - hit.c) + n3[1] * hit.b + n3[2] * hit.c).normalized();
        d.width = width;
        before = shape.faceNormal(hit.triangle);
        if (!out.isEmpty()) {
            const float step = (d.place - out.last().place).length();
            if (step < grain * 0.05f)
                continue;
            d.along = out.last().along + step;
        }
        out << d;
    }
    return out;
}

QImage drips(const ModelPtr& model, int material, const QSize& size, const ModelGeometry::Maps& shape, float amount, float length, float width, int seed)
{
    const Model3d& m = *model;
    const std::shared_ptr<const ModelGeometry> geometry = ModelGeometry::of(model);
    QVector<int> mine;
    QVector<double> area;
    double all = 0;
    for (int t = 0; t < m.triangles.size(); ++t)
        if (m.triangles[t].material == material) {
            const int* v = m.triangles[t].v;
            all += double(QVector3D::crossProduct(m.points[v[1]] - m.points[v[0]], m.points[v[2]] - m.points[v[0]]).length()) / 2;
            mine << t;
            area << all;
        }
    QImage out(size, QImage::Format_Grayscale8);
    out.fill(0);
    if (mine.isEmpty())
        return out;
    const float radius = m.radius();
    // As many for each piece of surface on large and small materials
    const int count = std::clamp(int(all / double(radius * radius) * 90 * double(amount * amount * 1.6f + amount * 0.3f) / std::sqrt(double(width))), amount > 0 ? 3 : 0, 6000);
    QRandomGenerator random(quint32(seed) * 77u + 13u);
    QVector<Path> paths;
    for (int tries = 0, made = 0; made < count && tries < count * 12; ++tries) {
        const double where = random.generateDouble() * all;
        int t = mine[std::min<qsizetype>(mine.size() - 1, std::lower_bound(area.constBegin(), area.constEnd(), where) - area.constBegin())];
        float b = float(random.generateDouble()), c = float(random.generateDouble());
        if (b + c > 1) {
            b = 1 - b;
            c = 1 - c;
        }
        const float chance = float(random.generateDouble()), longness = float(random.generateDouble()), wide = float(random.generateDouble()), strong = float(random.generateDouble());
        // They start where water collects: at edges and in corners.
        const QVector2D* uv = &m.uvs[qsizetype(t) * 3];
        const QVector2D q = uv[0] * (1 - b - c) + uv[1] * b + uv[2] * c;
        const int px = std::min(shape.fine.width() - 1, int((q.x() - std::floor(q.x())) * float(shape.fine.width()))), py = std::min(shape.fine.height() - 1, int((q.y() - std::floor(q.y())) * float(shape.fine.height())));
        const float source = std::max({float(shape.coarse.constScanLine(py)[px]), float(shape.hollow.constScanLine(py)[px]) * 1.3f, float(shape.fine.constScanLine(py)[px])}) / 255;
        if (chance > 0.12f + source * 2)
            continue;
        const int* v = m.triangles[t].v;
        QVector3D p = m.points[v[0]] * (1 - b - c) + m.points[v[1]] * b + m.points[v[2]] * c;
        const float whole = radius * length * (0.15f + 0.95f * longness * longness), half = radius * 0.011f * width * (0.5f + wide);
        const float grain = std::max(half * 0.7f, radius * 0.004f);
        Path path;
        float gone = 0, sinceDot = 0;
        int from = -1;
        auto dot = [&](const QVector3D& n) {
            const float k = gone / whole;
            path << Dot{p, n, half * (1 - 0.45f * k), (0.45f + 0.55f * strong) * std::pow(std::max(0.f, 1 - k), 0.7f), gone};
        };
        dot(geometry->faceNormal(t));
        for (int guard = 0; gone < whole && guard < 4000; ++guard) {
            const QVector3D n = geometry->faceNormal(t);
            QVector3D way = QVector3D(0, -1, 0) + n * n.y();
            const float steep = way.length();
            if (steep < 0.12f || n.y() < -0.75f) // flat ground, or it drops off
                break;
            way /= steep;
            const int* c3 = m.triangles[t].v;
            float to = 1e30f;
            int leave = -1;
            for (int k = 0; k < 3; ++k) {
                if (k == from)
                    continue;
                const QVector3D &a = m.points[c3[k]], &e = m.points[c3[(k + 1) % 3]];
                const QVector3D in = QVector3D::crossProduct(n, e - a);
                const float speed = QVector3D::dotProduct(way, in);
                if (speed >= 0)
                    continue;
                const float d = std::max(0.f, QVector3D::dotProduct(p - a, in)) / -speed;
                if (d < to) {
                    to = d;
                    leave = k;
                }
            }
            if (leave < 0)
                break;
            const float step = std::min({to, whole - gone, grain - sinceDot});
            p += way * step;
            gone += step;
            sinceDot += step;
            if (sinceDot >= grain * 0.999f || gone >= whole) {
                dot(n);
                sinceDot = 0;
            }
            if (step >= to) {
                const int next = geometry->neighbor(t, leave);
                if (next < 0)
                    break;
                // Two sides that both run down towards each other: it stays in the corner.
                const QVector3D nn = geometry->faceNormal(next);
                from = -1;
                for (int k = 0; k < 3; ++k)
                    if (geometry->neighbor(next, k) == t)
                        from = k;
                const QVector3D onward = QVector3D(0, -1, 0) + nn * nn.y();
                if (from >= 0) {
                    const int* o = m.triangles[next].v;
                    const QVector3D in = QVector3D::crossProduct(nn, m.points[o[(from + 1) % 3]] - m.points[o[from]]);
                    if (QVector3D::dotProduct(onward, in) <= 0)
                        break;
                }
                t = next;
            }
        }
        if (path.size() > 1) {
            path.last().alpha = 0;
            paths << path;
            ++made;
        }
    }
    uchar* bits = out.bits();
    const qsizetype stride = out.bytesPerLine();
    walk(model, material, size, paths, [&](int x, int y, const Spot& s) {
        const float k = 1 - std::abs(s.across), start = std::min(1.f, s.along / std::max(1e-9f, s.width));
        const uchar v = uchar(std::lround(255 * std::clamp(k * 1.6f, 0.f, 1.f) * s.alpha * (0.3f + 0.7f * start)));
        uchar& o = bits[y * stride + x];
        o = std::max(o, v);
    });
    return out;
}

// ------------------------------------------------------------------ the Line tool

const QVector<Style>& styles()
{
    static const QVector<Style> list = {{"groove", "Panel Line", 0.006f, false}, {"stitch", "Stitches", 0.012f, true}, {"double", "Double Stitches", 0.022f, true}, {"weld", "Weld Seam", 0.014f, false},
        {"zipper", "Zipper", 0.028f, true}, {"rivets", "Rivets", 0.014f, false}, {"rope", "Rope", 0.018f, true}, {"cable", "Cable", 0.013f, true}, {"paint", "Painted Line", 0.01f, true}, {"dashes", "Dashed Line", 0.01f, true}};
    return list;
}

QJsonObject material(const ModelPtr& model, const Line& line)
{
    QJsonArray points;
    const QVector3D middle = model->center();
    const float k = 1 / model->radius();
    for (const QVector3D& p : line.points) {
        const QVector3D q = (p - middle) * k;
        for (int a = 0; a < 3; ++a)
            points.append(std::round(double(q[a]) * 1e5) / 1e5);
    }
    const QString color = (line.color.isValid() ? line.color : QColor(230, 224, 208)).name(), dark = QColor(line.color.isValid() ? line.color : QColor(230, 224, 208)).darker(230).name();
    QJsonArray coats;
    auto coat = [&](const QString& name, const QString& shape, double width, const QString& c, double rough, double metal, double bump, const QJsonObject& affect = {}, const QJsonArray& patterns = {}) {
        QJsonObject wear{{"kind", "line"}, {"shape", shape}, {"points", points}, {"width", double(line.width) * width}, {"closed", line.closed}, {"corners", line.corners}};
        QJsonObject o{{"name", name}, {"color", c}, {"rough", rough}, {"metal", metal}, {"bump", bump}, {"wear", wear}};
        if (!affect.isEmpty())
            o["affect"] = affect;
        if (!patterns.isEmpty())
            o["patterns"] = patterns;
        coats.append(o);
    };
    const QJsonObject dentOnly{{"color", 0.25}, {"rough", 0}, {"metal", 0}};
    const QJsonArray thread{QJsonObject{{"type", "brushed"}, {"size", 0.05}, {"color", dark}, {"mix", 0.5}, {"rough", 0.1}}};
    const QString s = line.style;
    if (s == "stitch" || s == "double") {
        coat("Seam", s == "double" ? "valleys" : "valley", 1, "#181410", 0.8, 0, -0.5, dentOnly);
        coat("Thread", s, 1, color, 0.8, 0, 0.5, {}, thread);
    } else if (s == "weld") {
        coat("Heat marks", "soft", 2.6, "#3a3f58", 0.4, 1, 0, {{"color", 0.6}, {"bump", 0}});
        coat("Weld", "weld", 1, "#8d8a86", 0.36, 1, 0.8);
    } else if (s == "zipper") {
        coat("Tape", "flat", 1.7, dark, 0.9, 0, 0.1);
        coat("Teeth", "teeth", 0.8, "#b9bbbf", 0.3, 1, 0.8);
    } else if (s == "rivets") {
        coat("Rims", "rims", 1.35, "#15130f", 0.8, 0, -0.4, {{"color", 0.6}, {"metal", 0.5}});
        coat("Rivets", "rivets", 1, "#9b9da1", 0.34, 1, 0.8);
    } else if (s == "rope") {
        coat("Shade", "soft", 1.4, "#14100c", 0.9, 0, 0, {{"color", 0.5}, {"bump", 0}, {"rough", 0}, {"metal", 0}});
        coat("Rope", "rope", 1, color, 0.92, 0, 0.9);
    } else if (s == "cable") {
        coat("Shade", "soft", 1.5, "#101010", 0.9, 0, 0, {{"color", 0.5}, {"bump", 0}, {"rough", 0}, {"metal", 0}});
        coat("Cable", "tube", 1, color, 0.45, 0, 1);
    } else if (s == "paint" || s == "dashes") {
        coat("Line", s == "paint" ? "flat" : "dashes", 1, color, 0.5, 0, 0.04);
    } else {
        coat("Panel line", "groove", 1, "#0d0d0e", 0.85, 0, -0.9, {{"color", 0.75}, {"metal", 0.7}});
    }
    QString name = "Line";
    for (const Style& k : styles())
        if (k.id == s)
            name = k.name;
    return QJsonObject{{"name", name}, {"line", s}, {"lineColor", line.color.isValid() ? QJsonValue(line.color.name()) : QJsonValue()}, {"coats", coats}};
}

bool isLine(const QJsonObject& m) { return m.contains("line"); }

namespace {
QVector<QVector3D> placesOf(const Model3d& model, const QJsonObject& wear)
{
    QVector<QVector3D> out;
    const QJsonArray p = wear.value("points").toArray();
    for (int i = 0; i + 2 < p.size(); i += 3)
        out << model.center() + QVector3D(float(p[i].toDouble()), float(p[i + 1].toDouble()), float(p[i + 2].toDouble())) * model.radius();
    return out;
}
} // namespace

Line lineOf(const ModelPtr& model, const QJsonObject& m)
{
    Line l;
    l.style = m.value("line").toString("groove");
    const QJsonObject coat = m.value("coats").toArray().last().toObject(), wear = coat.value("wear").toObject();
    l.points = placesOf(*model, wear);
    l.width = float(wear.value("width").toDouble(0.01)) / (l.style == "zipper" ? 0.8f : 1.f);
    l.closed = wear.value("closed").toBool();
    l.corners = wear.value("corners").toBool();
    if (m.value("lineColor").isString())
        l.color = QColor(m.value("lineColor").toString());
    return l;
}

QImage mask(const ModelPtr& model, int material, const QSize& size, const QJsonObject& wear)
{
    QImage out(size, QImage::Format_Grayscale8);
    out.fill(0);
    const auto shape = ModelGeometry::of(model);
    const float width = std::max(1e-5f, float(wear.value("width").toDouble(0.01))) * model->radius();
    const Path path = through(*shape, placesOf(*model, wear), width, wear.value("closed").toBool(), wear.value("corners").toBool());
    if (path.size() < 2)
        return out;
    const QString s = wear.value("shape").toString();
    const int kind = int(QStringList{"groove", "valley", "stitch", "valleys", "double", "soft", "weld", "flat", "teeth", "rims", "rivets", "rope", "tube", "dashes"}.indexOf(s));
    // Whole stitches, teeth and rivets: the pattern is stretched a little to fit.
    const float unit = kind == 2 || kind == 4 ? 3.4f : kind == 8 ? 1.1f : kind == 9 || kind == 10 ? 5.2f : kind == 13 ? 6.f : kind == 11 ? 1.7f : 0.75f;
    const float scale = kind == 9 ? 1 / 1.35f : 1; // (the rims belong to the rivets, which are smaller)
    const float total = path.last().along / (width * scale), count = std::max(1.f, std::round(total / unit)), step = total / count;
    uchar* bits = out.bits();
    const qsizetype stride = out.bytesPerLine();
    auto smooth = [](float lo, float hi, float v) {
        const float t = std::clamp((v - lo) / (hi - lo), 0.f, 1.f);
        return t * t * (3 - 2 * t);
    };
    walk(model, material, size, {path}, [&](int x, int y, const Spot& q) {
        const float a = std::abs(q.across), u = q.along / (width * scale), part = u / step - std::floor(u / step), end = std::min(q.along, q.total - q.along) / width;
        float v = 0;
        // A thread that lies in the seam: `c` = how far from its middle
        auto thread = [&](float c, float thick) {
            const float l = std::max(0.f, (std::abs(part - 0.5f) - 0.5f + 0.75f / step) * step) / thick, w = c / thick;
            const float d = std::sqrt(l * l + w * w);
            return d < 1 ? smooth(0, 0.5f, 1 - d) : 0.f;
        };
        switch (kind) {
        case 0: v = 1 - smooth(0.35f, 1, a); break;
        case 1: v = (1 - smooth(0.1f, 1, a)); break;
        case 2: v = thread(a, 0.42f); break;
        case 3: v = 1 - smooth(0, 0.45f, std::abs(a - 0.55f)); break;
        case 4: v = thread(std::abs(a - 0.55f), 0.24f); break;
        case 5: v = (1 - a) * (1 - a); break;
        case 6: {
            // Scales, curved towards where the welder came from
            const float w = u - a * a * 0.9f, p = w / 0.75f - std::floor(w / 0.75f);
            v = std::sqrt(std::max(0.f, 1 - a * a)) * (0.72f + 0.28f * std::sqrt(std::max(0.f, 1 - (2 * p - 1) * (2 * p - 1))));
            break;
        }
        case 7: v = 1 - smooth(0.9f, 1, a); break;
        case 8: {
            const bool left = q.across < 0;
            const float p = u / step * 2 - std::floor(u / step * 2);
            const bool mine = (int(std::floor(u / step * 2)) & 1) == int(left);
            v = mine && a < 0.75f && a > -0.1f ? smooth(0, 0.18f, std::min(p, 1 - p)) * (1 - smooth(0.6f, 0.75f, a)) : (a < 0.12f ? 0.5f : 0.f);
            break;
        }
        case 9:
        case 10: {
            const float l = (part - 0.5f) * step, d = std::sqrt(l * l + q.across * q.across / (scale * scale));
            v = kind == 10 ? std::sqrt(std::max(0.f, 1 - d * d)) : 1 - smooth(1.05f, 1.33f, d);
            break;
        }
        case 11: {
            const float p = (u + q.across * 1.1f) / step - std::floor((u + q.across * 1.1f) / step);
            v = std::sqrt(std::max(0.f, 1 - a * a)) * (0.5f + 0.5f * std::sin(p * 3.14159265f));
            break;
        }
        case 12: v = std::sqrt(std::max(0.f, 1 - a * a)); break;
        case 13: v = part < 0.62f ? 1 - smooth(0.9f, 1, a) : 0.f; break;
        }
        if (!wear.value("closed").toBool() && kind != 10 && kind != 9)
            v *= smooth(0, 0.6f, end);
        bits[y * stride + x] = uchar(std::lround(255 * std::clamp(v, 0.f, 1.f)));
    });
    return out;
}

} // namespace SurfaceLines
