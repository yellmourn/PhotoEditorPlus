// Rotate Object: TripoSR guesses a whole 3D object from one picture. The object is made once; after that,
// turning it only draws it again, which is quick enough to follow the mouse. Where the photo saw the
// surface its own pixels are used, elsewhere the model's (softer) colours.
#include "ImageEngine.h"
#include "Tasks.h"

#include "ai/AiCatalog.h"

#include <QCryptographicHash>
#include <QPainter>

#include <algorithm>
#include <array>
#include <cmath>

namespace Ai {

using namespace detail;

namespace {

struct V3 {
    float x = 0, y = 0, z = 0;
};
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V3 unit(V3 a)
{
    const float l = std::sqrt(dot(a, a));
    return l > 1e-9f ? a * (1 / l) : V3{0, 0, 1};
}

// The camera TripoSR was trained with: on the x axis, looking at the middle, z up.
constexpr float kDistance = 1.9f;
constexpr float kTan = 0.36397023f; // tan(40 degrees / 2)
constexpr float kRadius = 0.87f;

// Where a point lands in a picture 1 wide and 1 high (z = distance from the camera).
V3 seen(V3 p)
{
    const float d = kDistance - p.x;
    return {0.5f + p.y / (2 * kTan * d), 0.5f - p.z / (2 * kTan * d), d};
}

} // namespace

struct Object3d {
    QByteArray key;
    std::vector<V3> at, normal, color;
    std::vector<quint32> tri; // three per triangle
    QImage photo;             // RGBA, kPhoto x kPhoto: the picture the model saw
    std::vector<float> depth; // of the object in the photo, kPhoto x kPhoto
};

namespace {

constexpr int kPhoto = 1024;

// Draws the triangles into size x size; write(pixel index, triangle, weights a/b/c, depth) for each new nearest one.
template <class Write>
void raster(const Object3d& o, const std::vector<V3>& pos, int size, std::vector<float>& depth, Write write)
{
    depth.assign(size_t(size) * size, 1e9f);
    std::vector<V3> s(pos.size());
    for (size_t i = 0; i < pos.size(); ++i) {
        s[i] = seen(pos[i]);
        s[i].x = s[i].x * size - 0.5f;
        s[i].y = s[i].y * size - 0.5f;
    }
    for (size_t t = 0; t + 2 < o.tri.size(); t += 3) {
        const V3 a = s[o.tri[t]], b = s[o.tri[t + 1]], c = s[o.tri[t + 2]];
        const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
        if (std::abs(area) < 1e-9f)
            continue;
        const int x0 = std::max(0, int(std::ceil(std::min({a.x, b.x, c.x})))), x1 = std::min(size - 1, int(std::floor(std::max({a.x, b.x, c.x}))));
        const int y0 = std::max(0, int(std::ceil(std::min({a.y, b.y, c.y})))), y1 = std::min(size - 1, int(std::floor(std::max({a.y, b.y, c.y}))));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const float wb = ((x - a.x) * (c.y - a.y) - (y - a.y) * (c.x - a.x)) / area;
                const float wc = ((b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x)) / area;
                const float wa = 1 - wb - wc;
                if (wa < -1e-5f || wb < -1e-5f || wc < -1e-5f)
                    continue;
                const float z = wa * a.z + wb * b.z + wc * c.z;
                float& have = depth[size_t(y) * size + x];
                if (z >= have)
                    continue;
                have = z;
                write(size_t(y) * size + x, t, wa, wb, wc);
            }
    }
}

// The surface where density crosses `level`: one point per grid cell it passes through, joined up
// between neighbouring cells ("surface nets").
void surface(const std::vector<float>& f, int n, float level, Object3d* o)
{
    auto at = [&](int x, int y, int z) { return f[(size_t(x) * n + y) * n + z] - level; };
    std::vector<qint32> index(f.size(), -1);
    const float step = 2 * kRadius / (n - 1);
    for (int x = 0; x + 1 < n; ++x)
        for (int y = 0; y + 1 < n; ++y)
            for (int z = 0; z + 1 < n; ++z) {
                float v[8];
                int in = 0;
                for (int k = 0; k < 8; ++k) {
                    v[k] = at(x + (k >> 2), y + ((k >> 1) & 1), z + (k & 1));
                    in += v[k] > 0;
                }
                if (in == 0 || in == 8)
                    continue;
                V3 sum;
                int count = 0;
                for (int k = 0; k < 8; ++k)
                    for (int axis = 1; axis <= 4; axis <<= 1) {
                        const int j = k | axis;
                        if (j == k || (v[k] > 0) == (v[j] > 0))
                            continue;
                        const float t = v[k] / (v[k] - v[j]);
                        V3 p{float(k >> 2), float((k >> 1) & 1), float(k & 1)};
                        (axis == 4 ? p.x : axis == 2 ? p.y : p.z) += t;
                        sum = sum + p;
                        ++count;
                    }
                const V3 p = sum * (1.f / count);
                index[(size_t(x) * n + y) * n + z] = qint32(o->at.size());
                o->at.push_back({(x + p.x) * step - kRadius, (y + p.y) * step - kRadius, (z + p.z) * step - kRadius});
            }
    auto cell = [&](int x, int y, int z) { return index[(size_t(x) * n + y) * n + z]; };
    auto quad = [&](qint32 a, qint32 b, qint32 c, qint32 d, bool flip) {
        if (a < 0 || b < 0 || c < 0 || d < 0)
            return;
        if (flip)
            std::swap(b, d);
        for (const qint32 i : {a, b, c, a, c, d})
            o->tri.push_back(quint32(i));
    };
    for (int x = 1; x + 1 < n; ++x)
        for (int y = 1; y + 1 < n; ++y)
            for (int z = 1; z + 1 < n; ++z) {
                const bool in = at(x, y, z) > 0;
                if (in != (at(x + 1, y, z) > 0))
                    quad(cell(x, y - 1, z - 1), cell(x, y, z - 1), cell(x, y, z), cell(x, y - 1, z), !in);
                if (in != (at(x, y + 1, z) > 0))
                    quad(cell(x - 1, y, z - 1), cell(x - 1, y, z), cell(x, y, z), cell(x, y, z - 1), !in);
                if (in != (at(x, y, z + 1) > 0))
                    quad(cell(x - 1, y - 1, z), cell(x, y - 1, z), cell(x, y, z), cell(x - 1, y, z), !in);
            }
    o->normal.assign(o->at.size(), {});
    for (size_t t = 0; t + 2 < o->tri.size(); t += 3) {
        const V3 a = o->at[o->tri[t]], n3 = cross(o->at[o->tri[t + 1]] - a, o->at[o->tri[t + 2]] - a);
        for (size_t k = 0; k < 3; ++k)
            o->normal[o->tri[t + k]] = o->normal[o->tri[t + k]] + n3;
    }
    for (V3& v : o->normal)
        v = unit(v);
}

} // namespace

// Here, where Object3d is known.
Worker::Worker(Runtime* rt) : m_rt(rt) {}
Worker::~Worker() = default;

// job.image: the object alone on a transparent square (it fills about 85 % of it).
// params: turn (degrees to the right), tilt (degrees towards you), lean, size (of the drawing).
Result Worker::object3d(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    if (!m) {
        r.error = "The selected model isn't in the catalog.";
        return r;
    }
    auto progress = [&job](double v) {
        if (job.progress)
            job.progress(v);
    };
    const QImage src = job.image.convertToFormat(QImage::Format_RGBA8888);
    const QByteArray key = QCryptographicHash::hash(QByteArray::fromRawData(reinterpret_cast<const char*>(src.constBits()), src.sizeInBytes()),
                                                    QCryptographicHash::Md5);
    if (!m_object || m_object->key != key) {
        m_object.reset();
        auto o = std::make_unique<Object3d>();
        o->photo = src.scaled(kPhoto, kPhoto, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888);
        const int side = m->spec.value("size").toInt(512);
        QImage in(side, side, QImage::Format_RGB888);
        in.fill(QColor(128, 128, 128));
        {
            QPainter p(&in);
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.drawImage(in.rect(), o->photo.scaled(side, side, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
        }
        progress(0.05);
        Session* s = session(m->id, AiCatalog::modelFile(*m, "model"), &r.error);
        if (!s)
            return r;
        r.error.clear();
        std::vector<Tensor> planes;
        if (!s->run({{s->inputs().front().name, toTensor(in, {})}}, planes, &r.error))
            return r;
        dropSession(AiCatalog::modelFile(*m, "model")); // over 3 GB, and done
        progress(0.5);
        Session* field = session(m->id, AiCatalog::modelFile(*m, "field"), &r.error);
        if (!field)
            return r;
        r.error.clear();
        // Asks the model about points in space: how solid it is there, and which colour.
        auto ask = [&](const std::vector<V3>& pts, std::vector<float>* density, std::vector<V3>* color, double from, double to) {
            constexpr size_t kAtOnce = 65536;
            for (size_t i = 0; i < pts.size(); i += kAtOnce) {
                if (job.cancelled && job.cancelled->load()) {
                    r.error = "Cancelled.";
                    return false;
                }
                const size_t n = std::min(kAtOnce, pts.size() - i);
                Tensor xyz = Tensor::floats({int64_t(n), 3});
                for (size_t k = 0; k < n; ++k) {
                    xyz.f[k * 3] = pts[i + k].x;
                    xyz.f[k * 3 + 1] = pts[i + k].y;
                    xyz.f[k * 3 + 2] = pts[i + k].z;
                }
                std::vector<Tensor> out;
                if (!field->run({{"triplane", planes[0]}, {"xyz", xyz}}, out, &r.error, {"density", "color"}))
                    return false;
                if (out.size() != 2 || out[0].f.size() != n || out[1].f.size() < n * 3) {
                    r.error = "The model's answer has an unexpected shape.";
                    return false;
                }
                if (density)
                    density->insert(density->end(), out[0].f.begin(), out[0].f.end());
                if (color)
                    for (size_t k = 0; k < n; ++k)
                        color->push_back({out[1].f[k * 3], out[1].f[k * 3 + 1], out[1].f[k * 3 + 2]});
                progress(from + (to - from) * double(i + n) / double(pts.size()));
            }
            return true;
        };
        const float level = jnum(m->spec, "level", 25.f);
        const int coarse = 48, fine = 4; // look roughly first, then closely only near the surface
        const int n = coarse * fine + 1;
        auto place = [n](int i) { return 2 * kRadius * i / (n - 1) - kRadius; };
        const int c1 = coarse + 1;
        std::vector<V3> pts;
        for (int x = 0; x < c1; ++x)
            for (int y = 0; y < c1; ++y)
                for (int z = 0; z < c1; ++z)
                    pts.push_back({place(x * fine), place(y * fine), place(z * fine)});
        std::vector<float> rough;
        if (!ask(pts, &rough, nullptr, 0.5, 0.55))
            return r;
        std::vector<float> grid(size_t(n) * n * n, 0.f);
        std::vector<char> need(grid.size(), 0);
        auto R = [&](int x, int y, int z) {
            return rough[(size_t(std::clamp(x, 0, coarse)) * c1 + std::clamp(y, 0, coarse)) * c1 + std::clamp(z, 0, coarse)];
        };
        for (int x = 0; x < coarse; ++x)
            for (int y = 0; y < coarse; ++y)
                for (int z = 0; z < coarse; ++z) {
                    // Thin parts can hide between the rough points, so neighbours and faint density count too.
                    float lo = 1e9f, hi = -1e9f;
                    for (int dx = -1; dx <= 2; ++dx)
                        for (int dy = -1; dy <= 2; ++dy)
                            for (int dz = -1; dz <= 2; ++dz) {
                                lo = std::min(lo, R(x + dx, y + dy, z + dz));
                                hi = std::max(hi, R(x + dx, y + dy, z + dz));
                            }
                    const bool close = hi > level * 0.2f && lo < level;
                    for (int dx = 0; dx <= fine; ++dx)
                        for (int dy = 0; dy <= fine; ++dy)
                            for (int dz = 0; dz <= fine; ++dz) {
                                const size_t i = (size_t(x * fine + dx) * n + y * fine + dy) * n + z * fine + dz;
                                if (close)
                                    need[i] = 1;
                                else if (!need[i])
                                    grid[i] = lo;
                            }
                }
        pts.clear();
        std::vector<size_t> where;
        for (int x = 0; x < n; ++x)
            for (int y = 0; y < n; ++y)
                for (int z = 0; z < n; ++z)
                    if (const size_t i = (size_t(x) * n + y) * n + z; need[i]) {
                        pts.push_back({place(x), place(y), place(z)});
                        where.push_back(i);
                    }
        std::vector<float> close;
        if (!ask(pts, &close, nullptr, 0.55, 0.9))
            return r;
        for (size_t i = 0; i < where.size(); ++i)
            grid[where[i]] = close[i];
        surface(grid, n, level, o.get());
        if (o->tri.empty()) {
            r.error = "No 3D object could be made from this picture. It works best with one whole object.";
            return r;
        }
        if (!ask(o->at, nullptr, &o->color, 0.9, 0.97))
            return r;
        raster(*o, o->at, kPhoto, o->depth, [](size_t, size_t, float, float, float) {});
        o->key = key;
        m_object = std::move(o);
    }

    const Object3d& o = *m_object;
    const float d2r = 3.14159265f / 180;
    const float turn = jnum(job.params, "turn", 0) * d2r, tilt = jnum(job.params, "tilt", 0) * d2r, lean = jnum(job.params, "lean", 0) * d2r;
    std::vector<V3> pos(o.at.size());
    for (size_t i = 0; i < pos.size(); ++i) {
        V3 p = o.at[i];
        p = {p.x * std::cos(turn) - p.y * std::sin(turn), p.x * std::sin(turn) + p.y * std::cos(turn), p.z};
        p = {p.x * std::cos(tilt) + p.z * std::sin(tilt), p.y, -p.x * std::sin(tilt) + p.z * std::cos(tilt)};
        p = {p.x, p.y * std::cos(lean) + p.z * std::sin(lean), -p.y * std::sin(lean) + p.z * std::cos(lean)};
        pos[i] = p;
    }
    const int size = std::clamp(job.params.value("size").toInt(512), 64, 2048), big = size * 2; // drawn twice as big: smooth edges
    struct Hit {
        qint64 t = -1;
        float a = 0, b = 0, c = 0;
    };
    std::vector<Hit> hits(size_t(big) * big);
    std::vector<float> depth;
    raster(o, pos, big, depth, [&hits](size_t px, size_t t, float a, float b, float c) { hits[px] = {qint64(t), a, b, c}; });
    QImage img(big, big, QImage::Format_RGBA8888);
    img.fill(Qt::transparent);
    for (int y = 0; y < big; ++y) {
        uchar* row = img.scanLine(y);
        for (int x = 0; x < big; ++x) {
            const Hit& h = hits[size_t(y) * big + x];
            if (h.t < 0)
                continue;
            const quint32 i = o.tri[size_t(h.t)], j = o.tri[size_t(h.t) + 1], k = o.tri[size_t(h.t) + 2];
            V3 c = o.color[i] * h.a + o.color[j] * h.b + o.color[k] * h.c;
            // Did the photo see this spot? Then its own pixel is better.
            const V3 p = o.at[i] * h.a + o.at[j] * h.b + o.at[k] * h.c;
            const V3 nrm = unit(o.normal[i] * h.a + o.normal[j] * h.b + o.normal[k] * h.c);
            const float facing = dot(nrm, unit(V3{kDistance, 0, 0} - p));
            const V3 q = seen(p);
            const int px = int(q.x * kPhoto), py = int(q.y * kPhoto);
            if (facing > 0.15f && px >= 0 && py >= 0 && px < kPhoto && py < kPhoto && q.z < o.depth[size_t(py) * kPhoto + px] + 0.03f) {
                const uchar* s = o.photo.constScanLine(py) + px * 4;
                float w = std::clamp((facing - 0.15f) / 0.3f, 0.f, 1.f) * std::clamp((s[3] / 255.f - 0.8f) / 0.2f, 0.f, 1.f);
                w = w * w * (3 - 2 * w);
                c = c * (1 - w) + V3{s[0] / 255.f, s[1] / 255.f, s[2] / 255.f} * w;
            }
            row[x * 4] = uchar(std::clamp(c.x, 0.f, 1.f) * 255 + 0.5f);
            row[x * 4 + 1] = uchar(std::clamp(c.y, 0.f, 1.f) * 255 + 0.5f);
            row[x * 4 + 2] = uchar(std::clamp(c.z, 0.f, 1.f) * 255 + 0.5f);
            row[x * 4 + 3] = 255;
        }
    }
    r.image = img.scaled(size, size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBA8888);
    return r;
}

} // namespace Ai
