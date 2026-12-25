#include "ModelTransfer.h"

#include "../Document.h"
#include "../Layer.h"
#include "../Pages.h"
#include "../Parallel.h"
#include "../VectorPath.h"
#include "MaterialLayers.h"
#include "ModelBake.h"
#include "ModelDoc.h"
#include "ModelGeometry.h"
#include "SurfaceLines.h"
#include "TextureWalk.h"

#include <QMap>
#include <QJsonDocument>

#include <atomic>
#include <cmath>

namespace ModelTransfer {
namespace {

struct Spot {
    float u = -1, v = 0; // in the old texture, 0..1; u < 0 = nowhere
    bool far = false; // the old model had nothing close to this place
};
using Lookup = std::vector<Spot>;
struct Turn { // from the texture directions there to the ones here, for normal maps
    float xx = 1, xy = 0, yx = 0, yy = 1;
};
using Turns = std::vector<Turn>;

// For every texel of a material of the new model: where its place is in the texture of the old one.
bool look(const ModelPtr& to, int material, const QSize& size, const ModelPtr& from, int old, Lookup* out, Turns* turns, const std::function<bool(double)>& progress)
{
    const auto shape = ModelGeometry::of(from);
    const float close = from->radius() * 0.04f;
    const int w = size.width(), h = size.height();
    out->assign(size_t(w) * size_t(h), Spot());
    QVector<int> mine;
    for (int t = 0; t < to->triangles.size(); ++t)
        if (to->triangles[t].material == material)
            mine << t;
    std::atomic<int> rows{0};
    std::atomic<bool> stopped{false};
    constexpr int kStrip = 16;
    Spot* spots = out->data();
    const QVector<QVector4D>*before = nullptr, *after = nullptr;
    const auto now = ModelGeometry::of(to);
    if (turns) {
        turns->assign(out->size(), Turn());
        before = &shape->tangents();
        after = &now->tangents();
    }
    parallelBands(0, (h - 1) / kStrip, w * kStrip * 64, [&](int first, int last) {
        for (int strip = first; strip <= last && !stopped; ++strip) {
            const int top = strip * kStrip, bottom = std::min(h - 1, top + kStrip - 1);
            for (int t : std::as_const(mine)) {
                const int* v = to->triangles[t].v;
                const QVector3D* n3 = &to->normals[qsizetype(t) * 3];
                TextureSpots::walk(*to, t, size, top, bottom, [&](int x, int y, float b, float c) {
                    const float a = 1 - b - c;
                    const QVector3D p = to->points[v[0]] * a + to->points[v[1]] * b + to->points[v[2]] * c, n = n3[0] * a + n3[1] * b + n3[2] * c;
                    // Thin things have two sides: the one that looks the same way is meant.
                    ModelGeometry::Hit hit = shape->nearest(p, close, [&](int k) { return from->triangles[k].material == old && QVector3D::dotProduct(shape->faceNormal(k), n) > 0; });
                    Spot& s = spots[size_t(y) * size_t(w) + size_t(x)];
                    if (!hit.valid()) {
                        hit = shape->nearest(p, 1e30f, [&](int k) { return from->triangles[k].material == old; });
                        s.far = hit.distance > close;
                    }
                    if (!hit.valid())
                        return;
                    const QVector2D* uv = &from->uvs[qsizetype(hit.triangle) * 3];
                    const QVector2D q = uv[0] * (1 - hit.b - hit.c) + uv[1] * hit.b + uv[2] * hit.c;
                    s.u = q.x() - std::floor(q.x());
                    s.v = q.y() - std::floor(q.y());
                    if (turns) {
                        const QVector4D &t0 = (*before)[qsizetype(hit.triangle) * 3], &t1 = (*after)[qsizetype(t) * 3];
                        const QVector3D m = n.normalized(), r0 = t0.toVector3D(), r1 = t1.toVector3D();
                        const QVector3D u0 = QVector3D::crossProduct(m, r0) * t0.w(), u1 = QVector3D::crossProduct(m, r1) * t1.w();
                        (*turns)[size_t(y) * size_t(w) + size_t(x)] = {QVector3D::dotProduct(r0, r1), QVector3D::dotProduct(u0, r1), QVector3D::dotProduct(r0, u1), QVector3D::dotProduct(u0, u1)};
                    }
                });
            }
            rows += bottom - top + 1;
            if (progress && !progress(double(rows) / h))
                stopped = true;
        }
    });
    if (stopped)
        return false;
    TextureSpots seams;
    seams.set(to, material, size);
    for (const TextureSpots::Seam& s : seams.seams()) {
        spots[s.to] = spots[s.from];
        if (turns)
            (*turns)[size_t(s.to)] = (*turns)[size_t(s.from)];
    }
    return true;
}

// Does every place of the new model have the same place in the texture as before?
bool sameLayout(const ModelPtr& to, int material, const ModelPtr& from, int old, const QSize& size)
{
    const auto shape = ModelGeometry::of(from);
    QVector<int> mine;
    for (int t = 0; t < to->triangles.size(); ++t)
        if (to->triangles[t].material == material)
            mine << t;
    const qsizetype every = std::max<qsizetype>(1, mine.size() / 1500);
    int looked = 0, differ = 0;
    for (qsizetype i = 0; i < mine.size(); i += every) {
        const int t = mine[i];
        const int* v = to->triangles[t].v;
        const auto hit = shape->nearest((to->points[v[0]] + to->points[v[1]] + to->points[v[2]]) / 3, from->radius() * 0.02f,
                                        [&](int k) { return from->triangles[k].material == old && QVector3D::dotProduct(shape->faceNormal(k), to->normals[qsizetype(t) * 3]) > -0.2f; });
        if (!hit.valid())
            continue; // (new there: the layout has a new piece)
        const QVector2D *a = &to->uvs[qsizetype(t) * 3], *b = &from->uvs[qsizetype(hit.triangle) * 3];
        const QVector2D here = (a[0] + a[1] + a[2]) / 3, there = b[0] * (1 - hit.b - hit.c) + b[1] * hit.b + b[2] * hit.c;
        ++looked;
        differ += std::abs(here.x() - there.x()) * float(size.width()) > 3 || std::abs(here.y() - there.y()) * float(size.height()) > 3;
    }
    return looked > 0 && differ <= looked / 50;
}

template <class T, int N, class Put>
QImage pixels(const QImage& from, const QPoint& offset, const Lookup& spots, const QSize& oldSize, const QSize& size, bool farToo, const Put& put)
{
    QImage out(size, from.format());
    out.fill(0);
    uchar* bits = out.bits();
    const qsizetype stride = out.bytesPerLine();
    parallelBands(0, size.height() - 1, size.width() * 6, [&](int top, int bottom) {
        for (int y = top; y <= bottom; ++y) {
            T* o = reinterpret_cast<T*>(bits + y * stride);
            const Spot* s = spots.data() + size_t(y) * size_t(size.width());
            for (int x = 0; x < size.width(); ++x) {
                if (s[x].u < 0 || (s[x].far && !farToo))
                    continue;
                const float fx = s[x].u * float(oldSize.width()) - 0.5f - float(offset.x()), fy = s[x].v * float(oldSize.height()) - 0.5f - float(offset.y());
                const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
                const float kx = fx - float(x0), ky = fy - float(y0);
                float sum[4] = {0, 0, 0, 0};
                for (int i = 0; i < 4; ++i) {
                    int px = x0 + (i & 1), py = y0 + (i >> 1);
                    if (farToo) { // (a background has no outside)
                        px = std::clamp(px, 0, from.width() - 1);
                        py = std::clamp(py, 0, from.height() - 1);
                    } else if (px < 0 || py < 0 || px >= from.width() || py >= from.height()) {
                        continue;
                    }
                    const float k = (i & 1 ? kx : 1 - kx) * (i & 2 ? ky : 1 - ky);
                    const T* c = reinterpret_cast<const T*>(from.constScanLine(py)) + px * N;
                    for (int n = 0; n < 4; ++n)
                        sum[n] += put.get(c, n) * k;
                }
                put.set(o + x * N, sum);
            }
        }
    });
    return out;
}

struct Bytes { // four bytes for each pixel
    static float get(const uchar* p, int n) { return p[n]; }
    static void set(uchar* p, const float* v)
    {
        for (int n = 0; n < 4; ++n)
            p[n] = uchar(v[n] + 0.5f);
    }
};
struct Words {
    static float get(const quint16* p, int n) { return p[n]; }
    static void set(quint16* p, const float* v)
    {
        for (int n = 0; n < 4; ++n)
            p[n] = quint16(v[n] + 0.5f);
    }
};
struct Floats {
    static float get(const float* p, int n) { return p[n]; }
    static void set(float* p, const float* v)
    {
        for (int n = 0; n < 4; ++n)
            p[n] = v[n];
    }
};

QImage carry(const QImage& from, const QPoint& offset, const Lookup& spots, const QSize& oldSize, const QSize& size, bool farToo)
{
    if (from.isNull())
        return {};
    if (from.format() == QImage::Format_RGBA64_Premultiplied || from.format() == QImage::Format_RGBA64)
        return pixels<quint16, 4>(from, offset, spots, oldSize, size, farToo, Words());
    if (from.format() == QImage::Format_RGBA32FPx4_Premultiplied)
        return pixels<float, 4>(from, offset, spots, oldSize, size, farToo, Floats());
    const QImage img = from.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    return pixels<uchar, 4>(img, offset, spots, oldSize, size, farToo, Bytes());
}

// The directions in a normal map belong to the layout: they turn with it. `most` = a full channel.
template <class T>
void turned(QImage& img, const Turns& turns, float most, float half)
{
    for (int y = 0; y < img.height(); ++y) {
        T* o = reinterpret_cast<T*>(img.scanLine(y));
        const Turn* t = turns.data() + size_t(y) * size_t(img.width());
        constexpr int red = std::is_same_v<T, uchar> ? 2 : 0; // (8 bits: blue, green, red)
        for (int x = 0; x < img.width(); ++x, o += 4) {
            const float middle = float(o[3]) / most * half, a = float(o[red]) - middle, b = float(o[1]) - middle;
            auto put = [&](float v) {
                if constexpr (std::is_same_v<T, float>)
                    return v;
                else
                    return T(std::clamp(v + 0.5f, 0.f, float(o[3])));
            };
            o[red] = put(a * t[x].xx + b * t[x].xy + middle);
            o[1] = put(a * t[x].yx + b * t[x].yy + middle);
        }
    }
}

void turn(QImage& img, const Turns& turns)
{
    if (img.isNull())
        return;
    if (img.format() == QImage::Format_RGBA64_Premultiplied)
        turned<quint16>(img, turns, 65535, 32767.5f);
    else if (img.format() == QImage::Format_RGBA32FPx4_Premultiplied)
        turned<float>(img, turns, 1, 0.5f);
    else if (img.format() == QImage::Format_ARGB32_Premultiplied)
        turned<uchar>(img, turns, 255, 127.5f);
}

void carry(LayerMask& m, const Lookup& spots, const QSize& oldSize, const QSize& size)
{
    if (m.image.isNull())
        return;
    QImage out(size, QImage::Format_Grayscale8);
    out.fill(m.defaultColor);
    for (int y = 0; y < size.height(); ++y) {
        uchar* o = out.scanLine(y);
        const Spot* s = spots.data() + size_t(y) * size_t(size.width());
        for (int x = 0; x < size.width(); ++x) {
            if (s[x].u < 0 || s[x].far)
                continue;
            const float fx = s[x].u * float(oldSize.width()) - 0.5f, fy = s[x].v * float(oldSize.height()) - 0.5f;
            const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
            const float kx = fx - float(x0), ky = fy - float(y0);
            float sum = 0;
            for (int i = 0; i < 4; ++i)
                sum += float(m.valueAt(x0 + (i & 1), y0 + (i >> 1))) * (i & 1 ? kx : 1 - kx) * (i & 2 ? ky : 1 - ky);
            o[x] = uchar(sum + 0.5f);
        }
    }
    m.image = out;
    m.offset = QPoint();
}

struct Carrier {
    const Job& job;
    const Lookup& spots;
    QSize oldSize, size;
    int material, map; // of the new model
    bool sameLayout;
    QHash<QString, QJsonObject>& lines;
    QColor plain;
    const Turns* turns; // null = this is not a normal map

    QJsonObject fitting(const QJsonObject& material) const
    {
        if (!SurfaceLines::isLine(material))
            return material;
        // Lines are places on the old model: they move to the new one.
        const QString key = QString::fromUtf8(QJsonDocument(material).toJson(QJsonDocument::Compact));
        auto it = lines.find(key);
        if (it == lines.end()) {
            SurfaceLines::Line line = SurfaceLines::lineOf(job.old, material);
            const auto shape = ModelGeometry::of(job.to);
            for (QVector3D& p : line.points)
                if (const auto hit = shape->nearest(job.fit.map(p)); hit.valid()) {
                    const int* v = job.to->triangles[hit.triangle].v;
                    p = job.to->points[v[0]] * (1 - hit.b - hit.c) + job.to->points[v[1]] * hit.b + job.to->points[v[2]] * hit.c;
                }
            line.width *= job.from->radius() / job.to->radius();
            it = lines.insert(key, SurfaceLines::material(job.to, line));
        }
        return *it;
    }

    void layer(Layer& l, bool insideMaterial) const
    {
        if (!sameLayout) {
            if (l.vmask) { // a path has no meaning in another layout: its shape becomes part of the mask
                l.mask.ensureCovers(QRect(QPoint(), oldSize));
                for (int y = 0; y < oldSize.height(); ++y) {
                    uchar* o = l.mask.image.scanLine(y - l.mask.offset.y()) - l.mask.offset.x();
                    for (int x = 0; x < oldSize.width(); ++x)
                        o[x] = uchar(float(o[x]) * l.vmask->at(x, y) + 0.5f);
                }
                l.vmask = nullptr;
            }
            carry(l.mask, spots, oldSize, size);
            if (!l.isGroup && !l.isSpecial() && !insideMaterial) {
                l.hi = carry(l.hi, l.hiOffset, spots, oldSize, size, l.isBackground);
                l.hiOffset = QPoint();
                l.image = carry(l.image, l.offset, spots, oldSize, size, l.isBackground);
                l.offset = QPoint();
                if (turns) {
                    turn(l.hi, *turns);
                    turn(l.image, *turns);
                }
                if (l.isBackground) { // between the pieces of the layout
                    for (int y = 0; y < size.height(); ++y) {
                        QRgb* o = reinterpret_cast<QRgb*>(l.image.scanLine(y));
                        for (int x = 0; x < size.width(); ++x)
                            if (spots[size_t(y) * size_t(size.width()) + size_t(x)].u < 0)
                                o[x] = plain.rgb();
                    }
                }
                // What it was made from belongs to the old layout.
                l.text = nullptr;
                l.shape = nullptr;
                l.smart = nullptr;
                l.cloneOf = 0;
                l.frameShape = 0;
                if (!MaterialLayers::is(&l))
                    l.recipe = nullptr;
            }
            l.artboard = QRect();
        }
        const std::vector<LayerPtr> children = l.children;
        for (const LayerPtr& c : children) {
            layer(*c, insideMaterial || MaterialLayers::is(c.get()));
            if (MaterialLayers::is(c.get()))
                MaterialLayers::rebuild(c.get(), job.to, material, map, size, fitting(MaterialLayers::material(c.get())));
        }
    }
};

QColor plainOf(const Model3d::Material& m, int map)
{
    auto grey = [](float v) { return QColor::fromRgbF(v, v, v); };
    return map == Model3d::Roughness ? grey(m.roughness) : map == Model3d::Metal ? grey(m.metal) : map == Model3d::Bump ? QColor(128, 128, 128) : map == Model3d::Normal ? QColor(128, 128, 255) : map == Model3d::Glow ? m.glow : m.color;
}

} // namespace

Job plan(const Document* d, const ModelPtr& to)
{
    Job j;
    j.old = d->model();
    j.to = to;
    j.pages = ModelDoc::editable(d);
    j.dpi = d->dpi();
    j.size = std::max(d->width(), d->height());
    for (const DocPagePtr& p : j.pages->pages) {
        const ModelDoc::Place at = ModelDoc::placeOf(d, *p);
        j.places.append({at.material, at.map});
    }
    return j;
}

bool run(Job& job, const std::function<bool(int)>& progress)
{
    const int count = int(job.to->materials.size());
    job.made = std::make_shared<PageSet>();
    job.fit = ModelBake::align(*job.to, *job.old);
    job.from = job.fit.isIdentity() ? job.old : ModelPtr(ModelBake::moved(*job.old, job.fit));
    // Which material of the old model each one of the new model goes on with: by name, or by where it lies
    const auto shape = ModelGeometry::of(job.from);
    QVector<int> old(count, -1);
    for (int m = 0; m < count; ++m)
        for (int o = 0; o < job.from->materials.size() && old[m] < 0; ++o)
            if (job.from->materials[o].name.compare(job.to->materials[m].name, Qt::CaseInsensitive) == 0)
                old[m] = o;
    for (int m = 0; m < count; ++m) {
        if (old[m] >= 0)
            continue;
        QVector<int> mine;
        for (int t = 0; t < job.to->triangles.size(); ++t)
            if (job.to->triangles[t].material == m)
                mine << t;
        QMap<int, float> votes; // by area
        float all = 0;
        for (qsizetype i = 0; i < mine.size(); i += std::max<qsizetype>(1, mine.size() / 600)) {
            const int* v = job.to->triangles[mine[i]].v;
            const float area = QVector3D::crossProduct(job.to->points[v[1]] - job.to->points[v[0]], job.to->points[v[2]] - job.to->points[v[0]]).length();
            all += area;
            if (const auto hit = shape->nearest((job.to->points[v[0]] + job.to->points[v[1]] + job.to->points[v[2]]) / 3, job.from->radius() * 0.04f); hit.valid())
                votes[job.from->triangles[hit.triangle].material] += area;
        }
        for (auto it = votes.constBegin(); it != votes.constEnd(); ++it)
            if (it.value() * 3 > all && (old[m] < 0 || it.value() > votes.value(old[m])))
                old[m] = it.key();
    }
    for (int o = 0; o < job.from->materials.size(); ++o)
        if (!old.contains(o))
            job.left << job.from->materials[o].name;
    // Where nothing was painted, the model keeps looking as it did (some kinds of files forget about metal or roughness).
    auto same = std::make_shared<Model3d>(*job.to);
    for (int m = 0; m < count; ++m)
        if (old[m] >= 0) {
            const Model3d::Material& was = job.from->materials[old[m]];
            same->materials[m].color = was.color;
            same->materials[m].glow = was.glow;
            same->materials[m].roughness = was.roughness;
            same->materials[m].metal = was.metal;
        }
    job.to = same;
    QHash<QString, QJsonObject> lines;
    quint64 id = 0;
    for (int m = 0; m < count; ++m) {
        auto tell = [&](double part) { return !progress || progress(int((m + part) * 100 / count)); };
        if (!tell(0))
            return false;
        if (old[m] < 0) {
            job.made->pages.push_back(ModelDoc::startPage(*job.to, m, Model3d::Color, ++id, job.size, true, true));
            ++job.fresh;
            continue;
        }
        QMap<int, DocPagePtr> pages; // by map
        for (size_t i = 0; i < job.pages->pages.size(); ++i)
            if (job.places[int(i)].first == old[m])
                pages.insert(job.places[int(i)].second, job.pages->pages[i]);
        const DocPagePtr color = pages.value(Model3d::Color);
        const QSize size = color ? color->size : QSize(job.size, job.size);
        const bool stays = sameLayout(job.to, m, job.from, old[m], size);
        ++(stays ? job.kept : job.carried);
        // Pictures the old model came with and that nobody painted yet
        for (int map = 0; map < Model3d::MapCount; ++map)
            if (!pages.contains(map) && !job.from->materials[old[m]].maps[size_t(map)].empty() && job.to->materials[m].maps[size_t(map)].empty())
                pages.insert(map, ModelDoc::startPage(*job.from, old[m], map, 0, size.width(), true, false));
        std::map<std::pair<int, int>, Lookup> lookups; // for each size
        int done = 0;
        for (auto it = pages.constBegin(); it != pages.constEnd(); ++it, ++done) {
            const DocPagePtr& page = it.value();
            const LayerPtr was = page->tree();
            if (!was)
                continue;
            // Small pictures get finer, or their paint would turn blocky in another layout.
            QSize texels = page->size;
            if (!stays && std::max(texels.width(), texels.height()) < 1024)
                texels *= std::ceil(1024.0 / std::max(texels.width(), texels.height()));
            Lookup& spots = lookups[{texels.width(), texels.height()}];
            Turns turns;
            const bool turning = !stays && it.key() == Model3d::Normal;
            if (!stays && (spots.empty() || turning) && !look(job.to, m, texels, job.from, old[m], &spots, turning ? &turns : nullptr, [&](double part) { return tell(part * 0.8); }))
                return false;
            const LayerPtr root = was->shallowClone();
            const Carrier carrier{job, spots, page->size, texels, m, it.key(), stays, lines, plainOf(job.to->materials[m], it.key()), turning ? &turns : nullptr};
            carrier.layer(*root, false);
            auto now = std::make_shared<DocPage>();
            now->id = ++id;
            now->size = texels;
            now->dpi = page->dpi;
            now->activePath = page->activePath;
            now->setTree(root);
            DocPage::Extras extras = page->extras();
            extras.meta["model"] = ModelDoc::note(m, it.key());
            now->setExtras(extras);
            job.made->pages.push_back(now);
            if (!tell(0.8 + 0.2 * (done + 1) / double(pages.size())))
                return false;
        }
    }
    return true;
}

Document* finish(const Job& job)
{
    Document* d = ModelDoc::fromPages(job.to, job.made);
    if (d)
        d->setModified(true);
    return d;
}

} // namespace ModelTransfer
