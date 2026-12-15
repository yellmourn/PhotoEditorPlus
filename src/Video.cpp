#include "Video.h"

#include "Compositor.h"
#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"

#include <QJsonObject>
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
    return o;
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
    ImageOps::forEachLayer(doc->root(), [](Layer* l) { l->timeOpacity = 1.f; });
    doc->refresh();
}

void setClip(Document* doc, const Layer* layer, const Clip& c, const QString& history)
{
    QJsonObject v = data(doc);
    QJsonObject clips = v.value("clips").toObject();
    Clip fixed = c;
    fixed.start = std::max(0.0, fixed.start);
    fixed.length = std::max(0.0, fixed.length);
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

double visibility(const Document* doc, const Layer* layer, double t, int* sequenceFrame)
{
    if (sequenceFrame)
        *sequenceFrame = -1;
    if (!hasClip(doc, layer))
        return 1;
    const Clip c = clip(doc, layer);
    const double end = c.length > 0 ? c.start + c.length : duration(doc);
    const double eps = 1e-6;
    if (t + eps < c.start || t + eps >= end)
        return 0;
    double v = 1;
    if (c.fadeIn > 0)
        v = std::min(v, (t - c.start) / c.fadeIn);
    if (c.fadeOut > 0)
        v = std::min(v, (end - t) / c.fadeOut);
    if (sequenceFrame && c.sequence)
        *sequenceFrame = int(std::floor((t - c.start + c.inPoint) * c.videoFps + 1e-4));
    return std::clamp(v, 0.0, 1.0);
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
            if (on)
                v = float(visibility(doc, c.get(), t, &frame));
            if (c->timeOpacity != v) {
                c->timeOpacity = v;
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
