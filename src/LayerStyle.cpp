#include "LayerStyle.h"

#include "Compositor.h"
#include "Patterns.h"
#include "PsdDescriptor.h"
#include "PsdNative.h"
#include "VectorPath.h"

#include <QJsonArray>
#include <QPainter>
#include <QPainterPath>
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
    if (f.gradient)
        o["gradient"] = f.gradient->toJson();
    o["style"] = f.gradientStyle;
    o["angle"] = f.angle;
    o["scale"] = f.scale;
    o["reverse"] = f.reverse;
    o["align"] = f.alignLayer;
    o["patternName"] = f.patternName;
    if (f.type == FillData::Pattern && !f.phase.isNull())
        o["phase"] = QJsonArray{f.phase.x(), f.phase.y()};
    if (!f.patternId.isEmpty())
        o["patternId"] = f.patternId;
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
    f.gradient.reset();
    if (o.contains("gradient"))
        f.setGradient(GradientDef::fromJson(o.value("gradient").toObject()));
    f.gradientStyle = o.value("style").toInt(def.gradientStyle);
    f.angle = o.value("angle").toDouble(def.angle);
    f.scale = o.value("scale").toDouble(def.scale);
    f.reverse = o.value("reverse").toBool(def.reverse);
    f.alignLayer = o.value("align").toBool(false); // (files from before this setting: across the canvas)
    f.patternName = o.value("patternName").toString();
    f.phase = QPointF(o.value("phase").toArray().at(0).toDouble(), o.value("phase").toArray().at(1).toDouble());
    f.patternId = o.value("patternId").toString();
    if (f.pattern.isNull() && !f.patternName.isEmpty())
        for (const Pattern& p : Patterns::all())
            if (p.name == f.patternName) {
                f.pattern = p.image;
                break;
            }
    return f;
}

QJsonObject shadowJson(const ShadowFx& s)
{
    return QJsonObject{{"on", s.on}, {"blend", blendName(s.blend)}, {"color", s.color.name()}, {"opacity", s.opacity},
                       {"angle", s.angle}, {"global", s.globalLight}, {"distance", s.distance}, {"spread", s.spread},
                       {"size", s.size}, {"knockout", s.knockout}, {"contour", s.contour}, {"aa", s.antiAliased},
                       {"noise", s.noise}};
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
    s.contour = o.value("contour").toInt(0);
    s.antiAliased = o.value("aa").toBool(false);
    s.noise = o.value("noise").toInt(0);
    return s;
}
QJsonObject glowJson(const GlowFx& g)
{
    return QJsonObject{{"on", g.on}, {"blend", blendName(g.blend)}, {"color", g.color.name()}, {"opacity", g.opacity},
                       {"spread", g.spread}, {"size", g.size}, {"center", g.fromCenter}, {"contour", g.contour},
                       {"aa", g.antiAliased}, {"noise", g.noise}, {"range", g.range}};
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
    g.contour = o.value("contour").toInt(0);
    g.antiAliased = o.value("aa").toBool(false);
    g.noise = o.value("noise").toInt(0);
    g.range = o.value("range").toInt(50);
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

// Soft edges: two running averages as wide as `size`, so an edge fades out over exactly `size` pixels on either
// side (the profile Photoshop's effects have). `outside` = what lies beyond the plane.
void boxBlur(Plane& p, double size, float outside = 0.f)
{
    const int n = int(std::lround(size));
    if (n < 2 || p.w == 0)
        return;
    const int w = p.w, h = p.h;
    std::vector<float> line;
    std::vector<double> sum;
    // Averages of n values, once from the left and once from the right, along one row or column.
    auto run = [&](float* first, int count, size_t step) {
        for (int pass = 0; pass < 2; ++pass) {
            const int before = pass == 0 ? n / 2 : (n - 1) / 2;
            sum.assign(size_t(count) + 1, 0.0);
            for (int i = 0; i < count; ++i)
                sum[size_t(i) + 1] = sum[size_t(i)] + first[size_t(i) * step];
            for (int i = 0; i < count; ++i) {
                const int a = i - before, b = a + n;
                const int ca = std::max(0, a), cb = std::min(count, b);
                first[size_t(i) * step] =
                    float((sum[size_t(cb)] - sum[size_t(ca)] + double(outside) * (n - (cb - ca))) / n);
            }
        }
    };
    for (int y = 0; y < h; ++y)
        run(&p.v[size_t(y) * w], w, 1);
    line.resize(size_t(h));
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y)
            line[size_t(y)] = p.v[size_t(y) * w + x];
        run(line.data(), h, 1);
        for (int y = 0; y < h; ++y)
            p.v[size_t(y) * w + x] = line[size_t(y)];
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
            const QRgb c = f.colorAt(area.left() + x - shapeRect.left() - f.phase.x() + 0.5,
                                     area.top() + y - shapeRect.top() - f.phase.y() + 0.5,
                                     QRectF(-f.phase, QSizeF(shapeRect.size())));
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
    const void* vmask = nullptr;
    QSize doc;
    quint64 groupSig = 0;
    qint64 maskSoft = 0; // mask density and feather
    bool operator==(const Key& o) const
    {
        return image == o.image && mask == o.mask && offset == o.offset && maskOffset == o.maskOffset &&
               maskOn == o.maskOn && style == o.style && fill == o.fill && doc == o.doc && groupSig == o.groupSig &&
               maskSoft == o.maskSoft && vmask == o.vmask;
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
        mix(quint64(c->mask.density) << 32 | quint64(c->mask.feather * 16));
        mix(reinterpret_cast<quintptr>(c->style.get()));
        mix(reinterpret_cast<quintptr>(c->adjustment.get()));
        mix(reinterpret_cast<quintptr>(c->fill.get()));
        mix(reinterpret_cast<quintptr>(c->vmask.get()));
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
                       colorOverlay.on || gradientOverlay.on || patternOverlay.on || stroke.on || anyMore());
}

bool LayerStyle::anyMore() const
{
    auto on = [](const auto& v) {
        for (const auto& f : v)
            if (f.on)
                return true;
        return false;
    };
    return on(moreDropShadows) || on(moreInnerShadows) || on(moreColorOverlays) || on(moreGradientOverlays) || on(moreStrokes);
}

LayerStyle LayerStyle::scaled(double k) const
{
    LayerStyle s = *this;
    // Something that was there stays at least a pixel wide.
    auto px = [k](int& v, int max) { v = v > 0 ? std::clamp(int(std::lround(v * k)), 1, max) : v; };
    auto tile = [k](FillData& f) {
        if (f.type == FillData::Pattern)
            f.scale = std::clamp(f.scale * k, 1.0, 1000.0);
    };
    auto shadow = [&](ShadowFx& f) { px(f.distance, 30000); px(f.size, 250); };
    auto glow = [&](GlowFx& f) { px(f.size, 250); };
    auto stroke = [&](StrokeFx& f) { px(f.size, 250); tile(f.fill); };
    shadow(s.dropShadow);
    shadow(s.innerShadow);
    for (auto& f : s.moreDropShadows)
        shadow(f);
    for (auto& f : s.moreInnerShadows)
        shadow(f);
    glow(s.outerGlow);
    glow(s.innerGlow);
    px(s.bevel.size, 250);
    px(s.bevel.soften, 16);
    s.bevel.textureScale = std::clamp(int(std::lround(s.bevel.textureScale * k)), 1, 1000);
    px(s.satin.distance, 250);
    px(s.satin.size, 250);
    tile(s.patternOverlay.fill);
    stroke(s.stroke);
    for (auto& f : s.moreStrokes)
        stroke(f);
    return s;
}

QStringList LayerStyle::activeNames() const
{
    QStringList l;
    if (bevel.on) l << "Bevel & Emboss";
    if (stroke.on || std::any_of(moreStrokes.begin(), moreStrokes.end(), [](const StrokeFx& f) { return f.on; })) l << "Stroke";
    if (innerShadow.on || std::any_of(moreInnerShadows.begin(), moreInnerShadows.end(), [](const ShadowFx& f) { return f.on; })) l << "Inner Shadow";
    if (innerGlow.on) l << "Inner Glow";
    if (satin.on) l << "Satin";
    if (colorOverlay.on || std::any_of(moreColorOverlays.begin(), moreColorOverlays.end(), [](const OverlayFx& f) { return f.on; })) l << "Color Overlay";
    if (gradientOverlay.on || std::any_of(moreGradientOverlays.begin(), moreGradientOverlays.end(), [](const OverlayFx& f) { return f.on; })) l << "Gradient Overlay";
    if (patternOverlay.on) l << "Pattern Overlay";
    if (outerGlow.on) l << "Outer Glow";
    if (dropShadow.on || std::any_of(moreDropShadows.begin(), moreDropShadows.end(), [](const ShadowFx& f) { return f.on; })) l << "Drop Shadow";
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
                             {"shColor", bevel.shadowColor.name()}, {"shOpacity", bevel.shadowOpacity},
                             {"gloss", bevel.glossContour}, {"glossAA", bevel.glossAntiAliased},
                             {"contourOn", bevel.contourOn}, {"contour", bevel.contour},
                             {"contourAA", bevel.contourAntiAliased}, {"contourRange", bevel.contourRange},
                             {"textureOn", bevel.textureOn}, {"textureName", bevel.textureName}, {"textureId", bevel.textureId},
                             {"textureScale", bevel.textureScale}, {"textureDepth", bevel.textureDepth},
                             {"textureInvert", bevel.textureInvert}, {"textureLink", bevel.textureLink}};
    o["satin"] = QJsonObject{{"on", satin.on}, {"blend", blendName(satin.blend)}, {"color", satin.color.name()},
                             {"opacity", satin.opacity}, {"angle", satin.angle}, {"distance", satin.distance},
                             {"size", satin.size}, {"invert", satin.invert}, {"contour", satin.contour},
                             {"aa", satin.antiAliased}};
    auto ov = [](const OverlayFx& f) {
        return QJsonObject{{"on", f.on}, {"blend", blendName(f.blend)}, {"opacity", f.opacity}, {"fill", fillToJson(f.fill)}};
    };
    o["colorOverlay"] = ov(colorOverlay);
    o["gradientOverlay"] = ov(gradientOverlay);
    o["patternOverlay"] = ov(patternOverlay);
    auto strokeJ = [](const StrokeFx& f) {
        return QJsonObject{{"on", f.on}, {"size", f.size}, {"position", f.position}, {"blend", blendName(f.blend)},
                           {"opacity", f.opacity}, {"fill", fillToJson(f.fill)}};
    };
    o["stroke"] = strokeJ(stroke);
    auto arr = [](const auto& v, const auto& fn) {
        QJsonArray a;
        for (const auto& f : v)
            a.append(fn(f));
        return a;
    };
    if (!moreDropShadows.empty()) o["moreDropShadows"] = arr(moreDropShadows, shadowJson);
    if (!moreInnerShadows.empty()) o["moreInnerShadows"] = arr(moreInnerShadows, shadowJson);
    if (!moreColorOverlays.empty()) o["moreColorOverlays"] = arr(moreColorOverlays, ov);
    if (!moreGradientOverlays.empty()) o["moreGradientOverlays"] = arr(moreGradientOverlays, ov);
    if (!moreStrokes.empty()) o["moreStrokes"] = arr(moreStrokes, strokeJ);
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
    s.bevel.glossContour = b.value("gloss").toInt(0);
    s.bevel.glossAntiAliased = b.value("glossAA").toBool(false);
    s.bevel.contourOn = b.value("contourOn").toBool(false);
    s.bevel.contour = b.value("contour").toInt(0);
    s.bevel.contourAntiAliased = b.value("contourAA").toBool(false);
    s.bevel.contourRange = b.value("contourRange").toInt(50);
    s.bevel.textureOn = b.value("textureOn").toBool(false);
    s.bevel.textureName = b.value("textureName").toString();
    s.bevel.textureId = b.value("textureId").toString();
    s.bevel.textureScale = b.value("textureScale").toInt(100);
    s.bevel.textureDepth = b.value("textureDepth").toInt(100);
    s.bevel.textureInvert = b.value("textureInvert").toBool(false);
    s.bevel.textureLink = b.value("textureLink").toBool(true);
    for (const Pattern& p : Patterns::all())
        if (p.name == s.bevel.textureName) {
            s.bevel.texture = p.image;
            break;
        }
    const QJsonObject sa = o.value("satin").toObject();
    s.satin.on = sa.value("on").toBool();
    s.satin.blend = blendFrom(sa.value("blend"), BlendMode::Multiply);
    s.satin.color = colorFrom(sa.value("color"), Qt::black);
    s.satin.opacity = sa.value("opacity").toInt(50);
    s.satin.angle = sa.value("angle").toDouble(19);
    s.satin.distance = sa.value("distance").toInt(11);
    s.satin.size = sa.value("size").toInt(14);
    s.satin.invert = sa.value("invert").toBool(true);
    s.satin.contour = sa.value("contour").toInt(0);
    s.satin.antiAliased = sa.value("aa").toBool(false);
    auto ov = [](const QJsonObject& j, OverlayFx& f) {
        f.on = j.value("on").toBool();
        f.blend = blendFrom(j.value("blend"), BlendMode::Normal);
        f.opacity = j.value("opacity").toInt(100);
        f.fill = fillFromJson(j.value("fill").toObject(), f.fill);
    };
    ov(o.value("colorOverlay").toObject(), s.colorOverlay);
    ov(o.value("gradientOverlay").toObject(), s.gradientOverlay);
    ov(o.value("patternOverlay").toObject(), s.patternOverlay);
    auto strokeFrom = [](const QJsonObject& st, const StrokeFx& def) {
        StrokeFx f = def;
        f.on = st.value("on").toBool();
        f.size = st.value("size").toInt(3);
        f.position = st.value("position").toInt(0);
        f.blend = blendFrom(st.value("blend"), BlendMode::Normal);
        f.opacity = st.value("opacity").toInt(100);
        f.fill = fillFromJson(st.value("fill").toObject(), def.fill);
        return f;
    };
    s.stroke = strokeFrom(o.value("stroke").toObject(), s.stroke);
    for (const QJsonValue& v : o.value("moreDropShadows").toArray())
        s.moreDropShadows.push_back(shadowFrom(v.toObject(), s.dropShadow));
    for (const QJsonValue& v : o.value("moreInnerShadows").toArray())
        s.moreInnerShadows.push_back(shadowFrom(v.toObject(), LayerStyle().innerShadow));
    for (const QJsonValue& v : o.value("moreColorOverlays").toArray()) {
        OverlayFx f = LayerStyle().colorOverlay;
        ov(v.toObject(), f);
        s.moreColorOverlays.push_back(f);
    }
    for (const QJsonValue& v : o.value("moreGradientOverlays").toArray()) {
        OverlayFx f = LayerStyle().gradientOverlay;
        ov(v.toObject(), f);
        s.moreGradientOverlays.push_back(f);
    }
    for (const QJsonValue& v : o.value("moreStrokes").toArray())
        s.moreStrokes.push_back(strokeFrom(v.toObject(), LayerStyle().stroke));
    return s;
}

// ------------------------------------------------------------------ rendering

namespace LayerStyles {

QStringList contourNames()
{
    return {"Linear", "Cone", "Cone - Inverted", "Cove - Deep", "Cove - Shallow", "Gaussian", "Half Round",
            "Ring", "Ring - Double", "Rolling Slope - Descending", "Rounded Steps", "Sawtooth 1"};
}

double contour(int index, double t)
{
    t = std::clamp(t, 0.0, 1.0);
    switch (index) {
    case 1: return 1.0 - std::fabs(2.0 * t - 1.0);                       // cone
    case 2: return std::fabs(2.0 * t - 1.0);                             // cone inverted
    case 3: return t * t * t;                                            // cove deep
    case 4: return t * t;                                                // cove shallow
    case 5: return t * t * (3.0 - 2.0 * t);                              // gaussian (s-curve)
    case 6: return std::sqrt(std::max(0.0, 1.0 - (1.0 - t) * (1.0 - t))); // half round
    case 7: return std::sin(t * kPi);                                    // ring
    case 8: return std::fabs(std::sin(t * 2.0 * kPi));                   // ring double
    case 9: return std::clamp(1.0 - t + 0.25 * std::sin(t * 2.0 * kPi), 0.0, 1.0); // rolling slope
    case 10: {                                                           // rounded steps
        const double k = t * 4.0, f = std::floor(k), r = k - f;
        return std::min(1.0, (f + r * r * (3.0 - 2.0 * r)) / 4.0);
    }
    case 11: return std::fmod(t * 3.0, 1.0);                             // sawtooth
    default: return t;
    }
}

QImage contourIcon(int index, int size)
{
    QImage img(size, size, QImage::Format_ARGB32_Premultiplied);
    img.fill(QColor(0x2a, 0x2a, 0x2a));
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    QPainterPath path;
    path.moveTo(0, size);
    for (int x = 0; x <= size; ++x)
        path.lineTo(x, size - 1 - contour(index, double(x) / size) * (size - 2));
    path.lineTo(size, size);
    path.closeSubpath();
    p.fillPath(path, QColor(0xc8, 0xc8, 0xc8));
    p.setPen(QColor(0x60, 0x60, 0x60));
    p.drawRect(QRectF(0.5, 0.5, size - 1, size - 1));
    return img;
}

namespace {

// Contour, range and noise applied to an effect's coverage.
void shapeCoverage(Plane& P, int contourIndex, int noise, int range = 100)
{
    if (contourIndex != 0 || range != 100)
        for (float& v : P.v) {
            if (v <= 0.f)
                continue;
            double t = v;
            if (range != 100)
                t = std::clamp(t * 100.0 / std::max(1, range), 0.0, 1.0);
            // (Curves that don't start at nothing still fade out where the effect ends.)
            v = std::min(float(contour(contourIndex, t)), 8.4f * v);
        }
    if (noise > 0) {
        quint32 seed = 0x9e3779b9u;
        const float amt = noise / 100.f;
        for (float& v : P.v) {
            seed = seed * 1664525u + 1013904223u;
            if (v > 0.f)
                v = std::clamp(v * (1.f + amt * (float((seed >> 8) & 0xffff) / 65535.f * 2.f - 1.f)), 0.f, 1.f);
        }
    }
}

} // namespace

int extent(const LayerStyle& s)
{
    int e = 0;
    if (s.dropShadow.on)
        e = std::max(e, s.dropShadow.distance + s.dropShadow.size + 2);
    for (const ShadowFx& d : s.moreDropShadows)
        if (d.on)
            e = std::max(e, d.distance + d.size + 2);
    for (const StrokeFx& k : s.moreStrokes)
        if (k.on && k.position != 1)
            e = std::max(e, k.size + 2);
    if (s.outerGlow.on)
        e = std::max(e, s.outerGlow.size + 2);
    if (s.stroke.on && s.stroke.position != 1)
        e = std::max(e, s.stroke.size + 2);
    if (s.bevel.on && (s.bevel.style == 0 || s.bevel.style == 2 || s.bevel.style == 3))
        e = std::max(e, s.bevel.size + 3);
    return e;
}

// How far from a place its look can depend on the shape (for shapes that go on beyond the canvas).
static int reach(const LayerStyle& s)
{
    int r = 0;
    for (const ShadowFx* f : {&s.dropShadow, &s.innerShadow})
        if (f->on)
            r = std::max(r, f->size + f->distance);
    for (const auto* more : {&s.moreDropShadows, &s.moreInnerShadows})
        for (const ShadowFx& f : *more)
            if (f.on)
                r = std::max(r, f.size + f.distance);
    for (const GlowFx* g : {&s.outerGlow, &s.innerGlow})
        if (g->on)
            r = std::max(r, g->size);
    if (s.bevel.on)
        r = std::max(r, s.bevel.size + s.bevel.soften);
    if (s.satin.on)
        r = std::max(r, s.satin.size + s.satin.distance);
    if (s.stroke.on)
        r = std::max(r, s.stroke.size);
    for (const StrokeFx& f : s.moreStrokes)
        if (f.on)
            r = std::max(r, f.size);
    return r;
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
    key.maskSoft = qint64(layer.mask.density) * 1000000 + qint64(std::lround(layer.mask.feather * 100));
    if (layer.mask.enabled)
        layer.mask.prepareSoft();
    key.style = layer.style.get();
    key.fill = layer.fill.get();
    key.vmask = layer.vmask.get();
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
        content = QImage(1, 1, QImage::Format_ARGB32_Premultiplied); // (stands for "everywhere", see below)
    } else {
        content = layer.image;
        contentOffset = layer.offset;
    }
    auto out = std::make_shared<Rendered>();
    const QRect docRect(QPoint(0, 0), docSize);
    // (room for the blurs of inner effects as well, which look at what is around the shape)
    const int pad = std::max(extent(st), reach(st)) + 2;
    // (Parts beyond the canvas count as well: the edge of the canvas is not an edge of the shape.)
    const int beyond = pad;
    const QRect nearby = docRect.adjusted(-beyond, -beyond, beyond, beyond);
    const QRect contentRect = layer.fill && !layer.isGroup ? nearby : QRect(contentOffset, content.size()).intersected(nearby);
    if (content.isNull() || contentRect.isEmpty()) {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_cache[layer.id()] = Entry{key, out, ++s_tick};
        return;
    }
    const QRect area = contentRect.adjusted(-pad, -pad, pad, pad).intersected(nearby);
    Plane A(area.width(), area.height());
    const bool useMask = layer.mask.enabled && !layer.mask.isNull();
    const VectorMask* vmask = layer.vmask && layer.vmask->enabled ? layer.vmask.get() : nullptr;
    QRect shape;
    const bool everywhere = layer.fill && !layer.isGroup; // fill layers have no edges of their own
    for (int y = 0; y < A.h; ++y) {
        const int dy = area.top() + y;
        const int sy = dy - contentOffset.y();
        if (!everywhere && (sy < 0 || sy >= content.height()))
            continue;
        const QRgb* line = everywhere ? nullptr : reinterpret_cast<const QRgb*>(content.constScanLine(sy));
        for (int x = 0; x < A.w; ++x) {
            const int dx = area.left() + x;
            const int sx = dx - contentOffset.x();
            if (!everywhere && (sx < 0 || sx >= content.width()))
                continue;
            float a = everywhere ? 1.f : qAlpha(line[sx]) / 255.f;
            if (useMask)
                a *= layer.mask.shownAt(dx, dy);
            if (vmask)
                a *= vmask->at(dx, dy);
            A.at(x, y) = a;
            if (a > 0.f)
                shape |= QRect(dx, dy, 1, 1);
        }
    }
    if (shape.isEmpty())
        shape = contentRect;
    if (everywhere)
        shape = shape.intersected(docRect); // gradients stretch across what the canvas shows

    Plane dOut, dIn;
    auto needOut = [&] { if (dOut.w == 0) dOut = distanceTo(A, true); };
    auto needIn = [&] { if (dIn.w == 0) dIn = distanceTo(A, false); };

    // The shape (or everything around it) grown by the solid part of the size, then faded over the rest.
    auto soft = [&](double size, double percent, bool around) {
        percent = std::clamp(percent, 0.0, 100.0) / 100.0;
        const double solid = std::floor(size * percent + 0.5);
        Plane S(A.w, A.h);
        if (solid > 0)
            around ? needIn() : needOut();
        for (size_t i = 0; i < S.v.size(); ++i) {
            S.v[i] = around ? 1.f - A.v[i] : A.v[i];
            if (solid > 0)
                S.v[i] = std::max(S.v[i], std::clamp(float(solid + 1.0) - (around ? dIn : dOut).v[i], 0.f, 1.f));
        }
        boxBlur(S, size - solid, around ? 1.f : 0.f);
        return S;
    };

    auto add = [&](QImage img, BlendMode blend, bool behind) {
        EffectImage e;
        e.image = std::move(img);
        e.offset = area.topLeft();
        e.blend = blend;
        e.behind = behind;
        out->effects.push_back(std::move(e));
    };

    // --- behind the layer
    auto dropShadow = [&](const ShadowFx& s) {
        if (!s.on)
            return;
        const QPointF off = shadowOffset(s.globalLight ? st.globalAngle : s.angle, s.distance);
        Plane S = shifted(soft(s.size, s.spread, false), off.x(), off.y(), 0.f);
        shapeCoverage(S, s.contour, s.noise);
        if (s.knockout)
            for (size_t i = 0; i < S.v.size(); ++i)
                S.v[i] *= 1.f - A.v[i];
        add(colorImage(S, s.color, s.opacity / 100.0), s.blend, true);
    };
    // Extra copies sit below the first one, as listed in the dialog (last = lowest).
    for (auto it = st.moreDropShadows.rbegin(); it != st.moreDropShadows.rend(); ++it)
        dropShadow(*it);
    dropShadow(st.dropShadow);
    if (st.outerGlow.on) {
        const GlowFx& g = st.outerGlow;
        Plane G = soft(g.size, g.spread, false);
        shapeCoverage(G, g.contour, g.noise, g.range); // (the usual 50% makes the edge itself solid)
        add(colorImage(G, g.color, g.opacity / 100.0), g.blend, true);
    }

    // --- over the layer (bottom to top)
    if (st.patternOverlay.on && !st.patternOverlay.fill.pattern.isNull())
        add(fillImage(A, st.patternOverlay.fill, st.patternOverlay.opacity / 100.0, area, shape), st.patternOverlay.blend, false);
    auto gradientOverlay = [&](const OverlayFx& o) {
        if (o.on)
            add(fillImage(A, o.fill, o.opacity / 100.0, area, shape), o.blend, false);
    };
    for (auto it = st.moreGradientOverlays.rbegin(); it != st.moreGradientOverlays.rend(); ++it)
        gradientOverlay(*it);
    gradientOverlay(st.gradientOverlay);
    auto colorOverlay = [&](const OverlayFx& o) {
        if (o.on)
            add(colorImage(A, o.fill.color, o.opacity / 100.0), o.blend, false);
    };
    for (auto it = st.moreColorOverlays.rbegin(); it != st.moreColorOverlays.rend(); ++it)
        colorOverlay(*it);
    colorOverlay(st.colorOverlay);
    if (st.satin.on) {
        const SatinFx& s = st.satin;
        Plane B = A;
        boxBlur(B, s.size);
        const QPointF off = shadowOffset(s.angle, std::max(1, s.distance));
        const Plane s1 = shifted(B, off.x(), off.y(), 0.f), s2 = shifted(B, -off.x(), -off.y(), 0.f);
        Plane S(A.w, A.h);
        for (size_t i = 0; i < S.v.size(); ++i) {
            float v = std::fabs(s1.v[i] - s2.v[i]);
            if (s.invert)
                v = 1.f - v;
            S.v[i] = float(contour(s.contour, v)) * A.v[i];
        }
        add(colorImage(S, s.color, s.opacity / 100.0), s.blend, false);
    }
    if (st.innerGlow.on) {
        const GlowFx& g = st.innerGlow;
        Plane G = soft(g.size, g.spread, true);
        if (g.fromCenter)
            for (float& v : G.v)
                v = 1.f - std::min(1.f, v * 100.f / std::max(1, g.range));
        shapeCoverage(G, g.contour, g.noise, g.fromCenter ? 100 : g.range);
        for (size_t i = 0; i < G.v.size(); ++i)
            G.v[i] *= A.v[i];
        add(colorImage(G, g.color, g.opacity / 100.0), g.blend, false);
    }
    auto innerShadow = [&](const ShadowFx& s) {
        if (!s.on)
            return;
        const QPointF off = shadowOffset(s.globalLight ? st.globalAngle : s.angle, s.distance);
        Plane S = shifted(soft(s.size, s.spread, true), off.x(), off.y(), 1.f);
        shapeCoverage(S, s.contour, s.noise);
        for (size_t i = 0; i < S.v.size(); ++i)
            S.v[i] *= A.v[i];
        add(colorImage(S, s.color, s.opacity / 100.0), s.blend, false);
    };
    for (auto it = st.moreInnerShadows.rbegin(); it != st.moreInnerShadows.rend(); ++it)
        innerShadow(*it);
    innerShadow(st.innerShadow);
    auto stroke = [&](const StrokeFx& s) {
        if (!s.on)
            return;
        needOut();
        needIn();
        Plane S(A.w, A.h);
        const double outW = s.position == 0 ? s.size : s.position == 2 ? s.size / 2.0 : 0.0;
        const double inW = s.position == 1 ? s.size : s.position == 2 ? s.size / 2.0 : 0.0;
        // An outside stroke goes behind the layer, so half-covered pixels at the edge mix the two colors smoothly.
        const bool behind = inW <= 0;
        const float filled = layer.fillOpacity / 255.f;
        for (size_t i = 0; i < S.v.size(); ++i) {
            const float a = A.v[i];
            float v = 0.f;
            if (outW > 0) {
                v = std::clamp(float(outW + 1.0 - dOut.v[i]), 0.f, 1.f) * (1.f - a) + (a > 0.f && a < 1.f ? a : 0.f);
                if (behind) // full where the layer covers the rest of the pixel, only the free part where its fill is hidden
                    v *= (1.f - a) / std::max(1e-4f, 1.f - a * filled);
            }
            if (inW > 0)
                v = std::max(v, std::clamp(float(inW + 1.0 - dIn.v[i]), 0.f, 1.f) * a);
            S.v[i] = std::min(1.f, v);
        }
        if (s.fill.type == FillData::Solid)
            add(colorImage(S, s.fill.color, s.opacity / 100.0), s.blend, behind);
        else {
            // Gradients run across the frame including its width; patterns start where the shape does.
            const int out = s.fill.type == FillData::Gradient ? int(std::ceil(outW)) : 0;
            add(fillImage(S, s.fill, s.opacity / 100.0, area, shape.adjusted(-out, -out, out, out)), s.blend, behind);
        }
    };
    for (auto it = st.moreStrokes.rbegin(); it != st.moreStrokes.rend(); ++it)
        stroke(*it);
    stroke(st.stroke);
    if (st.bevel.on) {
        const BevelFx& b = st.bevel;
        needOut();
        needIn();
        const int size = std::max(1, b.size);
        // The surface as a height in pixels. It always rises by half the size: over the size on one side of the
        // edge (outer and inner bevel) or over half of it on both sides (emboss).
        const bool both = b.style == 2 || b.style == 3;
        const double inside = both ? size / 2.0 : size, outside = inside;
        const double rise = size / 2.0;
        Plane H;
        if (b.technique == 0) {
            H = A;
            boxBlur(H, inside, everywhere ? 1.f : 0.f);
            for (float& v : H.v)
                v = float(v * inside);
        } else {
            H = Plane(A.w, A.h);
            const double top = both || b.style != 0 ? inside + 0.5 : 0.5;
            const double low = both || b.style == 0 ? outside + 1.5 : 0.5;
            const double slope = rise / (both ? size + 2.0 : size + 1.0);
            for (size_t i = 0; i < H.v.size(); ++i) {
                const bool in = A.v[i] >= 0.5f;
                double d = in ? dIn.v[i] - 0.5 : 0.5 - dOut.v[i];
                // (The side that isn't shown goes on rising or falling, so its light doesn't bend at the edge.)
                d = std::clamp(d, b.style == 0 || both ? -low : -4.0 * size - 8, b.style == 0 ? 4.0 * size + 8 : top);
                H.v[i] = float(d * slope + (b.technique == 2 ? (in ? 0.5 : -0.5) * slope : 0.0));
            }
        }
        if (b.contourOn) {
            const double range = std::max(1, b.contourRange) / 50.0;
            const double base = b.style == 0 || (both && b.technique == 0) ? 0.0 : rise;
            for (float& v : H.v) {
                double t = b.technique == 0 ? (v - base) / rise : both ? v / rise + 0.5 : b.style == 0 ? v / rise + 1.0 : v / rise;
                v = float(rise * contour(b.contour, std::clamp(t * range, 0.0, 1.0)));
            }
        }
        if (b.textureOn && !b.texture.isNull()) {
            // The pattern pressed into the surface (light = raised, unless inverted).
            const QImage tex = b.texture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            const double scale = std::max(1, b.textureScale) / 100.0;
            const double depth = b.textureDepth / 100.0 * 0.25;
            const QPoint origin = b.textureLink ? contentOffset : QPoint();
            for (int y = 0; y < A.h; ++y)
                for (int x = 0; x < A.w; ++x) {
                    if (A.at(x, y) <= 0.f)
                        continue;
                    int tx = int(std::floor((area.left() + x - origin.x()) / scale)) % tex.width();
                    int ty = int(std::floor((area.top() + y - origin.y()) / scale)) % tex.height();
                    if (tx < 0) tx += tex.width();
                    if (ty < 0) ty += tex.height();
                    double g = qGray(tex.pixel(tx, ty)) / 255.0;
                    if (b.textureInvert)
                        g = 1.0 - g;
                    H.at(x, y) += float((g - 0.5) * depth * size);
                }
        }
        const double ang = (b.globalLight ? st.globalAngle : b.angle) * kPi / 180.0;
        const double alt = (b.globalLight ? st.globalAltitude : b.altitude) * kPi / 180.0;
        const double lx = std::cos(alt) * std::cos(ang), ly = -std::cos(alt) * std::sin(ang), lz = std::max(0.02, std::sin(alt));
        const double k = b.depth / 100.0 * (b.up ? 1.0 : -1.0);
        // How much light each place gets: 0 none, 0.5 as much as a flat surface, 1 all of it.
        Plane light(A.w, A.h, 0.5f);
        for (int y = 0; y < A.h; ++y)
            for (int x = 0; x < A.w; ++x) {
                double gx = (H.at(std::min(x + 1, A.w - 1), y) - H.at(std::max(x - 1, 0), y)) / 2.0 * k;
                double gy = (H.at(x, std::min(y + 1, A.h - 1)) - H.at(x, std::max(y - 1, 0))) / 2.0 * k;
                if (gx == 0 && gy == 0)
                    continue;
                if (b.style == 3 && A.at(x, y) < 0.5f) { // pillow emboss: the outside goes down again
                    gx = -gx;
                    gy = -gy;
                }
                const double v = std::clamp((-gx * lx - gy * ly + lz) / std::sqrt(gx * gx + gy * gy + 1.0), 0.0, 1.0);
                light.at(x, y) = float(v > lz ? 0.5 + 0.5 * (v - lz) / std::max(0.02, 1.0 - lz) : 0.5 * v / lz);
            }
        boxBlur(light, b.soften, 0.5f);
        Plane hi(A.w, A.h), sh(A.w, A.h);
        for (int y = 0; y < A.h; ++y)
            for (int x = 0; x < A.w; ++x) {
                double region = 1.0;
                if (b.style == 0)
                    region = 1.0 - A.at(x, y);
                else if (!both)
                    region = A.at(x, y);
                if ((b.style == 0 || both) && A.at(x, y) < 0.5f)
                    region *= std::clamp(outside + b.soften + 2.0 - dOut.at(x, y), 0.0, 1.0);
                if (region <= 0)
                    continue;
                const double c = contour(b.glossContour, light.at(x, y)) * 2.0 - 1.0;
                (c > 0 ? hi : sh).at(x, y) = float(std::min(1.0, std::fabs(c)) * region);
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
    const QColor c = PsdNative::color(m);
    return c.isValid() ? c : def;
}

// Contour curves are matched by name with ours ("$$$/Contours/Defaults/Cone=Cone").
int psdContour(const QVariant& v)
{
    const QString name = v.toMap().value("Nm  ").toString().section('=', -1);
    return std::max(0, int(contourNames().indexOf(name)));
}

int num(const QVariantMap& m, const char* k, int def) { return m.contains(k) ? int(std::lround(m.value(k).toDouble())) : def; }

void readShadow(const QVariantMap& m, ShadowFx& s)
{
    // (short recorded steps leave out what is as usual: switched on, light from the shared angle)
    s.on = m.value("enab", true).toBool();
    s.blend = psdBlend(m.value("Md  "), s.blend);
    s.color = psdColor(m.value("Clr "), s.color);
    s.opacity = num(m, "Opct", s.opacity);
    s.globalLight = m.value("uglg", !m.contains("lagl")).toBool();
    s.angle = m.value("lagl", s.angle).toDouble();
    s.distance = num(m, "Dstn", s.distance);
    s.spread = num(m, "Ckmt", s.spread);
    s.size = num(m, "blur", s.size);
    s.noise = num(m, "Nose", 0);
    s.antiAliased = m.value("AntA").toBool();
    s.contour = psdContour(m.value("TrnS"));
    if (m.contains("layerConceals"))
        s.knockout = m.value("layerConceals").toBool();
}

void readGlow(const QVariantMap& m, GlowFx& g)
{
    g.on = m.value("enab", true).toBool();
    g.blend = psdBlend(m.value("Md  "), g.blend);
    g.color = psdColor(m.value("Clr "), g.color);
    g.opacity = num(m, "Opct", g.opacity);
    g.spread = num(m, "Ckmt", g.spread);
    g.size = num(m, "blur", g.size);
    g.fromCenter = m.value("glwS").toString() == "SrcC";
    g.noise = num(m, "Nose", 0);
    g.antiAliased = m.value("AntA").toBool();
    g.contour = psdContour(m.value("TrnS"));
    g.range = num(m, "Inpr", g.range);
}

void readPattern(const QVariantMap& m, FillData& f)
{
    const QVariantMap at = m.value("phase").toMap();
    f.phase = QPointF(at.value("Hrzn").toDouble(), at.value("Vrtc").toDouble());
    f.type = FillData::Pattern;
    f.scale = m.value("Scl ", 100).toDouble();
    f.patternName = m.value("Ptrn").toMap().value("Nm  ").toString();
    f.patternId = m.value("Ptrn").toMap().value("Idnt").toString();
}

void readGradient(const QVariantMap& m, FillData& f)
{
    f.type = FillData::Gradient;
    const QVariantMap grad = m.value("Grad").toMap();
    const QVariantList clrs = grad.value("Clrs").toList(), trns = grad.value("Trns").toList();
    auto place = [](const QVariantMap& s) { return std::clamp(s.value("Lctn").toDouble() / 4096.0, 0.0, 1.0); };
    auto middle = [](const QVariantMap& s) { return std::clamp(s.value("Mdpn", 50).toDouble() / 100.0, 0.01, 0.99); };
    GradientDef d;
    if (!clrs.isEmpty()) {
        d.colors.clear();
        d.smoothness = std::clamp(grad.value("Intr", 4096).toDouble() / 4096.0, 0.0, 1.0);
        for (const QVariant& c : clrs) {
            const QVariantMap cm = c.toMap();
            const QString kind = cm.value("Type").toString();
            const QColor def = kind == "BckC" ? Qt::white : Qt::black;
            d.colors.push_back({place(cm), psdColor(cm.value("Clr "), def), middle(cm), GradientDef::Fixed});
        }
        if (!trns.isEmpty()) {
            d.alphas.clear();
            for (const QVariant& s : trns) {
                const QVariantMap sm = s.toMap();
                d.alphas.push_back({place(sm), std::clamp(sm.value("Opct", 100).toDouble() / 100.0, 0.0, 1.0), middle(sm)});
            }
        }
        d.sort();
        f.setGradient(d);
    } else if (grad.contains("Mnm ")) {
        // A noise gradient. Its random numbers are the other program's own, so ours look alike, not the same.
        d.noise = true;
        d.roughness = std::clamp(grad.value("Smth").toDouble() / 4096.0, 0.0, 1.0);
        const QString space = grad.value("ClrS").toString();
        d.model = space.startsWith("HSB") ? 1 : space.startsWith("Lb") ? 2 : 0;
        d.seed = quint32(grad.value("RndS").toLongLong());
        d.restrictColors = grad.value("VctC").toBool();
        d.transparency = grad.value("ShTr").toBool();
        const QVariantList lo = grad.value("Mnm ").toList(), hi = grad.value("Mxm ").toList();
        for (int i = 0; i < 3; ++i) {
            d.low[i] = std::clamp(lo.value(i, 0).toDouble() / 100.0, 0.0, 1.0);
            d.high[i] = std::clamp(hi.value(i, 100).toDouble() / 100.0, 0.0, 1.0);
        }
        f.setGradient(d);
    }
    f.angle = m.value("Angl", 90).toDouble();
    const QString type = m.value("Type").toString();
    f.gradientStyle = type == "Rdl " ? 1 : type == "Angl" ? 2 : type == "Rflc" ? 3 : type == "Dmnd" ? 4 : 0;
    f.reverse = m.value("Rvrs").toBool();
    f.alignLayer = m.value("Algn", true).toBool();
    f.scale = m.value("Scl ", 100).toDouble();
}

} // namespace

BlendMode blendFromDescriptor(const QString& id, bool* known)
{
    const BlendMode a = psdBlend(id, BlendMode::Normal), b = psdBlend(id, BlendMode::Multiply);
    if (known)
        *known = a == b;
    return a;
}

bool gradientFromPsd(const QVariantMap& m, FillData& f)
{
    if (m.value("Grad").toMap().value("Clrs").toList().isEmpty())
        return false;
    readGradient(m, f);
    return true;
}

bool fromPsd(const QByteArray& data, LayerStyle& s)
{
    PsdDescReader r{data, 8}; // version (4) + descriptor version (4)
    return fromDescriptor(r.descriptor(), s);
}

bool fromDescriptor(const QVariantMap& m, LayerStyle& s)
{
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
        e.on = b.value("enab", true).toBool();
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
        e.globalLight = b.value("uglg", !b.contains("lagl")).toBool();
        e.angle = b.value("lagl", e.angle).toDouble();
        e.altitude = b.value("Lald", e.altitude).toDouble();
        e.depth = num(b, "srgR", e.depth);
        e.size = num(b, "blur", e.size);
        e.up = b.value("bvlD").toString() != "Out ";
        e.soften = num(b, "Sftn", e.soften);
        e.glossContour = psdContour(b.value("TrnS"));
        e.glossAntiAliased = b.value("antialiasGloss").toBool();
        e.contourOn = b.value("useShape").toBool();
        if (b.contains("MpgS")) {
            e.contour = psdContour(b.value("MpgS"));
            e.contourAntiAliased = b.value("AntA").toBool();
            e.contourRange = num(b, "Inpr", e.contourRange);
        }
        e.textureOn = b.value("useTexture").toBool();
        if (b.contains("Ptrn")) {
            const QVariantMap p = b.value("Ptrn").toMap();
            e.textureName = p.value("Nm  ").toString();
            e.textureId = p.value("Idnt").toString();
            e.textureScale = num(b, "Scl ", e.textureScale);
            e.textureDepth = num(b, "textureDepth", e.textureDepth);
            e.textureInvert = b.value("InvT").toBool();
            e.textureLink = b.value("Algn", true).toBool();
        }
    }
    if (m.contains("ChFX")) {
        const QVariantMap c = m.value("ChFX").toMap();
        s.satin.on = c.value("enab", true).toBool();
        s.satin.blend = psdBlend(c.value("Md  "), s.satin.blend);
        s.satin.color = psdColor(c.value("Clr "), s.satin.color);
        s.satin.invert = c.value("Invr").toBool();
        s.satin.opacity = num(c, "Opct", s.satin.opacity);
        s.satin.angle = c.value("lagl", s.satin.angle).toDouble();
        s.satin.distance = num(c, "Dstn", s.satin.distance);
        s.satin.size = num(c, "blur", s.satin.size);
        s.satin.antiAliased = c.value("AntA").toBool();
        s.satin.contour = psdContour(c.value("MpgS"));
    }
    auto readSolid = [](const QVariantMap& c, OverlayFx& f) {
        f.on = c.value("enab", true).toBool();
        f.blend = psdBlend(c.value("Md  "), BlendMode::Normal);
        f.opacity = num(c, "Opct", 100);
        f.fill.color = psdColor(c.value("Clr "), Qt::red);
    };
    auto readGrad = [](const QVariantMap& c, OverlayFx& f) {
        f.on = c.value("enab", true).toBool();
        f.blend = psdBlend(c.value("Md  "), BlendMode::Normal);
        f.opacity = num(c, "Opct", 100);
        readGradient(c, f.fill);
    };
    auto readFrame = [](const QVariantMap& c, StrokeFx& f) {
        f.on = c.value("enab", true).toBool();
        const QString pos = c.value("Styl").toString();
        f.position = pos == "InsF" ? 1 : pos == "CtrF" ? 2 : 0;
        f.blend = psdBlend(c.value("Md  "), BlendMode::Normal);
        f.opacity = num(c, "Opct", 100);
        f.size = num(c, "Sz  ", 3);
        f.fill.color = psdColor(c.value("Clr "), Qt::black);
        if (c.value("PntT").toString() == "GrFl")
            readGradient(c, f.fill);
        else if (c.value("PntT").toString() == "Ptrn")
            readPattern(c, f.fill);
    };
    if (m.contains("SoFi"))
        readSolid(m.value("SoFi").toMap(), s.colorOverlay);
    if (m.contains("GrFl"))
        readGrad(m.value("GrFl").toMap(), s.gradientOverlay);
    if (m.contains("patternFill")) {
        const QVariantMap c = m.value("patternFill").toMap();
        s.patternOverlay.on = c.value("enab", true).toBool();
        s.patternOverlay.blend = psdBlend(c.value("Md  "), BlendMode::Normal);
        s.patternOverlay.opacity = num(c, "Opct", 100);
        readPattern(c, s.patternOverlay.fill);
    }
    if (m.contains("FrFX"))
        readFrame(m.value("FrFX").toMap(), s.stroke);
    // Newer files list effects that were added more than once ("…Multi"): the first is the main one.
    auto multi = [&m](const char* key, const auto& readOne, auto& first, auto& more) {
        const QVariantList list = m.value(key).toList();
        for (int i = 0; i < list.size(); ++i) {
            auto f = first;
            readOne(list[i].toMap(), f);
            if (i == 0)
                first = f;
            else
                more.push_back(f);
        }
    };
    multi("dropShadowMulti", readShadow, s.dropShadow, s.moreDropShadows);
    multi("innerShadowMulti", readShadow, s.innerShadow, s.moreInnerShadows);
    multi("solidFillMulti", readSolid, s.colorOverlay, s.moreColorOverlays);
    multi("gradientFillMulti", readGrad, s.gradientOverlay, s.moreGradientOverlays);
    multi("frameFXMulti", readFrame, s.stroke, s.moreStrokes);
    if (m.contains("gagl"))
        s.globalAngle = m.value("gagl").toDouble();
    return true;
}

QPoint shapeOrigin(const Layer& layer)
{
    int left = INT_MAX, top = INT_MAX;
    if (layer.isGroup) {
        for (const auto& c : layer.children)
            if (c->visible) {
                const QPoint p = shapeOrigin(*c);
                left = std::min(left, p.x());
                top = std::min(top, p.y());
            }
    } else if (!layer.fill) {
        for (int y = 0; y < layer.image.height(); ++y) {
            const QRgb* line = reinterpret_cast<const QRgb*>(layer.image.constScanLine(y));
            for (int x = 0; x < layer.image.width(); ++x) {
                const int dx = x + layer.offset.x();
                if (dx >= left && top != INT_MAX)
                    break; // nothing more to learn from this row
                if (qAlpha(line[x])) {
                    left = std::min(left, dx);
                    top = std::min(top, y + layer.offset.y());
                    break;
                }
            }
        }
    }
    if (left == INT_MAX || top == INT_MAX)
        return {};
    if (layer.mask.enabled && !layer.mask.isNull() && layer.mask.defaultColor == 0) {
        left = std::max(left, layer.mask.offset.x());
        top = std::max(top, layer.mask.offset.y());
    }
    return QPoint(left, top);
}

LayerStyle withPatternsAt(const LayerStyle& s, const QPointF& move)
{
    LayerStyle o = s;
    o.patternOverlay.fill.phase += move;
    o.stroke.fill.phase += move;
    for (StrokeFx& f : o.moreStrokes)
        f.fill.phase += move;
    return o;
}

void movePatterns(Layer& layer, bool toCanvas)
{
    if (!layer.style)
        return;
    const QPointF at = shapeOrigin(layer);
    layer.style = std::make_shared<LayerStyle>(withPatternsAt(*layer.style, toCanvas ? at : -at));
}

QByteArray toPsd(const LayerStyle& s, bool all)
{
    auto start = [](const char* cls, bool on, BlendMode blend) {
        return PsdObj(cls).boolean("enab", on).boolean("present", true).boolean("showInDialog", true)
            .enumv("Md  ", "BlnM", psdBlendKey(blend));
    };
    auto rgb = [](PsdObj& o, const char* key, const QColor& c) { o.rgb(key, c.red(), c.green(), c.blue()); };
    auto curve = [](int index) {
        std::vector<PsdObj> pts;
        auto point = [&](double x, double y, bool smooth) {
            pts.push_back(PsdObj("CrPt").doub("Hrzn", std::round(x)).doub("Vrtc", std::round(y)).boolean("Cnty", smooth));
        };
        if (index == 11) { // three straight teeth
            for (const auto& [x, y] : {std::pair{0, 0}, {84, 252}, {85, 0}, {169, 252}, {170, 0}, {254, 252}, {255, 0}})
                point(x, y, false);
        } else {
            // (Photoshop refuses curves of more than 16 points.)
            const int n = index == 0 ? 1 : index == 1 || index == 2 ? 2 : index == 8 ? 14 : 12;
            for (int i = 0; i <= n; ++i)
                point(255.0 * i / n, 255.0 * contour(index, double(i) / n), n > 2 && !(index == 8 && i == n / 2));
        }
        return PsdObj("ShpC").text("Nm  ", contourNames().value(index, "Linear")).list("Crv ", pts);
    };
    auto patternRef = [](const QImage& tile, const QString& name) {
        return PsdObj("Ptrn").text("Nm  ", name).text("Idnt", PsdNative::patternId(tile));
    };
    auto shadow = [&](const char* cls, const ShadowFx& f) {
        PsdObj o = start(cls, f.on, f.blend);
        rgb(o, "Clr ", f.color);
        o.unit("Opct", "#Prc", f.opacity)
            .boolean("uglg", f.globalLight)
            .unit("lagl", "#Ang", f.globalLight ? s.globalAngle : f.angle)
            .unit("Dstn", "#Pxl", f.distance)
            .unit("Ckmt", "#Pxl", f.spread)
            .unit("blur", "#Pxl", f.size)
            .unit("Nose", "#Prc", f.noise)
            .boolean("AntA", f.antiAliased)
            .obj("TrnS", curve(f.contour));
        if (qstrcmp(cls, "DrSh") == 0)
            o.boolean("layerConceals", f.knockout);
        return o;
    };
    auto glow = [&](const char* cls, const GlowFx& g, bool inner) {
        PsdObj o = start(cls, g.on, g.blend);
        rgb(o, "Clr ", g.color);
        o.unit("Opct", "#Prc", g.opacity)
            .enumv("GlwT", "BETE", "SfBL")
            .unit("Ckmt", "#Pxl", g.spread)
            .unit("blur", "#Pxl", g.size)
            .unit("ShdN", "#Prc", 0)
            .unit("Nose", "#Prc", g.noise)
            .boolean("AntA", g.antiAliased);
        if (inner)
            o.enumv("glwS", "IGSr", g.fromCenter ? "SrcC" : "SrcE");
        o.obj("TrnS", curve(g.contour)).unit("Inpr", "#Prc", g.range);
        return o;
    };
    static const char* gradTypes[5] = {"Lnr ", "Rdl ", "Angl", "Rflc", "Dmnd"};
    auto gradientItems = [&](PsdObj& o, const FillData& f) {
        o.obj("Grad", PsdNative::gradient(f))
            .unit("Angl", "#Ang", f.angle)
            .enumv("Type", "GrdT", gradTypes[std::clamp(f.gradientStyle, 0, 4)])
            .boolean("Rvrs", f.reverse)
            .boolean("Algn", true)
            .unit("Scl ", "#Prc", f.scale);
    };
    auto solid = [&](const OverlayFx& c) {
        PsdObj o = start("SoFi", c.on, c.blend);
        rgb(o, "Clr ", c.fill.color);
        return o.unit("Opct", "#Prc", c.opacity);
    };
    auto grad = [&](const OverlayFx& c) {
        PsdObj o = start("GrFl", c.on, c.blend);
        o.unit("Opct", "#Prc", c.opacity);
        gradientItems(o, c.fill);
        return o;
    };
    auto frame = [&](const StrokeFx& c) {
        static const char* pos[3] = {"OutF", "InsF", "CtrF"};
        const bool pattern = c.fill.type == FillData::Pattern && !c.fill.pattern.isNull();
        PsdObj o("FrFX");
        o.boolean("enab", c.on).boolean("present", true).boolean("showInDialog", true)
            .enumv("Styl", "FStl", pos[std::clamp(c.position, 0, 2)])
            .enumv("PntT", "FrFl", c.fill.type == FillData::Gradient ? "GrFl" : pattern ? "Ptrn" : "SClr")
            .enumv("Md  ", "BlnM", psdBlendKey(c.blend))
            .unit("Opct", "#Prc", c.opacity)
            .unit("Sz  ", "#Pxl", c.size);
        rgb(o, "Clr ", c.fill.color);
        if (c.fill.type == FillData::Gradient)
            gradientItems(o, c.fill);
        else if (pattern)
            o.obj("Ptrn", patternRef(c.fill.pattern, c.fill.patternName)).unit("Scl ", "#Prc", c.fill.scale).boolean("Lnkd", true)
                .obj("phase", PsdObj("Pnt ").doub("Hrzn", c.fill.phase.x()).doub("Vrtc", c.fill.phase.y()));
        return o;
    };
    PsdObj w;
    w.unit("Scl ", "#Prc", 100).boolean("masterFXSwitch", s.enabled);
    // Effects that can be used several times are lists in the newer block, single items in the older one.
    auto put = [&](const char* one, const char* many, const auto& make, const auto& first, const auto& more) {
        if (!all) {
            w.obj(one, make(first));
            return;
        }
        std::vector<PsdObj> list = {make(first)};
        for (const auto& f : more)
            list.push_back(make(f));
        w.list(many, list);
    };
    put("DrSh", "dropShadowMulti", [&](const ShadowFx& f) { return shadow("DrSh", f); }, s.dropShadow, s.moreDropShadows);
    put("IrSh", "innerShadowMulti", [&](const ShadowFx& f) { return shadow("IrSh", f); }, s.innerShadow, s.moreInnerShadows);
    w.obj("OrGl", glow("OrGl", s.outerGlow, false));
    w.obj("IrGl", glow("IrGl", s.innerGlow, true));
    {
        const BevelFx& b = s.bevel;
        static const char* tech[3] = {"SfBL", "PrBL", "Slmt"};
        static const char* style[5] = {"OtrB", "InrB", "Embs", "PlEb", "strokeEmboss"};
        PsdObj o("ebbl");
        o.boolean("enab", b.on).boolean("present", true).boolean("showInDialog", true)
            .enumv("hglM", "BlnM", psdBlendKey(b.highlightBlend));
        rgb(o, "hglC", b.highlightColor);
        o.unit("hglO", "#Prc", b.highlightOpacity).enumv("sdwM", "BlnM", psdBlendKey(b.shadowBlend));
        rgb(o, "sdwC", b.shadowColor);
        o.unit("sdwO", "#Prc", b.shadowOpacity)
            .enumv("bvlT", "bvlT", tech[std::clamp(b.technique, 0, 2)])
            .enumv("bvlS", "BESl", style[std::clamp(b.style, 0, 4)])
            .boolean("uglg", b.globalLight)
            .unit("lagl", "#Ang", b.globalLight ? s.globalAngle : b.angle)
            .unit("Lald", "#Ang", b.globalLight ? s.globalAltitude : b.altitude)
            .unit("srgR", "#Prc", b.depth)
            .unit("blur", "#Pxl", b.size)
            .enumv("bvlD", "BESs", b.up ? "In  " : "Out ")
            .obj("TrnS", curve(b.glossContour))
            .boolean("antialiasGloss", b.glossAntiAliased)
            .unit("Sftn", "#Pxl", b.soften)
            .boolean("useShape", b.contourOn);
        if (b.contourOn)
            o.obj("MpgS", curve(b.contour)).boolean("AntA", b.contourAntiAliased).unit("Inpr", "#Prc", b.contourRange);
        const bool texture = b.textureOn && !b.texture.isNull();
        o.boolean("useTexture", texture);
        if (texture)
            o.boolean("InvT", b.textureInvert).boolean("Algn", b.textureLink).unit("Scl ", "#Prc", b.textureScale)
                .unit("textureDepth", "#Prc", b.textureDepth)
                .obj("Ptrn", patternRef(b.texture, b.textureName));
        w.obj("ebbl", o);
    }
    {
        const SatinFx& c = s.satin;
        PsdObj o = start("ChFX", c.on, c.blend);
        rgb(o, "Clr ", c.color);
        o.boolean("AntA", c.antiAliased)
            .boolean("Invr", c.invert)
            .unit("Opct", "#Prc", c.opacity)
            .unit("lagl", "#Ang", c.angle)
            .unit("Dstn", "#Pxl", c.distance)
            .unit("blur", "#Pxl", c.size)
            .obj("MpgS", curve(c.contour));
        w.obj("ChFX", o);
    }
    put("SoFi", "solidFillMulti", solid, s.colorOverlay, s.moreColorOverlays);
    put("GrFl", "gradientFillMulti", grad, s.gradientOverlay, s.moreGradientOverlays);
    if (!s.patternOverlay.fill.pattern.isNull()) {
        const OverlayFx& c = s.patternOverlay;
        w.obj("patternFill", start("patternFill", c.on, c.blend)
                                 .unit("Opct", "#Prc", c.opacity)
                                 .obj("Ptrn", patternRef(c.fill.pattern, c.fill.patternName))
                                 .unit("Scl ", "#Prc", c.fill.scale)
                                 .boolean("Algn", true)
                                 .obj("phase", PsdObj("Pnt ").doub("Hrzn", c.fill.phase.x()).doub("Vrtc", c.fill.phase.y())));
    }
    put("FrFX", "frameFXMulti", frame, s.stroke, s.moreStrokes);
    PsdDescWriter head;
    head.u32(0);
    return head.d + w.versioned();
}

} // namespace LayerStyles
