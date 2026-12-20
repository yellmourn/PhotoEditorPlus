#include "Animation.h"

#include "Compositor.h"
#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"

#include <QImageReader>
#include <QSettings>
#include <QJsonArray>

#include <algorithm>
#include <cmath>

namespace Anim {
namespace {

QJsonObject data(const Document* doc)
{
    return doc->root()->anim ? *doc->root()->anim : QJsonObject();
}

QJsonArray frames(const Document* doc)
{
    return data(doc).value("frames").toArray();
}

QJsonObject captureTree(Layer* root)
{
    QJsonObject layers;
    ImageOps::forEachLayer(root, [&](Layer* l) {
        QJsonObject s;
        s["v"] = l->visible;
        s["op"] = l->opacity;
        if (!l->isGroup) {
            s["x"] = l->offset.x();
            s["y"] = l->offset.y();
            s["mx"] = l->mask.offset.x();
            s["my"] = l->mask.offset.y();
        }
        layers.insert(QString::number(l->id()), s);
    });
    return layers;
}

void applyTree(Layer* root, const QJsonObject& layers)
{
    ImageOps::forEachLayer(root, [&](Layer* l) {
        const QJsonObject s = layers.value(QString::number(l->id())).toObject();
        if (s.isEmpty())
            return; // layers made after the frame keep how they are (visible in every frame)
        l->visible = s.value("v").toBool(true);
        l->opacity = s.value("op").toInt(255);
        if (!l->isGroup && s.contains("x")) {
            l->offset = QPoint(s.value("x").toInt(), s.value("y").toInt());
            l->mask.offset = QPoint(s.value("mx").toInt(), s.value("my").toInt());
        }
    });
}

// Stores the live layer state into the current frame of `o`.
void storeCurrent(const Document* doc, QJsonObject& o)
{
    QJsonArray f = o.value("frames").toArray();
    const int cur = o.value("cur").toInt();
    if (cur < 0 || cur >= f.size())
        return;
    QJsonObject fr = f[cur].toObject();
    fr["layers"] = captureTree(doc->root());
    f[cur] = fr;
    o["frames"] = f;
}

void setData(Document* doc, const QJsonObject& o, const QString& history)
{
    doc->root()->anim = o.isEmpty() ? nullptr : std::make_shared<const QJsonObject>(o);
    doc->refresh();
    doc->commit(history);
}

QJsonObject frameObject(double delay, const QJsonObject& layers)
{
    QJsonObject f;
    f["d"] = delay;
    f["layers"] = layers;
    return f;
}

} // namespace

bool has(const Document* doc) { return doc && doc->root()->anim && count(doc) > 0; }
int count(const Document* doc) { return int(frames(doc).size()); }
int current(const Document* doc) { return std::clamp(data(doc).value("cur").toInt(), 0, std::max(0, count(doc) - 1)); }
double delay(const Document* doc, int frame) { return frames(doc).at(frame).toObject().value("d").toDouble(0); }
int loops(const Document* doc) { return data(doc).value("loops").toInt(0); }

void create(Document* doc)
{
    QJsonObject o;
    o["frames"] = QJsonArray{frameObject(0, captureTree(doc->root()))};
    o["cur"] = 0;
    o["loops"] = 0;
    setData(doc, o, "Create Frame Animation");
}

void select(Document* doc, int frame)
{
    QJsonObject o = data(doc);
    const QJsonArray f = o.value("frames").toArray();
    if (frame < 0 || frame >= f.size() || frame == o.value("cur").toInt())
        return;
    storeCurrent(doc, o);
    o["cur"] = frame;
    applyTree(doc->root(), o.value("frames").toArray().at(frame).toObject().value("layers").toObject());
    setData(doc, o, "Select Frame");
}

void newFrame(Document* doc)
{
    if (!has(doc)) {
        create(doc);
        return;
    }
    QJsonObject o = data(doc);
    storeCurrent(doc, o);
    QJsonArray f = o.value("frames").toArray();
    const int cur = o.value("cur").toInt();
    f.insert(cur + 1, f.at(cur));
    o["frames"] = f;
    o["cur"] = cur + 1;
    setData(doc, o, "New Frame");
}

void deleteFrames(Document* doc, std::vector<int> list)
{
    QJsonObject o = data(doc);
    storeCurrent(doc, o);
    QJsonArray f = o.value("frames").toArray();
    std::sort(list.begin(), list.end());
    list.erase(std::unique(list.begin(), list.end()), list.end());
    if (int(list.size()) >= f.size()) {
        // Photoshop keeps at least one frame.
        list.erase(list.begin());
    }
    for (auto it = list.rbegin(); it != list.rend(); ++it)
        if (*it >= 0 && *it < f.size())
            f.removeAt(*it);
    o["frames"] = f;
    const int cur = std::clamp(o.value("cur").toInt(), 0, int(f.size()) - 1);
    o["cur"] = cur;
    applyTree(doc->root(), f.at(cur).toObject().value("layers").toObject());
    setData(doc, o, "Delete Frame");
}

void moveFrame(Document* doc, int from, int to)
{
    QJsonObject o = data(doc);
    storeCurrent(doc, o);
    QJsonArray f = o.value("frames").toArray();
    if (from < 0 || from >= f.size() || to < 0 || to >= f.size() || from == to)
        return;
    const QJsonValue v = f.at(from);
    f.removeAt(from);
    f.insert(to, v);
    o["frames"] = f;
    o["cur"] = to;
    applyTree(doc->root(), v.toObject().value("layers").toObject());
    setData(doc, o, "Move Frame");
}

void setDelay(Document* doc, const std::vector<int>& list, double seconds)
{
    QJsonObject o = data(doc);
    storeCurrent(doc, o);
    QJsonArray f = o.value("frames").toArray();
    for (int i : list)
        if (i >= 0 && i < f.size()) {
            QJsonObject fr = f[i].toObject();
            fr["d"] = seconds;
            f[i] = fr;
        }
    o["frames"] = f;
    setData(doc, o, "Frame Delay");
}

void setLoops(Document* doc, int n)
{
    QJsonObject o = data(doc);
    storeCurrent(doc, o);
    o["loops"] = std::max(0, n);
    setData(doc, o, "Looping Options");
}

void reverse(Document* doc)
{
    QJsonObject o = data(doc);
    storeCurrent(doc, o);
    QJsonArray f = o.value("frames").toArray(), r;
    for (int i = int(f.size()) - 1; i >= 0; --i)
        r.append(f.at(i));
    o["frames"] = r;
    const int cur = int(f.size()) - 1 - o.value("cur").toInt();
    o["cur"] = cur;
    setData(doc, o, "Reverse Frames");
}

void framesFromLayers(Document* doc)
{
    // One frame per top-level layer: that layer shown alone (a Background layer stays visible).
    QJsonObject o = data(doc);
    QJsonArray f;
    Layer* root = doc->root();
    const QJsonObject base = captureTree(root);
    Layer* background = !root->children.empty() && root->children.front()->isBackground ? root->children.front().get() : nullptr;
    for (const LayerPtr& l : root->children) {
        if (l.get() == background)
            continue;
        QJsonObject layers = base;
        for (const LayerPtr& other : root->children) {
            const QString key = QString::number(other->id());
            QJsonObject s = layers.value(key).toObject();
            s["v"] = other == l || other.get() == background;
            layers[key] = s;
        }
        f.append(frameObject(o.value("frames").toArray().isEmpty() ? 0.1 : delay(doc, current(doc)), layers));
    }
    if (f.isEmpty())
        f.append(frameObject(0, base));
    o["frames"] = f;
    o["cur"] = 0;
    if (!o.contains("loops"))
        o["loops"] = 0;
    applyTree(root, f.at(0).toObject().value("layers").toObject());
    setData(doc, o, "Make Frames From Layers");
}

void tween(Document* doc, int a, int b, int steps, bool position, bool opacity)
{
    QJsonObject o = data(doc);
    storeCurrent(doc, o);
    QJsonArray f = o.value("frames").toArray();
    if (a < 0 || b < 0 || a >= f.size() || b >= f.size() || a == b || steps < 1)
        return;
    const QJsonObject fa = f.at(a).toObject(), fb = f.at(b).toObject();
    const QJsonObject la = fa.value("layers").toObject(), lb = fb.value("layers").toObject();
    QJsonArray made;
    for (int k = 1; k <= steps; ++k) {
        const double t = double(k) / (steps + 1);
        QJsonObject layers;
        for (auto it = la.begin(); it != la.end(); ++it) {
            const QJsonObject sa = it->toObject();
            const QJsonObject sb = lb.value(it.key()).toObject();
            if (sb.isEmpty()) {
                layers.insert(it.key(), sa);
                continue;
            }
            QJsonObject s = sa;
            const bool va = sa.value("v").toBool(true), vb = sb.value("v").toBool(true);
            const double oa = va ? sa.value("op").toDouble(255) : 0, ob = vb ? sb.value("op").toDouble(255) : 0;
            if (opacity) {
                s["v"] = va || vb;
                s["op"] = int(std::lround(oa + (ob - oa) * t));
            } else {
                s["v"] = t < 0.5 ? va : vb;
            }
            if (position && sa.contains("x") && sb.contains("x"))
                for (const char* key : {"x", "y", "mx", "my"})
                    s[key] = int(std::lround(sa.value(key).toDouble() + (sb.value(key).toDouble() - sa.value(key).toDouble()) * t));
            layers.insert(it.key(), s);
        }
        made.append(frameObject(fa.value("d").toDouble(), layers));
    }
    // Neighbours: the in-betweens go between the two. Otherwise (tween with first/last frame)
    // they follow frame a, leading towards b.
    int insertAt;
    if (std::abs(a - b) == 1 && b < a) {
        insertAt = a;
        for (int k = int(made.size()) - 1; k >= 0; --k)
            f.insert(insertAt + (int(made.size()) - 1 - k), made.at(k));
    } else {
        insertAt = a + 1;
        for (int k = 0; k < made.size(); ++k)
            f.insert(insertAt + k, made.at(k));
    }
    o["frames"] = f;
    const int cur = o.value("cur").toInt();
    o["cur"] = cur >= insertAt ? cur + steps : cur;
    setData(doc, o, "Tween");
}

void remove(Document* doc)
{
    if (!doc->root()->anim)
        return;
    setData(doc, QJsonObject(), "Delete Animation");
}

OnionSkin& onionSkin()
{
    static OnionSkin o = [] {
        QSettings st;
        OnionSkin v;
        v.on = st.value("anim/onion", false).toBool();
        v.before = st.value("anim/onionBefore", 1).toInt();
        v.after = st.value("anim/onionAfter", 1).toInt();
        v.maxOpacity = st.value("anim/onionMax", 50).toInt();
        v.minOpacity = st.value("anim/onionMin", 25).toInt();
        v.multiply = st.value("anim/onionMultiply", true).toBool();
        return v;
    }();
    return o;
}

void saveOnionSkin()
{
    const OnionSkin& v = onionSkin();
    QSettings st;
    st.setValue("anim/onion", v.on);
    st.setValue("anim/onionBefore", v.before);
    st.setValue("anim/onionAfter", v.after);
    st.setValue("anim/onionMax", v.maxOpacity);
    st.setValue("anim/onionMin", v.minOpacity);
    st.setValue("anim/onionMultiply", v.multiply);
}

namespace {
bool s_playing = false;
}
bool playing() { return s_playing; }
void setPlaying(bool on) { s_playing = on; }

QImage render(const Document* doc, int frame)
{
    if (!has(doc) || frame == current(doc))
        return doc->image().copy();
    LayerPtr tree = doc->root()->shallowClone();
    applyTree(tree.get(), frames(doc).at(frame).toObject().value("layers").toObject());
    return Compositor::render(*tree, doc->size());
}

std::vector<QImage> renderAll(const Document* doc, std::vector<double>* delays)
{
    std::vector<QImage> out;
    const int n = has(doc) ? count(doc) : 1;
    for (int i = 0; i < n; ++i) {
        out.push_back(render(doc, i));
        if (delays)
            delays->push_back(has(doc) ? delay(doc, i) : 0);
    }
    return out;
}

void show(Document* doc, int frame)
{
    if (!has(doc) || frame < 0 || frame >= count(doc))
        return;
    applyTree(doc->root(), frames(doc).at(frame).toObject().value("layers").toObject());
    doc->refresh();
}

void restore(Document* doc)
{
    if (has(doc))
        show(doc, current(doc));
}

Document* loadAnimatedGif(const QString& path, QString* error, QObject* parent)
{
    QImageReader reader(path);
    if (!reader.supportsAnimation() || reader.imageCount() < 2)
        return nullptr;
    std::vector<QImage> images;
    std::vector<double> delays;
    for (int i = 0; i < 2000; ++i) {
        const QImage img = reader.read();
        if (img.isNull())
            break;
        images.push_back(img.convertToFormat(QImage::Format_ARGB32_Premultiplied));
        delays.push_back(std::max(0, reader.nextImageDelay()) / 1000.0);
    }
    if (images.size() < 2) {
        if (images.empty() && error)
            *error = reader.errorString();
        return nullptr;
    }
    const int loopCount = reader.loopCount();
    auto* doc = new Document(images[0].size(), parent);
    std::vector<quint64> ids;
    for (size_t i = 0; i < images.size(); ++i) {
        auto l = Layer::createPixelLayer(QString("Frame %1").arg(i + 1), images[i]);
        ids.push_back(l->id());
        doc->root()->addChild(l);
    }
    doc->setActiveLayer(doc->root()->children.back().get());
    QJsonArray f;
    for (size_t i = 0; i < images.size(); ++i) {
        QJsonObject layers;
        for (size_t j = 0; j < ids.size(); ++j) {
            QJsonObject s;
            s["v"] = i == j;
            s["op"] = 255;
            s["x"] = 0;
            s["y"] = 0;
            s["mx"] = 0;
            s["my"] = 0;
            layers.insert(QString::number(ids[j]), s);
        }
        f.append(frameObject(delays[i], layers));
    }
    QJsonObject o;
    o["frames"] = f;
    o["cur"] = 0;
    o["loops"] = loopCount > 0 ? loopCount : 0;
    doc->root()->anim = std::make_shared<const QJsonObject>(o);
    applyTree(doc->root(), f.at(0).toObject().value("layers").toObject());
    doc->refresh();
    return doc;
}

} // namespace Anim
