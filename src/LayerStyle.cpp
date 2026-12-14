#include "LayerStyle.h"

#include "Compositor.h"
#include "PsdDescriptor.h"

#include <QJsonArray>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <mutex>

namespace {

constexpr double kPi = 3.14159265358979323846;

// ------------------------------------------------------------------ JSON helpers

QString blendName(BlendMode m) { return blendModeInfo(m).psdKey; }
BlendMode blendFrom(const QJsonValue& v, BlendMode def)
{
    if (!v.isString())
        return def;
    bool known = false;
    const BlendMode m = blendModeFromPsdKey(v.toString().toLatin1(), &known);
    return known ? m : def;
}
QColor colorFrom(const QJsonValue& v, const QColor& def)
{
    const QColor c(v.toString());
    return c.isValid() ? c : def;
}

QJsonObject fillToJson(const FillData& f)
{
    QJsonObject o;
    o["type"] = int(f.type);
    o["color"] = f.color.name(QColor::HexArgb);
    QJsonArray stops;
    for (const auto& s : f.stops) {
        stops.append(s.first);
        stops.append(s.second.name(QColor::HexArgb));
    }
    o["stops"] = stops;
    o["style"] = f.gradientStyle;
    o["angle"] = f.angle;
    o["scale"] = f.scale;
    o["reverse"] = f.reverse;
    o["patternName"] = f.patternName;
    return o;
}

FillData fillFromJson(const QJsonObject& o, const FillData& def)
{
    FillData f = def;
    if (o.isEmpty())
        return f;
    f.type = FillData::Type(std::clamp(o.value("type").toInt(), 0, 2));
    f.color = colorFrom(o.value("color"), def.color);
    const QJsonArray st = o.value("stops").toArray();
    if (st.size() >= 4) {
        f.stops.clear();
        for (int i = 0; i + 1 < st.size(); i += 2)
            f.stops.append({st[i].toDouble(), colorFrom(st[i + 1], Qt::black)});
    }
    f.gradientStyle = o.value("style").toInt(def.gradientStyle);
    f.angle = o.value("angle").toDouble(def.angle);
    f.scale = o.value("scale").toDouble(def.scale);
    f.reverse = o.value("reverse").toBool(def.reverse);
    f.patternName = o.value("patternName").toString();
    return f;
}

QJsonObject shadowJson(const ShadowFx& s)
{
    return QJsonObject{{"on", s.on}, {"blend", blendName(s.blend)}, {"color", s.color.name()}, {"opacity", s.opacity},
                       {"angle", s.angle}, {"global", s.globalLight}, {"distance", s.distance}, {"spread", s.spread},
                       {"size", s.size}, {"knockout", s.knockout}};
}
ShadowFx shadowFrom(const QJsonObject& o, const ShadowFx& d)
{
    ShadowFx s = d;
    s.on = o.value("on").toBool();
    s.blend = blendFrom(o.value("blend"), d.blend);
    s.color = colorFrom(o.value("color"), d.color);
    s.opacity = o.value("opacity").toInt(d.opacity);
    s.angle = o.value("angle").toDouble(d.angle);
    s.globalLight = o.value("global").toBool(d.globalLight);
    s.distance = o.value("distance").toInt(d.distance);
    s.spread = o.value("spread").toInt(d.spread);
    s.size = o.value("size").toInt(d.size);
    s.knockout = o.value("knockout").toBool(d.knockout);
    return s;
}
QJsonObject glowJson(const GlowFx& g)
{
    return QJsonObject{{"on", g.on}, {"blend", blendName(g.blend)}, {"color", g.color.name()}, {"opacity", g.opacity},
                       {"spread", g.spread}, {"size", g.size}, {"center", g.fromCenter}};
}
GlowFx glowFrom(const QJsonObject& o, const GlowFx& d)
{
    GlowFx g = d;
    g.on = o.value("on").toBool();
    g.blend = blendFrom(o.value("blend"), d.blend);
    g.color = colorFrom(o.value("color"), d.color);
    g.opacity = o.value("opacity").toInt(d.opacity);
    g.spread = o.value("spread").toInt(d.spread);
    g.size = o.value("size").toInt(d.size);
    g.fromCenter = o.value("center").toBool(d.fromCenter);
    return g;
}

// ------------------------------------------------------------------ planes

struct Plane {
    int w = 0, h = 0;
    std::vector<float> v;
    Plane() = default;
    Plane(int w_, int h_, float fill = 0.f) : w(w_), h(h_), v(size_t(w_) * h_, fill) {}
    float& at(int x, int y) { return v[size_t(y) * w + x]; }
    float get(int x, int y) const
    {
        if (x < 0 || y < 0 || x >= w || y >= h)
            return 0.f;
        return v[size_t(y) * w + x];
    }
};

void boxBlur(Plane& p, double size)
{
    const int r = int(std::round(size / 3.0));
    if (r < 1 || p.w == 0)
        return;
    std::vector<float> tmp(p.v.size());
    const int w = p.w, h = p.h;
    for (int pass = 0; pass < 3; ++pass) {
        for (int y = 0; y < h; ++y) {
            const float* s = &p.v[size_t(y) * w];
            float* o = &tmp[size_t(y) * w];
            double acc = 0;
            for (int x = -r; x <= r; ++x)
                acc += (x >= 0 && x < w) ? s[x] : 0.f;
            for (int x = 0; x < w; ++x) {
                o[x] = float(acc / (2 * r + 1));
                const int add = x + r + 1, sub = x - r;
                acc += (add < w ? s[add] : 0.f) - (sub >= 0 ? s[sub] : 0.f);
            }
        }
        for (int x = 0; x < w; ++x) {
            double acc = 0;
            for (int y = -r; y <= r; ++y)
                acc += (y >= 0 && y < h) ? tmp[size_t(y) * w + x] : 0.f;
            for (int y = 0; y < h; ++y) {
                p.v[size_t(y) * w + x] = float(acc / (2 * r + 1));
                const int add = y + r + 1, sub = y - r;
                acc += (add < h ? tmp[size_t(add) * w + x] : 0.f) - (sub >= 0 ? tmp[size_t(sub) * w + x] : 0.f);
            }
        }
    }
}

Plane shifted(const Plane& p, double dx, double dy, float outside)
{
    Plane o(p.w, p.h);
    const int ix = int(std::round(dx)), iy = int(std::round(dy));
    for (int y = 0; y < p.h; ++y)
        for (int x = 0; x < p.w; ++x) {
            const int sx = x - ix, sy = y - iy;
            o.at(x, y) = (sx < 0 || sy < 0 || sx >= p.w || sy >= p.h) ? outside : p.v[size_t(sy) * p.w + sx];
        }
    return o;
}

// Felzenszwalb & Huttenlocher squared Euclidean distance transform.
void edt1d(const float* f, int n, float* d, std::vector<int>& v, std::vector<float>& z)
{
    int k = 0;
    v[0] = 0;
    z[0] = -std::numeric_limits<float>::infinity();
    z[1] = std::numeric_limits<float>::infinity();
    for (int q = 1; q < n; ++q) {
        float s;
        while (true) {
            s = ((f[q] + float(q) * q) - (f[v[size_t(k)]] + float(v[size_t(k)]) * v[size_t(k)])) / (2.f * q - 2.f * v[size_t(k)]);
            if (s <= z[size_t(k)] && k > 0) {
                --k;
                continue;
            }
            break;
        }
        if (s <= z[size_t(k)]) { // k == 0
            v[0] = q;
            z[0] = -std::numeric_limits<float>::infinity();
            z[1] = std::numeric_limits<float>::infinity();
            continue;
        }
        ++k;
        v[size_t(k)] = q;
        z[size_t(k)] = s;
        z[size_t(k) + 1] = std::numeric_limits<float>::infinity();
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (z[size_t(k) + 1] < q)
            ++k;
        const float dq = float(q - v[size_t(k)]);
        d[q] = dq * dq + f[v[size_t(k)]];
    }
}

// Distance (px) from each pixel to the nearest pixel where `feature` is true.
Plane distanceTo(const Plane& a, bool insideIsFeature)
{
    const float inf = 1e10f;
    Plane f(a.w, a.h);
    for (size_t i = 0; i < a.v.size(); ++i)
        f.v[i] = ((a.v[i] >= 0.5f) == insideIsFeature) ? 0.f : inf;
    const int n = std::max(a.w, a.h);
    std::vector<float> col(static_cast<size_t>(n)), out(static_cast<size_t>(n)), z(static_cast<size_t>(n) + 1);
    std::vector<int> v(static_cast<size_t>(n));
    for (int x = 0; x < a.w; ++x) {
        for (int y = 0; y < a.h; ++y)
            col[size_t(y)] = f.v[size_t(y) * a.w + x];
        edt1d(col.data(), a.h, out.data(), v, z);
        for (int y = 0; y < a.h; ++y)
            f.v[size_t(y) * a.w + x] = out[size_t(y)];
    }
    for (int y = 0; y < a.h; ++y) {
        float* row = &f.v[size_t(y) * a.w];
        std::copy(row, row + a.w, col.begin());
        edt1d(col.data(), a.w, out.data(), v, z);
        for (int x = 0; x < a.w; ++x)
            row[x] = std::sqrt(out[size_t(x)]);
    }
    return f;
}

QImage colorImage(const Plane& alpha, const QColor& c, double opacity)
{
    QImage img(alpha.w, alpha.h, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < alpha.h; ++y) {
        QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < alpha.w; ++x) {
            const float a = std::clamp(alpha.v[size_t(y) * alpha.w + x] * float(opacity), 0.f, 1.f);
            const int ai = int(a * 255.f + 0.5f);
            line[x] = qRgba(c.red() * ai / 255, c.green() * ai / 255, c.blue() * ai / 255, ai);
        }
    }
    return img;
}

QImage fillImage(const Plane& alpha, const FillData& f, double opacity, const QRect& area, const QRect& shapeRect)
{
    QImage img(alpha.w, alpha.h, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < alpha.h; ++y) {
        QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < alpha.w; ++x) {
            float a = std::clamp(alpha.v[size_t(y) * alpha.w + x] * float(opacity), 0.f, 1.f);
            if (a <= 0.f) {
                line[x] = 0;
                continue;
            }
            const QRgb c = f.colorAt(area.left() + x - shapeRect.left() + 0.5, area.top() + y - shapeRect.top() + 0.5,
                                     shapeRect.size());
            a *= qAlpha(c) / 255.f;
            const int ai = int(a * 255.f + 0.5f);
            line[x] = qRgba(qRed(c) * ai / 255, qGreen(c) * ai / 255, qBlue(c) * ai / 255, ai);
        }
    }
    return img;
}

QPointF shadowOffset(double angle, double distance)
{
    const double a = angle * kPi / 180.0;
    return QPointF(-std::cos(a) * distance, std::sin(a) * distance);
}

// ------------------------------------------------------------------ cache

struct Key {
    qint64 image = 0, mask = 0;
    QPoint offset, maskOffset;
    bool maskOn = true;
    const void* style = nullptr;
    const void* fill = nullptr;
    QSize doc;
    quint64 groupSig = 0;
    bool operator==(const Key& o) const
    {
        return image == o.image && mask == o.mask && offset == o.offset && maskOffset == o.maskOffset &&
               maskOn == o.maskOn && style == o.style && fill == o.fill && doc == o.doc && groupSig == o.groupSig;
    }
};

using Rendered = LayerStyles::Rendered;
struct Entry {
    Key key;
    std::shared_ptr<const Rendered> rendered;
    quint64 used = 0;
};

std::mutex s_mutex;
std::map<quint64, Entry> s_cache;
quint64 s_tick = 0;

quint64 groupSignature(const Layer& g)
{
    quint64 h = 1469598103934665603ull;
    auto mix = [&h](quint64 v) { h = (h ^ v) * 1099511628211ull; };
    for (const auto& c : g.children) {
        mix(quint64(c->image.cacheKey()));
        mix(quint64(c->offset.x()) << 32 | quint32(c->offset.y()));
        mix(c->visible);
        mix(quint64(c->opacity) << 8 | quint64(c->fillOpacity));
        mix(quint64(c->blend));
        mix(quint64(c->mask.image.cacheKey()));
        mix(reinterpret_cast<quintptr>(c->style.get()));
        mix(reinterpret_cast<quintptr>(c->adjustment.get()));
        mix(reinterpret_cast<quintptr>(c->fill.get()));
        if (c->isGroup)
            mix(groupSignature(*c));
    }
    return h;
}

} // namespace

// ------------------------------------------------------------------ LayerStyle

LayerStyle::LayerStyle()
{
    innerShadow.distance = 5;
    innerShadow.knockout = false;
    innerGlow.blend = BlendMode::Screen;
    colorOverlay.fill.type = FillData::Solid;
    colorOverlay.fill.color = QColor(255, 0, 0);
    gradientOverlay.fill.type = FillData::Gradient;
    gradientOverlay.fill.stops = {{0.0, Qt::black}, {1.0, Qt::white}};
    patternOverlay.fill.type = FillData::Pattern;
    stroke.fill.type = FillData::Solid;
    stroke.fill.color = Qt::black;
}

bool LayerStyle::any() const
{
    return enabled && (dropShadow.on || innerShadow.on || outerGlow.on || innerGlow.on || bevel.on || satin.on ||
                       colorOverlay.on || gradientOverlay.on || patternOverlay.on || stroke.on);
}

QStringList LayerStyle::activeNames() const
{
    QStringList l;
    if (bevel.on) l << "Bevel & Emboss";
    if (stroke.on) l << "Stroke";
    if (innerShadow.on) l << "Inner Shadow";
    if (innerGlow.on) l << "Inner Glow";
    if (satin.on) l << "Satin";
    if (colorOverlay.on) l << "Color Overlay";
    if (gradientOverlay.on) l << "Gradient Overlay";
    if (patternOverlay.on) l << "Pattern Overlay";
    if (outerGlow.on) l << "Outer Glow";
    if (dropShadow.on) l << "Drop Shadow";
    return l;
}

QJsonObject LayerStyle::toJson() const
{
    QJsonObject o;
    o["enabled"] = enabled;
    o["globalAngle"] = globalAngle;
    o["globalAltitude"] = globalAltitude;
    o["dropShadow"] = shadowJson(dropShadow);
    o["innerShadow"] = shadowJson(innerShadow);
    o["outerGlow"] = glowJson(outerGlow);
    o["innerGlow"] = glowJson(innerGlow);
    o["bevel"] = QJsonObject{{"on", bevel.on}, {"style", bevel.style}, {"technique", bevel.technique},
                             {"depth", bevel.depth}, {"up", bevel.up}, {"size", bevel.size}, {"soften", bevel.soften},
                             {"angle", bevel.angle}, {"global", bevel.globalLight}, {"altitude", bevel.altitude},
                             {"hiBlend", blendName(bevel.highlightBlend)}, {"hiColor", bevel.highlightColor.name()},
                             {"hiOpacity", bevel.highlightOpacity}, {"shBlend", blendName(bevel.shadowBlend)},
                             {"shColor", bevel.shadowColor.name()}, {"shOpacity", bevel.shadowOpacity}};
    o["satin"] = QJsonObject{{"on", satin.on}, {"blend", blendName(satin.blend)}, {"color", satin.color.name()},
                             {"opacity", satin.opacity}, {"angle", satin.angle}, {"distance", satin.distance},
                             {"size", satin.size}, {"invert", satin.invert}};
    auto ov = [](const OverlayFx& f) {
        return QJsonObject{{"on", f.on}, {"blend", blendName(f.blend)}, {"opacity", f.opacity}, {"fill", fillToJson(f.fill)}};
    };
    o["colorOverlay"] = ov(colorOverlay);
    o["gradientOverlay"] = ov(gradientOverlay);
    o["patternOverlay"] = ov(patternOverlay);
    o["stroke"] = QJsonObject{{"on", stroke.on}, {"size", stroke.size}, {"position", stroke.position},
                              {"blend", blendName(stroke.blend)}, {"opacity", stroke.opacity},
                              {"fill", fillToJson(stroke.fill)}};
    return o;
}

LayerStyle LayerStyle::fromJson(const QJsonObject& o)
{
    LayerStyle s;
    s.enabled = o.value("enabled").toBool(true);
    s.globalAngle = o.value("globalAngle").toDouble(120);
    s.globalAltitude = o.value("globalAltitude").toDouble(30);
    s.dropShadow = shadowFrom(o.value("dropShadow").toObject(), s.dropShadow);
    s.innerShadow = shadowFrom(o.value("innerShadow").toObject(), s.innerShadow);
    s.outerGlow = glowFrom(o.value("outerGlow").toObject(), s.outerGlow);
    s.innerGlow = glowFrom(o.value("innerGlow").toObject(), s.innerGlow);
    const QJsonObject b = o.value("bevel").toObject();
    s.bevel.on = b.value("on").toBool();
    s.bevel.style = b.value("style").toInt(1);
    s.bevel.technique = b.value("technique").toInt(0);
    s.bevel.depth = b.value("depth").toInt(100);
    s.bevel.up = b.value("up").toBool(true);
    s.bevel.size = b.value("size").toInt(5);
    s.bevel.soften = b.value("soften").toInt(0);
    s.bevel.angle = b.value("angle").toDouble(120);
    s.bevel.globalLight = b.value("global").toBool(true);
    s.bevel.altitude = b.value("altitude").toDouble(30);
    s.bevel.highlightBlend = blendFrom(b.value("hiBlend"), BlendMode::Screen);
    s.bevel.highlightColor = colorFrom(b.value("hiColor"), Qt::white);
    s.bevel.highlightOpacity = b.value("hiOpacity").toInt(75);
    s.bevel.shadowBlend = blendFrom(b.value("shBlend"), BlendMode::Multiply);
    s.bevel.shadowColor = colorFrom(b.value("shColor"), Qt::black);
    s.bevel.shadowOpacity = b.value("shOpacity").toInt(75);
    const QJsonObject sa = o.value("satin").toObject();
    s.satin.on = sa.value("on").toBool();
    s.satin.blend = blendFrom(sa.value("blend"), BlendMode::Multiply);
    s.satin.color = colorFrom(sa.value("color"), Qt::black);
    s.satin.opacity = sa.value("opacity").toInt(50);
    s.satin.angle = sa.value("angle").toDouble(19);
    s.satin.distance = sa.value("distance").toInt(11);
    s.satin.size = sa.value("size").toInt(14);
    s.satin.invert = sa.value("invert").toBool(true);
    auto ov = [](const QJsonObject& j, OverlayFx& f) {
        f.on = j.value("on").toBool();
        f.blend = blendFrom(j.value("blend"), BlendMode::Normal);
        f.opacity = j.value("opacity").toInt(100);
        f.fill = fillFromJson(j.value("fill").toObject(), f.fill);
    };
    ov(o.value("colorOverlay").toObject(), s.colorOverlay);
    ov(o.value("gradientOverlay").toObject(), s.gradientOverlay);
    ov(o.value("patternOverlay").toObject(), s.patternOverlay);
    const QJsonObject st = o.value("stroke").toObject();
    s.stroke.on = st.value("on").toBool();
    s.stroke.size = st.value("size").toInt(3);
    s.stroke.position = st.value("position").toInt(0);
    s.stroke.blend = blendFrom(st.value("blend"), BlendMode::Normal);
    s.stroke.opacity = st.value("opacity").toInt(100);
    s.stroke.fill = fillFromJson(st.value("fill").toObject(), s.stroke.fill);
    return s;
}

// ------------------------------------------------------------------ rendering

namespace LayerStyles {

int extent(const LayerStyle& s)
{
    int e = 0;
    if (s.dropShadow.on)
        e = std::max(e, s.dropShadow.distance + s.dropShadow.size + 2);
    if (s.outerGlow.on)
        e = std::max(e, s.outerGlow.size + 2);
    if (s.stroke.on && s.stroke.position != 1)
        e = std::max(e, s.stroke.size + 2);
    if (s.bevel.on && (s.bevel.style == 0 || s.bevel.style == 2 || s.bevel.style == 3))
        e = std::max(e, s.bevel.size + 2);
    return e;
}

void prepare(const Layer& layer, const QSize& docSize)
{
    if (!layer.style || !layer.style->any()) {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_cache.erase(layer.id());
        return;
    }
    const LayerStyle& st = *layer.style;
    Key key;
    key.image = layer.image.cacheKey();
    key.offset = layer.offset;
    key.mask = layer.mask.image.cacheKey();
    key.maskOffset = layer.mask.offset;
    key.maskOn = layer.mask.enabled;
    key.style = layer.style.get();
    key.fill = layer.fill.get();
    key.doc = docSize;
    if (layer.isGroup)
        key.groupSig = groupSignature(layer);
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        auto it = s_cache.find(layer.id());
        if (it != s_cache.end() && it->second.key == key) {
            it->second.used = ++s_tick;
            return;
        }
    }

    // The layer's shape (alpha), in document coordinates.
    QImage content;
    QPoint contentOffset;
    if (layer.isGroup) {
        content = Compositor::render(layer, docSize);
        contentOffset = QPoint();
    } else if (layer.fill) {
        content = QImage(docSize, QImage::Format_ARGB32_Premultiplied);
        content.fill(Qt::white);
    } else {
        content = layer.image;
        contentOffset = layer.offset;
    }
    auto out = std::make_shared<Rendered>();
    const QRect docRect(QPoint(0, 0), docSize);
    const QRect contentRect = QRect(contentOffset, content.size()).intersected(docRect);
    if (content.isNull() || contentRect.isEmpty()) {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_cache[layer.id()] = Entry{key, out, ++s_tick};
        return;
    }
    const int pad = extent(st) + 2;
    const QRect area = contentRect.adjusted(-pad, -pad, pad, pad).intersected(docRect);
    Plane A(area.width(), area.height());
    const bool useMask = layer.mask.enabled && !layer.mask.isNull();
    QRect shape;
    for (int y = 0; y < A.h; ++y) {
        const int dy = area.top() + y;
        const int sy = dy - contentOffset.y();
        if (sy < 0 || sy >= content.height())
            continue;
        const QRgb* line = reinterpret_cast<const QRgb*>(content.constScanLine(sy));
        for (int x = 0; x < A.w; ++x) {
            const int dx = area.left() + x;
            const int sx = dx - contentOffset.x();
            if (sx < 0 || sx >= content.width())
                continue;
            float a = qAlpha(line[sx]) / 255.f;
            if (useMask)
                a *= layer.mask.valueAt(dx, dy) / 255.f;
            A.at(x, y) = a;
            if (a > 0.f)
                shape |= QRect(dx, dy, 1, 1);
        }
    }
    if (shape.isEmpty())
        shape = contentRect;

    Plane dOut, dIn;
    auto needOut = [&] { if (dOut.w == 0) dOut = distanceTo(A, true); };
    auto needIn = [&] { if (dIn.w == 0) dIn = distanceTo(A, false); };

    auto add = [&](QImage img, BlendMode blend, bool behind) {
        EffectImage e;
        e.image = std::move(img);
        e.offset = area.topLeft();
        e.blend = blend;
        e.behind = behind;
        out->effects.push_back(std::move(e));
    };

    // --- behind the layer
    if (st.dropShadow.on) {
        const ShadowFx& s = st.dropShadow;
        const QPointF off = shadowOffset(s.globalLight ? st.globalAngle : s.angle, s.distance);
        Plane S = shifted(A, off.x(), off.y(), 0.f);
        const double spread = std::clamp(s.spread, 0, 99) / 100.0;
        boxBlur(S, s.size * (1.0 - spread));
        if (spread > 0)
            for (float& v : S.v)
                v = std::min(1.f, v / float(1.0 - spread));
        if (s.knockout)
            for (size_t i = 0; i < S.v.size(); ++i)
                S.v[i] *= 1.f - A.v[i];
        add(colorImage(S, s.color, s.opacity / 100.0), s.blend, true);
    }
    if (st.outerGlow.on) {
        const GlowFx& g = st.outerGlow;
        needOut();
        Plane G(A.w, A.h);
        const double spread = std::clamp(g.spread, 0, 100) / 100.0;
        const double solid = g.size * spread, fade = std::max(0.5, g.size * (1.0 - spread));
        for (size_t i = 0; i < G.v.size(); ++i) {
            const double d = dOut.v[i];
            double t = d <= solid ? 1.0 : std::clamp(1.0 - (d - solid) / fade, 0.0, 1.0);
            t = t * t * (3 - 2 * t);
            G.v[i] = float(std::max(t, double(A.v[i])));
        }
        add(colorImage(G, g.color, g.opacity / 100.0), g.blend, true);
    }

    // --- over the layer (bottom to top)
    if (st.patternOverlay.on && !st.patternOverlay.fill.pattern.isNull())
        add(fillImage(A, st.patternOverlay.fill, st.patternOverlay.opacity / 100.0, area, shape), st.patternOverlay.blend, false);
    if (st.gradientOverlay.on)
        add(fillImage(A, st.gradientOverlay.fill, st.gradientOverlay.opacity / 100.0, area, shape), st.gradientOverlay.blend, false);
    if (st.colorOverlay.on)
        add(colorImage(A, st.colorOverlay.fill.color, st.colorOverlay.opacity / 100.0), st.colorOverlay.blend, false);
    if (st.satin.on) {
        const SatinFx& s = st.satin;
        Plane B = A;
        boxBlur(B, s.size);
        const QPointF off = shadowOffset(s.angle, s.distance);
        const Plane s1 = shifted(B, off.x(), off.y(), 0.f), s2 = shifted(B, -off.x(), -off.y(), 0.f);
        Plane S(A.w, A.h);
        for (size_t i = 0; i < S.v.size(); ++i) {
            float v = std::fabs(s1.v[i] - s2.v[i]);
            if (s.invert)
                v = 1.f - v;
            S.v[i] = v * A.v[i];
        }
        add(colorImage(S, s.color, s.opacity / 100.0), s.blend, false);
    }
    if (st.innerGlow.on) {
        const GlowFx& g = st.innerGlow;
        needIn();
        Plane G(A.w, A.h);
        const double choke = std::clamp(g.spread, 0, 100) / 100.0;
        const double solid = g.size * choke, fade = std::max(0.5, g.size * (1.0 - choke));
        for (size_t i = 0; i < G.v.size(); ++i) {
            const double d = dIn.v[i];
            double t = d <= solid ? 1.0 : std::clamp(1.0 - (d - solid) / fade, 0.0, 1.0);
            t = t * t * (3 - 2 * t);
            if (g.fromCenter)
                t = 1.0 - t;
            G.v[i] = float(t) * A.v[i];
        }
        add(colorImage(G, g.color, g.opacity / 100.0), g.blend, false);
    }
    if (st.innerShadow.on) {
        const ShadowFx& s = st.innerShadow;
        const QPointF off = shadowOffset(s.globalLight ? st.globalAngle : s.angle, s.distance);
        Plane inv(A.w, A.h);
        for (size_t i = 0; i < inv.v.size(); ++i)
            inv.v[i] = 1.f - A.v[i];
        Plane S = shifted(inv, off.x(), off.y(), 1.f);
        const double choke = std::clamp(s.spread, 0, 99) / 100.0;
        boxBlur(S, s.size * (1.0 - choke));
        for (size_t i = 0; i < S.v.size(); ++i) {
            float v = S.v[i];
            if (choke > 0)
                v = std::min(1.f, v / float(1.0 - choke));
            S.v[i] = v * A.v[i];
        }
        add(colorImage(S, s.color, s.opacity / 100.0), s.blend, false);
    }
    if (st.stroke.on) {
        const StrokeFx& s = st.stroke;
        needOut();
        needIn();
        Plane S(A.w, A.h);
        const double outW = s.position == 0 ? s.size : s.position == 2 ? s.size / 2.0 : 0.0;
        const double inW = s.position == 1 ? s.size : s.position == 2 ? s.size / 2.0 : 0.0;
        for (size_t i = 0; i < S.v.size(); ++i) {
            const float a = A.v[i];
            float v = 0.f;
            if (outW > 0)
                v = std::max(v, std::clamp(float(outW + 0.5 - dOut.v[i]), 0.f, 1.f) * (1.f - a) + (a > 0.f && a < 1.f ? a : 0.f));
            if (inW > 0)
                v = std::max(v, std::clamp(float(inW + 0.5 - dIn.v[i]), 0.f, 1.f) * a);
            S.v[i] = std::min(1.f, v);
        }
        if (s.fill.type == FillData::Solid)
            add(colorImage(S, s.fill.color, s.opacity / 100.0), s.blend, false);
        else
            add(fillImage(S, s.fill, s.opacity / 100.0, area, shape), s.blend, false);
    }
    if (st.bevel.on) {
        const BevelFx& b = st.bevel;
        needOut();
        needIn();
        const double size = std::max(1, b.size);
        Plane H(A.w, A.h);
        for (size_t i = 0; i < H.v.size(); ++i) {
            const double in = std::clamp(dIn.v[i] / size, 0.0, 1.0);
            const double outv = std::clamp(dOut.v[i] / size, 0.0, 1.0);
            double h;
            switch (b.style) {
            case 0: h = A.v[i] >= 0.5f ? 1.0 : 1.0 - outv; break;       // outer bevel
            case 2: h = A.v[i] >= 0.5f ? 0.5 + in / 2 : 0.5 - outv / 2; break; // emboss
            case 3: h = A.v[i] >= 0.5f ? in : outv; break;              // pillow emboss
            default: h = in;                                             // inner / stroke emboss
            }
            if (b.technique == 0)
                h = std::sin(h * kPi / 2); // rounder profile for "smooth"
            H.v[i] = float(h);
        }
        if (b.technique != 1)
            boxBlur(H, std::max(2.0, size / 3.0) + b.soften);
        else if (b.soften > 0)
            boxBlur(H, b.soften);
        const double ang = (b.globalLight ? st.globalAngle : b.angle) * kPi / 180.0;
        const double alt = (b.globalLight ? st.globalAltitude : b.altitude) * kPi / 180.0;
        const double lx = std::cos(alt) * std::cos(ang), ly = -std::cos(alt) * std::sin(ang), lz = std::sin(alt);
        const double k = b.depth / 100.0 * size * (b.up ? 1.0 : -1.0);
        Plane hi(A.w, A.h), sh(A.w, A.h);
        for (int y = 0; y < A.h; ++y)
            for (int x = 0; x < A.w; ++x) {
                const double gx = (H.get(std::min(x + 1, A.w - 1), y) - H.get(std::max(x - 1, 0), y)) / 2.0 * k;
                const double gy = (H.get(x, std::min(y + 1, A.h - 1)) - H.get(x, std::max(y - 1, 0))) / 2.0 * k;
                const double nl = std::sqrt(gx * gx + gy * gy + 1.0);
                const double shade = (-gx * lx - gy * ly + lz) / nl - lz;
                double region;
                switch (b.style) {
                case 0: region = 1.0 - A.at(x, y); break;
                case 1: case 4: region = A.at(x, y); break;
                default: region = 1.0;
                }
                if (region <= 0)
                    continue;
                if (shade > 0)
                    hi.at(x, y) = float(std::min(1.0, shade / std::max(0.05, 1.0 - lz)) * region);
                else
                    sh.at(x, y) = float(std::min(1.0, -shade / std::max(0.05, lz)) * region);
            }
        add(colorImage(sh, b.shadowColor, b.shadowOpacity / 100.0), b.shadowBlend, b.style == 0);
        add(colorImage(hi, b.highlightColor, b.highlightOpacity / 100.0), b.highlightBlend, b.style == 0);
    }
    out->bounds = area;

    std::lock_guard<std::mutex> lock(s_mutex);
    s_cache[layer.id()] = Entry{key, out, ++s_tick};
    if (s_cache.size() > 200) {
        // Drop the least recently used half.
        std::vector<std::pair<quint64, quint64>> ages;
        for (const auto& [id, e] : s_cache)
            ages.push_back({e.used, id});
        std::sort(ages.begin(), ages.end());
        for (size_t i = 0; i < ages.size() / 2; ++i)
            s_cache.erase(ages[i].second);
    }
}

std::shared_ptr<const Rendered> rendered(const Layer& layer)
{
    if (!layer.style || !layer.style->any())
        return nullptr;
    std::lock_guard<std::mutex> lock(s_mutex);
    auto it = s_cache.find(layer.id());
    return it == s_cache.end() ? nullptr : it->second.rendered;
}

// ------------------------------------------------------------------ PSD

namespace {

const std::pair<const char*, BlendMode> kPsdBlend[] = {
    {"Nrml", BlendMode::Normal}, {"Dslv", BlendMode::Dissolve}, {"Drkn", BlendMode::Darken},
    {"Mltp", BlendMode::Multiply}, {"CBrn", BlendMode::ColorBurn}, {"linearBurn", BlendMode::LinearBurn},
    {"darkerColor", BlendMode::DarkerColor}, {"Lghn", BlendMode::Lighten}, {"Scrn", BlendMode::Screen},
    {"CDdg", BlendMode::ColorDodge}, {"linearDodge", BlendMode::LinearDodge}, {"lighterColor", BlendMode::LighterColor},
    {"Ovrl", BlendMode::Overlay}, {"SftL", BlendMode::SoftLight}, {"HrdL", BlendMode::HardLight},
    {"vividLight", BlendMode::VividLight}, {"linearLight", BlendMode::LinearLight}, {"pinLight", BlendMode::PinLight},
    {"hardMix", BlendMode::HardMix}, {"Dfrn", BlendMode::Difference}, {"Xclu", BlendMode::Exclusion},
    {"blendSubtraction", BlendMode::Subtract}, {"blendDivide", BlendMode::Divide}, {"H   ", BlendMode::Hue},
    {"Strt", BlendMode::Saturation}, {"Clr ", BlendMode::Color}, {"Lmns", BlendMode::Luminosity},
};

BlendMode psdBlend(const QVariant& v, BlendMode def)
{
    const QString s = v.toString();
    for (const auto& [k, m] : kPsdBlend)
        if (s == QLatin1String(k))
            return m;
    return def;
}

QByteArray psdBlendKey(BlendMode m)
{
    for (const auto& [k, mm] : kPsdBlend)
        if (mm == m)
            return k;
    return "Nrml";
}

QColor psdColor(const QVariant& v, const QColor& def)
{
    const QVariantMap m = v.toMap();
    if (!m.contains("Rd  "))
        return def;
    return QColor(std::clamp(int(m.value("Rd  ").toDouble()), 0, 255), std::clamp(int(m.value("Grn ").toDouble()), 0, 255),
                  std::clamp(int(m.value("Bl  ").toDouble()), 0, 255));
}

int num(const QVariantMap& m, const char* k, int def) { return m.contains(k) ? int(std::lround(m.value(k).toDouble())) : def; }

void readShadow(const QVariantMap& m, ShadowFx& s)
{
    s.on = m.value("enab").toBool();
    s.blend = psdBlend(m.value("Md  "), s.blend);
    s.color = psdColor(m.value("Clr "), s.color);
    s.opacity = num(m, "Opct", s.opacity);
    s.globalLight = m.value("uglg").toBool();
    s.angle = m.value("lagl", s.angle).toDouble();
    s.distance = num(m, "Dstn", s.distance);
    s.spread = num(m, "Ckmt", s.spread);
    s.size = num(m, "blur", s.size);
    if (m.contains("layerConceals"))
        s.knockout = m.value("layerConceals").toBool();
}

void readGlow(const QVariantMap& m, GlowFx& g)
{
    g.on = m.value("enab").toBool();
    g.blend = psdBlend(m.value("Md  "), g.blend);
    g.color = psdColor(m.value("Clr "), g.color);
    g.opacity = num(m, "Opct", g.opacity);
    g.spread = num(m, "Ckmt", g.spread);
    g.size = num(m, "blur", g.size);
    g.fromCenter = m.value("glwS").toString() == "SrcC";
}

void readGradient(const QVariantMap& m, FillData& f)
{
    f.type = FillData::Gradient;
    const QVariantMap grad = m.value("Grad").toMap();
    const QVariantList clrs = grad.value("Clrs").toList();
    if (!clrs.isEmpty()) {
        f.stops.clear();
        for (const QVariant& c : clrs) {
            const QVariantMap cm = c.toMap();
            f.stops.append({std::clamp(cm.value("Lctn").toDouble() / 4096.0, 0.0, 1.0), psdColor(cm.value("Clr "), Qt::black)});
        }
        // Opacity stops
        const QVariantList trns = grad.value("Trns").toList();
        if (!trns.isEmpty()) {
            for (auto& st : f.stops) {
                double a = 100;
                const QVariantMap first = trns.first().toMap();
                a = first.value("Opct", 100).toDouble();
                for (int i = 0; i + 1 < trns.size(); ++i) {
                    const QVariantMap t0 = trns[i].toMap(), t1 = trns[i + 1].toMap();
                    const double l0 = t0.value("Lctn").toDouble() / 4096.0, l1 = t1.value("Lctn").toDouble() / 4096.0;
                    if (st.first >= l0 && st.first <= l1) {
                        const double k = (st.first - l0) / std::max(1e-6, l1 - l0);
                        a = t0.value("Opct", 100).toDouble() * (1 - k) + t1.value("Opct", 100).toDouble() * k;
                    }
                }
                st.second.setAlphaF(std::clamp(a / 100.0, 0.0, 1.0));
            }
        }
        std::sort(f.stops.begin(), f.stops.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    }
    f.angle = m.value("Angl", 90).toDouble();
    const QString type = m.value("Type").toString();
    f.gradientStyle = type == "Rdl " ? 1 : type == "Angl" ? 2 : type == "Rflc" ? 3 : type == "Dmnd" ? 4 : 0;
    f.reverse = m.value("Rvrs").toBool();
    f.scale = m.value("Scl ", 100).toDouble();
}

} // namespace

bool fromPsd(const QByteArray& data, LayerStyle& s)
{
    PsdDescReader r{data, 8}; // version (4) + descriptor version (4)
    const QVariantMap m = r.descriptor();
    if (m.isEmpty())
        return false;
    s = LayerStyle();
    if (m.contains("masterFXSwitch"))
        s.enabled = m.value("masterFXSwitch").toBool();
    if (m.contains("DrSh"))
        readShadow(m.value("DrSh").toMap(), s.dropShadow);
    if (m.contains("IrSh"))
        readShadow(m.value("IrSh").toMap(), s.innerShadow);
    if (m.contains("OrGl"))
        readGlow(m.value("OrGl").toMap(), s.outerGlow);
    if (m.contains("IrGl"))
        readGlow(m.value("IrGl").toMap(), s.innerGlow);
    if (m.contains("ebbl")) {
        const QVariantMap b = m.value("ebbl").toMap();
        BevelFx& e = s.bevel;
        e.on = b.value("enab").toBool();
        e.highlightBlend = psdBlend(b.value("hglM"), e.highlightBlend);
        e.highlightColor = psdColor(b.value("hglC"), e.highlightColor);
        e.highlightOpacity = num(b, "hglO", e.highlightOpacity);
        e.shadowBlend = psdBlend(b.value("sdwM"), e.shadowBlend);
        e.shadowColor = psdColor(b.value("sdwC"), e.shadowColor);
        e.shadowOpacity = num(b, "sdwO", e.shadowOpacity);
        const QString tech = b.value("bvlT").toString();
        e.technique = tech == "PrBL" ? 1 : tech == "Slmt" ? 2 : 0;
        const QString style = b.value("bvlS").toString();
        e.style = style == "OtrB" ? 0 : style == "Embs" ? 2 : style == "PlEb" ? 3 : style == "strokeEmboss" ? 4 : 1;
        e.globalLight = b.value("uglg").toBool();
        e.angle = b.value("lagl", e.angle).toDouble();
        e.altitude = b.value("Lald", e.altitude).toDouble();
        e.depth = num(b, "srgR", e.depth);
        e.size = num(b, "blur", e.size);
        e.up = b.value("bvlD").toString() != "Out ";
        e.soften = num(b, "Sftn", e.soften);
    }
    if (m.contains("ChFX")) {
        const QVariantMap c = m.value("ChFX").toMap();
        s.satin.on = c.value("enab").toBool();
        s.satin.blend = psdBlend(c.value("Md  "), s.satin.blend);
        s.satin.color = psdColor(c.value("Clr "), s.satin.color);
        s.satin.invert = c.value("Invr").toBool();
        s.satin.opacity = num(c, "Opct", s.satin.opacity);
        s.satin.angle = c.value("lagl", s.satin.angle).toDouble();
        s.satin.distance = num(c, "Dstn", s.satin.distance);
        s.satin.size = num(c, "blur", s.satin.size);
    }
    if (m.contains("SoFi")) {
        const QVariantMap c = m.value("SoFi").toMap();
        s.colorOverlay.on = c.value("enab").toBool();
        s.colorOverlay.blend = psdBlend(c.value("Md  "), BlendMode::Normal);
        s.colorOverlay.opacity = num(c, "Opct", 100);
        s.colorOverlay.fill.color = psdColor(c.value("Clr "), Qt::red);
    }
    if (m.contains("GrFl")) {
        const QVariantMap c = m.value("GrFl").toMap();
        s.gradientOverlay.on = c.value("enab").toBool();
        s.gradientOverlay.blend = psdBlend(c.value("Md  "), BlendMode::Normal);
        s.gradientOverlay.opacity = num(c, "Opct", 100);
        readGradient(c, s.gradientOverlay.fill);
    }
    if (m.contains("patternFill")) {
        const QVariantMap c = m.value("patternFill").toMap();
        s.patternOverlay.on = c.value("enab").toBool();
        s.patternOverlay.blend = psdBlend(c.value("Md  "), BlendMode::Normal);
        s.patternOverlay.opacity = num(c, "Opct", 100);
        s.patternOverlay.fill.scale = c.value("Scl ", 100).toDouble();
        s.patternOverlay.fill.patternName = c.value("Ptrn").toMap().value("Nm  ").toString();
    }
    if (m.contains("FrFX")) {
        const QVariantMap c = m.value("FrFX").toMap();
        s.stroke.on = c.value("enab").toBool();
        const QString pos = c.value("Styl").toString();
        s.stroke.position = pos == "InsF" ? 1 : pos == "CtrF" ? 2 : 0;
        s.stroke.blend = psdBlend(c.value("Md  "), BlendMode::Normal);
        s.stroke.opacity = num(c, "Opct", 100);
        s.stroke.size = num(c, "Sz  ", 3);
        s.stroke.fill.color = psdColor(c.value("Clr "), Qt::black);
        if (c.value("PntT").toString() == "GrFl")
            readGradient(c, s.stroke.fill);
    }
    if (m.contains("gagl"))
        s.globalAngle = m.value("gagl").toDouble();
    return true;
}

QByteArray toPsd(const LayerStyle& s)
{
    PsdDescWriter w;
    w.u32(0);
    w.u32(16);
    w.begin("null", 11);
    w.unitF("Scl ", "#Prc", 100);
    w.boolean("masterFXSwitch", s.enabled);
    auto shadow = [&w](const QByteArray& key, const ShadowFx& f, bool drop) {
        w.object(key, key, drop ? 11 : 10);
        w.boolean("enab", f.on);
        w.enumv("Md  ", "BlnM", psdBlendKey(f.blend));
        w.rgb("Clr ", f.color.red(), f.color.green(), f.color.blue());
        w.unitF("Opct", "#Prc", f.opacity);
        w.boolean("uglg", f.globalLight);
        w.unitF("lagl", "#Ang", f.angle);
        w.unitF("Dstn", "#Pxl", f.distance);
        w.unitF("Ckmt", "#Pxl", f.spread);
        w.unitF("blur", "#Pxl", f.size);
        w.unitF("Nose", "#Prc", 0);
        if (drop)
            w.boolean("layerConceals", f.knockout);
    };
    auto glow = [&w](const QByteArray& key, const GlowFx& g, bool inner) {
        w.object(key, key, inner ? 8 : 7);
        w.boolean("enab", g.on);
        w.enumv("Md  ", "BlnM", psdBlendKey(g.blend));
        w.rgb("Clr ", g.color.red(), g.color.green(), g.color.blue());
        w.unitF("Opct", "#Prc", g.opacity);
        w.enumv("GlwT", "BETE", "SfBL");
        w.unitF("Ckmt", "#Pxl", g.spread);
        w.unitF("blur", "#Pxl", g.size);
        if (inner)
            w.enumv("glwS", "IGSr", g.fromCenter ? "SrcC" : "SrcE");
    };
    shadow("DrSh", s.dropShadow, true);
    shadow("IrSh", s.innerShadow, false);
    glow("OrGl", s.outerGlow, false);
    glow("IrGl", s.innerGlow, true);
    {
        const BevelFx& b = s.bevel;
        w.object("ebbl", "ebbl", 16);
        w.boolean("enab", b.on);
        w.enumv("hglM", "BlnM", psdBlendKey(b.highlightBlend));
        w.rgb("hglC", b.highlightColor.red(), b.highlightColor.green(), b.highlightColor.blue());
        w.unitF("hglO", "#Prc", b.highlightOpacity);
        w.enumv("sdwM", "BlnM", psdBlendKey(b.shadowBlend));
        w.rgb("sdwC", b.shadowColor.red(), b.shadowColor.green(), b.shadowColor.blue());
        w.unitF("sdwO", "#Prc", b.shadowOpacity);
        static const char* tech[3] = {"SfBL", "PrBL", "Slmt"};
        w.enumv("bvlT", "bvlT", tech[std::clamp(b.technique, 0, 2)]);
        static const char* style[5] = {"OtrB", "InrB", "Embs", "PlEb", "strokeEmboss"};
        w.enumv("bvlS", "BESl", style[std::clamp(b.style, 0, 4)]);
        w.boolean("uglg", b.globalLight);
        w.unitF("lagl", "#Ang", b.angle);
        w.unitF("Lald", "#Ang", b.altitude);
        w.unitF("srgR", "#Prc", b.depth);
        w.unitF("blur", "#Pxl", b.size);
        w.enumv("bvlD", "BESs", b.up ? "In  " : "Out ");
        w.unitF("Sftn", "#Pxl", b.soften);
    }
    {
        const SatinFx& c = s.satin;
        w.object("ChFX", "ChFX", 8);
        w.boolean("enab", c.on);
        w.enumv("Md  ", "BlnM", psdBlendKey(c.blend));
        w.rgb("Clr ", c.color.red(), c.color.green(), c.color.blue());
        w.boolean("Invr", c.invert);
        w.unitF("Opct", "#Prc", c.opacity);
        w.unitF("lagl", "#Ang", c.angle);
        w.unitF("Dstn", "#Pxl", c.distance);
        w.unitF("blur", "#Pxl", c.size);
    }
    {
        const OverlayFx& c = s.colorOverlay;
        w.object("SoFi", "SoFi", 4);
        w.boolean("enab", c.on);
        w.enumv("Md  ", "BlnM", psdBlendKey(c.blend));
        w.unitF("Opct", "#Prc", c.opacity);
        w.rgb("Clr ", c.fill.color.red(), c.fill.color.green(), c.fill.color.blue());
    }
    {
        const OverlayFx& c = s.gradientOverlay;
        w.object("GrFl", "GrFl", 8);
        w.boolean("enab", c.on);
        w.enumv("Md  ", "BlnM", psdBlendKey(c.blend));
        w.unitF("Opct", "#Prc", c.opacity);
        w.object("Grad", "Grdn", 5);
        w.text("Nm  ", "Custom");
        w.enumv("GrdF", "GrdF", "CstS");
        w.doub("Intr", 4096);
        w.list("Clrs", int(c.fill.stops.size()));
        for (const auto& st : c.fill.stops) {
            w.d.append("Objc");
            w.begin("Clrt", 4);
            w.rgb("Clr ", st.second.red(), st.second.green(), st.second.blue());
            w.enumv("Type", "Clry", "UsrS");
            w.lng("Lctn", int(std::lround(st.first * 4096)));
            w.lng("Mdpn", 50);
        }
        w.list("Trns", int(c.fill.stops.size()));
        for (const auto& st : c.fill.stops) {
            w.d.append("Objc");
            w.begin("TrnS", 3);
            w.unitF("Opct", "#Prc", st.second.alphaF() * 100);
            w.lng("Lctn", int(std::lround(st.first * 4096)));
            w.lng("Mdpn", 50);
        }
        w.unitF("Angl", "#Ang", c.fill.angle);
        static const char* types[5] = {"Lnr ", "Rdl ", "Angl", "Rflc", "Dmnd"};
        w.enumv("Type", "GrdT", types[std::clamp(c.fill.gradientStyle, 0, 4)]);
        w.boolean("Rvrs", c.fill.reverse);
        w.unitF("Scl ", "#Prc", c.fill.scale);
    }
    {
        const StrokeFx& c = s.stroke;
        w.object("FrFX", "FrFX", 7);
        w.boolean("enab", c.on);
        static const char* pos[3] = {"OutF", "InsF", "CtrF"};
        w.enumv("Styl", "FStl", pos[std::clamp(c.position, 0, 2)]);
        w.enumv("PntT", "FrFl", "SClr");
        w.enumv("Md  ", "BlnM", psdBlendKey(c.blend));
        w.unitF("Opct", "#Prc", c.opacity);
        w.unitF("Sz  ", "#Pxl", c.size);
        w.rgb("Clr ", c.fill.color.red(), c.fill.color.green(), c.fill.color.blue());
    }
    return w.d;
}

} // namespace LayerStyles
