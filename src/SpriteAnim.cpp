#include "SpriteAnim.h"

#include "Compositor.h"
#include "Document.h"
#include "ExportFiles.h"
#include "Layer.h"

#include <QJsonObject>
#include <QPainter>
#include <QRegularExpression>
#include <QSettings>

#include <algorithm>
#include <set>

namespace Sprites {
namespace {

constexpr int kSpeed = 12;

void setRecipe(Layer* anim, int fps, Way w)
{
    anim->recipe = std::make_shared<const QJsonObject>(QJsonObject{{"kind", "sprite"}, {"fps", std::clamp(fps, 1, 60)}, {"way", int(w)}});
}

LayerPtr newAnim(const QString& name, int fps = kSpeed, Way w = Loop)
{
    LayerPtr g = Layer::createGroup(name);
    setRecipe(g.get(), fps, w);
    return g;
}

LayerPtr emptyFrame(const QSize& size)
{
    QImage img(size, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    return Layer::createPixelLayer("Frame", img);
}

// Frames that carry a number as their name keep the right one. Names people gave stay.
void number(Layer* anim)
{
    static const QRegularExpression made("^Frame( \\d+)?( copy( \\d+)?)?$");
    int n = 0;
    for (const auto& c : anim->children) {
        ++n;
        if (made.match(c->name).hasMatch())
            c->name = QString("Frame %1").arg(n);
    }
}

// The layer tools work on: the frame itself, or the topmost picture in it.
Layer* workLayer(Layer* frame)
{
    if (!frame->isGroup)
        return frame;
    for (auto it = frame->children.rbegin(); it != frame->children.rend(); ++it)
        if (!(*it)->isSpecial())
            return workLayer(it->get());
    return frame;
}

// Only this frame of all animations shows. Returns whether anything changed.
bool reveal(Document* doc, const Layer* anim, int frame)
{
    bool changed = false;
    auto put = [&](Layer* l, bool on) {
        changed |= l->visible != on;
        l->visible = on;
    };
    for (Layer* a : all(doc)) {
        put(a, a == anim);
        if (a != anim)
            continue;
        int n = 0;
        for (Layer* f : frames(a))
            put(f, n++ == frame);
    }
    return changed;
}

void finish(Document* doc, Layer* anim, int frame, const QString& step)
{
    number(anim);
    const auto list = frames(anim);
    frame = std::clamp(frame, 0, std::max(0, int(list.size()) - 1));
    reveal(doc, anim, frame);
    doc->setActiveLayer(list.empty() ? anim : workLayer(list[size_t(frame)]));
    doc->commit(step);
}

template <class T> void mix(quint64& h, const T& v) { h = (h ^ quint64(qHash(v))) * 0x100000001b3ull + (h >> 29); }

void addKey(quint64& h, const Layer* l, bool top)
{
    mix(h, l->id());
    mix(h, l->image.cacheKey());
    mix(h, l->hi.cacheKey());
    mix(h, l->offset.x() * 65537 + l->offset.y());
    mix(h, (top || l->visible ? 1 : 0) + (l->clipped ? 2 : 0) + (l->mask.enabled ? 4 : 0));
    mix(h, l->opacity * 256 + l->fillOpacity);
    mix(h, int(l->blend));
    mix(h, l->mask.image.cacheKey());
    mix(h, l->mask.offset.x() * 65537 + l->mask.offset.y());
    mix(h, l->mask.density + l->mask.defaultColor * 256);
    mix(h, l->mask.feather);
    for (const void* p : {static_cast<const void*>(l->style.get()), static_cast<const void*>(l->text.get()), static_cast<const void*>(l->shape.get()),
                          static_cast<const void*>(l->smart.get()), static_cast<const void*>(l->vmask.get()), static_cast<const void*>(l->fill.get()),
                          static_cast<const void*>(l->adjustment.get()), static_cast<const void*>(l->liveMask.get())})
        mix(h, quintptr(p));
    for (const auto& c : l->children)
        addKey(h, c.get(), false);
}

} // namespace

bool is(const Layer* l) { return l && l->isGroup && l->recipe && l->recipe->value("kind").toString() == "sprite"; }

std::vector<Layer*> all(const Document* doc)
{
    std::vector<Layer*> out;
    if (doc)
        for (const auto& c : doc->root()->children)
            if (is(c.get()))
                out.push_back(c.get());
    return out;
}

bool has(const Document* doc)
{
    return doc && std::any_of(doc->root()->children.begin(), doc->root()->children.end(), [](const LayerPtr& c) { return is(c.get()); });
}

int speed(const Layer* anim) { return is(anim) ? std::clamp(anim->recipe->value("fps").toInt(kSpeed), 1, 60) : kSpeed; }
Way way(const Layer* anim) { return is(anim) ? Way(std::clamp(anim->recipe->value("way").toInt(), 0, 2)) : Loop; }

std::vector<Layer*> frames(const Layer* anim)
{
    std::vector<Layer*> out;
    if (anim)
        for (const auto& c : anim->children)
            out.push_back(c.get());
    return out;
}

Place current(const Document* doc)
{
    Place p;
    if (!doc)
        return p;
    // What the active layer belongs to...
    const Layer* inside = nullptr;
    for (Layer* l = doc->activeLayer(); l && l->parent; l = l->parent) {
        if (l->parent == doc->root() && is(l))
            p.anim = l;
        else if (!p.anim)
            inside = l;
    }
    if (!p.anim) { // ... or, while the backdrop is being painted, what shows
        inside = nullptr;
        for (Layer* a : all(doc))
            if (!p.anim || (a->visible && !p.anim->visible))
                p.anim = a;
        if (!p.anim)
            return p;
    }
    const auto list = frames(p.anim);
    const auto it = std::find_if(list.begin(), list.end(), [&](const Layer* f) { return inside ? f == inside : f->visible; });
    p.frame = list.empty() ? -1 : it == list.end() ? 0 : int(it - list.begin());
    return p;
}

void show(Document* doc, const Layer* anim, int frame)
{
    const auto list = frames(anim);
    if (!is(anim) || (frame < 0 && !list.empty()) || frame >= int(list.size()))
        return;
    if (reveal(doc, anim, frame)) {
        doc->refresh();
        emit doc->layersChanged();
    }
    Layer* active = doc->activeLayer();
    Layer* target = list.empty() ? const_cast<Layer*>(anim) : list[size_t(frame)];
    if (active != target && !target->isAncestorOf(active))
        doc->setActiveLayer(workLayer(target));
}

void follow(Document* doc)
{
    if (!has(doc))
        return;
    const Place p = current(doc);
    if (reveal(doc, p.anim, p.frame)) {
        doc->refresh();
        emit doc->layersChanged();
    }
}

// ------------------------------------------------------------------ changes

QString freeName(const Document* doc, const QString& base)
{
    std::set<QString> used;
    for (const Layer* a : all(doc))
        used.insert(a->name);
    for (int n = 1;; ++n)
        if (const QString name = QString("%1 %2").arg(base).arg(n); !used.count(name))
            return name;
}

bool start(Document* doc, const QString& name)
{
    LayerPtr g = newAnim(name);
    g->addChild(emptyFrame(doc->size()));
    doc->root()->addChild(g);
    finish(doc, g.get(), 0, "New Animation");
    return true;
}

namespace {
std::vector<Layer*> usable(const Document* doc)
{
    std::vector<Layer*> chosen, everything;
    for (const auto& c : doc->root()->children)
        if (!is(c.get()) && !c->isSpecial()) {
            everything.push_back(c.get());
            if (doc->isLayerSelected(c.get()))
                chosen.push_back(c.get());
        }
    if (chosen.size() > 1)
        return chosen;
    // The Background is what the frames are drawn on, unless it is all there is.
    if (everything.size() > 1 && everything.front()->isBackground)
        everything.erase(everything.begin());
    return everything;
}
} // namespace

bool canUseLayers(const Document* doc) { return doc && !usable(doc).empty(); }

bool fromLayers(Document* doc, const QString& name)
{
    const std::vector<Layer*> list = usable(doc);
    if (list.empty())
        return false;
    for (Layer* l : list)
        if (doc->refusesEdit(l))
            return false;
    LayerPtr g = newAnim(name);
    const Layer* active = doc->activeLayer();
    int frame = 0, n = 0;
    for (Layer* l : list) {
        if (l == active || l->isAncestorOf(active))
            frame = n;
        ++n;
        LayerPtr c = doc->root()->takeChild(l);
        c->isBackground = false;
        c->clipped = false;
        g->addChild(c);
    }
    doc->root()->addChild(g);
    finish(doc, g.get(), frame, "Frames from Layers");
    return true;
}

namespace {
bool addCopy(Document* doc, const std::vector<int>& which, const QString& name, const QString& step)
{
    const Place p = current(doc);
    if (!p.anim)
        return false;
    LayerPtr g = newAnim(name, speed(p.anim), way(p.anim));
    const auto list = frames(p.anim);
    for (int i : which)
        if (i >= 0 && i < int(list.size()))
            g->addChild(list[size_t(i)]->clone());
    if (g->children.empty())
        return false;
    doc->root()->addChild(g, p.anim->indexInParent() + 1);
    finish(doc, g.get(), 0, step);
    return true;
}
} // namespace

bool fromFrames(Document* doc, const std::vector<int>& which) { return addCopy(doc, which, freeName(doc), "Animation from Frames"); }

bool duplicate(Document* doc)
{
    const Place p = current(doc);
    if (!p.anim)
        return false;
    std::vector<int> every(p.anim->children.size());
    for (size_t i = 0; i < every.size(); ++i)
        every[i] = int(i);
    return addCopy(doc, every, freeName(doc, p.anim->name), "Duplicate Animation");
}

bool remove(Document* doc)
{
    const Place p = current(doc);
    if (!p.anim || doc->refusesEdit(p.anim))
        return false;
    const auto list = all(doc);
    const size_t at = size_t(std::find(list.begin(), list.end(), p.anim) - list.begin());
    Layer* next = list.size() < 2 ? nullptr : list[at + 1 < list.size() ? at + 1 : at - 1];
    const LayerPtr gone = doc->root()->takeChild(p.anim);
    if (next) {
        finish(doc, next, 0, "Delete Animation");
        return true;
    }
    if (doc->root()->children.empty()) // (a document always has a layer)
        doc->root()->addChild(Layer::createPixelLayer("Layer 1", emptyFrame(doc->size())->image));
    doc->setActiveLayer(doc->root()->children.back().get());
    doc->commit("Delete Animation");
    return true;
}

bool move(Document* doc, int by)
{
    const Place p = current(doc);
    const auto list = all(doc);
    const int at = int(std::find(list.begin(), list.end(), p.anim) - list.begin()), to = at + by;
    if (!p.anim || by == 0 || to < 0 || to >= int(list.size()))
        return false;
    const LayerPtr l = doc->root()->takeChild(p.anim);
    doc->root()->addChild(l, list[size_t(to)]->indexInParent() + (by > 0 ? 1 : 0));
    finish(doc, p.anim, p.frame, "Move Animation");
    return true;
}

bool rename(Document* doc, const QString& name)
{
    const Place p = current(doc);
    if (!p.anim || name.trimmed().isEmpty() || p.anim->name == name.trimmed())
        return false;
    p.anim->name = name.trimmed();
    finish(doc, p.anim, p.frame, "Rename Animation");
    return true;
}

bool setSpeed(Document* doc, int fps)
{
    const Place p = current(doc);
    if (!p.anim || speed(p.anim) == fps || doc->refusesEdit(p.anim))
        return false;
    setRecipe(p.anim, fps, way(p.anim));
    finish(doc, p.anim, p.frame, "Animation Speed");
    return true;
}

bool setWay(Document* doc, Way w)
{
    const Place p = current(doc);
    if (!p.anim || way(p.anim) == w || doc->refusesEdit(p.anim))
        return false;
    setRecipe(p.anim, speed(p.anim), w);
    finish(doc, p.anim, p.frame, "Repeat Animation");
    return true;
}

bool newFrame(Document* doc)
{
    const Place p = current(doc);
    if (!p.anim || doc->refusesEdit(p.anim))
        return false;
    p.anim->addChild(emptyFrame(doc->size()), p.frame + 1);
    finish(doc, p.anim, p.frame + 1, "New Frame");
    return true;
}

bool copyFrames(Document* doc, const std::vector<int>& which)
{
    const Place p = current(doc);
    if (!p.anim || which.empty() || doc->refusesEdit(p.anim))
        return false;
    const auto list = frames(p.anim);
    int at = *std::max_element(which.begin(), which.end()) + 1;
    const int first = at;
    for (int i : which)
        if (i >= 0 && i < int(list.size())) {
            LayerPtr c = list[size_t(i)]->clone();
            c->locks = 0; // (copied to be changed)
            p.anim->addChild(c, at++);
        }
    if (at == first)
        return false;
    finish(doc, p.anim, first, which.size() == 1 ? "Copy Frame" : "Copy Frames");
    return true;
}

bool removeFrames(Document* doc, std::vector<int> which)
{
    const Place p = current(doc);
    if (!p.anim || doc->refusesEdit(p.anim))
        return false;
    const auto list = frames(p.anim);
    std::sort(which.begin(), which.end());
    which.erase(std::unique(which.begin(), which.end()), which.end());
    which.erase(std::remove_if(which.begin(), which.end(), [&](int i) { return i < 0 || i >= int(list.size()); }), which.end());
    if (which.empty())
        return false;
    for (int i : which)
        if (doc->refusesEdit(list[size_t(i)]))
            return false;
    std::vector<LayerPtr> gone; // alive until the active layer is another one
    for (int i : which)
        gone.push_back(p.anim->takeChild(list[size_t(i)]));
    if (p.anim->children.empty())
        p.anim->addChild(emptyFrame(doc->size()));
    // The one being looked at stays, if it is still there.
    const int before = int(std::lower_bound(which.begin(), which.end(), p.frame) - which.begin());
    const bool stays = !std::binary_search(which.begin(), which.end(), p.frame);
    finish(doc, p.anim, stays ? p.frame - before : std::max(0, p.frame - before - 1), which.size() == 1 ? "Delete Frame" : "Delete Frames");
    return true;
}

bool moveFrame(Document* doc, int from, int to)
{
    const Place p = current(doc);
    const int n = p.anim ? int(p.anim->children.size()) : 0;
    if (from < 0 || to < 0 || from >= n || to >= n || from == to || doc->refusesEdit(p.anim))
        return false;
    const LayerPtr l = p.anim->takeChild(p.anim->children[size_t(from)].get());
    p.anim->addChild(l, to);
    finish(doc, p.anim, to, "Move Frame");
    return true;
}

bool setCount(Document* doc, int n)
{
    const Place p = current(doc);
    const int had = p.anim ? int(p.anim->children.size()) : 0;
    n = std::clamp(n, 1, 200);
    if (!p.anim || n == had)
        return false;
    if (n < had) {
        std::vector<int> last;
        for (int i = n; i < had; ++i)
            last.push_back(i);
        return removeFrames(doc, last);
    }
    if (doc->refusesEdit(p.anim))
        return false;
    for (int i = had; i < n; ++i)
        p.anim->addChild(emptyFrame(doc->size()));
    finish(doc, p.anim, std::max(0, p.frame), "Number of Frames");
    return true;
}

bool isEmpty(const Layer* f)
{
    if (f->isGroup)
        return std::all_of(f->children.begin(), f->children.end(), [](const LayerPtr& c) { return isEmpty(c.get()); });
    return !f->isSpecial() && ExportFiles::visibleRect(f->image.convertToFormat(QImage::Format_ARGB32_Premultiplied)).isEmpty();
}

Document* make(const std::vector<std::vector<QImage>>& animations, int fps)
{
    QSize size;
    for (const auto& a : animations)
        for (const QImage& img : a)
            size = size.expandedTo(img.size());
    if (size.isEmpty())
        return nullptr;
    auto* doc = new Document(size);
    int n = 0;
    for (const auto& a : animations) {
        if (a.empty())
            continue;
        LayerPtr g = newAnim(QString("Animation %1").arg(++n), fps);
        for (const QImage& img : a) {
            LayerPtr f = emptyFrame(size); // room to draw all over the frame
            QPainter p(&f->image);
            p.drawImage((size.width() - img.width()) / 2, size.height() - img.height(), img);
            p.end();
            g->addChild(f);
        }
        number(g.get());
        doc->root()->addChild(g);
    }
    Layer* first = all(doc).front();
    reveal(doc, first, 0);
    doc->setActiveLayer(first->children.front().get());
    doc->refresh();
    return doc;
}

// ------------------------------------------------------------------ pictures

QImage render(Document* doc, const Layer* frame) { return ExportFiles::renderAlone(doc, frame, true); }

quint64 key(const Layer* frame)
{
    quint64 h = 0xcbf29ce484222325ull;
    addKey(h, frame, true);
    if (const Layer* a = frame->parent) { // what the group does to it
        mix(h, a->opacity);
        mix(h, int(a->blend));
        mix(h, quintptr(a->style.get()));
        mix(h, a->mask.image.cacheKey());
    }
    return h;
}

std::vector<SpriteSheet::Sprite> forSheet(Document* doc)
{
    std::vector<SpriteSheet::Sprite> out;
    std::set<QString> used;
    for (const Layer* a : all(doc)) {
        QString name = a->name; // two of the same name would mix up their frames in the list
        for (int n = 2; used.count(name); ++n)
            name = QString("%1 %2").arg(a->name).arg(n);
        used.insert(name);
        int n = 0;
        for (const Layer* f : frames(a)) {
            SpriteSheet::Sprite s{QString("%1_%2").arg(name).arg(++n, 2, 10, QChar('0')), render(doc, f)};
            s.animation = name;
            s.fps = speed(a);
            s.backAndForth = way(a) == BackAndForth;
            s.once = way(a) == Once;
            out.push_back(s);
        }
    }
    return out;
}

int frameAt(int n, int count, Way w)
{
    if (count < 1)
        return -1;
    if (w == Once)
        return n < count ? n : -1;
    if (w == BackAndForth && count > 2) {
        const int k = n % (2 * count - 2);
        return k < count ? k : 2 * count - 2 - k;
    }
    return n % count;
}

// ------------------------------------------------------------------ the frames behind

namespace {
Behind& stored()
{
    static Behind b = [] {
        const QSettings s;
        Behind v;
        v.before = std::clamp(s.value("sprites/before", v.before).toInt(), 0, 8);
        v.after = std::clamp(s.value("sprites/after", v.after).toInt(), 0, 8);
        v.strength = std::clamp(s.value("sprites/strength", v.strength).toInt(), 5, 100);
        return v;
    }();
    return b;
}
} // namespace

const Behind& behind() { return stored(); }

void setBehind(const Behind& b)
{
    stored() = b;
    QSettings s;
    s.setValue("sprites/before", b.before);
    s.setValue("sprites/after", b.after);
    s.setValue("sprites/strength", b.strength);
}

bool showsBehind(const Document* doc)
{
    const Behind& b = stored();
    if ((b.before < 1 && b.after < 1) || !has(doc))
        return false;
    const Place p = current(doc);
    return p.frame >= 0 && p.anim->visible && (p.frame > 0 || b.after > 0) && p.anim->children.size() > 1;
}

QImage behindPart(const Document* doc, const QRect& part)
{
    const Behind& b = stored();
    const Place p = current(doc);
    if (p.frame < 0 || part.isEmpty())
        return {};
    const auto list = frames(p.anim);
    // The farthest one lies lowest and is the faintest.
    std::vector<std::pair<int, double>> which;
    for (int k = std::max(b.before, b.after); k >= 1; --k) {
        const double op = b.strength / 100.0 / k;
        if (k <= b.after && p.frame + k < int(list.size()))
            which.push_back({p.frame + k, op});
        if (k <= b.before && p.frame - k >= 0)
            which.push_back({p.frame - k, op});
    }
    static quint64 s_key = 0;
    static QImage s_picture;
    quint64 now = 1469598103934665603ull;
    mix(now, doc->width() * 65537 + doc->height());
    for (const auto& [i, op] : which) {
        mix(now, key(list[size_t(i)]));
        mix(now, op);
    }
    if (now != s_key || s_picture.isNull()) {
        QImage all(doc->size(), QImage::Format_ARGB32_Premultiplied);
        all.fill(Qt::transparent);
        QPainter g(&all);
        for (const auto& [i, op] : which) {
            g.setOpacity(op);
            g.drawImage(0, 0, render(const_cast<Document*>(doc), list[size_t(i)]));
        }
        g.end();
        s_picture = all;
        s_key = now;
    }
    QImage out = s_picture.copy(part);
    // The frame being drawn covers it. (Its pixels are only shared for a moment: a stroke goes on without copying them.)
    LayerPtr alone = Layer::createGroup({});
    LayerPtr f = list[size_t(p.frame)]->shallowClone();
    f->visible = true;
    f->blend = f->isGroup ? f->blend : BlendMode::Normal;
    alone->addChild(f);
    QPainter g(&out);
    g.setCompositionMode(QPainter::CompositionMode_DestinationOut);
    g.drawImage(0, 0, Compositor::renderArea(*alone, part));
    return out;
}

} // namespace Sprites
