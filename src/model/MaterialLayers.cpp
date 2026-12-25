#include "MaterialLayers.h"

#include "../Document.h"
#include "../Pages.h"
#include "ModelDoc.h"

#include <QJsonDocument>
#include <QSet>
#include <QUuid>

#include <atomic>

#include <algorithm>
#include <mutex>

namespace MaterialLayers {
namespace {

const QString kRoot = QStringLiteral("material3d"), kCoat = QStringLiteral("material3dCoat");

QString kindOf(const Layer* l) { return l && l->recipe ? l->recipe->value("kind").toString() : QString(); }

int coatOf(const Layer* l) { return kindOf(l) == kCoat ? l->recipe->value("coat").toInt(-1) : -1; }

QJsonArray coats(const QJsonObject& material) { return material.value("coats").toArray(); }

QImage scaled(const QImage& grey, const QSize& size)
{
    return grey.isNull() || grey.size() == size ? grey : grey.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
}

// The mask as one picture as big as the page; null = everything shows.
QImage whole(const LayerMask& m, const QSize& size)
{
    if (m.isNull())
        return {};
    if (m.offset.isNull() && m.image.size() == size)
        return m.image;
    LayerMask copy = m;
    copy.ensureCovers(QRect(QPoint(), size));
    return copy.image.copy(QRect(-copy.offset, size));
}

enum class How { Add, Remove };
void combine(LayerMask& m, const QImage& cover, const QSize& size, How how)
{
    if (cover.isNull()) {
        m.image = QImage();
        m.offset = QPoint();
        m.defaultColor = how == How::Add ? 255 : 0;
        return;
    }
    if (m.isNull() && how == How::Add)
        return;
    m.ensureCovers(QRect(QPoint(), size));
    const QImage c = scaled(cover, size);
    for (int y = 0; y < size.height(); ++y) {
        uchar* o = m.image.scanLine(y - m.offset.y()) - m.offset.x();
        const uchar* s = c.constScanLine(y);
        for (int x = 0; x < size.width(); ++x)
            o[x] = how == How::Add ? std::max(o[x], s[x]) : std::min(o[x], uchar(255 - s[x]));
    }
}

bool empty(const Layer& l) // a pixel layer with nothing on it
{
    if (l.isGroup || l.isSpecial() || l.image.format() != QImage::Format_ARGB32_Premultiplied)
        return false;
    for (int y = 0; y < l.image.height(); ++y) {
        const QRgb* p = reinterpret_cast<const QRgb*>(l.image.constScanLine(y));
        for (int x = 0; x < l.image.width(); ++x)
            if (p[x])
                return false;
    }
    return true;
}

LayerPtr coatLayer(const SurfaceMaterial::Result& r, const QJsonObject& coat, int map, const QSize& size, const QString& name)
{
    if (!SurfaceMaterial::affects(coat, map))
        return nullptr;
    LayerPtr l;
    if (!r.maps[size_t(map)].isNull()) {
        l = Layer::createPixelLayer(name, r.maps[size_t(map)]);
    } else {
        l = std::make_shared<Layer>();
        l->name = name;
        auto f = std::make_shared<FillData>();
        f->color = r.plain[size_t(map)];
        l->fill = f;
    }
    Q_UNUSED(size)
    l->mask.image = r.mask;
    l->fillOpacity = int(std::lround(SurfaceMaterial::strength(coat, map) * 255));
    return l;
}

// The layer (or group) of a material for one page; null when it has nothing to say there.
LayerPtr build(const QVector<SurfaceMaterial::Result>& results, const QJsonObject& material, int map, const QSize& size, const std::shared_ptr<const QJsonObject>& recipe)
{
    const QJsonArray all = coats(material);
    const QString name = material.value("name").toString();
    if (all.size() == 1 && !all[0].toObject().contains("wear")) {
        LayerPtr l = coatLayer(results[0], all[0].toObject(), map, size, name);
        if (l)
            l->recipe = recipe;
        return l;
    }
    const LayerPtr group = Layer::createGroup(name);
    group->blend = BlendMode::Normal;
    group->expanded = false;
    group->recipe = recipe;
    for (int i = 0; i < all.size(); ++i) {
        const QJsonObject c = all[i].toObject();
        const LayerPtr l = coatLayer(results[i], c, map, size, c.value("name").toString(name));
        if (!l)
            continue;
        l->recipe = std::make_shared<const QJsonObject>(QJsonObject{{"kind", kCoat}, {"coat", i}});
        group->addChild(l);
    }
    return group->children.empty() ? nullptr : group;
}

QVector<int> mapsOf(const QJsonObject& material)
{
    QVector<int> out;
    for (int map = 0; map < Model3d::Normal; ++map) {
        if (map == Model3d::Glow && !SurfaceMaterial::glows(material))
            continue;
        for (const QJsonValue& c : coats(material))
            if (SurfaceMaterial::affects(c.toObject(), map)) {
                out << map;
                break;
            }
    }
    return out;
}

QSize colorSize(const Document* d, int material)
{
    if (const quint64 id = ModelDoc::pageOf(d, material, Model3d::Color)) {
        if (id == d->livePage())
            return d->size();
        return d->pageList()->find(id)->size;
    }
    return d->size();
}

// The sizes of the pages a material goes to
QVector<QSize> sizes(const Document* d, int modelMaterial, const QJsonObject& material)
{
    QVector<QSize> out;
    const QSize color = colorSize(d, modelMaterial);
    for (int map : mapsOf(material)) {
        const quint64 id = ModelDoc::pageOf(d, modelMaterial, map);
        QSize s = !id ? color : id == d->livePage() ? d->size() : d->pageList()->find(id)->size;
        if (!id && !d->model()->materials[modelMaterial].maps[size_t(map)].empty())
            if (const QImage came = ModelDoc::texture(d, modelMaterial, map); !came.isNull())
                s = came.size(); // (it will be made from the picture that came with the model)
        if (!out.contains(s))
            out << s;
    }
    if (out.isEmpty())
        out << color;
    return out;
}

const Layer* treeOf(const Document* d, int material, int map, LayerPtr* keep)
{
    const quint64 id = ModelDoc::pageOf(d, material, map);
    if (!id)
        return nullptr;
    if (id == d->livePage())
        return d->root();
    *keep = d->pageList()->find(id)->tree();
    return keep->get();
}

void copyTo(Layer& to, const Layer& from)
{
    to.visible = from.visible;
    to.opacity = from.opacity;
    to.locks = from.locks;
    to.name = from.name;
    to.colorLabel = from.colorLabel;
    to.mask = from.mask;
}

QString freshUid() { return QUuid::createUuid().toString(QUuid::WithoutBraces).left(13); }

// Results are kept for a while: with a slider only one coat changes at a time.
struct Kept {
    const Model3d* model;
    int material;
    QSize size;
    QByteArray coat;
    SurfaceMaterial::Result result;
};
std::mutex s_lock;
QList<Kept> s_kept;

bool cached(const ModelPtr& model, int material, const QSize& size, const QJsonObject& coat, int seed, bool mask, SurfaceMaterial::Result* out, const std::function<bool(int)>& progress)
{
    QJsonObject o = coat;
    if (mask) {
        o = QJsonObject{{"wear", coat.value("wear")}};
        if (coat.value("wear").toObject().isEmpty())
            return true;
    } else {
        for (const char* k : {"wear", "name"})
            o.remove(k);
    }
    o["seed"] = seed;
    const QByteArray key = QJsonDocument(o).toJson(QJsonDocument::Compact);
    {
        const std::lock_guard<std::mutex> guard(s_lock);
        for (int i = 0; i < s_kept.size(); ++i)
            if (const Kept& k = s_kept[i]; k.model == model.get() && k.material == material && k.size == size && k.coat == key) {
                if (mask) {
                    out->mask = k.result.mask;
                } else {
                    out->maps = k.result.maps;
                    out->plain = k.result.plain;
                }
                s_kept.move(i, 0);
                return true;
            }
    }
    SurfaceMaterial::Want want;
    want.maps = !mask;
    want.mask = mask;
    std::atomic<bool> stopped{false};
    const SurfaceMaterial::Result r = SurfaceMaterial::render(model, material, size, coat, seed, want, [&](int v) {
        if (progress && !progress(v))
            stopped = true;
        return !stopped;
    });
    if (stopped)
        return false;
    if (mask) {
        out->mask = r.mask;
    } else {
        out->maps = r.maps;
        out->plain = r.plain;
    }
    const std::lock_guard<std::mutex> guard(s_lock);
    s_kept.prepend({model.get(), material, size, key, r});
    // (the pictures belong to layers anyway; what is kept here beyond that stays within 400 MB)
    qint64 all = 0;
    for (int i = 0; i < s_kept.size(); ++i) {
        for (const QImage& img : s_kept[i].result.maps)
            all += img.sizeInBytes();
        all += s_kept[i].result.mask.sizeInBytes();
        if (i > 0 && (all > 400 * 1000 * 1000 || i > 40)) {
            s_kept.erase(s_kept.begin() + i, s_kept.end());
            break;
        }
    }
    return true;
}

} // namespace

bool is(const Layer* l) { return kindOf(l) == kRoot; }

Layer* rootOf(Layer* l)
{
    for (; l; l = l->parent)
        if (is(l))
            return l;
    return nullptr;
}

QString uid(const Layer* root) { return is(root) ? root->recipe->value("uid").toString() : QString(); }

QJsonObject material(const Layer* root) { return is(root) ? root->recipe->value("material").toObject() : QJsonObject(); }

Layer* find(Layer* tree, const QString& id)
{
    if (!tree || id.isEmpty())
        return nullptr;
    if (uid(tree) == id)
        return tree;
    for (const LayerPtr& c : tree->children)
        if (Layer* f = find(c.get(), id))
            return f;
    return nullptr;
}

Layer* active(const Document* d) { return d ? rootOf(d->activeLayer()) : nullptr; }

// ------------------------------------------------------------------ putting materials on the model

WorkPtr planPut(const Document* d, const QJsonObject& material, const QVector<Area>& areas, const QString& step)
{
    auto w = std::make_shared<Work>();
    w->model = d->model();
    w->material = material;
    w->step = step;
    for (const Area& a : areas) {
        Work::Piece p;
        p.material = a.material;
        p.fresh = freshUid();
        p.cover = a.cover;
        // The same material again: its layer covers more, as long as only other materials lie above it.
        LayerPtr keep;
        if (const Layer* tree = treeOf(d, a.material, Model3d::Color, &keep))
            for (int i = int(tree->children.size()) - 1; i >= 0; --i) {
                const Layer& l = *tree->children[size_t(i)];
                if (is(&l) && MaterialLayers::material(&l) == material && l.visible) {
                    p.uid = uid(&l);
                    break;
                }
                if (!is(&l) && l.visible && !empty(l))
                    break;
            }
        if (p.uid.isEmpty())
            p.sizes = sizes(d, a.material, material);
        w->pieces << p;
    }
    return w;
}

WorkPtr planPaint(const Document* d, const QJsonObject& material, int modelMaterial)
{
    QImage none(1, 1, QImage::Format_Grayscale8);
    none.fill(0);
    WorkPtr w = planPut(d, material, {{modelMaterial, none}}, "Paint Material");
    w->forPainting = true;
    Work::Piece& p = w->pieces.first();
    if (!p.uid.isEmpty()) {
        // Under another material the paint would not show: then it starts a new layer on top.
        LayerPtr keep;
        const Layer* tree = treeOf(d, modelMaterial, Model3d::Color, &keep);
        for (int i = int(tree->children.size()) - 1; i >= 0; --i) {
            const Layer& l = *tree->children[size_t(i)];
            if (uid(&l) == p.uid)
                break;
            if (is(&l) && l.visible) {
                p.uid.clear();
                p.sizes = sizes(d, modelMaterial, material);
                break;
            }
        }
    }
    return w;
}

WorkPtr planChange(const Document* d, const Layer* root, const QJsonObject& material, const QString& step)
{
    auto w = std::make_shared<Work>();
    w->what = Work::Change;
    w->model = d->model();
    w->material = material;
    w->before = MaterialLayers::material(root);
    w->step = step;
    Work::Piece p;
    p.material = ModelDoc::current(d).material;
    p.uid = uid(root);
    p.sizes = sizes(d, p.material, material);
    if (!p.sizes.contains(d->size()))
        p.sizes << d->size();
    w->pieces << p;
    return w;
}

bool quick(const Work& w)
{
    return std::all_of(w.pieces.begin(), w.pieces.end(), [](const Work::Piece& p) { return p.sizes.isEmpty(); });
}

bool run(Work& w, const std::function<bool(int)>& progress)
{
    int all = 0, done = 0;
    const QJsonArray list = coats(w.material), was = coats(w.before);
    for (const Work::Piece& p : w.pieces)
        all += int(p.sizes.size() * list.size());
    const int seed = w.material.value("seed").toInt(1), oldSeed = w.before.value("seed").toInt(1);
    for (Work::Piece& p : w.pieces) {
        p.results.clear();
        p.oldMasks.clear();
        for (const QSize& size : p.sizes) {
            QVector<SurfaceMaterial::Result> results;
            QVector<QImage> old;
            for (int i = 0; i < list.size(); ++i, ++done) {
                auto tell = [&](int v) { return !progress || progress((done * 100 + v) / std::max(1, all)); };
                SurfaceMaterial::Result r;
                const QJsonObject coat = list[i].toObject();
                if (!cached(w.model, p.material, size, coat, seed, false, &r, tell) || !cached(w.model, p.material, size, coat, seed, true, &r, tell))
                    return false;
                results << r;
                SurfaceMaterial::Result before;
                if (w.what == Work::Change && i < was.size() && !cached(w.model, p.material, size, was[i].toObject(), oldSeed, true, &before, {}))
                    return false;
                old << before.mask;
            }
            p.results << results;
            p.oldMasks << old;
        }
    }
    return true;
}

bool rebuild(Layer* root, const ModelPtr& model, int modelMaterial, int map, const QSize& size, const QJsonObject& now)
{
    if (!is(root) || !root->parent)
        return false;
    QVector<SurfaceMaterial::Result> results;
    const int seed = now.value("seed").toInt(1);
    for (const QJsonValue& c : coats(now)) {
        SurfaceMaterial::Result r;
        if (!cached(model, modelMaterial, size, c.toObject(), seed, false, &r, {}) || !cached(model, modelMaterial, size, c.toObject(), seed, true, &r, {}))
            return false;
        results << r;
    }
    QJsonObject recipe = *root->recipe;
    recipe["material"] = now;
    const LayerPtr made = build(results, now, map, size, std::make_shared<const QJsonObject>(recipe));
    if (!made)
        return false;
    copyTo(*made, *root);
    made->expanded = root->expanded;
    made->blend = root->isGroup == made->isGroup ? root->blend : BlendMode::Normal;
    for (const LayerPtr& c : made->children)
        for (const LayerPtr& o : root->children)
            if (coatOf(c.get()) >= 0 && coatOf(c.get()) == coatOf(o.get())) {
                c->visible = o->visible;
                c->opacity = o->opacity;
            }
    Layer* parent = root->parent;
    const int place = root->indexInParent();
    const LayerPtr keep = parent->takeChild(root);
    parent->addChild(made, place);
    return true;
}

namespace {

// Strokes on the mask of a coat stay when its wear is worked out anew.
QImage keepStrokes(const QImage& fresh, const QImage& old, const LayerMask& now, const QSize& size)
{
    const QImage painted = whole(now, size);
    if (fresh.isNull() || old.isNull() || painted.isNull() || old.size() != size || fresh.size() != size || painted.cacheKey() == old.cacheKey())
        return fresh;
    QImage out = fresh;
    for (int y = 0; y < size.height(); ++y) {
        const uchar *o = old.constScanLine(y), *p = painted.constScanLine(y);
        for (int x = 0; x < size.width(); ++x)
            if (std::abs(o[x] - p[x]) > 3)
                out.scanLine(y)[x] = p[x];
    }
    return out;
}

} // namespace

bool finish(Document* d, const Work& w)
{
    if (!d || d->model() != w.model)
        return false;
    const std::shared_ptr<PageSet> set = ModelDoc::editable(d);
    const ModelDoc::Place here = ModelDoc::current(d);
    quint64 show = d->livePage();
    const QVector<int> maps = mapsOf(w.material);
    auto edited = [&](quint64 id) { // a copy of this page that may be changed
        for (DocPagePtr& p : set->pages)
            if (p->id == id) {
                auto now = std::make_shared<DocPage>(*p);
                const LayerPtr tree = p->tree();
                if (!tree)
                    return std::shared_ptr<DocPage>();
                now->setTree(tree->shallowClone());
                p = now;
                return now;
            }
        return std::shared_ptr<DocPage>();
    };
    bool any = false;
    for (const Work::Piece& piece : w.pieces) {
        const QString id = piece.uid.isEmpty() ? piece.fresh : piece.uid;
        const auto recipe = std::make_shared<const QJsonObject>(QJsonObject{{"kind", kRoot}, {"uid", id}, {"material", w.material}});
        QVector<quint64> pages;
        for (int map = 0; map < Model3d::Normal; ++map)
            for (const DocPagePtr& p : set->pages)
                if (const ModelDoc::Place at = ModelDoc::placeOf(d, *p); at.material == piece.material && at.map == map)
                    pages << p->id;
        LayerMask mask; // (one picture for all pages of the same size)
        QHash<QPair<int, int>, LayerMask> made;
        for (int map : maps) {
            const quint64 page = ModelDoc::ensure(d, *set, piece.material, map, false);
            if (!pages.contains(page))
                pages << page;
        }
        // What the layer looked like where it is already, for pages that are new to it
        LayerPtr sample;
        for (const DocPagePtr& p : set->pages)
            if (!sample && pages.contains(p->id))
                if (const LayerPtr tree = p->tree())
                    if (Layer* l = find(tree.get(), id))
                        sample = l->shallowClone();
        if (w.what == Work::Change && !sample)
            return false;
        for (quint64 pageId : std::as_const(pages)) {
            const std::shared_ptr<DocPage> page = edited(pageId);
            if (!page)
                continue;
            const LayerPtr tree = page->tree();
            const ModelDoc::Place at = ModelDoc::placeOf(d, *page);
            Layer* mine = find(tree.get(), id);
            const QSize size = page->size;
            if (w.what == Work::Put && !piece.uid.isEmpty()) { // covers more
                if (w.forPainting) {
                } else if (mine) {
                    combine(mine->mask, piece.cover, size, How::Add);
                    // ...and the materials above it make room
                    for (size_t i = size_t(mine->indexInParent()) + 1; i < mine->parent->children.size(); ++i)
                        if (Layer& above = *mine->parent->children[i]; is(&above))
                            combine(above.mask, piece.cover, size, How::Remove);
                }
            } else {
                const int index = int(piece.sizes.indexOf(size));
                const LayerPtr made1 = maps.contains(at.map) && index >= 0 && index < piece.results.size() ? build(piece.results[index], w.material, at.map, size, recipe) : nullptr;
                if (w.what == Work::Put) {
                    if (!made1)
                        continue;
                    LayerMask& m = made[{size.width(), size.height()}];
                    if (m.isNull() && !piece.cover.isNull()) {
                        if (w.forPainting)
                            m.defaultColor = 0;
                        else
                            m.image = scaled(piece.cover, size);
                    }
                    made1->mask = m;
                    tree->addChild(made1);
                    mine = made1.get();
                } else {
                    // The new layers take the place of the old ones and keep what was set by hand.
                    const LayerPtr old = mine ? mine->shallowClone() : nullptr;
                    const Layer& like = old ? *old : *sample;
                    Layer* parent = mine ? mine->parent : tree.get();
                    int place = mine ? mine->indexInParent() : -1;
                    if (mine)
                        parent->takeChild(mine);
                    mine = nullptr;
                    if (!made1)
                        continue;
                    if (like.name != w.before.value("name").toString())
                        made1->name = like.name;
                    made1->visible = like.visible;
                    made1->opacity = like.opacity;
                    made1->blend = like.isGroup == made1->isGroup ? like.blend : BlendMode::Normal;
                    made1->locks = like.locks;
                    made1->colorLabel = like.colorLabel;
                    made1->expanded = like.expanded;
                    made1->mask = like.mask;
                    if (!old && whole(like.mask, size).size() != size && !like.mask.image.isNull())
                        made1->mask.image = scaled(like.mask.image, size);
                    if (index < piece.oldMasks.size())
                        for (const LayerPtr& c : made1->children)
                            for (const LayerPtr& o : like.children)
                                if (const int n = coatOf(c.get()); n >= 0 && n == coatOf(o.get())) {
                                    c->visible = o->visible;
                                    c->opacity = o->opacity;
                                    c->mask.image = keepStrokes(c->mask.image, piece.oldMasks[index].value(n), o->mask, size);
                                }
                    parent->addChild(made1, place);
                    mine = made1.get();
                }
            }
            if (mine)
                page->activePath = Pages::layerPath(mine);
        }
        any = true;
        // Another material of the model was clicked: its color comes into view.
        if (w.pieces.size() == 1 && here.material != piece.material)
            for (const DocPagePtr& p : set->pages)
                if (const ModelDoc::Place at = ModelDoc::placeOf(d, *p); at.material == piece.material && at.map == (here.valid() && maps.contains(here.map) ? here.map : int(Model3d::Color)))
                    show = p->id;
    }
    if (!any)
        return false;
    d->setPages(set, show, w.step);
    return true;
}

bool put(Document* d, const QJsonObject& material, const QVector<Area>& areas, const QString& step)
{
    const WorkPtr w = planPut(d, material, areas, step);
    return run(*w) && finish(d, *w);
}

// ------------------------------------------------------------------ the other pages follow

namespace {

bool sameMask(const LayerMask& a, const LayerMask& b)
{
    return a.image.cacheKey() == b.image.cacheKey() && a.offset == b.offset && a.defaultColor == b.defaultColor && a.enabled == b.enabled && a.density == b.density && a.feather == b.feather;
}

void roots(Layer* tree, QVector<Layer*>* out)
{
    for (const LayerPtr& c : tree->children) {
        if (is(c.get()))
            *out << c.get();
        else if (c->isGroup)
            roots(c.get(), out);
    }
}

bool alike(const Layer& a, const Layer& b)
{
    return a.visible == b.visible && a.opacity == b.opacity && a.locks == b.locks && a.name == b.name && a.colorLabel == b.colorLabel && sameMask(a.mask, b.mask);
}

} // namespace

QVector<int> where(const Document* d, const QJsonObject& wanted)
{
    QVector<int> out;
    for (int m = 0; d->model() && m < d->model()->materials.size(); ++m)
        for (int map = 0; map < Model3d::Normal && !out.contains(m); ++map) {
            LayerPtr keep;
            QVector<Layer*> all;
            if (const Layer* tree = treeOf(d, m, map, &keep))
                roots(const_cast<Layer*>(tree), &all);
            for (const Layer* l : std::as_const(all))
                if (material(l) == wanted) {
                    out << m;
                    break;
                }
        }
    return out;
}

bool removeAll(Document* d, const QJsonObject& wanted, const QString& step)
{
    const std::shared_ptr<PageSet> set = ModelDoc::editable(d);
    bool any = false;
    for (DocPagePtr& p : set->pages) {
        LayerPtr tree = p->tree();
        QVector<Layer*> all;
        if (tree)
            roots(tree.get(), &all);
        if (std::none_of(all.begin(), all.end(), [&](const Layer* l) { return material(l) == wanted; }))
            continue;
        tree = tree->shallowClone();
        all.clear();
        roots(tree.get(), &all);
        for (Layer* l : std::as_const(all))
            if (material(l) == wanted)
                l->parent->takeChild(l);
        auto now = std::make_shared<DocPage>(*p);
        now->setTree(tree);
        now->activePath = {std::max(0, int(tree->children.size()) - 1)};
        p = now;
        any = true;
    }
    if (any)
        d->setPages(set, d->livePage(), step);
    return any;
}

std::shared_ptr<const PageSet> follow(const Document* d, const Layer* before, const QString& step)
{
    const PageSetPtr set = d->pageList();
    if (!d->model() || !set)
        return nullptr;
    QVector<Layer*> live, gone;
    roots(d->root(), &live);
    if (before && step.startsWith("Delete")) {
        QVector<Layer*> had;
        roots(const_cast<Layer*>(before), &had);
        for (Layer* l : had)
            if (!find(d->root(), uid(l)))
                gone << l;
    }
    if (live.isEmpty() && gone.isEmpty())
        return nullptr;
    // A copied material goes its own way.
    QSet<QString> seen;
    QVector<QPair<QString, QString>> copies;
    for (Layer* l : live) {
        const QString id = uid(l);
        if (seen.contains(id)) {
            const QString fresh = freshUid();
            QJsonObject o = *l->recipe;
            o["uid"] = fresh;
            l->recipe = std::make_shared<const QJsonObject>(o);
            copies << qMakePair(id, fresh);
            seen << fresh;
        } else {
            seen << id;
        }
    }
    const ModelDoc::Place here = ModelDoc::current(d);
    std::shared_ptr<PageSet> out;
    for (size_t i = 0; i < set->pages.size(); ++i) {
        const DocPagePtr& page = set->pages[i];
        if (page->id == d->livePage() || ModelDoc::placeOf(d, *page).material != here.material)
            continue;
        LayerPtr tree = page->tree();
        if (!tree)
            continue;
        bool changed = false;
        auto edit = [&] {
            if (!changed)
                tree = tree->shallowClone();
            changed = true;
        };
        for (const auto& [from, to] : copies)
            if (find(tree.get(), from)) {
                edit();
                Layer* l = find(tree.get(), from);
                const LayerPtr twin = l->clone();
                QJsonObject o = *l->recipe;
                o["uid"] = to;
                twin->recipe = std::make_shared<const QJsonObject>(o);
                l->parent->addChild(twin, l->indexInParent() + 1);
            }
        for (Layer* g : gone)
            if (find(tree.get(), uid(g))) {
                edit();
                Layer* l = find(tree.get(), uid(g));
                l->parent->takeChild(l);
            }
        const bool fits = page->size == d->size();
        for (const Layer* l : live) {
            Layer* mine = find(tree.get(), uid(l));
            if (!mine)
                continue;
            LayerMask mask = l->mask;
            if (!fits) { // (its own size; only a different mask is worth working out again)
                const Layer* was = before ? find(const_cast<Layer*>(before), uid(l)) : nullptr;
                if (was && sameMask(was->mask, l->mask)) {
                    mask = mine->mask;
                } else if (!mask.image.isNull()) {
                    mask.image = scaled(whole(l->mask, d->size()), page->size);
                    mask.offset = QPoint();
                }
            }
            Layer want = *l;
            want.mask = mask;
            if (!alike(*mine, want)) {
                edit();
                mine = find(tree.get(), uid(l));
                copyTo(*mine, want);
            }
            if (!fits || !l->isGroup || !mine->isGroup)
                continue;
            for (const LayerPtr& c : l->children)
                for (size_t k = 0; k < mine->children.size(); ++k)
                    if (coatOf(c.get()) >= 0 && coatOf(c.get()) == coatOf(mine->children[k].get()) && !alike(*mine->children[k], *c)) {
                        edit();
                        mine = find(tree.get(), uid(l));
                        copyTo(*mine->children[k], *c);
                    }
        }
        // The same order
        QStringList order, now;
        for (const LayerPtr& c : d->root()->children)
            if (is(c.get()) && find(tree.get(), uid(c.get())))
                order << uid(c.get());
        for (const LayerPtr& c : tree->children)
            if (order.contains(uid(c.get())))
                now << uid(c.get());
        if (now.size() == order.size() && now != order) {
            edit();
            std::vector<LayerPtr> sorted;
            for (const QString& id : std::as_const(order))
                for (const LayerPtr& c : tree->children)
                    if (uid(c.get()) == id)
                        sorted.push_back(c);
            size_t next = 0;
            for (LayerPtr& c : tree->children)
                if (order.contains(uid(c.get())))
                    c = sorted[next++];
        }
        if (!changed)
            continue;
        if (!out)
            out = std::make_shared<PageSet>(*set);
        auto fresh = std::make_shared<DocPage>(*page);
        fresh->setTree(tree);
        fresh->activePath = {std::max(0, int(tree->children.size()) - 1)};
        out->pages[i] = fresh;
    }
    return out;
}

void spread(PageSet& set, const Document* d, int modelMaterial, const QString& id, const LayerMask& mask, const QSize& size)
{
    for (DocPagePtr& p : set.pages) {
        if (ModelDoc::placeOf(d, *p).material != modelMaterial)
            continue;
        const LayerPtr tree = p->tree();
        if (!tree || !find(tree.get(), id))
            continue;
        auto now = std::make_shared<DocPage>(*p);
        const LayerPtr copy = tree->shallowClone();
        Layer* l = find(copy.get(), id);
        l->mask = mask;
        if (p->size != size) {
            l->mask.image = scaled(whole(mask, size), p->size);
            l->mask.offset = QPoint();
        }
        now->setTree(copy);
        p = now;
    }
}

Layer* paintLayer(Document* d)
{
    Layer* root = active(d);
    if (!root || !root->parent)
        return nullptr;
    const size_t next = size_t(root->indexInParent()) + 1;
    if (next < root->parent->children.size()) {
        Layer* l = root->parent->children[next].get();
        if (!l->isGroup && !l->isSpecial() && !l->recipe && !l->text && !l->shape && !l->smart && !l->cloneOf && l->visible && !l->isLocked(Layer::LockPixels) && !l->isLocked(Layer::LockAll)) {
            d->setActiveLayer(l);
            return l;
        }
    }
    QImage img(d->size(), QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    const LayerPtr made = Layer::createPixelLayer("Paint", img);
    root->parent->addChild(made, int(next));
    d->setActiveLayer(made.get());
    d->commit("New Layer");
    return d->activeLayer();
}

} // namespace MaterialLayers
