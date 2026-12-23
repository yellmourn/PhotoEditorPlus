#include "LayerComps.h"

#include "Compositor.h"
#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"
#include "LayerStyle.h"
#include "SmartObject.h"

#include <QJsonArray>

namespace LayerComps {
namespace {

QJsonArray comps(const Document* doc) { return doc->meta().value("comps").toArray(); }
void setComps(Document* doc, const QJsonArray& a)
{
    if (a.isEmpty())
        doc->meta().remove("comps");
    else
        doc->meta()["comps"] = a;
}

QJsonObject capture(Document* doc, int flags)
{
    QJsonObject layers;
    ImageOps::forEachLayer(doc->root(), [&](Layer* l) {
        QJsonObject s;
        if (flags & Visibility)
            s["v"] = l->visible;
        if (flags & Position) {
            s["x"] = l->offset.x();
            s["y"] = l->offset.y();
            s["mx"] = l->mask.offset.x();
            s["my"] = l->mask.offset.y();
        }
        if (flags & Appearance) {
            s["op"] = l->opacity;
            s["fop"] = l->fillOpacity;
            s["blend"] = int(l->blend);
            if (l->style)
                s["style"] = l->style->toJson();
        }
        layers.insert(QString::number(l->id()), s);
    });
    return layers;
}

} // namespace

int count(const Document* doc) { return int(comps(doc).size()); }

QJsonObject at(const Document* doc, int index) { return comps(doc).at(index).toObject(); }

int create(Document* doc, const QString& name, const QString& comment, int flags)
{
    QJsonArray a = comps(doc);
    QJsonObject c;
    c["name"] = name;
    c["comment"] = comment;
    c["flags"] = flags;
    c["layers"] = capture(doc, flags);
    a.append(c);
    setComps(doc, a);
    doc->meta()["lastComp"] = int(a.size()) - 1;
    doc->setModified(true);
    return int(a.size()) - 1;
}

void update(Document* doc, int index)
{
    QJsonArray a = comps(doc);
    if (index < 0 || index >= a.size())
        return;
    QJsonObject c = a[index].toObject();
    c["layers"] = capture(doc, c.value("flags").toInt(7));
    a[index] = c;
    setComps(doc, a);
    doc->setModified(true);
}

void setInfo(Document* doc, int index, const QString& name, const QString& comment, int flags)
{
    QJsonArray a = comps(doc);
    if (index < 0 || index >= a.size())
        return;
    QJsonObject c = a[index].toObject();
    c["name"] = name;
    c["comment"] = comment;
    c["flags"] = flags;
    a[index] = c;
    setComps(doc, a);
    doc->setModified(true);
}

void remove(Document* doc, int index)
{
    QJsonArray a = comps(doc);
    if (index < 0 || index >= a.size())
        return;
    a.removeAt(index);
    setComps(doc, a);
    doc->meta().remove("lastComp");
    doc->setModified(true);
}

int lastApplied(const Document* doc) { return doc->meta().value("lastComp").toInt(-1); }

namespace {
void applyTo(Layer* root, const QJsonObject& c)
{
    const int flags = c.value("flags").toInt(7);
    const QJsonObject layers = c.value("layers").toObject();
    // Parents first, so a moved group doesn't move its children twice.
    std::vector<Layer*> all;
    ImageOps::forEachLayer(root, [&](Layer* l) { all.push_back(l); });
    for (Layer* l : all) {
        const QJsonObject s = layers.value(QString::number(l->id())).toObject();
        if (s.isEmpty())
            continue;
        if ((flags & Visibility) && s.contains("v"))
            l->visible = s.value("v").toBool();
        if ((flags & Position) && s.contains("x") && !l->isGroup) {
            l->offset = QPoint(s.value("x").toInt(), s.value("y").toInt());
            l->mask.offset = QPoint(s.value("mx").toInt(), s.value("my").toInt());
        }
        if ((flags & Appearance) && s.contains("op")) {
            l->opacity = s.value("op").toInt(255);
            l->fillOpacity = s.value("fop").toInt(255);
            l->blend = BlendMode(s.value("blend").toInt(int(l->blend)));
            if (s.contains("style"))
                l->style = std::make_shared<LayerStyle>(LayerStyle::fromJson(s.value("style").toObject()));
            else
                l->style.reset();
        }
    }
}
} // namespace

bool apply(Document* doc, int index)
{
    const QJsonArray a = comps(doc);
    if (index < 0 || index >= a.size())
        return false;
    const Document::WholeDocument whole(doc);
    applyTo(doc->root(), a[index].toObject());
    doc->meta()["lastComp"] = index;
    doc->refresh();
    doc->commit("Apply Layer Comp");
    return true;
}

QImage render(const Document* doc, int index)
{
    const QJsonArray a = comps(doc);
    if (index < 0 || index >= a.size())
        return {};
    LayerPtr tree = doc->root()->shallowClone();
    applyTo(tree.get(), a[index].toObject());
    return Compositor::render(*tree, doc->size());
}

} // namespace LayerComps
