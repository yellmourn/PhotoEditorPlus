#include "Video.h"

#include "Compositor.h"
#include "Document.h"
#include "ExportFiles.h"
#include "ImageOps.h"
#include "Layer.h"
#include "LayerStyle.h"

#include <QColor>
#include <QJsonArray>
#include <QJsonObject>
#include <QPainter>
#include <QVariant>

#include <algorithm>
#include <cmath>

namespace Video {
namespace {

const char* kTimeProp = "pepVideoTime";

QJsonObject animData(const Document* doc)
{
    return doc->root()->anim ? *doc->root()->anim : QJsonObject();
}

QJsonObject data(const Document* doc)
{
    return animData(doc).value("video").toObject();
}

void setData(Document* doc, const QJsonObject& video, const QString& history)
{
    QJsonObject o; // a video timeline replaces a frame animation
    if (!video.isEmpty())
        o["video"] = video;
    doc->root()->anim = o.isEmpty() ? nullptr : std::make_shared<const QJsonObject>(o);
    apply(doc);
    doc->refresh();
    doc->commit(history);
}

QJsonObject clipJson(const Clip& c)
{
    QJsonObject o;
    o["s"] = c.start;
    o["d"] = c.length;
    if (c.fadeIn > 0)
        o["fi"] = c.fadeIn;
    if (c.fadeOut > 0)
        o["fo"] = c.fadeOut;
    if (c.sequence)
        o["seq"] = true;
    if (c.inPoint > 0)
        o["ip"] = c.inPoint;
    if (c.sequence)
        o["vfps"] = c.videoFps;
    if (c.inType != Transition::Fade)
        o["ti"] = int(c.inType);
    if (c.outType != Transition::Fade)
        o["to"] = int(c.outType);
    if ((c.inType == Transition::Color || c.outType == Transition::Color) && c.color != 0xff000000)
        o["tc"] = QColor(c.color).name();
    if (!c.keys.empty()) {
        QJsonArray keys;
        for (const Key& k : c.keys)
            keys << QJsonObject{{"t", k.t}, {"x", k.m.x}, {"y", k.m.y}, {"z", k.m.scale}, {"a", k.m.angle}, {"o", k.m.opacity}, {"e", int(k.ease)}};
        o["kf"] = keys;
        o["px"] = c.pivot.x();
        o["py"] = c.pivot.y();
    }
    return o;
}

Transition transitionFrom(const QJsonValue& v)
{
    const int i = v.toInt(0);
    return i > 0 && i < int(Transition::Count) ? Transition(i) : Transition::Fade;
}

// Another clip in the same group that ends (or starts) at time `at`, for cross fades.
const Layer* neighbour(const Document* doc, const Layer* layer, double at, bool endingThere)
{
    if (!layer->parent)
        return nullptr;
    const double tol = 0.5 / fps(doc);
    for (const LayerPtr& o : layer->parent->children) {
        if (o.get() == layer || !hasClip(doc, o.get()))
            continue;
        const double edge = endingThere ? clipEnd(doc, o.get()) : clip(doc, o.get()).start;
        if (std::abs(edge - at) <= tol)
            return o.get();
    }
    return nullptr;
}

// How long the cross fade from clip `a` (ending) into clip `b` (starting) lasts; 0 = none.
double crossLength(const Document* doc, const Layer* a, const Layer* b)
{
    const Clip ca = clip(doc, a), cb = clip(doc, b);
    double d = 0;
    if (cb.inType == Transition::CrossFade)
        d = std::max(d, cb.fadeIn);
    if (ca.outType == Transition::CrossFade)
        d = std::max(d, ca.fadeOut);
    return d;
}

bool isAbove(const Layer* a, const Layer* b)
{
    return a->parent == b->parent && a->indexInParent() > b->indexInParent();
}

int wipeOf(Transition t)
{
    switch (t) {
    case Transition::WipeLeft: return 1;
    case Transition::WipeRight: return 2;
    case Transition::WipeDown: return 3;
    case Transition::WipeUp: return 4;
    case Transition::Iris: return 5;
    default: return 0;
    }
}

// One end of a clip: p = 0 at the hidden end, 1 when fully shown.
void applyEdge(LayerState& s, Transition type, double p, QRgb color)
{
    p = std::clamp(p, 0.0, 1.0);
    switch (type) {
    case Transition::Fade:
    case Transition::CrossFade:
        s.opacity = std::min(s.opacity, p);
        break;
    case Transition::Black:
    case Transition::White:
    case Transition::Color:
        if (1 - p > s.tintAmount) {
            s.tintAmount = 1 - p;
            s.tint = type == Transition::Black ? 0xff000000 : type == Transition::White ? 0xffffffff : color;
        }
        break;
    default:
        if (p < s.reveal) {
            s.reveal = p;
            s.wipe = wipeOf(type);
        }
        break;
    }
}

int lastFrame(const Clip& c, double end)
{
    return std::max(0, int(std::floor((end - c.start + c.inPoint) * c.videoFps - 1e-3)));
}

} // namespace

bool has(const Document* doc) { return doc && doc->root()->anim && doc->root()->anim->contains("video"); }
double fps(const Document* doc) { return std::clamp(data(doc).value("fps").toDouble(30), 1.0, 120.0); }
double duration(const Document* doc) { return std::max(1.0 / fps(doc), data(doc).value("dur").toDouble(5)); }
int frameCount(const Document* doc) { return std::max(1, int(std::lround(duration(doc) * fps(doc)))); }

double time(const Document* doc)
{
    return std::clamp(doc->property(kTimeProp).toDouble(), 0.0, duration(doc));
}

bool hasClip(const Document* doc, const Layer* layer)
{
    return data(doc).value("clips").toObject().contains(QString::number(layer->id()));
}

Clip clip(const Document* doc, const Layer* layer)
{
    Clip c;
    const QJsonObject o = data(doc).value("clips").toObject().value(QString::number(layer->id())).toObject();
    c.start = o.value("s").toDouble(0);
    c.length = o.value("d").toDouble(0);
    c.fadeIn = o.value("fi").toDouble(0);
    c.fadeOut = o.value("fo").toDouble(0);
    c.sequence = o.value("seq").toBool(false);
    c.inPoint = o.value("ip").toDouble(0);
    c.videoFps = std::clamp(o.value("vfps").toDouble(30), 1.0, 240.0);
    c.inType = transitionFrom(o.value("ti"));
    c.outType = transitionFrom(o.value("to"));
    for (const QJsonValue& v : o.value("kf").toArray()) {
        const QJsonObject k = v.toObject();
        c.keys.push_back({k.value("t").toDouble(), {k.value("x").toDouble(), k.value("y").toDouble(), std::clamp(k.value("z").toDouble(100), 0.0, 10000.0), k.value("a").toDouble(),
                          std::clamp(k.value("o").toDouble(100), 0.0, 100.0)}, Ease(std::clamp(k.value("e").toInt(), 0, int(Ease::Count) - 1))});
    }
    std::stable_sort(c.keys.begin(), c.keys.end(), [](const Key& a, const Key& b) { return a.t < b.t; });
    c.pivot = {o.value("px").toDouble(), o.value("py").toDouble()};
    c.color = o.contains("tc") ? QColor(o.value("tc").toString()).rgb() : 0xff000000;
    return c;
}

double clipEnd(const Document* doc, const Layer* layer)
{
    const Clip c = clip(doc, layer);
    return c.length > 0 ? c.start + c.length : duration(doc);
}

void create(Document* doc)
{
    QJsonObject v;
    v["fps"] = 30;
    // Long enough for any video layer already in the file.
    v["dur"] = 5;
    doc->setProperty(kTimeProp, 0.0);
    setData(doc, v, "Create Video Timeline");
}

void remove(Document* doc)
{
    if (!has(doc))
        return;
    doc->setProperty(kTimeProp, 0.0);
    setData(doc, {}, "Delete Timeline");
    ImageOps::forEachLayer(doc->root(), [](Layer* l) {
        l->timeOpacity = 1.f;
        l->timeFx = Layer::TimeFx();
        l->timeStand.reset();
        l->timeStandKey = 0;
    });
    doc->refresh();
}

void setClip(Document* doc, const Layer* layer, const Clip& c, const QString& history)
{
    QJsonObject v = data(doc);
    QJsonObject clips = v.value("clips").toObject();
    Clip fixed = c;
    fixed.start = std::max(0.0, fixed.start);
    fixed.length = std::max(0.0, fixed.length);
    // The sound of a video layer moves with it.
    const double shift = fixed.start - clip(doc, layer).start;
    if (std::abs(shift) > 1e-9 && v.contains("audio")) {
        QJsonArray audio = v.value("audio").toArray();
        for (int i = 0; i < audio.size(); ++i) {
            QJsonObject a = audio[i].toObject();
            if (a.value("link").toString() == QString::number(layer->id())) {
                a["s"] = std::max(0.0, a.value("s").toDouble() + shift);
                audio[i] = a;
            }
        }
        v["audio"] = audio;
    }
    clips[QString::number(layer->id())] = clipJson(fixed);
    v["clips"] = clips;
    setData(doc, v, history);
}

double maxLength(const Document* doc, const Layer* layer)
{
    const Clip c = clip(doc, layer);
    if (!c.sequence)
        return 0;
    return std::max(1.0 / fps(doc), double(layer->children.size()) / c.videoFps - c.inPoint);
}

bool splitAt(Document* doc, Layer* layer, double t)
{
    if (!has(doc) || !layer || !layer->parent)
        return false;
    const Clip c = clip(doc, layer);
    const double end = clipEnd(doc, layer);
    const double f = fps(doc);
    t = std::round(t * f) / f;
    if (t <= c.start + 0.5 / f || t >= end - 0.5 / f)
        return false;
    LayerPtr copy = layer->clone();
    Layer* parent = layer->parent;
    parent->addChild(copy, layer->indexInParent() + 1);
    Clip first = c, second = c;
    first.length = t - c.start;
    first.fadeOut = 0;
    second.start = t;
    second.length = end - t;
    second.fadeIn = 0;
    if (c.sequence)
        second.inPoint = c.inPoint + (t - c.start);
    for (Key& k : second.keys) // both halves go on with the same movement
        k.t -= t - c.start;
    QJsonObject v = data(doc);
    QJsonObject clips = v.value("clips").toObject();
    clips[QString::number(layer->id())] = clipJson(first);
    clips[QString::number(copy->id())] = clipJson(second);
    v["clips"] = clips;
    doc->setActiveLayer(copy.get());
    setData(doc, v, "Split Clip");
    return true;
}

void setFps(Document* doc, double f)
{
    QJsonObject v = data(doc);
    v["fps"] = std::clamp(f, 1.0, 120.0);
    setData(doc, v, "Frame Rate");
}

void setDuration(Document* doc, double seconds)
{
    QJsonObject v = data(doc);
    v["dur"] = std::max(0.1, seconds);
    setData(doc, v, "Timeline Duration");
}

Layer* addVideoLayer(Document* doc, const QString& name, const std::vector<QImage>& frames, double f)
{
    if (frames.empty())
        return nullptr;
    if (!has(doc)) {
        QJsonObject v;
        v["fps"] = std::clamp(f, 1.0, 120.0);
        v["dur"] = 5;
        doc->setProperty(kTimeProp, 0.0);
        doc->root()->anim = std::make_shared<const QJsonObject>(QJsonObject{{"video", v}});
    }
    auto group = Layer::createGroup(name);
    group->expanded = false;
    for (size_t i = 0; i < frames.size(); ++i)
        group->addChild(Layer::createPixelLayer(QString("Frame %1").arg(i + 1),
                                                frames[i].convertToFormat(QImage::Format_ARGB32_Premultiplied)));
    doc->setActiveLayer(nullptr);
    Layer* g = doc->insertLayer(group);
    // Put it on top and let it start at the playhead.
    Layer* root = doc->root();
    if (g->parent == root && g->indexInParent() != int(root->children.size()) - 1) {
        LayerPtr taken = root->takeChild(g);
        root->addChild(taken);
        g = taken.get();
    }
    QJsonObject v = data(doc);
    Clip c;
    c.start = time(doc);
    c.length = double(frames.size()) / std::clamp(f, 1.0, 240.0);
    c.sequence = true;
    c.videoFps = std::clamp(f, 1.0, 240.0);
    QJsonObject clips = v.value("clips").toObject();
    clips[QString::number(g->id())] = clipJson(c);
    v["clips"] = clips;
    v["dur"] = std::max(v.value("dur").toDouble(5), c.start + c.length);
    doc->setActiveLayer(g);
    setData(doc, v, "Import Video");
    return doc->activeLayer();
}

QString transitionName(Transition t)
{
    switch (t) {
    case Transition::Fade: return "Fade";
    case Transition::CrossFade: return "Cross Fade";
    case Transition::Black: return "Fade With Black";
    case Transition::White: return "Fade With White";
    case Transition::Color: return "Fade With Color";
    case Transition::WipeLeft: return "Wipe From Left";
    case Transition::WipeRight: return "Wipe From Right";
    case Transition::WipeUp: return "Wipe Up";
    case Transition::WipeDown: return "Wipe Down";
    case Transition::Iris: return "Iris";
    default: return {};
    }
}

LayerState stateAt(const Document* doc, const Layer* layer, double t)
{
    LayerState s;
    if (!hasClip(doc, layer))
        return s;
    const Clip c = clip(doc, layer);
    const double end = c.length > 0 ? c.start + c.length : duration(doc);
    const double eps = 1e-6;
    if (t + eps < c.start) {
        s.opacity = 0;
        return s;
    }
    if (t + eps >= end) {
        // Held on during a cross fade into the clip that starts where this one ends.
        if (const Layer* next = neighbour(doc, layer, end, false)) {
            const double d = crossLength(doc, layer, next);
            if (d > 0 && t + eps < end + d) {
                const double p = (t - end) / d;
                s.opacity = isAbove(layer, next) ? std::clamp(1 - p, 0.0, 1.0) : 1.0;
                if (c.sequence)
                    s.frame = lastFrame(c, end);
                if (!c.keys.empty()) {
                    s.motion = motionAt(c.keys, end - c.start);
                    s.pivot = c.pivot;
                }
                return s;
            }
        }
        s.opacity = 0;
        return s;
    }
    if (c.sequence)
        s.frame = int(std::floor((t - c.start + c.inPoint) * c.videoFps + 1e-4));
    if (!c.keys.empty()) {
        s.motion = motionAt(c.keys, t - c.start);
        s.pivot = c.pivot;
    }
    // Start.
    bool crossed = false;
    if (const Layer* prev = neighbour(doc, layer, c.start, true)) {
        const double d = crossLength(doc, prev, layer);
        if (d > 0) {
            crossed = true;
            if (t < c.start + d && isAbove(layer, prev))
                s.opacity = std::clamp((t - c.start) / d, 0.0, 1.0);
        }
    }
    if (!crossed && c.fadeIn > 0)
        applyEdge(s, c.inType, (t - c.start) / c.fadeIn, c.color);
    // End: a cross fade happens after the end (on the next clip), so nothing changes here.
    const bool crossOut = c.outType == Transition::CrossFade && neighbour(doc, layer, end, false);
    if (!crossOut && c.fadeOut > 0) {
        const Layer* next = neighbour(doc, layer, end, false);
        if (!(next && crossLength(doc, layer, next) > 0))
            applyEdge(s, c.outType, (end - t) / c.fadeOut, c.color);
    }
    return s;
}

double visibility(const Document* doc, const Layer* layer, double t, int* sequenceFrame)
{
    const LayerState s = stateAt(doc, layer, t);
    if (sequenceFrame)
        *sequenceFrame = s.frame;
    return std::clamp(s.opacity, 0.0, 1.0);
}

namespace {

void mix(quint64& h, quint64 v) { h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); }

// Everything that changes how a layer looks where it is.
quint64 looks(const Layer& l, bool top)
{
    quint64 h = quint64(l.image.cacheKey());
    mix(h, quint64(quint32(l.offset.x())) << 32 | quint32(l.offset.y()));
    mix(h, quint64(l.fillOpacity) | quint64(l.mask.enabled) << 8 | quint64(l.mask.density) << 16);
    if (!top)
        mix(h, quint64(l.visible) | quint64(l.opacity) << 8 | quint64(int(l.blend)) << 16 | quint64(l.clipped) << 32 | quint64(l.timeOpacity * 65535.f) << 33);
    mix(h, quint64(l.mask.image.cacheKey()));
    mix(h, quint64(quint32(l.mask.offset.x())) << 32 | quint32(l.mask.offset.y()));
    for (const void* p : {static_cast<const void*>(l.style.get()), static_cast<const void*>(l.vmask.get()), static_cast<const void*>(l.fill.get()),
                          static_cast<const void*>(l.adjustment.get()), static_cast<const void*>(l.liveMask.get())})
        mix(h, quint64(quintptr(p)));
    mix(h, l.timeStandKey * quint64(!top));
    for (const auto& c : l.children)
        mix(h, looks(*c, false));
    return h;
}

// The layer alone, at rest. The last few are kept: during playback only the movement changes.
struct Rest {
    quint64 id = 0, key = 0;
    QImage image;
    QPoint at;
};
const Rest& atRest(const Document* doc, const Layer& l, quint64 key)
{
    static std::vector<Rest> kept;
    for (size_t i = 0; i < kept.size(); ++i)
        if (kept[i].id == l.id() && kept[i].key == key) {
            std::rotate(kept.begin(), kept.begin() + long(i), kept.begin() + long(i) + 1); // used last = first
            return kept.front();
        }
    LayerPtr copy = l.shallowClone();
    copy->visible = true;
    copy->opacity = 255;
    copy->blend = copy->isGroup ? BlendMode::PassThrough : BlendMode::Normal;
    copy->clipped = false;
    copy->timeOpacity = 1.f;
    copy->timeFx = Layer::TimeFx();
    copy->timeStand.reset();
    copy->blendThis = Layer().blendThis;
    copy->blendUnder = Layer().blendUnder;
    QRect area = copy->contentBounds();
    if (copy->style) // its shadows and glows
        if (const auto fx = LayerStyles::rendered(*copy))
            area |= fx->bounds;
    // (nobody needs what is very far outside)
    const int w = doc->width(), h = doc->height();
    area &= QRect(-w, -h, 3 * w, 3 * h);
    Rest r;
    r.id = l.id();
    r.key = key;
    if (!area.isEmpty()) {
        Layer root;
        root.isGroup = true;
        root.addChild(copy);
        r.image = Compositor::renderArea(root, area);
        r.at = area.topLeft();
    }
    qint64 bytes = 0;
    kept.insert(kept.begin(), r);
    for (size_t i = 0; i < kept.size(); ++i) {
        bytes += kept[i].image.sizeInBytes();
        if (i > 0 && (i >= 40 || bytes > (qint64(600) << 20))) {
            kept.resize(i);
            break;
        }
    }
    return kept.front();
}

// Puts the moved picture in the layer's place, or takes it away. Returns true if anything changed.
struct Preview {
    const Document* doc = nullptr;
    quint64 layer = 0;
    Motion m;
} s_preview;

bool stand(const Document* doc, Layer* l, const Motion& m, const QPointF& pivot)
{
    if (m.still() || l->adjustment || l->timeOpacity <= 0.f) {
        const bool had = l->timeStand != nullptr;
        l->timeStand.reset();
        l->timeStandKey = 0;
        return had;
    }
    const quint64 rest = looks(*l, true);
    quint64 key = rest;
    for (double v : {m.x, m.y, m.scale, m.angle, pivot.x(), pivot.y()})
        mix(key, quint64(qint64(std::llround(v * 1000))));
    mix(key, quint64(l->visible) | quint64(l->opacity) << 8 | quint64(int(l->blend)) << 16 | quint64(l->clipped) << 32 | quint64(l->timeOpacity * 65535.f) << 33);
    key ^= quint64(l->timeFx.wipe) << 50 ^ quint64(l->timeFx.reveal * 65535.f) << 20 ^ quint64(l->timeFx.tintAmount * 65535.f) << 4;
    key |= 1;
    if (l->timeStand && l->timeStandKey == key)
        return false;
    const Rest& r = atRest(doc, *l, rest);
    auto s = std::make_shared<Layer>();
    s->visible = l->visible;
    s->opacity = l->opacity;
    s->blend = l->blend == BlendMode::PassThrough ? BlendMode::Normal : l->blend;
    s->clipped = l->clipped;
    s->linearBlend = l->linearBlend;
    s->blendThis = l->blendThis;
    s->blendUnder = l->blendUnder;
    s->timeOpacity = l->timeOpacity;
    s->timeFx = l->timeFx;
    const QTransform t = transformOf(m, pivot);
    const QRect to = t.mapRect(QRectF(QRectF(r.at, QSizeF(r.image.size())))).toAlignedRect().adjusted(-1, -1, 1, 1) & QRect(QPoint(), doc->size());
    if (!to.isEmpty() && !r.image.isNull()) {
        QImage img(to.size(), QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QImage from = r.image;
        double k = 1;
        while (m.scale / 100 / k < 0.5 && std::min(from.width(), from.height()) > 8) { // much smaller: halved first, so that nothing flickers
            from = from.scaled((from.width() + 1) / 2, (from.height() + 1) / 2, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            k /= 2;
        }
        QPainter p(&img);
        // Whole-pixel moves stay perfectly sharp.
        const bool plain = m.scale == 100 && m.angle == 0;
        p.setRenderHint(QPainter::SmoothPixmapTransform, !plain || m.x != std::floor(m.x) || m.y != std::floor(m.y));
        p.setRenderHint(QPainter::Antialiasing, !plain);
        p.setTransform(t * QTransform::fromTranslate(-to.x(), -to.y()));
        p.drawImage(QRectF(QPointF(r.at), QSizeF(r.image.size())), from);
        p.end();
        s->image = img;
        s->offset = to.topLeft();
    }
    l->timeStand = s;
    l->timeStandKey = key;
    return true;
}

double eased(Ease e, double p)
{
    switch (e) {
    case Ease::Smooth: return p * p * (3 - 2 * p);
    case Ease::SlowStart: return p * p;
    case Ease::SlowEnd: return p * (2 - p);
    case Ease::Hold: return 0;
    case Ease::Bounce: {
        double q = 1 - p, b;
        q = 1 - q;
        if (q < 1 / 2.75)
            b = 7.5625 * q * q;
        else if (q < 2 / 2.75)
            b = 7.5625 * (q - 1.5 / 2.75) * (q - 1.5 / 2.75) + 0.75;
        else if (q < 2.5 / 2.75)
            b = 7.5625 * (q - 2.25 / 2.75) * (q - 2.25 / 2.75) + 0.9375;
        else
            b = 7.5625 * (q - 2.625 / 2.75) * (q - 2.625 / 2.75) + 0.984375;
        return b;
    }
    case Ease::Overshoot: {
        const double c = 1.70158, q = p - 1;
        return 1 + (c + 1) * q * q * q + c * q * q;
    }
    default: return p;
    }
}

} // namespace

QString easeName(Ease e)
{
    static const char* const names[] = {"Smooth", "Even", "Slow Start", "Slow End", "Hold", "Bounce", "Overshoot"};
    return names[std::clamp(int(e), 0, int(Ease::Count) - 1)];
}

QTransform transformOf(const Motion& m, const QPointF& pivot)
{
    QTransform t;
    t.translate(pivot.x() + m.x, pivot.y() + m.y);
    t.rotate(m.angle);
    t.scale(std::max(m.scale, 0.01) / 100, std::max(m.scale, 0.01) / 100);
    t.translate(-pivot.x(), -pivot.y());
    return t;
}

Motion motionAt(const std::vector<Key>& keys, double t)
{
    if (keys.empty())
        return {};
    if (t <= keys.front().t)
        return keys.front().m;
    if (t >= keys.back().t)
        return keys.back().m;
    size_t i = 0;
    while (i + 2 < keys.size() && t >= keys[i + 1].t)
        ++i;
    const Key &a = keys[i], &b = keys[i + 1];
    const double len = std::max(1e-6, b.t - a.t), p = std::clamp((t - a.t) / len, 0.0, 1.0);
    auto value = [&](double Motion::*f) {
        const double va = a.m.*f, vb = b.m.*f;
        if (a.ease != Ease::Smooth)
            return va + (vb - va) * eased(a.ease, p);
        // Smooth keyframes in a row flow into each other: the speed at a keyframe is that between its neighbors,
        // but never makes it swing past a value.
        auto speed = [&](size_t k) {
            if (k == 0 || k + 1 >= keys.size() || keys[k - 1].ease != Ease::Smooth || keys[k].ease != Ease::Smooth)
                return 0.0;
            const double before = (keys[k].m.*f - keys[k - 1].m.*f) / std::max(1e-6, keys[k].t - keys[k - 1].t);
            const double after = (keys[k + 1].m.*f - keys[k].m.*f) / std::max(1e-6, keys[k + 1].t - keys[k].t);
            if (before * after <= 0)
                return 0.0;
            return 2 * before * after / (before + after);
        };
        const double p2 = p * p, p3 = p2 * p;
        return (2 * p3 - 3 * p2 + 1) * va + (p3 - 2 * p2 + p) * len * speed(i) + (3 * p2 - 2 * p3) * vb + (p3 - p2) * len * speed(i + 1);
    };
    Motion m;
    m.x = value(&Motion::x);
    m.y = value(&Motion::y);
    m.scale = std::max(0.0, value(&Motion::scale));
    m.angle = value(&Motion::angle);
    m.opacity = std::clamp(value(&Motion::opacity), 0.0, 100.0);
    return m;
}

Motion motion(const Document* doc, const Layer* layer, double t)
{
    const Clip c = clip(doc, layer);
    return motionAt(c.keys, t - c.start);
}

QRectF restRect(const Document* doc, const Layer* layer)
{
    const QRect r = layer->contentBounds();
    const QRect canvas(QPoint(), doc->size());
    if (layer->fill || r.isEmpty())
        return canvas;
    // A layer with pixels: what can be seen of it.
    if (!layer->isGroup && !layer->image.isNull() && layer->image.format() == QImage::Format_ARGB32_Premultiplied) {
        const QRect seen = ExportFiles::visibleRect(layer->image);
        if (!seen.isEmpty())
            return seen.translated(layer->offset);
    }
    return r;
}

void setPreview(Document* doc, quint64 layer, const Motion* m)
{
    s_preview = m ? Preview{doc, layer, *m} : Preview{};
    apply(doc);
}

int keyAt(const Document* doc, const Layer* layer, double t)
{
    const Clip c = clip(doc, layer);
    const double near = 0.5 / fps(doc) + 1e-6;
    for (size_t i = 0; i < c.keys.size(); ++i)
        if (std::abs(c.keys[i].t - (t - c.start)) < near)
            return int(i);
    return -1;
}

void setKeys(Document* doc, const Layer* layer, const std::vector<Key>& keys, const QString& history)
{
    Clip c = clip(doc, layer);
    if (c.keys.empty())
        c.pivot = restRect(doc, layer).center();
    c.keys = keys;
    std::stable_sort(c.keys.begin(), c.keys.end(), [](const Key& a, const Key& b) { return a.t < b.t; });
    setClip(doc, layer, c, history);
}

void setKey(Document* doc, const Layer* layer, double t, const Motion& m, const QString& history)
{
    const Clip c = clip(doc, layer);
    std::vector<Key> keys = c.keys;
    const int at = keyAt(doc, layer, t);
    if (at >= 0) {
        keys[size_t(at)].m = m;
    } else {
        const double rel = t - c.start;
        if (keys.empty() && rel > 1e-6)
            keys.push_back({0, {}, Ease::Smooth});
        Key k;
        k.t = rel;
        k.m = m;
        for (const Key& o : keys) // goes on the way the one before it did
            if (o.t < rel)
                k.ease = o.ease;
        keys.push_back(k);
    }
    setKeys(doc, layer, keys, history);
}

void removeKey(Document* doc, const Layer* layer, int index)
{
    std::vector<Key> keys = clip(doc, layer).keys;
    if (index < 0 || index >= int(keys.size()))
        return;
    keys.erase(keys.begin() + index);
    if (keys.size() == 1 && keys[0].m.still() && keys[0].m.opacity == 100)
        keys.clear();
    setKeys(doc, layer, keys, "Delete Keyframe");
}

QStringList presetNames()
{
    return {"Slow Zoom In", "Slow Zoom Out", "Slow Pan to the Left", "Slow Pan to the Right", "Slide In from the Left", "Slide In from the Right", "Slide In from Below",
            "Slide In from Above", "Pop In", "Drop In and Bounce", "Fade In and Rise", "Spin Once", "Float Up and Down", "Shake"};
}

void applyPreset(Document* doc, const Layer* layer, int preset)
{
    const Clip c = clip(doc, layer);
    const double len = std::max(0.2, clipEnd(doc, layer) - c.start), in = std::min(0.8, len / 2);
    const QRectF r = restRect(doc, layer);
    const double w = doc->width(), h = doc->height();
    std::vector<Key> k;
    auto key = [&](double t, Motion m, Ease e = Ease::Smooth) { k.push_back({t, m, e}); };
    switch (preset) {
    case 0: key(0, {}); key(len, {0, 0, 120, 0, 100}); break;
    case 1: key(0, {0, 0, 120, 0, 100}); key(len, {}); break;
    case 2: key(0, {w * 0.05, 0, 112, 0, 100}, Ease::Linear); key(len, {-w * 0.05, 0, 112, 0, 100}); break;
    case 3: key(0, {-w * 0.05, 0, 112, 0, 100}, Ease::Linear); key(len, {w * 0.05, 0, 112, 0, 100}); break;
    case 4: key(0, {-r.right() - 5, 0, 100, 0, 100}, Ease::SlowEnd); key(in, {}); break;
    case 5: key(0, {w - r.left() + 5, 0, 100, 0, 100}, Ease::SlowEnd); key(in, {}); break;
    case 6: key(0, {0, h - r.top() + 5, 100, 0, 100}, Ease::SlowEnd); key(in, {}); break;
    case 7: key(0, {0, -r.bottom() - 5, 100, 0, 100}, Ease::SlowEnd); key(in, {}); break;
    case 8: key(0, {0, 0, 0, 0, 100}, Ease::Overshoot); key(std::min(0.5, in), {}); break;
    case 9: key(0, {0, -r.bottom() - 5, 100, 0, 100}, Ease::Bounce); key(std::min(1.2, len * 0.8), {}); break;
    case 10: key(0, {0, h * 0.06, 100, 0, 0}, Ease::SlowEnd); key(in, {}); break;
    case 11: key(0, {}); key(len, {0, 0, 100, 360, 100}); break;
    case 12: {
        const int n = std::max(2, int(std::lround(len / 1.0)));
        for (int i = 0; i <= n; ++i)
            key(len * i / n, {0, i % 2 ? -h * 0.03 : 0, 100, 0, 100});
        break;
    }
    case 13: {
        const double step = 0.06;
        const int n = std::min(200, int(std::min(len, 1.0) / step));
        for (int i = 0; i <= n; ++i) {
            const double s = i == n ? 0 : 1 - double(i) / n;
            key(i * step, {(i % 2 ? 1 : -1) * w * 0.012 * s, (i % 3 - 1) * h * 0.008 * s, 100, 0, 100}, Ease::Linear);
        }
        break;
    }
    default: return;
    }
    setKeys(doc, layer, k, presetNames().value(preset));
}

static bool applyAt(Document* doc, double t)
{
    bool changed = false;
    const bool on = has(doc);
    std::function<void(Layer*, bool)> walk = [&](Layer* l, bool inSequence) {
        for (const LayerPtr& c : l->children) {
            if (inSequence)
                continue; // set by the group below
            float v = 1.f;
            int frame = -1;
            Layer::TimeFx fx;
            Motion motion;
            QPointF pivot;
            if (on) {
                const LayerState st = stateAt(doc, c.get(), t);
                v = float(std::clamp(st.opacity, 0.0, 1.0) * st.motion.opacity / 100);
                motion = st.motion;
                pivot = st.pivot;
                if (s_preview.doc == doc && s_preview.layer == c->id()) {
                    motion = s_preview.m;
                    v = float(std::clamp(st.opacity, 0.0, 1.0) * motion.opacity / 100);
                    if (clip(doc, c.get()).keys.empty())
                        pivot = restRect(doc, c.get()).center();
                }
                frame = st.frame;
                fx.wipe = st.wipe;
                fx.reveal = float(st.reveal);
                fx.tint = st.tint;
                fx.tintAmount = float(st.tintAmount);
                if (fx.wipe)
                    fx.canvas = doc->size();
            }
            if (c->timeOpacity != v) {
                c->timeOpacity = v;
                changed = true;
            }
            if (c->timeFx != fx) {
                c->timeFx = fx;
                changed = true;
            }
            const bool seq = on && c->isGroup && hasClip(doc, c.get()) && clip(doc, c.get()).sequence;
            if (seq) {
                for (size_t i = 0; i < c->children.size(); ++i) {
                    const float cv = int(i) == std::min(frame, int(c->children.size()) - 1) ? 1.f : 0.f;
                    if (c->children[i]->timeOpacity != cv) {
                        c->children[i]->timeOpacity = cv;
                        changed = true;
                    }
                }
            }
            if (c->isGroup)
                walk(c.get(), seq);
            changed |= stand(doc, c.get(), motion, pivot);
        }
    };
    walk(doc->root(), false);
    return changed;
}

bool apply(Document* doc)
{
    const bool changed = applyAt(doc, has(doc) ? time(doc) : 0);
    if (changed)
        doc->refresh();
    return changed;
}

void setTime(Document* doc, double seconds)
{
    if (!has(doc))
        return;
    // Snap to a frame.
    const double f = fps(doc);
    const double t = std::clamp(std::round(seconds * f) / f, 0.0, duration(doc));
    doc->setProperty(kTimeProp, t);
    apply(doc);
}

std::vector<QImage> render(Document* doc, int from, int to, const std::function<bool(int)>& progress)
{
    std::vector<QImage> out;
    if (!has(doc))
        return out;
    const double f = fps(doc);
    for (int i = std::max(0, from); i <= to; ++i) {
        if (progress && !progress(i))
            break;
        applyAt(doc, i / f);
        out.push_back(Compositor::render(*doc->root(), doc->size()));
    }
    applyAt(doc, time(doc));
    doc->refresh();
    return out;
}

} // namespace Video
