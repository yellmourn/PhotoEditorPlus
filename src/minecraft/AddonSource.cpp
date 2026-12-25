#include "AddonSource.h"

#include <QFileInfo>
#include <QJsonArray>

QStringList Addon::Source::list(const QString& folder) const
{
    QStringList out;
    const QString start = root + folder;
    for (const QString& n : files->names())
        if (n.startsWith(start) && n.endsWith(".json", Qt::CaseInsensitive) && !n.mid(root.size()).contains('!'))
            out << n.mid(root.size());
    return out;
}

QString Addon::Source::texture(const QString& id) const
{
    for (const char* e : {".png", ".tga", ".jpg", ".jpeg"})
        if (files->has(root + id + e))
            return root + id + e;
    return files->has(root + id) ? root + id : QString();
}

// ------------------------------------------------------------------ Bedrock

void Addon::Source::readGeometry() const
{
    if (m_geometryRead)
        return;
    m_geometryRead = true;
    QHash<QString, QString> base; // "geometry.a:geometry.b" builds on b
    QStringList all = list("models/");
    if (files->has(root + "geometry.json")) // (skin packs)
        all << "geometry.json";
    for (const QString& f : std::as_const(all)) {
        const QJsonObject o = json(f);
        for (const QJsonValue& v : o.value("minecraft:geometry").toArray()) {
            QJsonObject g = v.toObject();
            const QJsonObject about = g.value("description").toObject();
            for (const char* k : {"texture_width", "texture_height"})
                if (about.contains(k))
                    g[k] = about.value(k);
            const QString id = about.value("identifier").toString();
            if (!id.isEmpty())
                m_geometry.insert(id, g);
        }
        for (auto it = o.begin(); it != o.end(); ++it) {
            if (!it.key().startsWith("geometry.") || !it.value().isObject())
                continue;
            QJsonObject g = it.value().toObject();
            if (g.contains("texturewidth"))
                g["texture_width"] = g.value("texturewidth");
            if (g.contains("textureheight"))
                g["texture_height"] = g.value("textureheight");
            const QString id = it.key().section(':', 0, 0);
            if (it.key().contains(':'))
                base.insert(id, it.key().section(':', 1));
            m_geometry.insert(id, g);
        }
    }
    // Bones with the same name replace those of the model below.
    std::function<QJsonObject(const QString&, int)> whole = [&](const QString& id, int deep) {
        QJsonObject g = m_geometry.value(id);
        if (!base.contains(id) || deep > 10)
            return g;
        const QJsonObject under = whole(base.value(id), deep + 1);
        const QJsonArray mine = g.value("bones").toArray();
        QJsonArray bones;
        QSet<QString> used;
        for (const QJsonValue& u : under.value("bones").toArray()) {
            QJsonObject b = u.toObject();
            for (const QJsonValue& v : mine)
                if (v.toObject().value("name").toString().compare(b.value("name").toString(), Qt::CaseInsensitive) == 0) {
                    const QJsonObject over = v.toObject();
                    for (auto it = over.begin(); it != over.end(); ++it)
                        b[it.key()] = it.value();
                    used << b.value("name").toString().toLower();
                }
            bones.append(b);
        }
        for (const QJsonValue& v : mine)
            if (!used.contains(v.toObject().value("name").toString().toLower()))
                bones.append(v);
        for (const char* k : {"texture_width", "texture_height"})
            if (!g.contains(k) && under.contains(k))
                g[k] = under.value(k);
        g["bones"] = bones;
        return g;
    };
    QHash<QString, QJsonObject> made;
    for (auto it = base.begin(); it != base.end(); ++it)
        made.insert(it.key(), whole(it.key(), 0));
    for (auto it = made.begin(); it != made.end(); ++it)
        m_geometry[it.key()] = it.value();
}

const QJsonObject& Addon::Source::geometry(const QString& id) const
{
    static const QJsonObject none;
    readGeometry();
    const auto it = m_geometry.constFind(id);
    return it == m_geometry.constEnd() ? none : *it;
}

const QVector<Addon::Source::Entity>& Addon::Source::entities() const
{
    if (m_entities)
        return *m_entities;
    m_entities = std::make_unique<QVector<Entity>>();
    for (const QString& f : list("entity/") + list("attachables/")) {
        const QJsonObject o = json(f);
        for (const char* kind : {"minecraft:client_entity", "minecraft:attachable"}) {
            const QJsonObject about = o.value(kind).toObject().value("description").toObject();
            if (about.isEmpty())
                continue;
            Entity e;
            e.id = about.value("identifier").toString();
            const QJsonObject t = about.value("textures").toObject(), g = about.value("geometry").toObject(), m = about.value("materials").toObject();
            for (auto it = t.begin(); it != t.end(); ++it)
                e.textures.insert(it.key(), it.value().toString().section('.', 0, 0));
            for (auto it = g.begin(); it != g.end(); ++it)
                e.geometries.insert(it.key(), it.value().toString());
            const QString look = (m.contains("default") ? m.value("default") : m.isEmpty() ? QJsonValue() : m.begin().value()).toString();
            e.solid = look == "entity" || look == "entity_static" || look == "opaque_block" || look.endsWith("_multitexture");
            m_entities->append(e);
        }
    }
    return *m_entities;
}

const QHash<QString, QStringList>& Addon::Source::terrain() const
{
    if (m_terrain)
        return *m_terrain;
    m_terrain = std::make_unique<QHash<QString, QStringList>>();
    const QJsonObject data = json("textures/terrain_texture.json").value("texture_data").toObject();
    for (auto it = data.begin(); it != data.end(); ++it) {
        QStringList out;
        std::function<void(const QJsonValue&)> add = [&](const QJsonValue& v) {
            if (v.isString()) {
                out << v.toString();
            } else if (v.isArray()) {
                for (const QJsonValue& a : v.toArray())
                    add(a);
            } else if (v.isObject()) {
                add(v.toObject().value("path"));
                add(v.toObject().value("variations"));
            }
        };
        add(it.value().toObject().value("textures"));
        m_terrain->insert(it.key(), out);
    }
    return *m_terrain;
}

const QSet<QString>& Addon::Source::flipbooks() const
{
    if (!m_flipbooks) {
        m_flipbooks = std::make_unique<QSet<QString>>();
        for (const QJsonValue& v : LooseJson::parse(files->read(entry("textures/flipbook_textures.json"))).toArray())
            m_flipbooks->insert(v.toObject().value("flipbook_texture").toString());
    }
    return *m_flipbooks;
}

const QVector<Addon::Source::Block>& Addon::Source::blocks() const
{
    if (m_blocks)
        return *m_blocks;
    m_blocks = std::make_unique<QVector<Block>>();
    // Behavior pack: the model and what it is covered with, also for the states a block can be in.
    for (const QString& f : list("blocks/")) {
        const QJsonObject o = json(f).value("minecraft:block").toObject();
        const QString id = o.value("description").toObject().value("identifier").toString();
        QVector<QJsonObject> parts = {o.value("components").toObject()};
        for (const QJsonValue& p : o.value("permutations").toArray())
            parts << p.toObject().value("components").toObject();
        Block first;
        for (const QJsonObject& c : std::as_const(parts)) {
            const QJsonValue g = c.value("minecraft:geometry");
            const QJsonObject m = c.value("minecraft:material_instances").toObject();
            if (g.isUndefined() && m.isEmpty())
                continue;
            Block b = first;
            b.id = id;
            if (!g.isUndefined())
                b.geometry = g.isObject() ? g.toObject().value("identifier").toString() : g.toString();
            for (auto it = m.begin(); it != m.end(); ++it) {
                // (a name can stand for another one of the list)
                QJsonValue v = it.value();
                if (v.isString())
                    v = m.value(v.toString());
                b.materials.insert(it.key(), v.toObject().value("texture").toString());
            }
            if (first.id.isEmpty())
                first = b;
            m_blocks->append(b);
        }
    }
    // Resource pack: plain cubes, one texture or one for each side.
    if (files->has(root + "blocks.json")) {
        const QJsonObject o = json("blocks.json");
        for (auto it = o.begin(); it != o.end(); ++it) {
            const QJsonValue t = it.value().toObject().value("textures");
            Block b;
            b.id = it.key();
            if (t.isString()) {
                b.materials.insert("*", t.toString());
            } else {
                const QJsonObject s = t.toObject();
                for (auto k = s.begin(); k != s.end(); ++k) {
                    if (k.key() == "side")
                        b.materials.insert("*", k.value().toString());
                    else
                        b.materials.insert(k.key(), k.value().toString());
                }
            }
            if (!b.materials.isEmpty())
                m_blocks->append(b);
        }
    }
    return *m_blocks;
}

const QHash<QString, QString>& Addon::Source::skins() const
{
    if (!m_skins) {
        m_skins = std::make_unique<QHash<QString, QString>>();
        for (const QJsonValue& v : json("skins.json").value("skins").toArray())
            m_skins->insert(entry(v.toObject().value("texture").toString()), v.toObject().value("geometry").toString("geometry.humanoid.custom"));
    }
    return *m_skins;
}

// ------------------------------------------------------------------ Java

QJsonObject Addon::Source::model(const QString& id) const
{
    const auto it = m_javaModels.constFind(id);
    if (it != m_javaModels.constEnd())
        return *it;
    const QJsonObject o = json("assets/" + id.section(':', 0, 0) + "/models/" + id.section(':', 1) + ".json");
    m_javaModels.insert(id, o);
    return o;
}

const QStringList& Addon::Source::models() const
{
    if (!m_models) {
        m_models = std::make_unique<QStringList>();
        for (const QString& f : list("assets/")) {
            const QString space = f.section('/', 1, 1), kind = f.section('/', 2, 2);
            if (kind == "models")
                m_models->append(space + ":" + f.section('/', 3).chopped(5));
        }
        // Blocks first: items mostly show the same model again.
        std::stable_sort(m_models->begin(), m_models->end(), [](const QString& a, const QString& b) { return !a.contains(":item/") && b.contains(":item/"); });
    }
    return *m_models;
}
