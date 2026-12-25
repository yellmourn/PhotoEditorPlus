#include "ModelRender.h"

#include "../Parallel.h"
#include "ModelGeometry.h"

#include <QtMath>

#include <atomic>
#include <climits>
#include <cmath>
#include <cstring>
#include <mutex>

// ------------------------------------------------------------------ camera

void ModelCamera::frame(const Model3d& model)
{
    target = model.center();
    distance = double(model.radius()) / std::sin(qDegreesToRadians(fov / 2)) * 1.05;
}

QVector3D ModelCamera::direction() const
{
    const double y = qDegreesToRadians(yaw), p = qDegreesToRadians(pitch);
    return QVector3D(float(std::sin(y) * std::cos(p)), float(std::sin(p)), float(std::cos(y) * std::cos(p)));
}

QVector3D ModelCamera::right() const
{
    const double y = qDegreesToRadians(yaw);
    return QVector3D(float(std::cos(y)), 0, float(-std::sin(y)));
}

QVector3D ModelCamera::up() const { return QVector3D::crossProduct(direction(), right()); }

ModelProjection::ModelProjection(const ModelCamera& c, const QSize& s) : size(s)
{
    // Without perspective the eye moves far away and looks through a very long lens.
    const double fov = c.flat ? 0.2 : c.fov;
    const double half = std::tan(qDegreesToRadians(fov / 2)), distance = c.flat ? c.distance * std::tan(qDegreesToRadians(c.fov / 2)) / half : c.distance;
    const QVector3D d = c.direction(), r = c.right(), u = c.up();
    const double e[3] = {c.target.x() + d.x() * distance, c.target.y() + d.y() * distance, c.target.z() + d.z() * distance};
    eye = QVector3D(float(e[0]), float(e[1]), float(e[2]));
    const double focal = s.height() / 2.0 / half;
    pixel = 1 / focal;
    const double w = s.width() / 2.0, h = s.height() / 2.0;
    for (int k = 0; k < 3; ++k) {
        const double depth = -double(d[k]);
        m[0][k] = focal * double(r[k]) + w * depth;
        m[1][k] = -focal * double(u[k]) + h * depth;
        m[2][k] = depth;
    }
    for (auto& row : m)
        row[3] = -(row[0] * e[0] + row[1] * e[1] + row[2] * e[2]);
}

QPointF ModelProjection::point(const QVector3D& p) const
{
    double v[3];
    map(p, v);
    return std::abs(v[2]) < 1e-12 ? QPointF(-1e9, -1e9) : QPointF(v[0] / v[2], v[1] / v[2]);
}

void ModelProjection::ray(const QPointF& at, QVector3D* from, QVector3D* direction) const
{
    // The point on the plane at distance 1 that lands on this pixel (the 3 x 3 part of the matrix, solved).
    const double r[3] = {at.x(), at.y(), 1};
    const double d = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    double v[3];
    for (int k = 0; k < 3; ++k) {
        double a[3][3];
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                a[i][j] = j == k ? r[i] : m[i][j];
        v[k] = (a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) + a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0])) / d;
    }
    *from = eye;
    *direction = QVector3D(float(v[0]), float(v[1]), float(v[2]));
}

// ------------------------------------------------------------------ pictures in several sizes

void MipImage::set(const QImage& image, bool own)
{
    m_levels.clear();
    if (image.isNull())
        return;
    m_levels << (image.format() == QImage::Format_ARGB32_Premultiplied || image.format() == QImage::Format_RGB32
                     ? (own ? image.copy() : image) : image.convertToFormat(QImage::Format_ARGB32_Premultiplied));
    while (m_levels.last().width() > 1 || m_levels.last().height() > 1) {
        const QSize s(std::max(1, m_levels.last().width() / 2), std::max(1, m_levels.last().height() / 2));
        m_levels << QImage(s, QImage::Format_ARGB32_Premultiplied);
        reduce(int(m_levels.size()) - 1, QRect(QPoint(0, 0), s));
    }
}

void MipImage::update(const QImage& image, const QRect& rect)
{
    if (isNull() || image.size() != m_levels[0].size() || rect.isNull() || image.depth() != 32) {
        set(image, true);
        return;
    }
    QRect r = rect & image.rect();
    for (int y = r.top(); y <= r.bottom(); ++y)
        std::memcpy(m_levels[0].scanLine(y) + r.left() * 4, image.constScanLine(y) + r.left() * 4, size_t(r.width()) * 4);
    for (int i = 1; i < m_levels.size() && !r.isEmpty(); ++i) {
        r = QRect(QPoint(r.left() / 2 - 1, r.top() / 2 - 1), QPoint(r.right() / 2 + 1, r.bottom() / 2 + 1)) & m_levels[i].rect();
        reduce(i, r);
    }
}

void MipImage::reduce(int level, const QRect& rect)
{
    const QImage& from = m_levels[level - 1];
    QImage& to = m_levels[level];
    uchar* bits = to.bits();
    const auto stride = to.bytesPerLine();
    const int w = from.width(), h = from.height();
    parallelBands(rect.top(), rect.bottom(), rect.width() * 4, [&](int first, int last) {
        for (int y = first; y <= last; ++y) {
            const QRgb* a = reinterpret_cast<const QRgb*>(from.constScanLine(std::min(h - 1, y * 2)));
            const QRgb* b = reinterpret_cast<const QRgb*>(from.constScanLine(std::min(h - 1, y * 2 + 1)));
            QRgb* o = reinterpret_cast<QRgb*>(bits + y * stride);
            for (int x = rect.left(); x <= rect.right(); ++x) {
                const int l = std::min(w - 1, x * 2), r = std::min(w - 1, x * 2 + 1);
                const quint32 even = (a[l] & 0xFF00FF) + (a[r] & 0xFF00FF) + (b[l] & 0xFF00FF) + (b[r] & 0xFF00FF) + 0x20002;
                const quint32 odd = (a[l] >> 8 & 0xFF00FF) + (a[r] >> 8 & 0xFF00FF) + (b[l] >> 8 & 0xFF00FF) + (b[r] >> 8 & 0xFF00FF) + 0x20002;
                o[x] = (even >> 2 & 0xFF00FF) | (odd >> 2 & 0xFF00FF) << 8;
            }
        }
    });
}

// ------------------------------------------------------------------ what each pixel shows

void ModelRender::setModel(const ModelPtr& model)
{
    m_hidden.clear();
    m_model = model;
    m_pixels.clear();
    m_projection = ModelProjection();
}

namespace {
// The texel a place (0..1, repeating) falls into.
inline int texelAt(float at, int size)
{
    const float in = at - std::floor(at);
    return std::clamp(int(in * float(size)), 0, size - 1);
}
} // namespace

void ModelRender::trace(const ModelProjection& projection, const QVector<QImage>& holes)
{
    m_projection = projection;
    const int w = projection.size.width(), h = projection.size.height();
    m_pixels.resize(qsizetype(w) * h);
    if (!m_model || w < 1 || h < 1)
        return;
    const Model3d& model = *m_model;
    const int points = int(model.points.size()), count = int(model.triangles.size());
    struct Corner {
        double x, y, w;
    };
    QVector<Corner> places(points);
    Corner* place = places.data();
    parallelBands(0, points - 1, 8, [&](int a, int b) {
        for (int i = a; i <= b; ++i) {
            double v[3];
            projection.map(model.points[i], v);
            place[i] = {v[0], v[1], v[2]};
        }
    });
    const double nearest = double(model.radius()) * 1e-4;
    m_detail.resize(count);
    // First where each triangle lies, then the bands of the picture on their own.
    struct Box {
        int left, top, right, bottom;
    };
    QVector<Box> boxList(count);
    Box* boxes = boxList.data();
    float* detail = m_detail.data();
    parallelBands(0, count - 1, 24, [&](int first, int last) {
        for (int t = first; t <= last; ++t) {
            const Corner &a = place[model.triangles[t].v[0]], &b = place[model.triangles[t].v[1]], &c = place[model.triangles[t].v[2]];
            Box box{1, 1, 0, 0};
            const int in = (a.w > nearest) + (b.w > nearest) + (c.w > nearest);
            if (isHidden(t)) {
            } else if (in == 3) {
                const double x[3] = {a.x / a.w, b.x / b.w, c.x / c.w}, y[3] = {a.y / a.w, b.y / b.w, c.y / c.w};
                const double l = std::min({x[0], x[1], x[2]}), r = std::max({x[0], x[1], x[2]}), u = std::min({y[0], y[1], y[2]}), d = std::max({y[0], y[1], y[2]});
                if (r > 0 && d > 0 && l < w && u < h)
                    box = {int(std::max(0., std::ceil(l - 0.5))), int(std::max(0., std::ceil(u - 0.5))), int(std::min(w - 1., std::floor(r - 0.5))), int(std::min(h - 1., std::floor(d - 0.5)))};
            } else if (in > 0) {
                box = {0, 0, w - 1, h - 1};
            }
            boxes[t] = box;
            const double det = a.x * (b.y * c.w - b.w * c.y) - a.y * (b.x * c.w - b.w * c.x) + a.w * (b.x * c.y - b.y * c.x);
            const QVector2D* uv = &model.uvs[t * 3];
            const double area = std::abs(double(uv[1].x() - uv[0].x()) * double(uv[2].y() - uv[0].y()) - double(uv[1].y() - uv[0].y()) * double(uv[2].x() - uv[0].x()));
            detail[t] = std::abs(det) > 1e-300 ? float(area / std::abs(det)) : 0;
        }
    });
    Pixel* pixels = m_pixels.data();
    // Narrow stripes, handed out as threads get free: models are rarely spread evenly.
    const int stripe = 16, stripes = (h + stripe - 1) / stripe;
    // Neighbors in the list are mostly neighbors on the model: whole groups that lie elsewhere are passed over.
    constexpr int kGroup = 128;
    struct Rows {
        int top = INT_MAX, bottom = -1;
    };
    QVector<Rows> groupList((count + kGroup - 1) / kGroup);
    Rows* groups = groupList.data();
    const int groupCount = int(groupList.size());
    parallelBands(0, groupCount - 1, kGroup, [&](int first, int last) {
        for (int g = first; g <= last; ++g)
            for (int t = g * kGroup; t < std::min(count, (g + 1) * kGroup); ++t)
                if (boxes[t].left <= boxes[t].right && boxes[t].top <= boxes[t].bottom) {
                    groups[g].top = std::min(groups[g].top, boxes[t].top);
                    groups[g].bottom = std::max(groups[g].bottom, boxes[t].bottom);
                }
    });
    std::atomic<int> next{0};
    parallelBands(0, std::max(1, std::min(stripes, 64)) - 1, w * h, [&](int, int) {
        for (;;) {
            const int s = next++;
            if (s >= stripes)
                return;
            const int top = s * stripe, bottom = std::min(h, top + stripe) - 1;
            std::fill(pixels + qsizetype(top) * w, pixels + qsizetype(bottom + 1) * w, Pixel());
            for (int t = 0; t < count; ++t) {
                if (t % kGroup == 0 && (groups[t / kGroup].top > bottom || groups[t / kGroup].bottom < top)) {
                    t += kGroup - 1;
                    continue;
                }
                const Box& box = boxes[t];
                if (box.top > bottom || box.bottom < top || box.left > box.right)
                    continue;
                const Corner &a = place[model.triangles[t].v[0]], &b = place[model.triangles[t].v[1]], &c = place[model.triangles[t].v[2]];
                // Rows of the inverse of (a b c): how much of each corner a pixel shows, divided by its distance.
                double e[3][3] = {{b.y * c.w - b.w * c.y, b.w * c.x - b.x * c.w, b.x * c.y - b.y * c.x},
                                  {c.y * a.w - c.w * a.y, c.w * a.x - c.x * a.w, c.x * a.y - c.y * a.x},
                                  {a.y * b.w - a.w * b.y, a.w * b.x - a.x * b.w, a.x * b.y - a.y * b.x}};
                const double det = a.x * e[0][0] + a.y * e[0][1] + a.w * e[0][2];
                if (std::abs(det) < 1e-300)
                    continue;
                for (auto& row : e)
                    for (double& v : row)
                        v /= det;
                // Back sides lose against a front in the same place.
                const float bias = det < 0 ? 1.f : 1.0003f;
                const int mat = model.triangles[t].material;
                const QImage* hole = mat < holes.size() && !holes[mat].isNull() ? &holes[mat] : nullptr;
                const double dx[3] = {e[0][0], e[1][0], e[2][0]}, sum = dx[0] + dx[1] + dx[2];
                for (int y = std::max(top, box.top); y <= std::min(bottom, box.bottom); ++y) {
                    Pixel* row = pixels + qsizetype(y) * w;
                    const double x0 = 0.5, y0 = y + 0.5;
                    double v[3];
                    int l = box.left, r = box.right;
                    for (int k = 0; k < 3; ++k) {
                        v[k] = e[k][0] * x0 + e[k][1] * y0 + e[k][2];
                        // From where to where this edge lets the row in.
                        if (dx[k] > 0)
                            l = int(std::max(double(l), std::ceil(std::min(-v[k] / dx[k] - 1e-9, double(w)))));
                        else if (dx[k] < 0)
                            r = int(std::min(double(r), std::floor(std::max(-v[k] / dx[k] + 1e-9, -1.))));
                        else if (v[k] < 0)
                            r = -1;
                    }
                    if (l > r)
                        continue;
                    const double total = v[0] + v[1] + v[2];
                    for (int x = l; x <= r; ++x) {
                        const double inverse = total + sum * x;
                        if (!(inverse > 0))
                            continue;
                        const float z = float(1 / inverse);
                        if (z < float(nearest))
                            continue;
                        Pixel& p = row[x];
                        if (p.triangle >= 0 && p.w <= z * bias)
                            continue;
                        const Pixel now{t, float((v[1] + dx[1] * x) / inverse), float((v[2] + dx[2] * x) / inverse), z * bias};
                        if (hole) {
                            const QVector2D* uv = &model.uvs[qsizetype(t) * 3];
                            const QVector2D q = uv[0] * (1 - now.b - now.c) + uv[1] * now.b + uv[2] * now.c;
                            if (qAlpha(reinterpret_cast<const QRgb*>(hole->constScanLine(texelAt(q.y(), hole->height())))[texelAt(q.x(), hole->width())]) < 26)
                                continue;
                        }
                        p = now;
                    }
                }
            }
        }
    });
}

// ------------------------------------------------------------------ light

namespace {

struct Tables {
    float linear[256];
    uchar shown[4097];
    Tables()
    {
        for (int i = 0; i < 256; ++i) {
            const double v = i / 255.0;
            linear[i] = float(v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4));
        }
        for (int i = 0; i <= 4096; ++i) {
            const double v = i / 4096.0;
            shown[i] = uchar(std::lround(255 * (v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1 / 2.4) - 0.055)));
        }
    }
    int show(float v) const { return shown[int(std::clamp(v, 0.f, 1.f) * 4096 + 0.5f)]; }
};
const Tables& tables()
{
    static const Tables t;
    return t;
}

struct Rgb {
    float r = 0, g = 0, b = 0;
    Rgb operator*(float k) const { return {r * k, g * k, b * k}; }
    Rgb operator*(const Rgb& o) const { return {r * o.r, g * o.g, b * o.b}; }
    Rgb operator+(const Rgb& o) const { return {r + o.r, g + o.g, b + o.b}; }
};

struct Lamp {
    QVector3D direction; // towards the lamp
    Rgb color;
    float size; // of its reflection, 0..1
};
struct Stage {
    QVector<Lamp> lamps;
    Rgb sky, side, ground;
};
Stage stage(int light, double turn)
{
    Stage s;
    auto lamp = [&](double around, double high, Rgb color, float size) {
        const double a = qDegreesToRadians(around + turn), h = qDegreesToRadians(high);
        s.lamps << Lamp{QVector3D(float(std::sin(a) * std::cos(h)), float(std::sin(h)), float(std::cos(a) * std::cos(h))), color, size};
    };
    if (light == ModelRender::Daylight) {
        lamp(35, 50, {2.6f, 2.45f, 2.2f}, 0.05f);
        s.sky = {0.55f, 0.68f, 0.9f};
        s.side = {0.42f, 0.46f, 0.5f};
        s.ground = {0.2f, 0.18f, 0.15f};
    } else if (light == ModelRender::Evening) {
        lamp(-60, 14, {2.9f, 1.5f, 0.7f}, 0.08f);
        lamp(130, 30, {0.25f, 0.35f, 0.7f}, 0.4f);
        s.sky = {0.2f, 0.24f, 0.42f};
        s.side = {0.34f, 0.24f, 0.22f};
        s.ground = {0.09f, 0.08f, 0.09f};
    } else {
        lamp(-40, 42, {1.7f, 1.68f, 1.64f}, 0.35f);
        lamp(55, 20, {0.6f, 0.63f, 0.7f}, 0.45f);
        lamp(170, 35, {0.8f, 0.8f, 0.82f}, 0.25f);
        s.sky = {0.5f, 0.5f, 0.52f};
        s.side = {0.3f, 0.3f, 0.31f};
        s.ground = {0.14f, 0.14f, 0.14f};
    }
    return s;
}
// What there is to see (and to be lit by) in a direction, the more blurred the rougher.
Rgb around(const Stage& s, const QVector3D& d, float rough)
{
    const float soft = 0.25f + rough * 0.75f;
    const float up = std::clamp(d.y() / soft, -1.f, 1.f);
    Rgb c = up > 0 ? s.side * (1 - up) + s.sky * up : s.side * (1 + up) + s.ground * -up;
    return c;
}

inline float whole(float v) // floor, without a call into the math library
{
    const int i = int(v);
    return float(v < float(i) ? i - 1 : i);
}
inline QVector3D unit(const QVector3D& v)
{
    const float l = v.x() * v.x() + v.y() * v.y() + v.z() * v.z();
    const float k = l > 1e-30f ? 1 / std::sqrt(l) : 0;
    return QVector3D(v.x() * k, v.y() * k, v.z() * k);
}
inline float fifth(float v)
{
    const float s = v * v;
    return s * s * v;
}
struct Texel {
    float c[4];
};
// The picture at (u, v), repeated beyond its borders; 0..255.
Texel sample(const MipImage& image, float u, float v, float texels, bool sharp)
{
    if (sharp && texels <= 1) { // texels as squares
        const QImage& img = image.level(0);
        const QRgb p = reinterpret_cast<const QRgb*>(img.constScanLine(texelAt(v, img.height())))[texelAt(u, img.width())];
        return {{float(qRed(p)), float(qGreen(p)), float(qBlue(p)), float(qAlpha(p))}};
    }
    // `texels`: how many pixels of the picture one pixel on the screen covers.
    int level = 0;
    for (float t = texels * 0.7071f; t >= 1 && level + 1 < image.levels(); t *= 0.5f)
        ++level;
    const QImage& img = image.level(level);
    const int w = img.width(), h = img.height();
    const float x = (u - whole(u)) * float(w) - 0.5f, y = (v - whole(v)) * float(h) - 0.5f;
    const int xi = int(whole(x)), yi = int(whole(y));
    const float fx = x - float(xi), fy = y - float(yi);
    const int x0 = xi < 0 ? w - 1 : xi, x1 = xi + 1 >= w ? 0 : xi + 1, y0 = yi < 0 ? h - 1 : yi, y1 = yi + 1 >= h ? 0 : yi + 1;
    const QRgb *a = reinterpret_cast<const QRgb*>(img.constScanLine(y0)), *b = reinterpret_cast<const QRgb*>(img.constScanLine(y1));
    const float k[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
    const QRgb p[4] = {a[x0], a[x1], b[x0], b[x1]};
    Texel out{{0, 0, 0, 0}};
    for (int i = 0; i < 4; ++i) {
        out.c[0] += float(qRed(p[i])) * k[i];
        out.c[1] += float(qGreen(p[i])) * k[i];
        out.c[2] += float(qBlue(p[i])) * k[i];
        out.c[3] += float(qAlpha(p[i])) * k[i];
    }
    return out;
}

} // namespace

QString ModelRender::lightName(int light)
{
    static const char* names[LightCount] = {"Studio", "Daylight", "Evening", "No Shading"};
    return QString::fromLatin1(names[std::clamp(light, 0, int(LightCount) - 1)]);
}

QRgb ModelRender::backdrop(int y, int height)
{
    const int v = 62 - 26 * y / std::max(1, height);
    return qRgb(v, v, v + 2);
}

QRect ModelRender::shade(QImage& out, const QVector<Surface>& surfaces, const Look& look, const QRect& rect, int material, const QRect& texture, const QSize& textureSize)
{
    const int w = size().width(), h = size().height();
    const QRect area = rect & QRect(0, 0, w, h);
    if (area.isEmpty() || !m_model || m_pixels.size() != qsizetype(w) * h || out.size() != size())
        return QRect();
    const Model3d& model = *m_model;
    // Only triangles that touch the changed part of the texture matter.
    QVector<uchar> touched;
    if (material >= 0 && !textureSize.isEmpty()) {
        touched.resize(model.triangles.size());
        const float l = float(texture.left() - 2) / float(textureSize.width()), r = float(texture.right() + 3) / float(textureSize.width());
        const float t = float(texture.top() - 2) / float(textureSize.height()), b = float(texture.bottom() + 3) / float(textureSize.height());
        parallelBands(0, int(touched.size()) - 1, 12, [&](int first, int last) {
            for (int i = first; i <= last; ++i) {
                touched[i] = 0;
                if (model.triangles[i].material != material)
                    continue;
                const QVector2D* uv = &model.uvs[i * 3];
                const float ul = std::min({uv[0].x(), uv[1].x(), uv[2].x()}), ur = std::max({uv[0].x(), uv[1].x(), uv[2].x()});
                const float ut = std::min({uv[0].y(), uv[1].y(), uv[2].y()}), ub = std::max({uv[0].y(), uv[1].y(), uv[2].y()});
                // In some repeat of the picture...
                const bool x = std::floor(ur - l) >= std::ceil(ul - r), y = std::floor(ub - t) >= std::ceil(ut - b);
                touched[i] = x && y;
            }
        });
    }
    const Surface plain;
    const Tables& tab = tables();
    const Stage lights = stage(look.light, look.turn);
    const bool lit = look.light != Unlit && look.only < 0;
    const QVector3D eye = m_projection.eye;
    const QVector<QVector4D>* tangents = nullptr; // for normal maps
    std::shared_ptr<const ModelGeometry> geometry;
    if (lit && std::any_of(surfaces.begin(), surfaces.end(), [](const Surface& s) { return s.maps[Model3d::Normal] && !s.maps[Model3d::Normal]->isNull(); })) {
        geometry = ModelGeometry::of(m_model);
        tangents = &geometry->tangents();
    }
    uchar* bits = out.bits();
    const auto stride = out.bytesPerLine();
    const float fold = float(m_projection.pixel) * 1.0f;
    std::mutex lock;
    QRect drawn;
    // Rows are handed out a few at a time: the model rarely fills all of them.
    std::atomic<int> next{area.top()};
    parallelBands(area.top(), area.bottom(), area.width() * (touched.isEmpty() ? 24 : 4), [&](int, int) {
        int left = w, right = -1, top = h, bottom = -1;
        for (int y = next++; y <= area.bottom(); y = next++) {
            const QRgb back = backdrop(y, h);
            const Pixel* row = m_pixels.constData() + qsizetype(y) * w;
            QRgb* o = reinterpret_cast<QRgb*>(bits + y * stride);
            for (int x = area.left(); x <= area.right(); ++x) {
                const Pixel& p = row[x];
                if (p.triangle < 0) {
                    if (touched.isEmpty())
                        o[x] = back;
                    continue;
                }
                if (!touched.isEmpty() && !touched[p.triangle])
                    continue;
                left = std::min(left, x);
                right = std::max(right, x);
                top = std::min(top, y);
                bottom = std::max(bottom, y);
                const Model3d::Triangle& t = model.triangles[p.triangle];
                const Model3d::Material& mat = model.materials[t.material];
                const Surface& s = t.material < surfaces.size() ? surfaces[t.material] : plain;
                const float a = 1 - p.b - p.c;
                const QVector2D* uv = &model.uvs[qsizetype(p.triangle) * 3];
                const float u = uv[0].x() * a + uv[1].x() * p.b + uv[2].x() * p.c, v = uv[0].y() * a + uv[1].y() * p.b + uv[2].y() * p.c;
                const float density = std::sqrt(m_detail[p.triangle] * p.w * p.w * p.w);
                auto look1 = [&](int map, float other) { // a grey map, 0..1
                    const auto& m = s.maps[map];
                    if (!m || m->isNull())
                        return other;
                    const Texel c = sample(*m, u, v, density * float(m->size().width()), model.pixelated);
                    float g = s.channel[map] >= 0 ? c.c[std::min(3, s.channel[map])] : c.c[0] * 0.299f + c.c[1] * 0.587f + c.c[2] * 0.114f;
                    g /= 255;
                    if (s.inverted[map])
                        g = 1 - g;
                    return s.channel[map] >= 0 ? g : g + other * (1 - c.c[3] / 255);
                };
                auto look3 = [&](int map, const QColor& other, bool raw) {
                    const auto& m = s.maps[map];
                    const QRgb c = other.rgb();
                    auto lin = [&](int k) { return raw ? float(k) / 255 : tab.linear[k]; };
                    const Rgb under{lin(qRed(c)), lin(qGreen(c)), lin(qBlue(c))};
                    if (!m || m->isNull())
                        return under;
                    const Texel q = sample(*m, u, v, density * float(m->size().width()), model.pixelated);
                    const float al = q.c[3] / 255;
                    if (al < 0.004f)
                        return under;
                    auto one = [&](int k, float below) {
                        const float full = std::min(255.f, q.c[k] / al);
                        return (raw ? full / 255 : tab.linear[int(full + 0.5f)]) * al + below * (1 - al);
                    };
                    return Rgb{one(0, under.r), one(1, under.g), one(2, under.b)};
                };
                Rgb color;
                if (look.only >= 0 && look.only != Model3d::Color) {
                    if (Model3d::isGreyMap(look.only)) {
                        const float g = look1(look.only, look.only == Model3d::Roughness ? mat.roughness : look.only == Model3d::Metal ? mat.metal : 0.5f);
                        color = {g, g, g};
                    } else {
                        color = look3(look.only, look.only == Model3d::Glow ? mat.glow : QColor(128, 128, 255), true);
                    }
                    color = {tab.linear[int(color.r * 255 + 0.5f)], tab.linear[int(color.g * 255 + 0.5f)], tab.linear[int(color.b * 255 + 0.5f)]};
                } else {
                    color = look3(Model3d::Color, mat.color, false);
                }
                if (lit) {
                    const QVector3D* normals = &model.normals[qsizetype(p.triangle) * 3];
                    QVector3D n = unit(normals[0] * a + normals[1] * p.b + normals[2] * p.c);
                    const QVector3D &p0 = model.points[t.v[0]], &p1 = model.points[t.v[1]], &p2 = model.points[t.v[2]];
                    const QVector3D place = p0 * a + p1 * p.b + p2 * p.c;
                    const QVector3D view = unit(eye - place);
                    const QVector3D face = QVector3D::crossProduct(p1 - p0, p2 - p0);
                    const float turned = QVector3D::dotProduct(face, view) < 0 ? -1.f : 1.f; // seen from behind
                    n *= turned;
                    // Dents and bumps
                    const auto &bump = s.maps[Model3d::Bump], &normal = s.maps[Model3d::Normal];
                    if ((bump && !bump->isNull()) || (normal && !normal->isNull())) {
                        const QVector2D d1 = uv[1] - uv[0], d2 = uv[2] - uv[0];
                        const float det = d1.x() * d2.y() - d1.y() * d2.x();
                        if (std::abs(det) > 1e-20f) {
                            QVector3D tu = ((p1 - p0) * d2.y() - (p2 - p0) * d1.y()) / det, tv = ((p2 - p0) * d1.x() - (p1 - p0) * d2.x()) / det;
                            if (normal && !normal->isNull()) {
                                const Texel c = sample(*normal, u, v, density * float(normal->size().width()), model.pixelated);
                                const float nx = c.c[0] / 127.5f - 1, ny = c.c[1] / 127.5f - 1, nz = c.c[2] / 127.5f - 1;
                                const QVector4D* t3 = &(*tangents)[qsizetype(p.triangle) * 3];
                                const QVector3D right = t3[0].toVector3D() * a + t3[1].toVector3D() * p.b + t3[2].toVector3D() * p.c;
                                n = unit(right * nx + QVector3D::crossProduct(n, right) * (t3[0].w() * ny * turned) + n * std::max(0.05f, nz));
                            }
                            if (bump && !bump->isNull()) {
                                const float step = std::max(1.f, density * float(bump->size().width())) / float(bump->size().width());
                                const float stepV = step * float(bump->size().width()) / float(bump->size().height());
                                const float here = density * float(bump->size().width());
                                auto height = [&](float du, float dv) {
                                    const Texel c = sample(*bump, u + du, v + dv, here, model.pixelated);
                                    return (c.c[0] * 0.299f + c.c[1] * 0.587f + c.c[2] * 0.114f) / 255 + 0.5f * (1 - c.c[3] / 255);
                                };
                                // (the same steepness as in the normal map made from it)
                                const float k = look.bump * 4 / 1024.f;
                                const float hu = (height(step, 0) - height(-step, 0)) / (2 * step) * k * 2, hv = (height(0, stepV) - height(0, -stepV)) / (2 * stepV) * k * 2;
                                n = unit(n - unit(tu) * hu - unit(tv) * hv);
                            }
                        }
                    }
                    const float rough = std::clamp(look1(Model3d::Roughness, mat.roughness), 0.045f, 1.f), metal = std::clamp(look1(Model3d::Metal, mat.metal), 0.f, 1.f);
                    const float nv = std::max(0.02f, QVector3D::dotProduct(n, view));
                    const Rgb mirror{0.04f + (color.r - 0.04f) * metal, 0.04f + (color.g - 0.04f) * metal, 0.04f + (color.b - 0.04f) * metal};
                    const Rgb matte = color * (1 - metal);
                    Rgb sum = matte * around(lights, n, 1);
                    // What is mirrored of the surroundings
                    const QVector3D bounced = n * (2 * QVector3D::dotProduct(n, view)) - view;
                    const float edge = fifth(1 - nv) * (1 - rough * 0.8f);
                    sum = sum + around(lights, bounced, rough) * Rgb{mirror.r + (1 - mirror.r) * edge, mirror.g + (1 - mirror.g) * edge, mirror.b + (1 - mirror.b) * edge};
                    for (const Lamp& l : lights.lamps) {
                        const float nl = QVector3D::dotProduct(n, l.direction);
                        if (nl <= 0)
                            continue;
                        const QVector3D half = unit(l.direction + view);
                        const float r2 = std::max(rough, l.size * 0.5f), alpha = r2 * r2, a2 = alpha * alpha;
                        const float nh = std::max(0.f, QVector3D::dotProduct(n, half)), vh = std::max(0.f, QVector3D::dotProduct(view, half));
                        const float d = nh * nh * (a2 - 1) + 1, k = (r2 + 1) * (r2 + 1) / 8;
                        const float spread = a2 / (3.14159f * d * d) / (4 * (nv * (1 - k) + k) * (nl * (1 - k) + k));
                        const float fresnel = fifth(1 - vh);
                        const Rgb shine{(mirror.r + (1 - mirror.r) * fresnel) * spread, (mirror.g + (1 - mirror.g) * fresnel) * spread, (mirror.b + (1 - mirror.b) * fresnel) * spread};
                        sum = sum + (matte * 0.3183f + shine) * l.color * nl;
                    }
                    sum = sum + look3(Model3d::Glow, mat.glow, false);
                    // Bright spots roll off softly instead of turning into flat white.
                    auto soft = [](float c) { return c < 0.7f ? c : 0.7f + 0.3f * (c - 0.7f) / (c - 0.4f); };
                    color = {soft(sum.r), soft(sum.g), soft(sum.b)};
                }
                if (look.faded >= 0 && look.faded != t.material)
                    color = color * 0.35f + Rgb{0.05f, 0.05f, 0.05f};
                int r = tab.show(color.r), g = tab.show(color.g), b = tab.show(color.b);
                if (look.wire) {
                    // Close to an edge of the triangle, measured in pixels of the screen.
                    const QVector3D &p0 = model.points[t.v[0]], &p1 = model.points[t.v[1]], &p2 = model.points[t.v[2]];
                    const float twice = QVector3D::crossProduct(p1 - p0, p2 - p0).length(), unit = std::max(1e-20f, p.w * fold);
                    const float gap = std::min({a * twice / std::max(1e-20f, (p2 - p1).length()), p.b * twice / std::max(1e-20f, (p2 - p0).length()),
                                                p.c * twice / std::max(1e-20f, (p1 - p0).length())}) / unit;
                    if (gap < 1.2f) {
                        const float k = std::min(1.f, 1.2f - gap) * 0.65f;
                        r = int(float(r) * (1 - k) + 90 * k);
                        g = int(float(g) * (1 - k) + 190 * k);
                        b = int(float(b) * (1 - k) + 255 * k);
                    }
                }
                o[x] = qRgb(r, g, b);
            }
        }
        if (right >= 0) {
            const std::lock_guard<std::mutex> guard(lock);
            drawn |= QRect(QPoint(left, top), QPoint(right, bottom));
        }
    });
    return touched.isEmpty() ? area : drawn;
}

QImage ModelRender::flat(const MipImage& texture, int material, const QSize& size) const
{
    QImage out(size, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    const int w = m_projection.size.width(), h = m_projection.size.height();
    if (!m_model || texture.isNull() || m_pixels.size() != qsizetype(w) * h || size.isEmpty())
        return out;
    // Averaged when more was traced than is asked for.
    const int more = std::clamp(int(std::lround(double(w) / size.width())), 1, 4);
    uchar* bits = out.bits();
    const auto stride = out.bytesPerLine();
    parallelBands(0, size.height() - 1, size.width() * 8, [&](int first, int last) {
        for (int y = first; y <= last; ++y) {
            QRgb* o = reinterpret_cast<QRgb*>(bits + y * stride);
            for (int x = 0; x < size.width(); ++x) {
                float sum[4] = {0, 0, 0, 0};
                int hits = 0;
                for (int j = 0; j < more; ++j)
                    for (int i = 0; i < more; ++i) {
                        const int px = std::min(w - 1, int((x + (i + 0.5) / more) * w / size.width())), py = std::min(h - 1, int((y + (j + 0.5) / more) * h / size.height()));
                        const Pixel& p = at(px, py);
                        if (p.triangle < 0 || m_model->triangles[p.triangle].material != material)
                            continue;
                        const QVector2D* uv = &m_model->uvs[qsizetype(p.triangle) * 3];
                        const QVector2D q = uv[0] * (1 - p.b - p.c) + uv[1] * p.b + uv[2] * p.c;
                        const Texel t = sample(texture, q.x(), q.y(), std::sqrt(m_detail[p.triangle] * p.w * p.w * p.w) * float(texture.size().width()), m_model->pixelated);
                        for (int k = 0; k < 4; ++k)
                            sum[k] += t.c[k];
                        ++hits;
                    }
                if (hits)
                    o[x] = qRgba(int(sum[0] / float(hits) + 0.5f), int(sum[1] / float(hits) + 0.5f), int(sum[2] / float(hits) + 0.5f), int(sum[3] / float(hits) + 0.5f));
            }
        }
    });
    return out;
}
