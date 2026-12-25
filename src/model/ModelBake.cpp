#include "ModelBake.h"

#include "../Parallel.h"
#include "ModelGeometry.h"
#include "TextureWalk.h"

#include <atomic>
#include <cmath>
#include <limits>

namespace ModelBake {
namespace {

QVector3D mapPoint(const QMatrix4x4& m, const QVector3D& p) { return m.map(p); }

void box(const Model3d& m, const QMatrix4x4& by, QVector3D* low, QVector3D* high)
{
    *low = QVector3D(1e30f, 1e30f, 1e30f);
    *high = -*low;
    for (const QVector3D& p : m.points) {
        const QVector3D q = mapPoint(by, p);
        for (int a = 0; a < 3; ++a) {
            (*low)[a] = std::min((*low)[a], q[a]);
            (*high)[a] = std::max((*high)[a], q[a]);
        }
    }
}

// Average distance of some points of `other` from the surface of `onto`
float apart(const ModelPtr& onto, const Model3d& other, const QMatrix4x4& by)
{
    const auto shape = ModelGeometry::of(onto);
    const qsizetype every = std::max<qsizetype>(1, other.triangles.size() / 400);
    double sum = 0;
    int count = 0;
    for (qsizetype t = 0; t < other.triangles.size(); t += every, ++count) {
        const int* v = other.triangles[t].v;
        sum += double(shape->nearest(mapPoint(by, (other.points[v[0]] + other.points[v[1]] + other.points[v[2]]) / 3)).distance);
    }
    return count ? float(sum / count) / onto->radius() : 1e30f;
}

} // namespace

QMatrix4x4 align(const Model3d& onto, const Model3d& other)
{
    const ModelPtr base = std::make_shared<Model3d>(onto);
    QMatrix4x4 best;
    float least = apart(base, other, best);
    if (least < 0.02f)
        return best;
    // Standing on another side, and fitted into the same box
    for (int turn = 0; turn < 4; ++turn) {
        QMatrix4x4 m;
        if (turn == 1)
            m.rotate(-90, 1, 0, 0);
        else if (turn == 2)
            m.rotate(90, 1, 0, 0);
        else if (turn == 3)
            m.rotate(180, 0, 1, 0);
        QVector3D low, high;
        box(other, m, &low, &high);
        for (int fit = 0; fit < 2; ++fit) {
            QMatrix4x4 all = m;
            if (fit) {
                const float k = (onto.high - onto.low).length() / std::max(1e-20f, (high - low).length());
                QMatrix4x4 to;
                to.translate(onto.center());
                to.scale(k);
                to.translate(-(low + high) / 2);
                all = to * m;
            }
            if (const float d = apart(base, other, all); d < least * 0.7f) {
                least = d;
                best = all;
            }
        }
    }
    return best;
}

std::shared_ptr<Model3d> moved(const Model3d& model, const QMatrix4x4& by)
{
    auto out = std::make_shared<Model3d>(model);
    if (by.isIdentity())
        return out;
    for (QVector3D& p : out->points)
        p = by.map(p);
    for (QVector3D& n : out->normals)
        n = by.mapVector(n).normalized(); // (turned and sized evenly only)
    out->finish();
    return out;
}

float distance(const ModelPtr& onto, const ModelPtr& other) { return apart(onto, *other, QMatrix4x4()); }

Result bake(const ModelPtr& simple, int material, const QSize& size, const ModelPtr& detailed, const QVector<QImage>& pictures, const Options& options, const std::function<bool(int)>& progress)
{
    const QSize work = options.fine ? size * 2 : size;
    const auto low = ModelGeometry::of(simple), high = ModelGeometry::of(detailed);
    const QVector<QVector4D>& tangents = low->tangents();
    const QVector<QVector3D>& ways = low->smoothNormals();
    const float reach = options.reach * simple->radius();
    Result r;
    r.normal = QImage(work, QImage::Format_RGB32);
    r.normal.fill(qRgb(128, 128, 255));
    if (options.color) {
        r.color = QImage(work, QImage::Format_ARGB32_Premultiplied);
        r.color.fill(Qt::transparent);
    }
    QVector<QImage> looks;
    for (const QImage& p : pictures)
        looks << (p.isNull() ? QImage() : p.convertToFormat(QImage::Format_ARGB32_Premultiplied));
    uchar *normals = r.normal.bits(), *colors = r.color.isNull() ? nullptr : r.color.bits();
    const qsizetype stride = r.normal.bytesPerLine(), colorStride = r.color.bytesPerLine();
    QVector<int> mine;
    for (int t = 0; t < simple->triangles.size(); ++t)
        if (simple->triangles[t].material == material)
            mine << t;
    std::atomic<int> found{0}, missed{0}, rows{0};
    std::atomic<bool> stopped{false};
    constexpr int kStrip = 16;
    parallelBands(0, (work.height() - 1) / kStrip, work.width() * kStrip * 64, [&](int first, int last) {
        for (int strip = first; strip <= last && !stopped; ++strip) {
            const int top = strip * kStrip, bottom = std::min(work.height() - 1, top + kStrip - 1);
            int here = 0, not_ = 0;
            for (int t : std::as_const(mine)) {
                const int* v = simple->triangles[t].v;
                const QVector3D* n3 = &simple->normals[qsizetype(t) * 3];
                TextureSpots::walk(*simple, t, work, top, bottom, [&](int x, int y, float b, float c) {
                    const float a = 1 - b - c;
                    const QVector3D p = simple->points[v[0]] * a + simple->points[v[1]] * b + simple->points[v[2]] * c;
                    const QVector3D n = (n3[0] * a + n3[1] * b + n3[2] * c).normalized();
                    // Looks along evened out directions, so that nothing is left out at hard edges
                    const QVector3D way = (ways[v[0]] * a + ways[v[1]] * b + ways[v[2]] * c).normalized();
                    ModelGeometry::Hit hit;
                    QVector3D from = p + way * reach;
                    float left = reach * 2;
                    for (int guard = 0; guard < 8 && left > 0; ++guard) { // the outermost side that faces us
                        const auto h = high->ray(from, -way, left);
                        if (!h.valid())
                            break;
                        if (QVector3D::dotProduct(high->faceNormal(h.triangle), way) > 0) {
                            hit = h;
                            break;
                        }
                        const float on = h.distance + reach * 1e-4f;
                        from -= way * on;
                        left -= on;
                    }
                    if (!hit.valid())
                        hit = high->nearest(p, reach, [&](int k) { return QVector3D::dotProduct(high->faceNormal(k), way) > 0; });
                    if (!hit.valid()) {
                        ++not_;
                        return;
                    }
                    ++here;
                    const QVector3D* h3 = &detailed->normals[qsizetype(hit.triangle) * 3];
                    const float ha = 1 - hit.b - hit.c;
                    const QVector3D target = (h3[0] * ha + h3[1] * hit.b + h3[2] * hit.c).normalized();
                    const QVector4D* t3 = &tangents[qsizetype(t) * 3];
                    const QVector3D tangent = t3[0].toVector3D() * a + t3[1].toVector3D() * b + t3[2].toVector3D() * c;
                    const QVector3D across = QVector3D::crossProduct(n, tangent) * t3[0].w();
                    // The three numbers that give this direction again (Cramer)
                    const float det = QVector3D::dotProduct(tangent, QVector3D::crossProduct(across, n));
                    QVector3D out(0, 0, 1);
                    if (std::abs(det) > 1e-12f)
                        out = QVector3D(QVector3D::dotProduct(target, QVector3D::crossProduct(across, n)), QVector3D::dotProduct(tangent, QVector3D::crossProduct(target, n)),
                                        QVector3D::dotProduct(tangent, QVector3D::crossProduct(across, target))) / det;
                    out.setZ(std::max(out.z(), 0.02f));
                    out.normalize();
                    auto byte = [](float f) { return std::clamp(int(std::lround((f + 1) * 127.5f)), 0, 255); };
                    reinterpret_cast<QRgb*>(normals + y * stride)[x] = qRgb(byte(out.x()), byte(out.y()), byte(out.z()));
                    if (colors) {
                        const int m = detailed->triangles[hit.triangle].material;
                        QRgb look = detailed->materials[m].color.rgb();
                        if (const QImage img = looks.value(m); !img.isNull()) {
                            const QVector2D* uv = &detailed->uvs[qsizetype(hit.triangle) * 3];
                            const QVector2D q = uv[0] * ha + uv[1] * hit.b + uv[2] * hit.c;
                            const QRgb s = reinterpret_cast<const QRgb*>(img.constScanLine(TextureSpots::wrap(int(std::floor(q.y() * float(img.height()))), img.height())))[TextureSpots::wrap(int(std::floor(q.x() * float(img.width()))), img.width())];
                            look = s;
                        }
                        reinterpret_cast<QRgb*>(colors + y * colorStride)[x] = look;
                    }
                });
            }
            found += here;
            missed += not_;
            rows += bottom - top + 1;
            if (progress && !progress(std::min(99, rows * 100 / work.height())))
                stopped = true;
        }
    });
    if (stopped)
        return {};
    // Past the borders of the layout, so that no line shows there
    TextureSpots spots;
    spots.set(simple, material, work);
    const int w = work.width();
    for (const TextureSpots::Seam& s : spots.seams()) {
        reinterpret_cast<QRgb*>(normals + (s.to / w) * stride)[s.to % w] = reinterpret_cast<const QRgb*>(normals + (s.from / w) * stride)[s.from % w];
        if (colors)
            reinterpret_cast<QRgb*>(colors + (s.to / w) * colorStride)[s.to % w] = reinterpret_cast<const QRgb*>(colors + (s.from / w) * colorStride)[s.from % w];
    }
    if (options.fine) {
        r.normal = r.normal.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
        if (colors)
            r.color = r.color.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    }
    r.found = found;
    r.missed = missed;
    return r;
}

} // namespace ModelBake
