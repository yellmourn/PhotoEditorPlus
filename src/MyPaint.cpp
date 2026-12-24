#include "MyPaint.h"

#include "FilterUtil.h"

#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>

extern "C" {
#include "helpers.h"
#include "mypaint-brush.h"
#include "mypaint-surface.h"
}

using Filters::util::parallelRows;

namespace MyPaint {
namespace {

constexpr int kTile = 64;
constexpr float kPi = 3.14159265358979f;

QString ownFolder() { return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/MyPaint"; }

std::vector<Preset>& list()
{
    static std::vector<Preset> all = [] {
        std::vector<Preset> out;
        QFile f(":/mypaint/brushes.json");
        if (f.open(QIODevice::ReadOnly)) {
            const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
            const QImage sheet(":/mypaint/previews.jpg");
            const int cell = o["cell"].toInt(96), columns = std::max(1, o["columns"].toInt(14));
            int i = 0;
            for (const QJsonValue& v : o["brushes"].toArray()) {
                Preset p;
                p.name = v["name"].toString();
                p.group = v["group"].toString();
                p.settings = v["settings"].toObject();
                p.preview = sheet.copy(i % columns * cell, i / columns * cell, cell, cell);
                ++i;
                out.push_back(p);
            }
        }
        for (const QFileInfo& i : QDir(ownFolder()).entryInfoList({"*.myb"}, QDir::Files, QDir::Name | QDir::IgnoreCase)) {
            QFile m(i.filePath());
            Preset p;
            if (!m.open(QIODevice::ReadOnly) || !read(m.readAll(), &p.settings, nullptr))
                continue;
            p.name = i.completeBaseName();
            p.group = "My Brushes";
            p.file = i.filePath();
            p.preview = QImage(i.path() + "/" + i.completeBaseName() + "_prev.png");
            if (p.preview.isNull())
                p.preview = sample(p.settings, {96, 96});
            out.push_back(p);
        }
        return out;
    }();
    return all;
}

// How much paint a dab puts at a point; rr = (distance / radius) squared.
inline float strength(float rr, float hardness)
{
    if (rr > 1.f)
        return 0.f;
    return rr <= hardness ? 1.f - rr * (1.f / hardness - 1.f) : hardness / (1.f - hardness) * (1.f - rr);
}

float lum(const float* c) { return 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2]; }

} // namespace

// ---------------------------------------------------------------- brushes

double Preset::size() const
{
    return 2 * std::exp(settings["radius_logarithmic"].toObject()["base_value"].toDouble(2.0));
}

const std::vector<Preset>& presets() { return list(); }

const Preset& preset(const QString& id)
{
    for (const Preset& p : list())
        if (p.id() == id)
            return p;
    for (const Preset& p : list()) // a good one to begin with
        if (p.id() == "Deevad/2B pencil")
            return p;
    static const Preset none;
    return list().empty() ? none : list().front();
}

bool read(const QByteArray& data, QJsonObject* settings, QString* why)
{
    const QJsonDocument doc = QJsonDocument::fromJson(data);
    if (doc.isObject() && doc.object()["settings"].isObject()) {
        *settings = doc.object()["settings"].toObject();
        return !settings->isEmpty();
    }
    // Up to MyPaint 1.1: one setting a line, "radius_logarithmic 2.5 | pressure 0.0 -1.0, 1.0 0.5".
    QJsonObject out;
    int version = 0;
    for (QString line : QString::fromUtf8(data).split('\n')) {
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        const QStringList parts = line.split('|');
        const QStringList head = parts[0].split(' ', Qt::SkipEmptyParts);
        if (head.size() < 2)
            continue;
        if (head[0] == "version") {
            version = head[1].toInt();
            continue;
        }
        bool ok = false;
        const double base = head[1].toDouble(&ok);
        if (!ok)
            continue; // parent_brush_name and the like
        QJsonObject inputs;
        for (int i = 1; i < parts.size(); ++i) {
            const QString p = parts[i].trimmed();
            const int space = int(p.indexOf(' '));
            QJsonArray points;
            for (const QString& pair : p.mid(space + 1).split(',')) {
                const QStringList xy = pair.trimmed().split(' ', Qt::SkipEmptyParts);
                if (xy.size() == 2)
                    points << QJsonArray{xy[0].toDouble(), xy[1].toDouble()};
            }
            if (space > 0 && points.size() > 1)
                inputs[p.left(space)] = points;
        }
        out[head[0]] = QJsonObject{{"base_value", base}, {"inputs", inputs}};
    }
    if (version == 2 && out.contains("radius_logarithmic")) {
        *settings = out;
        return true;
    }
    if (why)
        *why = "This isn't a MyPaint brush file.";
    return false;
}

int import(const QStringList& files, QString* why)
{
    int n = 0;
    QDir().mkpath(ownFolder());
    for (const QString& path : files) {
        QFile f(path);
        QJsonObject settings;
        QString reason;
        const QFileInfo info(path);
        if (!f.open(QIODevice::ReadOnly))
            reason = "The file can't be read.";
        else if (f.size() > 4 * 1024 * 1024)
            reason = "This isn't a MyPaint brush file.";
        else if (read(f.readAll(), &settings, &reason)) {
            QString name = info.completeBaseName();
            for (int k = 2; QFile::exists(ownFolder() + "/" + name + ".myb"); ++k)
                name = QString("%1 %2").arg(info.completeBaseName()).arg(k);
            QFile out(ownFolder() + "/" + name + ".myb");
            const QByteArray data = QJsonDocument(QJsonObject{{"version", 3}, {"settings", settings}}).toJson(QJsonDocument::Compact);
            if (!out.open(QIODevice::WriteOnly) || out.write(data) != data.size()) {
                reason = out.errorString();
            } else {
                Preset p;
                p.name = name;
                p.group = "My Brushes";
                p.settings = settings;
                p.file = out.fileName();
                const QString picture = info.path() + "/" + info.completeBaseName() + "_prev.png";
                p.preview = QImage(picture);
                if (p.preview.isNull())
                    p.preview = sample(settings, {96, 96});
                else
                    p.preview.save(ownFolder() + "/" + name + "_prev.png");
                list().push_back(p);
                ++n;
            }
        }
        if (why && !reason.isEmpty())
            *why += info.fileName() + ": " + reason + "\n";
    }
    return n;
}

bool remove(const QString& id)
{
    auto& all = list();
    const auto it = std::find_if(all.begin(), all.end(), [&](const Preset& p) { return !p.file.isEmpty() && p.id() == id; });
    if (it == all.end() || !QFile::remove(it->file))
        return false;
    QFile::remove(it->file.chopped(4) + "_prev.png");
    all.erase(it);
    return true;
}

// ---------------------------------------------------------------- surface

struct Surface::Api {
    MyPaintSurface2 s; // first: the engine hands this back to us
    Surface* owner = nullptr;
    static Surface* of(void* self) { return reinterpret_cast<Api*>(self)->owner; }
};

Surface::Surface(const QImage& base) : m_base(base), m_size(base.size()), m_api(std::make_unique<Api>())
{
    Api& a = *m_api;
    a.owner = this;
    mypaint_surface_init(&a.s.parent);
    a.s.parent.destroy = [](MyPaintSurface*) {};
    a.s.parent.save_png = nullptr;
    a.s.parent.begin_atomic = [](MyPaintSurface*) {};
    a.s.parent.end_atomic = [](MyPaintSurface*, MyPaintRectangle*) {};
    a.s.parent.draw_dab = [](MyPaintSurface* self, float x, float y, float radius, float r, float g, float b, float opaque, float hardness,
                             float alpha, float ratio, float angle, float lock, float colorize) {
        return Api::of(self)->dab(x, y, radius, r, g, b, opaque, hardness, alpha, ratio, angle, lock, colorize, 0, 1, 0);
    };
    a.s.parent.get_color = [](MyPaintSurface* self, float x, float y, float radius, float* r, float* g, float* b, float* al) {
        Api::of(self)->color(x, y, radius, r, g, b, al);
    };
    a.s.draw_dab_pigment = [](MyPaintSurface2* self, float x, float y, float radius, float r, float g, float b, float opaque, float hardness,
                              float alpha, float ratio, float angle, float lock, float colorize, float posterize, float levels, float paint) {
        return Api::of(self)->dab(x, y, radius, r, g, b, opaque, hardness, alpha, ratio, angle, lock, colorize, posterize, levels, paint);
    };
    a.s.get_color_pigment = [](MyPaintSurface2* self, float x, float y, float radius, float* r, float* g, float* b, float* al, float) {
        Api::of(self)->color(x, y, radius, r, g, b, al);
    };
    a.s.end_atomic_multi = [](MyPaintSurface2*, MyPaintRectangles*) {};
}

Surface::~Surface() = default;

void* Surface::api() const { return &m_api->s; }

QRect Surface::takeDirty()
{
    const QRect r = m_dirty & QRect(QPoint(0, 0), m_size);
    m_dirty = QRect();
    return r;
}

float* Surface::tile(int tx, int ty)
{
    std::vector<float>& t = m_tiles[quint32(ty) << 16 | quint32(tx)];
    if (t.empty()) {
        t.assign(size_t(kTile) * kTile * 4, 0.f);
        const QRect area = QRect(tx * kTile, ty * kTile, kTile, kTile) & m_base.rect();
        const QImage part = m_base.copy(area).convertToFormat(QImage::Format_RGBA32FPx4_Premultiplied);
        for (int y = 0; y < area.height(); ++y)
            std::copy_n(reinterpret_cast<const float*>(part.constScanLine(y)), size_t(area.width()) * 4, t.data() + size_t(y) * kTile * 4);
    }
    return t.data();
}

const float* Surface::pixel(int x, int y)
{
    return tile(x / kTile, y / kTile) + (size_t(y % kTile) * kTile + size_t(x % kTile)) * 4;
}

int Surface::dab(float cx, float cy, float radius, float r, float g, float b, float opaque, float hardness, float alpha,
                 float ratio, float angle, float lock, float colorize, float posterize, float levels, float pigment)
{
    auto unit = [](float v) { return std::clamp(v, 0.f, 1.f); };
    opaque = unit(opaque);
    hardness = std::min(unit(hardness), 0.9999f);
    alpha = unit(alpha);
    lock = unit(lock);
    colorize = unit(colorize);
    posterize = unit(posterize);
    pigment = unit(pigment);
    const float steps = std::clamp(std::round(levels * 100.f), 1.f, 128.f);
    if (!(radius >= 0.1f) || hardness <= 0.f || opaque <= 0.f || !std::isfinite(cx) || !std::isfinite(cy))
        return 0;
    ratio = std::max(1.f, ratio);
    const float c[3] = {unit(r), unit(g), unit(b)};
    const float normal = (1 - lock) * (1 - colorize) * (1 - posterize);
    const float cs = std::cos(angle / 180.f * kPi), sn = std::sin(angle / 180.f * kPi), over = 1.f / (radius * radius);
    const QRect area = QRect(QPoint(int(std::floor(std::max(-1e6f, cx - radius - 1))), int(std::floor(std::max(-1e6f, cy - radius - 1)))),
                             QPoint(int(std::floor(std::min(1e6f, cx + radius + 1))), int(std::floor(std::min(1e6f, cy + radius + 1))))) &
                       QRect(QPoint(0, 0), m_size);
    if (area.isEmpty())
        return 0;
    auto rr = [&](float x, float y) {
        const float dx = x - cx, dy = y - cy;
        const float across = (dy * cs - dx * sn) * ratio, along = dy * sn + dx * cs;
        return (across * across + along * along) * over;
    };
    float ink[10] = {};
    if (pigment > 0)
        rgb_to_spectral(c[0], c[1], c[2], ink);
    const int tx0 = area.left() / kTile, tx1 = area.right() / kTile, ty0 = area.top() / kTile, ty1 = area.bottom() / kTile;
    const int across = tx1 - tx0 + 1;
    std::vector<float*> tiles;
    for (int ty = ty0; ty <= ty1; ++ty)
        for (int tx = tx0; tx <= tx1; ++tx)
            tiles.push_back(tile(tx, ty));
    auto paintTile = [&](int n) {
        const QPoint at((tx0 + n % across) * kTile, (ty0 + n / across) * kTile);
        const QRect part = QRect(at, QSize(kTile, kTile)) & area;
        for (int y = part.top(); y <= part.bottom(); ++y) {
            float* o = tiles[size_t(n)] + (size_t(y - at.y()) * kTile + size_t(part.left() - at.x())) * 4;
            for (int x = part.left(); x <= part.right(); ++x, o += 4) {
                float m;
                if (radius < 3.f) { // small ones are looked at more closely, for soft edges
                    m = 0;
                    for (int k = 0; k < 16; ++k)
                        m += strength(rr(float(x) + (float(k % 4) + 0.5f) / 4, float(y) + (float(k / 4) + 0.5f) / 4), hardness);
                    m /= 16;
                } else {
                    m = strength(rr(float(x) + 0.5f, float(y) + 0.5f), hardness);
                }
                if (m <= 0.f)
                    continue;
                m *= opaque;
                if (normal > 0) {
                    const float top = m * normal, below = 1 - top, laid = top * alpha, was = o[3];
                    float add[3];
                    for (int i = 0; i < 3; ++i)
                        add[i] = laid * c[i] + below * o[i];
                    const float now = laid + below * was;
                    // Pigments mix like real paint (blue and yellow make green), where there is paint already.
                    const float real = pigment > 0 && alpha > 0 ? pigment * std::min(1.f, was * 1.2f) : 0.f;
                    if (real > 0.001f && now > 1e-5f) {
                        float under[10] = {}, mixed[10], rgb[3] = {};
                        rgb_to_spectral(unit(o[0] / was), unit(o[1] / was), unit(o[2] / was), under);
                        const float k = top / (top + below * was) * alpha;
                        for (int i = 0; i < 10; ++i)
                            mixed[i] = std::exp(std::log(std::max(1e-4f, ink[i])) * k + std::log(std::max(1e-4f, under[i])) * (1 - k));
                        spectral_to_rgb(mixed, rgb);
                        for (int i = 0; i < 3; ++i)
                            add[i] += (unit(rgb[i]) * now - add[i]) * real;
                    }
                    o[0] = add[0], o[1] = add[1], o[2] = add[2], o[3] = now;
                }
                if (lock > 0 && alpha > 0) {
                    const float k = m * lock * (1 - colorize) * (1 - posterize);
                    for (int i = 0; i < 3; ++i)
                        o[i] += (c[i] * o[3] - o[i]) * k;
                }
                if (colorize > 0 && o[3] > 0) { // the ink's color with the picture's light
                    const float bottom[3] = {o[0] / o[3], o[1] / o[3], o[2] / o[3]};
                    const float by = lum(bottom) - lum(c);
                    float v[3] = {c[0] + by, c[1] + by, c[2] + by};
                    const float l = lum(v), lo = std::min({v[0], v[1], v[2]}), hi = std::max({v[0], v[1], v[2]});
                    for (float& e : v) {
                        if (lo < 0)
                            e = l + (e - l) * l / (l - lo);
                        if (hi > 1)
                            e = l + (e - l) * (1 - l) / (hi - l);
                    }
                    for (int i = 0; i < 3; ++i)
                        o[i] += (unit(v[i]) * o[3] - o[i]) * m * colorize;
                }
                if (posterize > 0 && o[3] > 0)
                    for (int i = 0; i < 3; ++i)
                        o[i] += (std::floor(o[i] / o[3] * steps + 0.5f) / steps * o[3] - o[i]) * m * posterize;
            }
        }
    };
    if (tiles.size() > 12)
        parallelRows(int(tiles.size()), paintTile);
    else
        for (int n = 0; n < int(tiles.size()); ++n)
            paintTile(n);
    m_dirty |= area;
    return 1;
}

void Surface::color(float cx, float cy, float radius, float* r, float* g, float* b, float* a)
{
    radius = std::max(1.f, radius);
    const QRect area = QRect(QPoint(int(std::floor(cx - radius)), int(std::floor(cy - radius))),
                             QPoint(int(std::floor(cx + radius)), int(std::floor(cy + radius)))) &
                       QRect(QPoint(0, 0), m_size);
    const int step = std::max(1, int(radius / 24)); // a big dab doesn't need every pixel
    double sum[4] = {}, weight = 0;
    for (int y = area.top(); y <= area.bottom(); y += step)
        for (int x = area.left(); x <= area.right(); x += step) {
            const float dx = float(x) + 0.5f - cx, dy = float(y) + 0.5f - cy;
            const float m = strength((dx * dx + dy * dy) / (radius * radius), 0.5f);
            if (m <= 0)
                continue;
            const float* p = pixel(x, y);
            for (int i = 0; i < 4; ++i)
                sum[i] += double(p[i]) * m;
            weight += m;
        }
    *r = *g = *b = *a = 0;
    if (weight <= 0 || sum[3] <= 0) {
        *g = 1; // (what the engine expects for "nothing here")
        return;
    }
    *a = float(std::min(1.0, sum[3] / weight));
    *r = float(std::clamp(sum[0] / sum[3], 0.0, 1.0));
    *g = float(std::clamp(sum[1] / sum[3], 0.0, 1.0));
    *b = float(std::clamp(sum[2] / sum[3], 0.0, 1.0));
}

// ---------------------------------------------------------------- strokes

Brush::Brush() : m_brush(mypaint_brush_new_with_buckets(256))
{
    mypaint_brush_from_defaults(m_brush);
}

Brush::~Brush() { mypaint_brush_unref(m_brush); }

void Brush::load(const QJsonObject& settings)
{
    mypaint_brush_from_defaults(m_brush);
    for (auto it = settings.begin(); it != settings.end(); ++it) {
        const MyPaintBrushSetting id = mypaint_brush_setting_from_cname(it.key().toLatin1().constData());
        if (int(id) < 0 || int(id) >= MYPAINT_BRUSH_SETTINGS_COUNT)
            continue; // from a newer or older version
        const QJsonObject o = it.value().toObject();
        mypaint_brush_set_base_value(m_brush, id, float(o["base_value"].toDouble()));
        for (int i = 0; i < MYPAINT_BRUSH_INPUTS_COUNT; ++i)
            mypaint_brush_set_mapping_n(m_brush, id, MyPaintBrushInput(i), 0);
        const QJsonObject inputs = o["inputs"].toObject();
        for (auto in = inputs.begin(); in != inputs.end(); ++in) {
            const MyPaintBrushInput input = mypaint_brush_input_from_cname(in.key().toLatin1().constData());
            const QJsonArray pts = in.value().toArray();
            if (int(input) < 0 || int(input) >= MYPAINT_BRUSH_INPUTS_COUNT || pts.size() < 2 || pts.size() > 64)
                continue;
            // The engine wants rising x values.
            bool rising = true;
            for (int k = 1; k < pts.size(); ++k)
                rising &= pts[k].toArray()[0].toDouble() >= pts[k - 1].toArray()[0].toDouble();
            if (!rising)
                continue;
            mypaint_brush_set_mapping_n(m_brush, id, input, int(pts.size()));
            for (int k = 0; k < pts.size(); ++k)
                mypaint_brush_set_mapping_point(m_brush, id, input, k, float(pts[k].toArray()[0].toDouble()), float(pts[k].toArray()[1].toDouble()));
        }
    }
    m_opaque = mypaint_brush_get_base_value(m_brush, MYPAINT_BRUSH_SETTING_OPAQUE);
}

void Brush::setColor(const QColor& c)
{
    float h = std::max(0.f, float(c.hsvHueF())), s = float(c.hsvSaturationF()), v = float(c.valueF());
    mypaint_brush_set_base_value(m_brush, MYPAINT_BRUSH_SETTING_COLOR_H, h);
    mypaint_brush_set_base_value(m_brush, MYPAINT_BRUSH_SETTING_COLOR_S, s);
    mypaint_brush_set_base_value(m_brush, MYPAINT_BRUSH_SETTING_COLOR_V, v);
}

void Brush::setSize(double d)
{
    mypaint_brush_set_base_value(m_brush, MYPAINT_BRUSH_SETTING_RADIUS_LOGARITHMIC, float(std::log(std::max(0.2, d / 2))));
}

void Brush::setOpacity(double f)
{
    mypaint_brush_set_base_value(m_brush, MYPAINT_BRUSH_SETTING_OPAQUE, float(m_opaque * f));
}

void Brush::setErase(bool on)
{
    if (on) {
        mypaint_brush_set_base_value(m_brush, MYPAINT_BRUSH_SETTING_ERASER, 1.f);
        mypaint_brush_set_base_value(m_brush, MYPAINT_BRUSH_SETTING_SMUDGE, 0.f);
    }
}

void Brush::begin(Surface& s, const QPointF& at, double zoom)
{
    mypaint_brush_reset(m_brush);
    mypaint_brush_new_stroke(m_brush);
    to(s, at, 0, {}, 10, zoom);
}

void Brush::to(Surface& s, const QPointF& p, double pressure, const QPointF& tilt, double seconds, double zoom, double rotation)
{
    mypaint_brush_stroke_to_2(m_brush, static_cast<MyPaintSurface2*>(s.api()), float(p.x()), float(p.y()), float(std::clamp(pressure, 0.0, 1.0)),
                              float(std::clamp(tilt.x(), -1.0, 1.0)), float(std::clamp(tilt.y(), -1.0, 1.0)), std::max(0.0001, seconds),
                              float(std::max(0.01, zoom)), 0.f, float(rotation));
}

QImage sample(const QJsonObject& settings, const QSize& size)
{
    QImage img(size, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::white);
    Surface s(img);
    Brush b;
    b.load(settings);
    b.setColor(QColor(40, 40, 40));
    b.setSize(std::min(size.height() / 3.0, 2 * std::exp(settings["radius_logarithmic"].toObject()["base_value"].toDouble(2.0))));
    const double w = size.width(), h = size.height();
    auto at = [&](double t) { return QPointF(w * (0.12 + 0.76 * t), h * (0.5 + 0.28 * std::sin(t * 2 * kPi))); };
    b.begin(s, at(0), 1);
    for (int i = 1; i <= 60; ++i)
        b.to(s, at(i / 60.0), 0.15 + 0.75 * std::sin(i / 60.0 * kPi), {}, 0.015, 1);
    const QRect r = s.takeDirty();
    for (int y = r.top(); y <= r.bottom(); ++y)
        for (int x = r.left(); x <= r.right(); ++x) {
            const float* p = s.pixel(x, y);
            auto v = [](float f) { return int(std::clamp(f, 0.f, 1.f) * 255 + 0.5f); };
            img.setPixel(x, y, qRgba(v(p[0]), v(p[1]), v(p[2]), v(p[3])));
        }
    return img;
}

} // namespace MyPaint
