// 3D models for the textures of an addon: Bedrock geometry, Java block models, plain blocks and the player.
#include "AddonSource.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtMath>

#include <algorithm>
#include <array>
#include <cmath>

namespace {

// Sides of a box. X points east, Y up, Z south; models look north.
enum Side { North, South, East, West, Up, Down, SideCount };
const char* const kSides[SideCount] = {"north", "south", "east", "west", "up", "down"};

struct Face {
    bool on = false;
    double u1 = 0, v1 = 0, u2 = 1, v2 = 1; // 0..1; where the top left and the bottom right corner lie
    int turn = 0; // quarter turns, clockwise
    int material = 0;
};
struct Box {
    QVector3D from, to;
    std::array<Face, SideCount> faces;
    QMatrix4x4 place;
    int part = 0;
};

// The corners of a side seen from outside: top left, top right, bottom right, bottom left. 0 = the low end of an axis.
const int kCorners[SideCount][4][3] = {
    {{1, 1, 0}, {0, 1, 0}, {0, 0, 0}, {1, 0, 0}}, {{0, 1, 1}, {1, 1, 1}, {1, 0, 1}, {0, 0, 1}}, {{1, 1, 1}, {1, 1, 0}, {1, 0, 0}, {1, 0, 1}},
    {{0, 1, 0}, {0, 1, 1}, {0, 0, 1}, {0, 0, 0}}, {{0, 1, 0}, {1, 1, 0}, {1, 1, 1}, {0, 1, 1}}, {{0, 0, 1}, {1, 0, 1}, {1, 0, 0}, {0, 0, 0}}};

void addBox(Model3d& m, const Box& box)
{
    for (int s = 0; s < SideCount; ++s) {
        const Face& f = box.faces[size_t(s)];
        if (!f.on)
            continue;
        QVector3D p[4];
        for (int k = 0; k < 4; ++k) {
            const int* c = kCorners[s][k];
            p[k] = box.place.map(QVector3D(c[0] ? box.to.x() : box.from.x(), c[1] ? box.to.y() : box.from.y(), c[2] ? box.to.z() : box.from.z()));
        }
        const QVector3D n = QVector3D::crossProduct(p[3] - p[0], p[2] - p[0]);
        if (n.length() < 1e-7f)
            continue;
        const QVector2D uv[4] = {QVector2D(float(f.u1), float(f.v1)), QVector2D(float(f.u2), float(f.v1)), QVector2D(float(f.u2), float(f.v2)), QVector2D(float(f.u1), float(f.v2))};
        const int at = int(m.points.size());
        for (const QVector3D& q : p)
            m.points << QVector3D(-q.x(), q.y(), -q.z()); // turned around: the front looks at the person
        const QVector3D out = QVector3D(-n.x(), n.y(), -n.z()).normalized();
        for (const std::array<int, 3>& t : {std::array<int, 3>{0, 3, 2}, std::array<int, 3>{0, 2, 1}}) {
            Model3d::Triangle tri;
            for (int k = 0; k < 3; ++k) {
                tri.v[k] = at + t[size_t(k)];
                m.uvs << uv[(t[size_t(k)] + 4 - f.turn % 4) % 4];
                m.normals << out;
            }
            tri.material = f.material;
            tri.part = box.part;
            m.triangles << tri;
        }
    }
}

QVector3D vec(const QJsonValue& v, const QVector3D& other = {})
{
    const QJsonArray a = v.toArray();
    return a.size() < 3 ? other : QVector3D(float(a[0].toDouble()), float(a[1].toDouble()), float(a[2].toDouble()));
}

QMatrix4x4 turned(const QVector3D& pivot, const QVector3D& degrees) // first around X, then Y, then Z
{
    QMatrix4x4 m;
    m.translate(pivot);
    m.rotate(degrees.z(), 0, 0, 1);
    m.rotate(degrees.y(), 0, 1, 0);
    m.rotate(degrees.x(), 1, 0, 0);
    m.translate(-pivot);
    return m;
}
// Bedrock counts X the other way round.
QVector3D flipped(const QVector3D& p) { return {-p.x(), p.y(), p.z()}; }
QVector3D flippedTurn(const QVector3D& r) { return {-r.x(), -r.y(), r.z()}; }

// Bedrock geometry. `material` says which material a side with this name of a material belongs to.
void addGeometry(Model3d& m, const QJsonObject& g, const std::function<int(const QString&)>& material)
{
    const double tw = std::max(1.0, g.value("texture_width").toDouble(64)), th = std::max(1.0, g.value("texture_height").toDouble(64));
    const QJsonArray bones = g.value("bones").toArray();
    QHash<QString, int> byName;
    for (int i = 0; i < bones.size(); ++i)
        byName.insert(bones[i].toObject().value("name").toString().toLower(), i);
    auto own = [&](const QJsonObject& b) {
        const QVector3D turn = b.contains("rotation") ? vec(b.value("rotation")) : vec(b.value("bind_pose_rotation"));
        return turned(flipped(vec(b.value("pivot"))), flippedTurn(turn));
    };
    for (int i = 0; i < bones.size(); ++i) {
        const QJsonObject b = bones[i].toObject();
        if (b.value("neverRender").toBool())
            continue;
        const QJsonArray cubes = b.value("cubes").toArray();
        if (cubes.isEmpty())
            continue;
        QMatrix4x4 place = own(b);
        QString up = b.value("parent").toString().toLower();
        for (int deep = 0; !up.isEmpty() && byName.contains(up) && deep < 100; ++deep) {
            const QJsonObject parent = bones[byName.value(up)].toObject();
            place = own(parent) * place;
            up = parent.value("parent").toString().toLower();
        }
        const int part = int(m.parts.size());
        m.parts << b.value("name").toString();
        for (const QJsonValue& v : cubes) {
            const QJsonObject c = v.toObject();
            const QVector3D size = vec(c.value("size")), origin = vec(c.value("origin"));
            const float grow = float(c.contains("inflate") ? c.value("inflate").toDouble() : b.value("inflate").toDouble());
            const bool mirror = c.contains("mirror") ? c.value("mirror").toBool() : b.value("mirror").toBool();
            Box box;
            box.part = part;
            box.from = QVector3D(-(origin.x() + size.x()), origin.y(), origin.z());
            box.to = box.from + size;
            box.place = place;
            if (c.contains("rotation"))
                box.place = place * turned(c.contains("pivot") ? flipped(vec(c.value("pivot"))) : (box.from + box.to) / 2, flippedTurn(vec(c.value("rotation"))));
            const QVector3D more(grow, grow, grow);
            box.from -= more;
            box.to += more;
            const QJsonValue uv = c.value("uv");
            auto set = [&](int side, double u, double t, double w, double h) {
                Face& f = box.faces[size_t(side)];
                f.on = true;
                f.u1 = u / tw;
                f.v1 = t / th;
                f.u2 = (u + w) / tw;
                f.v2 = (t + h) / th;
            };
            if (uv.isObject()) {
                const QJsonObject faces = uv.toObject();
                const double full[SideCount][2] = {{size.x(), size.y()}, {size.x(), size.y()}, {size.z(), size.y()}, {size.z(), size.y()}, {size.x(), size.z()}, {size.x(), size.z()}};
                for (int s = 0; s < SideCount; ++s) {
                    if (!faces.contains(kSides[s]))
                        continue;
                    const QJsonObject f = faces.value(kSides[s]).toObject();
                    const QJsonArray at = f.value("uv").toArray(), big = f.value("uv_size").toArray();
                    const double u = at.at(0).toDouble(), t = at.at(1).toDouble();
                    const double w = big.size() == 2 ? big[0].toDouble() : full[s][0], h = big.size() == 2 ? big[1].toDouble() : full[s][1];
                    if (s == Up || s == Down)
                        set(s, u + w, t + h, -w, -h);
                    else
                        set(s, u, t, w, h);
                    box.faces[size_t(s)].turn = ((f.value("uv_rotation").toInt() / 90) % 4 + 4) % 4;
                    box.faces[size_t(s)].material = material(f.value("material_instance").toString(kSides[s]));
                }
            } else {
                // The box unfolded: sides in a row, top and bottom above them.
                const QJsonArray at = uv.toArray();
                const double u = at.at(0).toDouble(), t = at.at(1).toDouble();
                const double x = std::floor(double(size.x())), y = std::floor(double(size.y())), z = std::floor(double(size.z()));
                set(East, u, t + z, z, y);
                set(West, u + z + x, t + z, z, y);
                set(Up, u + z + x, t + z, -x, -z);
                set(Down, u + z + 2 * x, t, -x, z);
                set(South, u + 2 * z + x, t + z, x, y);
                set(North, u + z, t + z, x, y);
                if (mirror) {
                    for (Face& f : box.faces)
                        std::swap(f.u1, f.u2);
                    std::swap(box.faces[East], box.faces[West]);
                }
                for (int s = 0; s < SideCount; ++s)
                    box.faces[size_t(s)].material = material(kSides[s]);
            }
            addBox(m, box);
        }
    }
}

// The player: head, body, arms and legs, each with a second layer around it. Old skins are half as high, without those.
QJsonObject playerGeometry(bool slim, bool old)
{
    QJsonArray bones;
    auto add = [&](const char* name, std::array<double, 3> at, std::array<double, 3> size, int u, int v, double grow, bool mirror = false) {
        QJsonObject cube{{"origin", QJsonArray{at[0], at[1], at[2]}}, {"size", QJsonArray{size[0], size[1], size[2]}}, {"uv", QJsonArray{u, v}}, {"inflate", grow}, {"mirror", mirror}};
        bones.append(QJsonObject{{"name", name}, {"cubes", QJsonArray{cube}}});
    };
    const double arm = slim ? 3 : 4;
    add("Head", {-4, 24, -4}, {8, 8, 8}, 0, 0, 0);
    add("Body", {-4, 12, -2}, {8, 12, 4}, 16, 16, 0);
    add("Right Arm", {-4 - arm, 12, -2}, {arm, 12, 4}, 40, 16, 0);
    add("Right Leg", {-4, 0, -2}, {4, 12, 4}, 0, 16, 0);
    if (old) {
        add("Left Arm", {4, 12, -2}, {arm, 12, 4}, 40, 16, 0, true);
        add("Left Leg", {0, 0, -2}, {4, 12, 4}, 0, 16, 0, true);
    } else {
        add("Left Arm", {4, 12, -2}, {arm, 12, 4}, 32, 48, 0);
        add("Left Leg", {0, 0, -2}, {4, 12, 4}, 16, 48, 0);
    }
    add("Hat", {-4, 24, -4}, {8, 8, 8}, 32, 0, 0.5);
    if (!old) {
        add("Jacket", {-4, 12, -2}, {8, 12, 4}, 16, 32, 0.25);
        add("Right Sleeve", {-4 - arm, 12, -2}, {arm, 12, 4}, 40, 32, 0.25);
        add("Left Sleeve", {4, 12, -2}, {arm, 12, 4}, 48, 48, 0.25);
        add("Right Pants", {-4, 0, -2}, {4, 12, 4}, 0, 32, 0.25);
        add("Left Pants", {0, 0, -2}, {4, 12, 4}, 0, 48, 0.25);
    }
    return QJsonObject{{"texture_width", 64}, {"texture_height", old ? 32 : 64}, {"bones", bones}};
}

bool looksSlim(const QImage& skin)
{
    // With thin arms, two columns next to the right arm stay empty.
    const int k = skin.width() / 64;
    if (k < 1 || skin.height() != skin.width() || !skin.hasAlphaChannel())
        return false;
    for (int y = 20; y < 32; ++y)
        for (int x = 54; x < 56; ++x)
            if (qAlpha(skin.pixel(x * k, y * k)) > 0)
                return false;
    return true;
}

// The simplest parents of Java block models, for when the game isn't installed. Only their shape matters here.
QJsonObject builtInJava(const QString& id)
{
    auto cube = [](std::array<const char*, SideCount> t) {
        QJsonObject faces;
        for (int s = 0; s < SideCount; ++s)
            faces[kSides[s]] = QJsonObject{{"texture", t[size_t(s)]}};
        return QJsonObject{{"elements", QJsonArray{QJsonObject{{"from", QJsonArray{0, 0, 0}}, {"to", QJsonArray{16, 16, 16}}, {"faces", faces}}}}};
    };
    const QString name = id.section("block/", 1);
    if (!id.startsWith("minecraft:block/"))
        return {};
    if (name == "cube" || name == "cube_directional")
        return cube({"#north", "#south", "#east", "#west", "#up", "#down"});
    if (name == "cube_all" || name == "leaves" || name == "cube_mirrored_all")
        return cube({"#all", "#all", "#all", "#all", "#all", "#all"});
    if (name == "cube_column" || name == "cube_column_horizontal")
        return cube({"#side", "#side", "#side", "#side", "#end", "#end"});
    if (name == "cube_bottom_top")
        return cube({"#side", "#side", "#side", "#side", "#top", "#bottom"});
    if (name == "cube_top")
        return cube({"#side", "#side", "#side", "#side", "#top", "#side"});
    if (name == "orientable" || name == "orientable_with_bottom")
        return cube({"#front", "#side", "#side", "#side", "#top", name == "orientable" ? "#top" : "#bottom"});
    if (name == "orientable_vertical")
        return cube({"#side", "#side", "#side", "#side", "#front", "#side"});
    if (name == "cross" || name == "tinted_cross") {
        QJsonArray both;
        for (int k = 0; k < 2; ++k) {
            const QJsonObject side{{"uv", QJsonArray{0, 0, 16, 16}}, {"texture", "#cross"}};
            const QJsonObject turn{{"origin", QJsonArray{8, 8, 8}}, {"axis", "y"}, {"angle", 45}, {"rescale", true}};
            both.append(k ? QJsonObject{{"from", QJsonArray{8, 0, 0.8}}, {"to", QJsonArray{8, 16, 15.2}}, {"rotation", turn}, {"faces", QJsonObject{{"west", side}, {"east", side}}}}
                          : QJsonObject{{"from", QJsonArray{0.8, 0, 8}}, {"to", QJsonArray{15.2, 16, 8}}, {"rotation", turn}, {"faces", QJsonObject{{"north", side}, {"south", side}}}});
        }
        return QJsonObject{{"elements", both}};
    }
    return {};
}

QString withSpace(const QString& id) { return id.contains(':') ? id : "minecraft:" + id; }

struct JavaModel {
    QHash<QString, QString> textures;
    QJsonArray elements;
    QString texture(QString name) const // "#side" -> "minecraft:block/stone"
    {
        for (int deep = 0; deep < 20; ++deep) {
            if (name.startsWith('#'))
                name.remove(0, 1);
            const auto it = textures.constFind(name);
            if (it == textures.constEnd())
                return {};
            if (!it->startsWith('#'))
                return withSpace(*it);
            name = *it;
        }
        return {};
    }
};

template <class Sources>
JavaModel javaModel(const Sources& sources, QString id)
{
    JavaModel out;
    for (int deep = 0; deep < 30 && !id.isEmpty(); ++deep) {
        id = withSpace(id);
        QJsonObject o;
        for (const auto& s : sources)
            if (s->java && !(o = s->model(id)).isEmpty())
                break;
        if (o.isEmpty())
            o = builtInJava(id);
        const QJsonObject t = o.value("textures").toObject();
        for (auto it = t.begin(); it != t.end(); ++it)
            if (!out.textures.contains(it.key()))
                out.textures.insert(it.key(), it.value().isObject() ? it.value().toObject().value("sprite").toString() : it.value().toString());
        if (out.elements.isEmpty())
            out.elements = o.value("elements").toArray();
        id = o.value("parent").toString();
    }
    return out;
}

QMatrix4x4 javaTurn(const QJsonObject& r)
{
    if (r.isEmpty())
        return {};
    const QVector3D origin = vec(r.value("origin"), {8, 8, 8});
    if (!r.contains("axis")) // (since 1.21.11 around all three)
        return turned(origin, QVector3D(float(r.value("x").toDouble()), float(r.value("y").toDouble()), float(r.value("z").toDouble())));
    const QString axis = r.value("axis").toString("y");
    const float angle = float(r.value("angle").toDouble());
    const QVector3D way(axis == "x", axis == "y", axis == "z");
    QMatrix4x4 m;
    m.translate(origin);
    m.rotate(angle, way);
    if (r.value("rescale").toBool()) {
        const float k = 1 / std::max(0.1f, std::abs(std::cos(qDegreesToRadians(angle))));
        m.scale(way.x() > 0 ? 1 : k, way.y() > 0 ? 1 : k, way.z() > 0 ? 1 : k);
    }
    m.translate(-origin);
    return m;
}

} // namespace

// ------------------------------------------------------------------ which models there are

std::shared_ptr<Addon::Source> Addon::source(int pack) const
{
    auto& s = m_sources[pack];
    if (!s) {
        s = std::make_shared<Source>();
        if (pack >= 0) {
            s->files = m_files;
            s->root = m_packs[pack].root;
            s->java = m_packs[pack].java();
        } else {
            // The game itself: -1 = Java, -2 = Bedrock
            s->own = false;
            s->java = pack == -1;
            const QString at = s->java ? MinecraftHome::javaJar() : MinecraftHome::bedrockVanilla();
            if (!at.isEmpty())
                s->files = AddonFiles::open(s->java ? at : at + "/vanilla", nullptr);
        }
    }
    return s;
}

QVector<std::shared_ptr<Addon::Source>> Addon::sources(int first) const
{
    QVector<std::shared_ptr<Source>> out = {source(first)};
    for (int i = 0; i < m_packs.size(); ++i)
        if (i != first && !m_packs[i].locked)
            out << source(i);
    if (!m_skin)
        if (const auto game = source(m_packs[first].java() ? -1 : -2); game->files)
            out << game;
    return out;
}

QVector<Addon::Shape> Addon::shapesFor(const QString& entry) const
{
    QVector<Shape> out;
    const int at = indexOf(entry);
    if (at < 0)
        return out;
    const Texture& t = m_textures[at];
    const Pack& pack = m_packs[t.pack];
    const QString in = entry.mid(pack.root.size()), id = in.section('.', 0, -2);
    auto add = [&](Shape::Kind kind, const QString& name, const QString& label) {
        for (const Shape& s : std::as_const(out))
            if (s.kind == kind && s.id == name)
                return;
        if (out.size() < 40)
            out << Shape{kind, name, label};
    };
    auto player = [&] {
        const QSize size = picture(entry).size();
        return size.width() >= 64 && size.width() % 64 == 0 && (size.height() == size.width() || size.height() * 2 == size.width());
    };
    if (m_skin) {
        if (player())
            add(Shape::Player, {}, "Player");
        return out;
    }
    const auto all = sources(t.pack);
    if (pack.java()) {
        if (in.startsWith("assets/") && in.section('/', 2, 2) == "textures") {
            const QString wanted = in.section('/', 1, 1) + ":" + id.section('/', 3);
            QVector<Shape> close, others;
            for (const auto& s : all) {
                if (!s->java || (!s->own && !(close.isEmpty() && others.isEmpty())))
                    continue; // (the game's models only when the addon has none)
                for (const QString& m : s->models()) {
                    const JavaModel j = javaModel(all, m);
                    if (j.elements.isEmpty())
                        continue;
                    bool used = false;
                    for (auto it = j.textures.begin(); !used && it != j.textures.end(); ++it)
                        used = !it->startsWith('#') && withSpace(*it) == wanted;
                    if (!used)
                        continue;
                    // (some name textures that no side wears)
                    used = false;
                    for (const QJsonValue& e : j.elements)
                        for (const QJsonValue& f : e.toObject().value("faces").toObject())
                            used = used || j.texture(f.toObject().value("texture").toString()) == wanted;
                    if (used)
                        (m.section('/', -1) == t.name ? close : others) << Shape{Shape::Java, m, m.section('/', -1).replace('_', ' ')};
                }
            }
            for (const Shape& s : close + others)
                add(s.kind, s.id, s.label);
        }
        if ((in.contains("/entity/player/") || QStringList{"zombie", "husk", "drowned", "steve", "alex"}.contains(t.name)) && player())
            add(Shape::Player, {}, "Player");
        if (out.isEmpty() && (in.contains("/textures/block/") || in.contains("/textures/blocks/")))
            add(Shape::Cube, {}, "Block");
        return out;
    }
    if (pack.kind == Pack::Skins) {
        const QString g = source(t.pack)->skins().value(entry);
        bool own = false;
        for (const auto& s : all)
            own |= !s->java && !g.isEmpty() && !s->geometry(g).isEmpty();
        if (own)
            add(Shape::Bedrock, g, g.section('.', 1));
        else if (player())
            add(Shape::Player, g, "Player");
        return out;
    }
    for (const auto& s : all) {
        if (s->java || (!s->own && !out.isEmpty()))
            continue;
        for (const Source::Entity& e : s->entities())
            for (auto it = e.textures.begin(); it != e.textures.end(); ++it) {
                if (it.value() != id)
                    continue;
                QStringList names = e.geometries.values();
                names.sort();
                // The model with the same short name, or the ordinary one.
                for (const QString& best : {e.geometries.value("default"), e.geometries.value(it.key())})
                    if (!best.isEmpty()) {
                        names.removeAll(best);
                        names.prepend(best);
                    }
                for (const QString& g : std::as_const(names)) {
                    bool there = false;
                    for (const auto& q : all)
                        there |= !q->java && !q->geometry(g).value("bones").toArray().isEmpty();
                    if (there)
                        add(Shape::Bedrock, g + (e.solid ? "|solid" : ""), g.section('.', 1));
                    else if (g.startsWith("geometry.humanoid") && player())
                        add(Shape::Player, g, "Player");
                }
            }
    }
    // Blocks: the short names this texture goes by, then the blocks that use one of them.
    QSet<QString> shorts;
    for (const auto& s : all)
        if (!s->java)
            for (auto it = s->terrain().begin(); it != s->terrain().end(); ++it)
                if (it->contains(id) || it->contains(in))
                    shorts << it.key();
    if (!shorts.isEmpty())
        for (int i = 0; i < all.size(); ++i) {
            if (all[i]->java || (!all[i]->own && !out.isEmpty()))
                continue;
            const auto& blocks = all[i]->blocks();
            for (int k = 0; k < blocks.size(); ++k)
                for (const QString& used : blocks[k].materials)
                    if (shorts.contains(used)) {
                        add(Shape::BedrockBlock, QString("%1/%2").arg(i).arg(k), blocks[k].id.section(':', -1).replace('_', ' '));
                        break;
                    }
        }
    if (out.isEmpty() && t.group == "Blocks")
        add(Shape::Cube, {}, "Block");
    return out;
}

// ------------------------------------------------------------------ putting them together

std::shared_ptr<Model3d> Addon::build(const Shape& shape, const QString& entry, QStringList* entries) const
{
    const int at = indexOf(entry);
    if (at < 0)
        return nullptr;
    const auto all = sources(m_textures[at].pack);
    auto m = std::make_shared<Model3d>();
    m->pixelated = true;
    m->name = m_textures[at].name;
    m->sourcePath = path();
    entries->clear();
    QHash<QString, int> known; // file -> material
    QVector<QSize> sizes; // of each material's texture...
    QVector<QSize> frames; // ...and the part that is shown (animated ones)
    auto material = [&](const QString& file, const std::shared_ptr<Source>& from, const QString& name) {
        const QString key = (from && !from->own ? "game:" : "") + file;
        if (const auto it = known.constFind(key); it != known.constEnd())
            return *it;
        Model3d::Material mat;
        mat.name = name;
        mat.color = QColor(150, 150, 150);
        mat.roughness = 1;
        mat.twoSided = true;
        QSize size;
        const bool own = !from || from->own;
        if (!file.isEmpty()) {
            const QImage img = decode((from ? *from->files : *m_files).read(file), file);
            if (!img.isNull()) {
                QByteArray data = "PEPRAW";
                QDataStream s(&data, QIODevice::Append);
                s << img;
                Model3d::Picture& p = mat.maps[Model3d::Color];
                p.data = data;
                // (a picture of the game goes into the addon once it was painted on)
                p.path = own ? file : "+" + m_packs[m_textures[at].pack].root + file;
                p.found = true;
                size = img.size();
            }
        }
        const int i = int(m->materials.size());
        m->materials << mat;
        sizes << size;
        frames << (own && !size.isEmpty() ? frame(file, size) : size);
        known.insert(key, i);
        return i;
    };
    material(entry, nullptr, m_textures[at].name); // always there, and first

    if (shape.kind == Shape::Player || shape.kind == Shape::Bedrock) {
        QJsonObject g;
        const QString id = shape.id.section('|', 0, 0);
        if (shape.kind == Shape::Player) {
            const QImage skin = picture(entry);
            const bool old = skin.height() * 2 == skin.width();
            g = playerGeometry(!old && (id.contains("slim", Qt::CaseInsensitive) || (id.isEmpty() && (entry.contains("/slim/") || looksSlim(skin)))), old);
        } else {
            for (const auto& s : all)
                if (!s->java && g.isEmpty())
                    g = s->geometry(id);
        }
        if (g.isEmpty())
            return nullptr;
        m->materials[0].solid = shape.id.endsWith("|solid");
        addGeometry(*m, g, [](const QString&) { return 0; });
    } else if (shape.kind == Shape::BedrockBlock) {
        const int i = shape.id.section('/', 0, 0).toInt(), k = shape.id.section('/', 1).toInt();
        if (i >= all.size() || k >= all[i]->blocks().size())
            return nullptr;
        const Source::Block block = all[i]->blocks()[k];
        auto cover = [&](const QString& side) {
            QString name = block.materials.value(side);
            if (name.isEmpty())
                name = block.materials.value("*");
            for (const auto& s : all) {
                if (s->java)
                    continue;
                const QStringList files = s->terrain().value(name);
                // The very texture that was opened, when it is one of several that take turns.
                for (const QString& f : files)
                    for (const auto& q : all)
                        if (!q->java && q->own && q->texture(f) == entry)
                            return 0;
                for (const QString& f : files)
                    for (const auto& q : all)
                        if (!q->java)
                            if (const QString file = q->texture(f); !file.isEmpty())
                                return material(file, q, f.section('/', -1));
            }
            return material({}, nullptr, name.isEmpty() ? QString("Missing") : name);
        };
        QJsonObject g;
        for (const auto& s : all)
            if (!s->java && g.isEmpty() && !block.geometry.isEmpty())
                g = s->geometry(block.geometry);
        if (g.isEmpty()) {
            Box box;
            box.from = QVector3D(-8, 0, -8);
            box.to = QVector3D(8, 16, 8);
            m->parts << "Block";
            for (int s = 0; s < SideCount; ++s) {
                box.faces[size_t(s)].on = true;
                box.faces[size_t(s)].material = cover(kSides[s]);
            }
            addBox(*m, box);
        } else {
            addGeometry(*m, g, cover);
        }
    } else if (shape.kind == Shape::Java) {
        const JavaModel j = javaModel(all, shape.id);
        m->parts << shape.label;
        for (const QJsonValue& v : j.elements) {
            const QJsonObject e = v.toObject(), faces = e.value("faces").toObject();
            Box box;
            box.from = vec(e.value("from"));
            box.to = vec(e.value("to"), {16, 16, 16});
            box.place = javaTurn(e.value("rotation").toObject());
            const QVector3D a = box.from, b = box.to;
            const double plain[SideCount][4] = {{16 - b.x(), 16 - b.y(), 16 - a.x(), 16 - a.y()}, {a.x(), 16 - b.y(), b.x(), 16 - a.y()}, {16 - b.z(), 16 - b.y(), 16 - a.z(), 16 - a.y()},
                                                {a.z(), 16 - b.y(), b.z(), 16 - a.y()}, {a.x(), a.z(), b.x(), b.z()}, {a.x(), 16 - b.z(), b.x(), 16 - a.z()}};
            for (int s = 0; s < SideCount; ++s) {
                const QJsonObject f = faces.value(kSides[s]).toObject();
                if (f.isEmpty())
                    continue;
                const QString id = j.texture(f.value("texture").toString());
                Face& face = box.faces[size_t(s)];
                face.on = true;
                face.turn = ((f.value("rotation").toInt() / 90) % 4 + 4) % 4;
                const QJsonArray uv = f.value("uv").toArray();
                double* const to[4] = {&face.u1, &face.v1, &face.u2, &face.v2};
                for (int k = 0; k < 4; ++k)
                    *to[k] = (uv.size() == 4 ? uv[k].toDouble() : plain[s][k]) / 16;
                const QString file = "assets/" + id.section(':', 0, 0) + "/textures/" + id.section(':', 1);
                int got = -1;
                for (const auto& q : all)
                    if (q->java && got < 0 && !id.isEmpty())
                        if (const QString there = q->texture(file); !there.isEmpty())
                            got = material(there, q, id.section('/', -1));
                face.material = got >= 0 ? got : material({}, nullptr, "Missing");
            }
            addBox(*m, box);
        }
    } else {
        Box box;
        box.from = QVector3D(-8, 0, -8);
        box.to = QVector3D(8, 16, 8);
        for (Face& f : box.faces)
            f.on = true;
        m->parts << "Block";
        addBox(*m, box);
    }
    // An animated texture is a strip of pictures: the model shows the first.
    for (int t = 0; t < m->triangles.size(); ++t) {
        const QSize size = sizes[m->triangles[t].material], part = frames[m->triangles[t].material];
        if (size != part && !size.isEmpty())
            for (int k = 0; k < 3; ++k)
                m->uvs[t * 3 + k] *= QVector2D(float(part.width()) / float(size.width()), float(part.height()) / float(size.height()));
    }
    if (!m->finish())
        return nullptr;
    // (materials nobody wears are gone now)
    for (const Model3d::Material& mat : std::as_const(m->materials))
        entries->append(mat.maps[Model3d::Color].path);
    return entries->first() == entry ? m : nullptr;
}
