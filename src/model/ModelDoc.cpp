#include "ModelDoc.h"

#include "../Channels.h"
#include "../Document.h"
#include "../Layer.h"
#include "../Pages.h"

#include <QDataStream>
#include <QFile>
#include <QFileInfo>
#include <QJsonObject>
#include <QTemporaryDir>

namespace ModelDoc {

QJsonObject note(int material, int map)
{
    return QJsonObject{{"material", material}, {"map", Model3d::mapId(map)}};
}

namespace {

Place placeFrom(const QJsonObject& meta)
{
    const QJsonObject o = meta.value("model").toObject();
    if (o.isEmpty())
        return {};
    return {o.value("material").toInt(-1), Model3d::mapFromId(o.value("map").toString())};
}

QColor plain(const Model3d::Material& m, int map)
{
    auto grey = [](float v) { const int g = int(std::lround(std::clamp(v, 0.f, 1.f) * 255)); return QColor(g, g, g); };
    switch (map) {
    case Model3d::Roughness: return grey(m.roughness);
    case Model3d::Metal: return grey(m.metal);
    case Model3d::Bump: return QColor(128, 128, 128);
    case Model3d::Glow: return m.glow;
    case Model3d::Normal: return QColor(128, 128, 255);
    default: return m.color;
    }
}

// The layers of a new page.
LayerPtr layers(const Model3d& model, int material, int map, int size, bool ownSize, bool paintLayer, QSize* got)
{
    const Model3d::Material& m = model.materials[material];
    QImage start = picture(m.maps[map]);
    if (!start.isNull()) {
        if (!ownSize)
            start = start.scaled(size, size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        // Pictures that are put together from several maps are taken apart, and gloss is turned into roughness.
        if (Model3d::isGreyMap(map) && (m.maps[map].channel >= 0 || m.maps[map].inverted)) {
            start = start.convertToFormat(QImage::Format_ARGB32);
            for (int y = 0; y < start.height(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(start.scanLine(y));
                for (int x = 0; x < start.width(); ++x) {
                    const int c[4] = {qRed(o[x]), qGreen(o[x]), qBlue(o[x]), qAlpha(o[x])};
                    int g = m.maps[map].channel >= 0 ? c[std::min(3, m.maps[map].channel)] : qGray(o[x]);
                    if (m.maps[map].inverted)
                        g = 255 - g;
                    o[x] = qRgb(g, g, g);
                }
            }
        }
    } else {
        start = QImage(size, size, QImage::Format_ARGB32_Premultiplied);
        start.fill(plain(m, map));
    }
    *got = start.size();
    auto root = Layer::createGroup("Root");
    const bool solid = !start.hasAlphaChannel() || start.format() == QImage::Format_ARGB32_Premultiplied;
    auto base = Layer::createPixelLayer("Background", start);
    bool clear = false;
    if (!solid) {
        for (int y = 0; !clear && y < base->image.height(); ++y) {
            const QRgb* p = reinterpret_cast<const QRgb*>(base->image.constScanLine(y));
            for (int x = 0; !clear && x < base->image.width(); ++x)
                clear = qAlpha(p[x]) < 255;
        }
    }
    base->isBackground = !clear;
    if (clear)
        base->name = "Texture";
    root->addChild(base, 0);
    if (paintLayer) {
        QImage empty(start.size(), QImage::Format_ARGB32_Premultiplied);
        empty.fill(Qt::transparent);
        root->addChild(Layer::createPixelLayer("Paint", empty), 1);
    }
    return root;
}

} // namespace

QImage picture(const Model3d::Picture& p)
{
    if (!p.data.isEmpty()) {
        if (p.data.startsWith("PEPRAW")) {
            QDataStream s(p.data.mid(6));
            QImage img;
            s >> img;
            return img;
        }
        const QImage img = QImage::fromData(p.data);
        if (!img.isNull())
            return img;
        // Something only our own readers know (Targa, DDS...): they read files.
        QTemporaryDir dir;
        QString ending = QFileInfo(p.path).suffix().toLower();
        if (ending.isEmpty())
            ending = p.data.startsWith("DDS ") ? "dds" : "tga";
        const QString file = dir.filePath("texture." + ending);
        QFile f(file);
        if (!dir.isValid() || !f.open(QIODevice::WriteOnly))
            return {};
        f.write(p.data);
        f.close();
        const std::unique_ptr<Document> d(Document::load(file, nullptr));
        return d ? d->image() : QImage();
    }
    if (!p.found || !QFileInfo(p.path).isFile())
        return {};
    const std::unique_ptr<Document> d(Document::load(p.path, nullptr));
    return d ? d->image() : QImage();
}

std::shared_ptr<DocPage> startPage(const Model3d& model, int material, int map, quint64 id, int size, bool ownSize, bool paintLayer)
{
    QSize got;
    const LayerPtr root = layers(model, material, map, size, ownSize, paintLayer, &got);
    auto page = std::make_shared<DocPage>();
    page->id = id;
    page->size = got;
    page->dpi = 72;
    page->activePath = {int(root->children.size()) - 1};
    page->setTree(root);
    DocPage::Extras extras;
    extras.meta["model"] = note(material, map);
    page->setExtras(extras);
    return page;
}

Document* fromPages(const ModelPtr& model, const std::shared_ptr<PageSet>& set)
{
    if (!set || set->pages.empty())
        return nullptr;
    const Document helper(QSize(1, 1));
    const DocPagePtr first = set->pages.front();
    std::unique_ptr<Document> doc = helper.pageDocument(*set, first);
    if (!doc)
        return nullptr;
    doc->setFilePath(QString());
    doc->meta() = first->extras().meta; // (the helper has a page 1 of its own)
    doc->setModel(model);
    doc->setPageNumbers(1, int(set->pages.size()));
    doc->refresh();
    if (set->pages.size() > 1)
        doc->adoptPages(set, first->id);
    doc->setUntitledName(model->name.isEmpty() ? QStringLiteral("Model") : model->name);
    doc->resetHistory("Open");
    return doc.release();
}

Document* create(const std::shared_ptr<Model3d>& model, const Options& options, const std::function<bool(int)>& progress)
{
    if (!model || model->materials.isEmpty())
        return nullptr;
    auto set = std::make_shared<PageSet>();
    const int count = int(model->materials.size());
    for (int m = 0; m < count; ++m) {
        if (progress && !progress(m * 100 / count))
            return nullptr;
        set->pages.push_back(startPage(*model, m, Model3d::Color, quint64(m + 1), options.size, options.ownSize, options.paintLayer));
    }
    return fromPages(model, set);
}

Place placeOf(const Document* d, quint64 page)
{
    if (!d || !d->model())
        return {};
    const Place p = placeFrom(page == d->livePage() ? d->meta() : d->extrasOf(page).meta);
    return p.material < d->model()->materials.size() ? p : Place();
}

Place current(const Document* d) { return d ? placeOf(d, d->livePage()) : Place(); }

quint64 pageOf(const Document* d, int material, int map)
{
    if (!d || !d->model())
        return 0;
    const Place here = current(d);
    if (here.material == material && here.map == map)
        return d->livePage();
    if (d->hasPages())
        for (const DocPagePtr& p : d->pageList()->pages) {
            const Place at = placeOf(d, p->id);
            if (at.material == material && at.map == map)
                return p->id;
        }
    return 0;
}

QString label(const Document* d, quint64 page)
{
    const Place p = placeOf(d, page);
    if (!p.valid())
        return {};
    return d->model()->materials.size() > 1 ? d->model()->materials[p.material].name + ": " + Model3d::mapName(p.map) : Model3d::mapName(p.map);
}

std::shared_ptr<PageSet> editable(const Document* d)
{
    if (const PageSetPtr now = d->pages())
        return std::make_shared<PageSet>(*now);
    auto set = std::make_shared<PageSet>();
    auto first = std::make_shared<DocPage>();
    const Document::HistoryEntry state = d->currentState();
    first->id = d->livePage();
    first->size = state.size;
    first->dpi = state.dpi;
    first->activePath = state.activePath;
    first->selection = state.selection;
    first->setTree(Document::unpacked(state).root);
    first->setExtras(d->extrasOf(first->id));
    set->pages.push_back(first);
    return set;
}

Place placeOf(const Document* d, const DocPage& page)
{
    if (page.id == d->livePage())
        return current(d);
    const Place p = placeOf(d, page.id);
    return p.valid() ? p : placeFrom(page.extras().meta);
}

quint64 ensure(const Document* d, PageSet& set, int material, int map, bool paintLayer)
{
    // As big as the material's color, and right after its other pages.
    QSize size = d->size();
    size_t at = set.pages.size();
    for (size_t i = 0; i < set.pages.size(); ++i) {
        const Place p = placeOf(d, *set.pages[i]);
        if (p.material != material)
            continue;
        if (p.map == map)
            return set.pages[i]->id;
        at = i + 1;
        if (p.map == Model3d::Color)
            size = set.pages[i]->size;
    }
    QSize got;
    const LayerPtr root = layers(*d->model(), material, map, std::max(size.width(), size.height()), true, paintLayer, &got);
    if (d->model()->materials[material].maps[map].empty() && got != size) { // (not every texture is square)
        got = size;
        for (const LayerPtr& l : root->children)
            l->image = l->image.scaled(size);
    }
    auto page = std::make_shared<DocPage>();
    page->id = set.newId();
    page->size = got;
    page->dpi = d->dpi();
    page->activePath = {int(root->children.size()) - 1};
    page->setTree(root);
    DocPage::Extras extras;
    extras.meta["model"] = note(material, map);
    page->setExtras(extras);
    set.pages.insert(set.pages.begin() + qsizetype(at), page);
    return page->id;
}

void show(Document* d, int material, int map)
{
    if (!d || !d->model() || material < 0 || material >= d->model()->materials.size() || map < 0 || map >= Model3d::MapCount)
        return;
    if (const quint64 page = pageOf(d, material, map)) {
        d->showPage(page);
        return;
    }
    auto set = editable(d);
    const quint64 page = ensure(d, *set, material, map);
    d->setPages(set, page, "Paint " + Model3d::mapName(map));
}

QImage texture(const Document* d, int material, int map)
{
    const quint64 id = pageOf(d, material, map);
    if (!id)
        return d && d->model() && material >= 0 && material < d->model()->materials.size() ? picture(d->model()->materials[material].maps[map]) : QImage();
    if (id == d->livePage())
        return d->image();
    const PageSetPtr set = d->pages();
    const std::unique_ptr<Document> page = d->pageDocument(*set, set->find(id));
    if (!page)
        return {};
    page->refresh();
    return page->image();
}

qint64 textureKey(const Document* d, int material, int map)
{
    const quint64 id = pageOf(d, material, map);
    if (!id)
        return -1;
    if (id == d->livePage())
        return -2; // (it changes all the time: its picture says when)
    return qint64(reinterpret_cast<quintptr>(d->pageList()->find(id).get()));
}

} // namespace ModelDoc
