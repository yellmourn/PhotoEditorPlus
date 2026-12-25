#include "Pages.h"

#include "Channels.h"
#include "model/ModelDoc.h"
#include "Document.h"
#include "LayerTransform.h"
#include "PsdFormat.h"
#include "TextEngine.h"
#include "tools/TextTool.h"
#include "SafeFile.h"

#include <QFile>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <set>

// ------------------------------------------------------------------ one page

DocPage::DocPage(const DocPage& o)
    : id(o.id), master(o.master), name(o.name), usesMaster(o.usesMaster), rev(o.rev), size(o.size), dpi(o.dpi), activePath(o.activePath),
      selection(o.selection), codes(o.codes), numbersDone(o.numbersDone), masterDone(o.masterDone)
{
    const std::lock_guard<std::mutex> hold(o.m_lock);
    m_root = o.m_root;
    m_extras = o.m_extras;
    m_file = o.m_file;
    m_thumb = o.m_thumb;
}

void DocPage::setTree(const LayerPtr& root)
{
    const std::lock_guard<std::mutex> hold(m_lock);
    if (!m_extras && !m_file.isEmpty())
        load(); // (the guides and notes that came with the file stay)
    m_root = root;
    m_file.clear();
    m_thumb = QImage();
}

// (m_lock is held.)
void DocPage::load() const
{
    if (m_file.isEmpty() || (m_root && m_extras))
        return;
    QString why;
    const std::unique_ptr<Document> d(Psd::fromBytes(m_file, &why));
    if (!d)
        return;
    if (!m_root)
        m_root = d->root()->shallowClone();
    if (!m_extras)
        m_extras = std::make_shared<const Extras>(Extras{d->meta(), d->guides()});
}

LayerPtr DocPage::tree() const
{
    const std::lock_guard<std::mutex> hold(m_lock);
    load();
    return m_root;
}

bool DocPage::loaded() const
{
    const std::lock_guard<std::mutex> hold(m_lock);
    return bool(m_root);
}

DocPage::Extras DocPage::extras() const
{
    const std::lock_guard<std::mutex> hold(m_lock);
    if (!m_extras)
        load();
    return m_extras ? *m_extras : Extras();
}

void DocPage::setExtras(const Extras& e)
{
    const std::lock_guard<std::mutex> hold(m_lock);
    m_extras = std::make_shared<const Extras>(e);
}

QByteArray DocPage::file() const
{
    const std::lock_guard<std::mutex> hold(m_lock);
    return m_file;
}

void DocPage::setFile(const QByteArray& psd) const
{
    const std::lock_guard<std::mutex> hold(m_lock);
    m_file = psd;
}

QImage DocPage::thumb() const
{
    const std::lock_guard<std::mutex> hold(m_lock);
    return m_thumb;
}

void DocPage::setThumb(const QImage& img) const
{
    const std::lock_guard<std::mutex> hold(m_lock);
    m_thumb = img;
}

void DocPage::letGo() const
{
    const std::lock_guard<std::mutex> hold(m_lock);
    if (m_file.isEmpty())
        return;
    m_root.reset();
    m_extras.reset(); // (they name layers by the numbers those layers had)
}

// ------------------------------------------------------------------ all of them

DocPagePtr PageSet::find(quint64 id) const
{
    for (const auto* list : {&pages, &masters})
        for (const DocPagePtr& p : *list)
            if (p->id == id)
                return p;
    return nullptr;
}

int PageSet::indexOf(quint64 id) const
{
    for (size_t i = 0; i < pages.size(); ++i)
        if (pages[i]->id == id)
            return int(i);
    return -1;
}

quint64 PageSet::newId() const
{
    quint64 n = 1;
    for (const auto* list : {&pages, &masters})
        for (const DocPagePtr& p : *list)
            n = std::max(n, p->id);
    return n + 1;
}

std::vector<std::vector<int>> PageSet::spreads() const
{
    std::vector<std::vector<int>> out;
    const int n = int(pages.size());
    int i = 0;
    if (cover && n > 0) {
        out.push_back({-1, 0});
        i = 1;
    }
    for (; i < n; i += 2)
        out.push_back({i, i + 1 < n ? i + 1 : -1});
    return out;
}

int PageSet::partner(int index, bool* left) const
{
    if (!facing || index < 0 || index >= int(pages.size()))
        return -1;
    const bool onLeft = cover ? index % 2 == 1 : index % 2 == 0;
    if (left)
        *left = !onLeft;
    const int other = onLeft ? index + 1 : index - 1;
    return other >= 0 && other < int(pages.size()) && !(cover && index == 0) ? other : -1;
}

namespace Pages {

// ------------------------------------------------------------------ small helpers

std::vector<int> layerPath(const Layer* layer)
{
    std::vector<int> path;
    for (const Layer* l = layer; l && l->parent; l = l->parent)
        path.insert(path.begin(), l->indexInParent());
    return path;
}

Layer* layerAt(Layer* root, const std::vector<int>& path)
{
    if (path.empty())
        return nullptr;
    Layer* l = root;
    for (int i : path) {
        if (!l || i < 0 || i >= int(l->children.size()))
            return nullptr;
        l = l->children[size_t(i)].get();
    }
    return l;
}

namespace {

bool pageCode(const TextData& t) { return t.text.contains("{page}") || t.text.contains("{pages}"); }

template <typename F> void walk(Layer* g, const F& f)
{
    for (const auto& c : g->children) {
        f(c.get());
        walk(c.get(), f);
    }
}

LayerPtr masterGroup(Layer* g)
{
    for (const auto& c : g->children) {
        if (c->masterOf)
            return c;
        if (LayerPtr in = masterGroup(c.get()))
            return in;
    }
    return nullptr;
}

// The pages as a set that may be changed; an ordinary document is its own first page.
std::shared_ptr<PageSet> editable(const Document* d)
{
    if (const PageSetPtr now = d->pages())
        return std::make_shared<PageSet>(*now);
    auto set = std::make_shared<PageSet>();
    auto p = std::make_shared<DocPage>();
    const Document::HistoryEntry e = d->currentState();
    p->id = d->livePage();
    p->setTree(e.root);
    p->size = e.size;
    p->dpi = e.dpi;
    p->activePath = e.activePath;
    p->selection = e.selection;
    p->codes = hasPageCodes(*e.root);
    p->setExtras({d->meta(), d->guides()});
    set->pages.push_back(p);
    return set;
}

std::shared_ptr<DocPage> emptyLike(const Document* d, bool transparent)
{
    auto p = std::make_shared<DocPage>();
    p->size = d->size();
    p->dpi = d->dpi();
    auto root = Layer::createGroup("root");
    root->blend = BlendMode::Normal;
    root->colorSetup = d->root()->colorSetup;
    const bool paper = !transparent && !d->root()->children.empty() && d->root()->children.front()->isBackground;
    QImage img(p->size, QImage::Format_ARGB32_Premultiplied);
    img.fill(paper ? Qt::white : Qt::transparent);
    auto layer = Layer::createPixelLayer(paper ? "Background" : "Layer 1", img);
    layer->isBackground = paper;
    root->addChild(layer);
    p->activePath = {0};
    p->setTree(root);
    // Margins and folds are the same on every page.
    DocPage::Extras extras;
    extras.guides = d->guides();
    p->setExtras(extras);
    return p;
}

} // namespace

bool hasPageCodes(const Layer& root)
{
    for (const auto& c : root.children)
        if ((c->text && pageCode(*c->text)) || hasPageCodes(*c))
            return true;
    return false;
}

DocPagePtr prepared(const Document& d, const PageSet& set, const DocPagePtr& page)
{
    const int index = page ? set.indexOf(page->id) : -1;
    if (index < 0)
        return page;
    const QString number = QString("%1/%2").arg(index + 1).arg(set.pages.size());
    DocPagePtr master = page->usesMaster ? set.find(page->usesMaster) : nullptr;
    if (master && !master->master)
        master = nullptr;
    const QString wantMaster = master ? QString::number(master->id) + ":" + master->rev + (master->codes ? "|" + number : QString()) : QString();
    const bool drawNumbers = page->codes && page->numbersDone != number;
    if (page->masterDone == wantMaster && !drawNumbers)
        return page;
    const LayerPtr had = page->tree();
    const LayerPtr from = master ? master->tree() : nullptr;
    if (!had || (master && !from))
        return page;
    const LayerPtr root = had->shallowClone();
    Layer* active = layerAt(root.get(), page->activePath);
    std::set<Layer*> ours; // layers that belong to the master: always drawn anew
    if (page->masterDone != wantMaster) {
        LayerPtr group = masterGroup(root.get());
        if (!master) {
            if (group) {
                if (active == group.get() || (active && group->isAncestorOf(active)))
                    active = nullptr;
                group->parent->takeChild(group.get());
            }
        } else {
            if (!group) {
                group = Layer::createGroup(master->name);
                const bool paper = !root->children.empty() && root->children.front()->isBackground;
                root->addChild(group, paper ? 1 : 0);
                group->expanded = false;
            }
            if (active && group->isAncestorOf(active))
                active = group.get();
            group->masterOf = master->id;
            group->name = master->name;
            group->locks |= Layer::LockAll;
            group->children.clear();
            for (const auto& c : from->children) {
                const LayerPtr copy = c->clone();
                copy->isBackground = false;
                group->addChild(copy);
            }
            walk(group.get(), [&](Layer* l) { ours.insert(l); });
        }
    }
    // Type with a page number in it.
    Document scratch(page->size);
    scratch.setDpi(page->dpi);
    scratch.setFilePath(d.filePath());
    scratch.setUntitledName(d.displayName());
    scratch.setPageNumbers(index + 1, int(set.pages.size()));
    walk(root.get(), [&](Layer* l) {
        if (!l->text || !pageCode(*l->text) || !(drawNumbers || ours.count(l)))
            return;
        TextData t = TextTool::currentData(l);
        TextTool::renderInto(&scratch, l, t);
        l->text = std::make_shared<TextData>(t);
    });
    auto out = std::make_shared<DocPage>(*page);
    out->setTree(root);
    out->activePath = active ? layerPath(active) : std::vector<int>();
    out->masterDone = wantMaster;
    out->numbersDone = page->codes ? number : QString();
    return out;
}

// ------------------------------------------------------------------ asking

int count(const Document* d) { return d && d->hasPages() ? d->pageTotal() : 1; }

int current(const Document* d)
{
    if (!d || !d->hasPages())
        return 0;
    return d->pageList()->indexOf(d->livePage());
}

quint64 idAt(const Document* d, int index)
{
    if (!d->hasPages())
        return index == 0 ? d->livePage() : 0;
    const PageSetPtr set = d->pageList();
    return index >= 0 && index < int(set->pages.size()) ? set->pages[size_t(index)]->id : 0;
}

QString label(const Document* d, quint64 id)
{
    if (!d || !d->hasPages())
        return "Page 1";
    const PageSetPtr set = d->pageList();
    const int at = set->indexOf(id);
    if (d->model()) // the textures of a 3D model go by what they are for
        if (const QString name = ModelDoc::label(d, id); !name.isEmpty())
            return name;
    if (at >= 0)
        return QString("Page %1").arg(at + 1);
    const DocPagePtr p = set->find(id);
    return p ? p->name : QString();
}

// ------------------------------------------------------------------ changing

void add(Document* d, int at, int howMany, quint64 master)
{
    if (!d || howMany < 1)
        return;
    const auto set = editable(d);
    at = std::clamp(at, 0, int(set->pages.size()));
    const auto blank = emptyLike(d, false);
    quint64 id = set->newId();
    const quint64 first = id;
    for (int i = 0; i < howMany; ++i) {
        auto p = std::make_shared<DocPage>(*blank); // (they share the white paper until something is drawn on it)
        p->id = id++;
        p->usesMaster = master;
        set->pages.insert(set->pages.begin() + at + i, p);
    }
    d->setPages(set, first, howMany == 1 ? QString("Add Page") : QString("Add %1 Pages").arg(howMany));
}

void insert(Document* d, int at, const std::vector<Document*>& from, const QString& historyName)
{
    if (!d || from.empty())
        return;
    const auto set = editable(d);
    at = std::clamp(at, 0, int(set->pages.size()));
    quint64 id = set->newId();
    const quint64 first = id;
    for (Document* f : from) {
        const auto theirs = editable(f);
        for (const DocPagePtr& page : theirs->pages) {
            const DocPagePtr ready = prepared(*f, *theirs, page);
            const LayerPtr tree = ready->tree();
            if (!tree)
                continue;
            auto p = std::make_shared<DocPage>(*ready);
            const LayerPtr root = tree->shallowClone();
            walk(root.get(), [](Layer* l) {
                if (l->masterOf) { // that document's master page doesn't come along: what it showed does
                    l->masterOf = 0;
                    l->locks &= ~Layer::LockAll;
                }
            });
            p->setTree(root);
            p->setExtras(f->extrasOf(page->id));
            p->id = id++;
            p->usesMaster = 0;
            p->masterDone.clear();
            p->numbersDone.clear();
            set->pages.insert(set->pages.begin() + at++, p);
        }
    }
    if (id != first)
        d->setPages(set, first, historyName);
}

void duplicate(Document* d, const std::vector<quint64>& ids)
{
    if (!d)
        return;
    const auto set = editable(d);
    std::vector<DocPagePtr> copies;
    size_t at = 0;
    quint64 id = set->newId();
    for (size_t i = 0; i < set->pages.size(); ++i)
        if (std::find(ids.begin(), ids.end(), set->pages[i]->id) != ids.end()) {
            auto p = std::make_shared<DocPage>(*set->pages[i]);
            p->setExtras(d->extrasOf(p->id));
            p->id = id++;
            copies.push_back(p);
            at = i + 1;
        }
    if (copies.empty())
        return;
    set->pages.insert(set->pages.begin() + qsizetype(at), copies.begin(), copies.end());
    d->setPages(set, copies.front()->id, copies.size() == 1 ? QString("Duplicate Page") : QString("Duplicate Pages"));
}

void remove(Document* d, const std::vector<quint64>& ids)
{
    if (!d || !d->hasPages())
        return;
    const auto set = editable(d);
    auto gone = [&](const DocPagePtr& p) { return std::find(ids.begin(), ids.end(), p->id) != ids.end(); };
    const size_t nPages = size_t(std::count_if(set->pages.begin(), set->pages.end(), gone));
    const size_t nMasters = size_t(std::count_if(set->masters.begin(), set->masters.end(), gone));
    if (nPages == set->pages.size() || nPages + nMasters == 0)
        return; // a document keeps at least one page
    quint64 show = d->livePage();
    if (const DocPagePtr live = set->find(show); live && gone(live)) {
        // The page after it, else the one before.
        const int at = std::max(0, set->indexOf(show));
        show = 0;
        for (int i = at; i < int(set->pages.size()) && !show; ++i)
            show = gone(set->pages[size_t(i)]) ? 0 : set->pages[size_t(i)]->id;
        for (int i = at; i >= 0 && !show; --i)
            show = gone(set->pages[size_t(i)]) ? 0 : set->pages[size_t(i)]->id;
    }
    set->pages.erase(std::remove_if(set->pages.begin(), set->pages.end(), gone), set->pages.end());
    set->masters.erase(std::remove_if(set->masters.begin(), set->masters.end(), gone), set->masters.end());
    d->setPages(set, show, nPages == 0 ? "Delete Master Page" : nPages == 1 ? "Delete Page" : QString("Delete %1 Pages").arg(nPages));
}

void move(Document* d, const std::vector<quint64>& ids, int before)
{
    if (!d || !d->hasPages())
        return;
    const auto set = editable(d);
    std::vector<DocPagePtr> moved, rest;
    size_t at = 0;
    for (size_t i = 0; i < set->pages.size(); ++i) {
        const DocPagePtr& p = set->pages[i];
        if (std::find(ids.begin(), ids.end(), p->id) != ids.end()) {
            moved.push_back(p);
        } else {
            if (int(i) < before)
                ++at;
            rest.push_back(p);
        }
    }
    rest.insert(rest.begin() + qsizetype(at), moved.begin(), moved.end());
    if (moved.empty() || rest == set->pages)
        return;
    set->pages = rest;
    d->setPages(set, d->livePage(), moved.size() == 1 ? "Move Page" : "Move Pages");
}

void setFacing(Document* d, bool facing, bool cover)
{
    if (!d)
        return;
    const auto set = editable(d);
    if (set->facing == facing && set->cover == cover)
        return;
    set->facing = facing;
    set->cover = cover;
    d->setPages(set, d->livePage(), facing ? "Facing Pages" : "Single Pages");
}

quint64 newMaster(Document* d, bool fromCurrent)
{
    if (!d)
        return 0;
    const auto set = editable(d);
    auto p = emptyLike(d, true);
    if (fromCurrent) {
        const LayerPtr root = d->root()->shallowClone();
        // The paper stays behind, and so does another master's group.
        for (size_t i = root->children.size(); i-- > 0;)
            if (root->children[i]->isBackground || root->children[i]->masterOf)
                root->children.erase(root->children.begin() + qsizetype(i));
        if (root->children.empty())
            root->addChild(p->tree()->children.front()->shallowClone());
        p->setTree(root);
        p->activePath = {int(root->children.size()) - 1};
        p->codes = hasPageCodes(*root);
    }
    QStringList names;
    for (const DocPagePtr& m : set->masters)
        names << m->name;
    for (char c = 'A'; c <= 'Z'; ++c)
        if (p->name.isEmpty() && !names.contains(QString("Master ") + c))
            p->name = QString("Master ") + c;
    if (p->name.isEmpty())
        p->name = QString("Master %1").arg(names.size() + 1);
    p->master = true;
    p->rev = "0";
    p->id = set->newId();
    set->masters.push_back(p);
    d->setPages(set, p->id, "New Master Page");
    return p->id;
}

void renameMaster(Document* d, quint64 id, const QString& name)
{
    if (!d || !d->hasPages() || name.trimmed().isEmpty())
        return;
    const auto set = editable(d);
    for (DocPagePtr& m : set->masters)
        if (m->id == id && m->name != name.trimmed()) {
            auto p = std::make_shared<DocPage>(*m);
            p->name = name.trimmed();
            p->rev += "n"; // (the groups on the pages are named after it)
            m = p;
            d->setPages(set, d->livePage(), "Rename Master Page");
            return;
        }
}

void applyMaster(Document* d, const std::vector<quint64>& pages, quint64 master)
{
    if (!d || !d->hasPages())
        return;
    const auto set = editable(d);
    bool any = false;
    for (DocPagePtr& page : set->pages)
        if (page->usesMaster != master && std::find(pages.begin(), pages.end(), page->id) != pages.end()) {
            auto p = std::make_shared<DocPage>(*page);
            p->usesMaster = master;
            page = p;
            any = true;
        }
    if (any)
        d->setPages(set, d->livePage(), master ? "Use Master Page" : "Remove Master Page");
}

void detachMaster(Document* d)
{
    if (!d || !d->hasPages())
        return;
    const auto set = editable(d);
    for (DocPagePtr& page : set->pages) {
        if (page->id != d->livePage() || !page->usesMaster)
            continue;
        const LayerPtr root = page->tree()->shallowClone();
        if (const LayerPtr g = masterGroup(root.get())) {
            g->masterOf = 0;
            g->locks &= ~Layer::LockAll;
            g->expanded = true;
        }
        auto p = std::make_shared<DocPage>(*page);
        p->setTree(root);
        p->codes = hasPageCodes(*root);
        p->usesMaster = 0;
        p->masterDone.clear();
        page = p;
        d->setPages(set, d->livePage(), "Unlink from Master Page");
        return;
    }
}

bool continueOnFacing(Document* d, Layer* layer, QString* why)
{
    quint64 other = 0;
    const QRectF next = facingRect(d, &other);
    if (next.isEmpty()) {
        *why = "This page has no page beside it. Turn on Facing Pages in the Pages panel first.";
        return false;
    }
    if (!layer || layer == d->root() || layer->isBackground || layer->masterOf) {
        *why = "Select an ordinary layer first.";
        return false;
    }
    const auto set = editable(d);
    for (DocPagePtr& page : set->pages) {
        if (page->id != other)
            continue;
        const DocPagePtr ready = prepared(*d, *set, page);
        const LayerPtr tree = ready->tree();
        if (!tree)
            return false;
        const LayerPtr root = tree->shallowClone();
        const LayerPtr copy = layer->clone();
        copy->locks = 0;
        root->addChild(copy);
        Document scratch(ready->size);
        scratch.setDpi(ready->dpi);
        LayerTransform::applyAll(&scratch, LayerTransform::collect({copy.get()}), QTransform::fromTranslate(-next.left(), -next.top()), false);
        auto p = std::make_shared<DocPage>(*ready);
        p->setTree(root);
        p->codes = hasPageCodes(*root);
        p->activePath = layerPath(copy.get());
        page = p;
        d->setPages(set, d->livePage(), "Continue on Facing Page");
        return true;
    }
    return false;
}

// ------------------------------------------------------------------ pictures

namespace {

constexpr int kFacing = 2000;

struct Picture {
    std::weak_ptr<const DocPage> page;
    QImage image;
};
std::vector<Picture>& pictures()
{
    static std::vector<Picture> list;
    return list;
}

} // namespace

QRectF facingRect(const Document* d, quint64* id)
{
    if (!d || !d->hasPages())
        return {};
    const PageSetPtr set = d->pageList();
    bool left = false;
    const int other = set->partner(set->indexOf(d->livePage()), &left);
    if (other < 0)
        return {};
    const DocPagePtr p = set->pages[size_t(other)];
    if (id)
        *id = p->id;
    // Pages of another resolution are shown at the size they print.
    const double k = p->dpi > 0 && d->dpi() > 0 ? d->dpi() / p->dpi : 1;
    const QSizeF s = QSizeF(p->size) * k;
    return QRectF(QPointF(left ? -s.width() : d->width(), 0), s);
}

void rememberPicture(const DocPagePtr& page, const QImage& composite)
{
    if (!page || composite.isNull())
        return;
    QImage img = composite;
    if (std::max(img.width(), img.height()) > kFacing)
        img = img.scaled(kFacing, kFacing, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    auto& list = pictures();
    list.erase(std::remove_if(list.begin(), list.end(), [&](const Picture& p) { return p.page.expired() || p.page.lock() == page; }), list.end());
    list.push_back({page, img});
    if (list.size() > 4)
        list.erase(list.begin());
}

QImage facingPicture(const Document* d)
{
    quint64 id = 0;
    if (facingRect(d, &id).isEmpty())
        return {};
    const DocPagePtr page = d->preparedPage(id);
    for (const Picture& p : pictures())
        if (page && p.page.lock() == page)
            return p.image;
    const auto one = d->pageDocument(*d->pages(), page);
    if (!one)
        return {};
    one->refresh();
    rememberPicture(page, one->image());
    return pictures().back().image;
}

QImage render(const Document* d, int index)
{
    if (!d->hasPages() || index == current(d))
        return d->composite8();
    const auto one = d->pageDocument(*d->pages(), d->preparedPage(idAt(d, index)));
    if (!one)
        return {};
    one->refresh();
    return one->composite8();
}

bool hasThumbnail(const Document* d, quint64 id)
{
    if (!d || !d->hasPages() || id == d->livePage())
        return true;
    const DocPagePtr p = d->preparedPage(id);
    return !p || !p->thumb().isNull();
}

QImage thumbnail(const Document* d, quint64 id)
{
    if (!d)
        return {};
    const auto small = [](const QImage& img) {
        return img.isNull() ? img : img.scaled(kThumb, kThumb, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    };
    if (!d->hasPages() || id == d->livePage()) {
        const QImage& img = d->image();
        const QSize s = QSizeF(img.size()).scaled(kThumb, kThumb, Qt::KeepAspectRatio).toSize().expandedTo(QSize(1, 1));
        const bool big = img.width() > s.width() * 8;
        return (big ? img.scaled(s * 4, Qt::IgnoreAspectRatio, Qt::FastTransformation) : img).scaled(s, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    const DocPagePtr p = d->preparedPage(id);
    if (!p)
        return {};
    if (const QImage t = p->thumb(); !t.isNull())
        return t;
    const bool kept = p->loaded();
    const auto one = d->pageDocument(*d->pages(), p);
    if (!one)
        return {};
    one->refresh();
    p->setThumb(small(one->image()));
    if (!kept)
        p->letGo(); // (only looked at)
    return p->thumb();
}

// ------------------------------------------------------------------ paper

std::vector<int> parseRange(const QString& text, int count)
{
    std::vector<int> out;
    for (const QString& part : text.split(QRegularExpression("[,;]"), Qt::SkipEmptyParts)) {
        static const QRegularExpression one("^\\s*(\\d+)\\s*$"), range("^\\s*(\\d*)\\s*[-\u2013]\\s*(\\d*)\\s*$");
        int a, b;
        if (const auto m = one.match(part); m.hasMatch()) {
            a = b = m.captured(1).toInt();
        } else if (const auto r = range.match(part); r.hasMatch() && (!r.captured(1).isEmpty() || !r.captured(2).isEmpty())) {
            a = r.captured(1).isEmpty() ? 1 : r.captured(1).toInt();
            b = r.captured(2).isEmpty() ? count : r.captured(2).toInt();
        } else {
            return {};
        }
        if (a < 1 || b < 1 || a > count || b > count)
            return {};
        for (int i = a; a <= b ? i <= b : i >= b; i += a <= b ? 1 : -1)
            out.push_back(i - 1);
    }
    return out;
}

std::vector<SheetSide> bookletSides(int pages)
{
    std::vector<SheetSide> out;
    const int all = (pages + 3) / 4 * 4;
    auto real = [pages](int i) { return i < pages ? i : -1; };
    for (int lo = 0, hi = all - 1; lo < hi; lo += 2, hi -= 2) {
        out.push_back({real(hi), real(lo)});         // front: last page on the left, first on the right
        out.push_back({real(lo + 1), real(hi - 1)}); // back
    }
    return out;
}

std::vector<Sheet> sheets(const Document* d, const std::vector<int>& chosen, Layout layout)
{
    auto inches = [d](int page) {
        const DocPagePtr p = d->hasPages() ? d->pageList()->pages[size_t(page)] : nullptr;
        const bool live = !p || p->id == d->livePage();
        const QSizeF px = live ? d->size() : p->size;
        const double dpi = live ? d->dpi() : p->dpi;
        return px / (dpi > 0 ? dpi : 72);
    };
    std::vector<Sheet> out;
    auto put = [&](const std::vector<int>& pages) {
        Sheet s;
        s.pages = pages;
        QSizeF one;
        for (int p : pages)
            if (p >= 0)
                one = one.expandedTo(inches(p));
        double w = 0;
        for (int p : pages)
            w += p >= 0 ? inches(p).width() : one.width();
        s.inches = QSizeF(w, one.height());
        out.push_back(s);
    };
    if (layout == Layout::Booklet) {
        for (const SheetSide& s : bookletSides(int(chosen.size())))
            put({s.left < 0 ? -1 : chosen[size_t(s.left)], s.right < 0 ? -1 : chosen[size_t(s.right)]});
    } else if (layout == Layout::Spreads && d->hasPages()) {
        for (std::vector<int> s : d->pageList()->spreads()) {
            std::vector<int> have;
            for (int p : s)
                if (p >= 0 && std::find(chosen.begin(), chosen.end(), p) != chosen.end())
                    have.push_back(p);
            if (!have.empty())
                put(have);
        }
    } else {
        for (int p : chosen)
            put({p});
    }
    return out;
}

void paint(const Document* d, const Sheet& s, QPainter& p, const QRectF& target)
{
    p.save();
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const double k = target.width() / std::max(0.01, s.inches.width());
    double x = target.left();
    // A blank half is as wide as the page beside it.
    double blank = s.inches.width() / std::max<size_t>(1, s.pages.size());
    for (int page : s.pages) {
        if (page < 0) {
            x += blank * k;
            continue;
        }
        const DocPagePtr info = d->hasPages() ? d->pageList()->pages[size_t(page)] : nullptr;
        const double dpi = info && info->id != d->livePage() ? info->dpi : d->dpi();
        const QImage img = render(d, page);
        const QSizeF in = QSizeF(img.size()) / (dpi > 0 ? dpi : 72);
        p.drawImage(QRectF(QPointF(x, target.top()), in * k), img);
        x += in.width() * k;
    }
    p.restore();
}

static bool pdfInto(const Document* d, const QString& path, const std::vector<int>& pages, Layout layout, QString* why,
                    const std::function<bool(int, int)>& progress)
{
    const std::vector<Sheet> all = sheets(d, pages, layout);
    if (all.empty()) {
        if (why)
            *why = "There are no pages to save.";
        return false;
    }
    QPdfWriter pdf(path);
    pdf.setCreator("PhotoEditorPlus");
    pdf.setTitle(d->displayName());
    pdf.setResolution(std::clamp(int(std::lround(d->dpi() > 0 ? d->dpi() : 72)), 72, 1200));
    QPainter p;
    for (size_t i = 0; i < all.size(); ++i) {
        if (progress && !progress(int(i), int(all.size()))) {
            p.end();
            if (why)
                why->clear();
            return false;
        }
        pdf.setPageSize(QPageSize(all[i].inches, QPageSize::Inch, QString(), QPageSize::ExactMatch));
        pdf.setPageMargins(QMarginsF(0, 0, 0, 0));
        if (i == 0 ? !p.begin(&pdf) : !pdf.newPage()) {
            if (why)
                *why = "Couldn't create the PDF file.";
            return false;
        }
        paint(d, all[i], p, QRectF(QPointF(0, 0), all[i].inches * pdf.resolution()));
    }
    p.end();
    return true;
}

bool writePdf(const Document* d, const QString& path, const std::vector<int>& pages, Layout layout, QString* why,
              const std::function<bool(int, int)>& progress)
{
    return SafeFile::replace(path, [&](const QString& file) { return pdfInto(d, file, pages, layout, why, progress); }, why);
}

} // namespace Pages
