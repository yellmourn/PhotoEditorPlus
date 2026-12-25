// Reads Maya's own files: .ma (a list of commands) and .mb (the same as chunks of numbers, big-endian). Both describe nodes
// with attributes and the connections between them; what Maya works out from those when it opens a file isn't in there.
// So shapes that still depend on modeling steps come in only when the steps are ones known here (basic shapes, moved
// points, anything that leaves the shape alone); the others are left out and named.
#include "ModelImport.h"

#include <QFile>
#include <QHash>
#include <QQuaternion>
#include <QSet>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <numeric>

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Bad : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Values {
    QVector<double> numbers;
    QStringList words;
};

struct Faces {
    QVector<int> starts{0};
    QVector<int> edges; // for each corner: the edge that starts there; -1 - e = walked backwards
    QHash<int, QVector<int>> uvs; // for each set and corner: the place, -1 = none
    bool holes = false;
};

struct Node {
    QString type, name;
    QVector<int> parents; // more than one = instances
    QHash<QString, Values> attributes;
    Faces faces;

    double number(const QString& key, double usual, int i = 0) const
    {
        const auto it = attributes.constFind(key);
        return it != attributes.constEnd() && i < it->numbers.size() ? it->numbers[i] : usual;
    }
    // "t" with three numbers, or "tx", "ty", "tz".
    QVector3D three(const QString& key, float usual) const
    {
        QVector3D v;
        for (int i = 0; i < 3; ++i)
            v[i] = float(number(key + QLatin1Char("xyz"[i]), number(key, usual, i)));
        return v;
    }
    QString word(const QString& key) const { return attributes.value(key).words.value(0); }
};

// Files can be written with the long names of the attributes; the readers here only know the short ones.
QString shortened(const QString& path)
{
    static const QHash<QString, QString> names = {
        {"vrts", "vt"}, {"edge", "ed"}, {"face", "fc"}, {"pnts", "pt"}, {"normals", "n"}, {"uvSet", "uvst"}, {"uvSetPoints", "uvsp"}, {"uvSetName", "uvsn"},
        {"currentUVSet", "cuvs"}, {"visibility", "v"}, {"intermediateObject", "io"}, {"translate", "t"}, {"translateX", "tx"}, {"translateY", "ty"},
        {"translateZ", "tz"}, {"rotate", "r"}, {"rotateX", "rx"}, {"rotateY", "ry"}, {"rotateZ", "rz"}, {"scale", "s"}, {"scaleX", "sx"}, {"scaleY", "sy"},
        {"scaleZ", "sz"}, {"shear", "sh"}, {"rotatePivot", "rp"}, {"rotatePivotTranslate", "rpt"}, {"scalePivot", "sp"}, {"scalePivotTranslate", "spt"},
        {"rotateOrder", "ro"}, {"rotateAxis", "ra"}, {"jointOrient", "jo"}, {"offsetParentMatrix", "opm"}, {"inMesh", "i"}, {"inputPolymesh", "ip"},
        {"inputGeometry", "ig"}, {"tweak", "tk"}, {"vlist", "vl"}, {"vertex", "vt"}, {"transform", "txf"}, {"groupId", "gi"}, {"inputComponents", "ic"},
        {"instObjGroups", "iog"}, {"objectGroups", "og"}, {"objectGrpCompList", "gcl"}, {"objectGroupId", "gid"}, {"dagSetMembers", "dsm"},
        {"surfaceShader", "ss"}, {"outColor", "oc"}, {"outAlpha", "oa"}, {"fileTextureName", "ftn"}, {"uvTilingMode", "uvt"}, {"alphaIsLuminance", "ail"},
        {"bumpInterp", "bi"}, {"width", "w"}, {"height", "h"}, {"depth", "d"}, {"radius", "r"}, {"sectionRadius", "sr"}, {"axis", "ax"},
        {"subdivisionsWidth", "sw"}, {"subdivisionsHeight", "sh"}, {"subdivisionsDepth", "sd"}, {"subdivisionsAxis", "sa"}, {"subdivisionsCaps", "sc"},
    };
    QStringList parts = path.split('.');
    for (QString& p : parts) {
        const qsizetype at = p.indexOf('[');
        if (const auto it = names.constFind(at < 0 ? p : p.left(at)); it != names.constEnd())
            p = at < 0 ? *it : *it + p.mid(at);
    }
    return parts.join('.');
}

struct Link {
    int from = -1, to = -1;
    QString source, target; // the attributes
};

struct Scene {
    QVector<Node> nodes;
    QHash<QString, QVector<int>> byName; // last part of the name
    QVector<QPair<QString, QString>> connections; // as written
    QVector<Link> links;
    QHash<int, QVector<int>> into, outOf; // node -> links
    QStringList references;
    double angle = kPi / 180; // of the numbers for turns

    int add(const QString& type, const QString& name)
    {
        Node n;
        n.type = type;
        n.name = name;
        nodes.append(n);
        byName[name].append(int(nodes.size()) - 1);
        return int(nodes.size()) - 1;
    }

    // "name", "|group|name", ":name"; -1 = not in this file.
    int find(QString path) const
    {
        const QStringList parts = path.split('|', Qt::SkipEmptyParts);
        if (parts.isEmpty())
            return -1;
        auto clean = [](QString s) { return s.startsWith(':') ? s.mid(1) : s; };
        const QVector<int> all = byName.value(clean(parts.last()));
        if (all.size() < 2)
            return all.value(0, -1);
        for (int i : all) {
            // Every part before must be an ancestor.
            int at = i, k = int(parts.size()) - 2;
            while (k >= 0) {
                at = nodes[at].parents.value(0, -1);
                if (at < 0 || nodes[at].name != clean(parts[k]))
                    break;
                --k;
            }
            if (k < 0 && (!path.startsWith('|') || nodes[at].parents.isEmpty()))
                return i;
        }
        return all.last();
    }

    void connect()
    {
        for (const auto& c : std::as_const(connections)) {
            const int a = int(c.first.indexOf('.')), b = int(c.second.indexOf('.'));
            if (a < 1 || b < 1)
                continue;
            Link l{find(c.first.left(a)), find(c.second.left(b)), shortened(c.first.mid(a + 1)), shortened(c.second.mid(b + 1))};
            if (l.from < 0)
                continue;
            if (l.to < 0) {
                // (the first shading group is there without being made)
                if (!c.second.contains("initialShadingGroup"))
                    continue;
                l.to = add("shadingEngine", "initialShadingGroup");
            }
            links.append(l);
            into[l.to].append(int(links.size()) - 1);
            outOf[l.from].append(int(links.size()) - 1);
        }
        connections.clear();
    }
};

// Splits "uvst[0].uvsp[0:49]" into the name, and the first and last index at its end (-1 = none).
QString split(QString name, int* first, int* last)
{
    if (name.startsWith('.'))
        name.remove(0, 1);
    *first = *last = -1;
    if (!name.endsWith(']'))
        return name;
    const qsizetype at = name.lastIndexOf('[');
    const QString in = name.mid(at + 1, name.size() - at - 2);
    bool ok = false;
    const int a = in.section(':', 0, 0).toInt(&ok);
    if (at < 0 || !ok)
        return name;
    *first = a;
    *last = in.contains(':') ? in.section(':', 1, 1).toInt() : a;
    return name.left(at);
}

void store(Node& node, const QString& name, const Values& v)
{
    int first = 0, last = 0;
    const QString key = shortened(split(name, &first, &last));
    Values& to = node.attributes[key];
    if (!v.words.isEmpty())
        to.words = v.words;
    if (v.numbers.isEmpty())
        return;
    const qint64 count = std::max(1, last - first + 1);
    if (first < 0) {
        to.numbers = v.numbers;
        return;
    }
    // A part of a list.
    const qint64 width = std::max<qint64>(1, v.numbers.size() / count), at = first * width;
    if (at > 400'000'000)
        return;
    if (to.numbers.size() < at + v.numbers.size())
        to.numbers.resize(at + v.numbers.size());
    std::copy(v.numbers.begin(), v.numbers.end(), to.numbers.begin() + at);
}

// ---------------------------------------------------------------------------------------------------------------- .ma

class Ascii {
public:
    Ascii(const QByteArray& data, Scene& scene) : m_at(data.constData()), m_end(m_at + data.size()), m_scene(scene) {}

    void read()
    {
        while (command()) {
        }
    }

private:
    const char* m_at;
    const char* m_end;
    Scene& m_scene;
    int m_node = -1; // the one setAttr writes to

    // One piece of a command.
    enum Kind { End, Word, Text, Semicolon };
    const char* m_piece = nullptr;
    qsizetype m_length = 0;
    QByteArray m_text;

    Kind next()
    {
        while (m_at < m_end) {
            const char c = *m_at;
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '+' ) {
                ++m_at;
                continue;
            }
            if (c == '/' && m_at + 1 < m_end && m_at[1] == '/') {
                while (m_at < m_end && *m_at != '\n')
                    ++m_at;
                continue;
            }
            if (c == ';') {
                ++m_at;
                return Semicolon;
            }
            if (c == '"') {
                m_text.clear();
                for (++m_at; m_at < m_end && *m_at != '"'; ++m_at) {
                    if (*m_at == '\\' && m_at + 1 < m_end) {
                        ++m_at;
                        m_text += *m_at == 'n' ? '\n' : *m_at == 't' ? '\t' : *m_at;
                    } else {
                        m_text += *m_at;
                    }
                }
                ++m_at;
                return Text;
            }
            m_piece = m_at;
            while (m_at < m_end && *m_at != ' ' && *m_at != '\t' && *m_at != '\n' && *m_at != '\r' && *m_at != ';' && *m_at != '"')
                ++m_at;
            m_length = m_at - m_piece;
            return Word;
        }
        return End;
    }
    QByteArrayView piece() const { return QByteArrayView(m_piece, m_length); }

    double number(bool* ok = nullptr) const
    {
        // Whole numbers are what big meshes are made of.
        const char* p = m_piece;
        const char* e = p + m_length;
        const bool minus = p < e && *p == '-';
        if (minus)
            ++p;
        if (e - p > 0 && e - p < 10) {
            int v = 0;
            const char* q = p;
            for (; q < e && *q >= '0' && *q <= '9'; ++q)
                v = v * 10 + (*q - '0');
            if (q == e) {
                if (ok)
                    *ok = true;
                return minus ? -v : v;
            }
        }
        return QByteArray::fromRawData(m_piece, m_length).toDouble(ok);
    }

    void skip()
    {
        for (Kind k = next(); k != Semicolon && k != End; k = next()) {
        }
    }

    // The flags with their values, and what is left over. Flags in `alone` have no value.
    QHash<QString, QString> arguments(const QSet<QString>& alone, QStringList* rest)
    {
        QHash<QString, QString> flags;
        QString open;
        for (Kind k = next(); k != Semicolon && k != End; k = next()) {
            const QString s = k == Text ? QString::fromUtf8(m_text) : QString::fromLatin1(piece());
            if (k == Word && s.size() > 1 && s[0] == '-' && s[1].isLetter()) {
                open = s.mid(1);
                flags[open] = QString();
                if (alone.contains(open))
                    open.clear();
            } else if (!open.isEmpty()) {
                flags[open] = s;
                open.clear();
            } else {
                rest->append(s);
            }
        }
        return flags;
    }

    bool command()
    {
        const Kind k = next();
        if (k == End)
            return false;
        if (k == Semicolon)
            return true;
        const QByteArray name = k == Word ? piece().toByteArray() : QByteArray();
        QStringList rest;
        if (name == "setAttr") {
            setAttr();
        } else if (name == "createNode") {
            const auto flags = arguments({"s", "shared", "ss", "skipSelect"}, &rest);
            QString parent = flags.contains("p") ? flags["p"] : flags.value("parent");
            const int above = parent.isEmpty() ? -1 : m_scene.find(parent);
            m_node = m_scene.add(rest.value(0), (flags.contains("n") ? flags["n"] : flags.value("name")).section('|', -1));
            if (above >= 0)
                m_scene.nodes[m_node].parents.append(above);
        } else if (name == "select") {
            const auto flags = arguments({"ne", "noExpand", "r", "replace"}, &rest);
            m_node = m_scene.find(rest.value(0));
            if (m_node < 0 && !rest.isEmpty())
                m_node = m_scene.add(QString(), rest[0].startsWith(':') ? rest[0].mid(1) : rest[0]);
        } else if (name == "connectAttr") {
            arguments({"na", "nextAvailable", "f", "force"}, &rest);
            if (rest.size() >= 2)
                m_scene.connections.append({rest[0], rest[1]});
        } else if (name == "parent") {
            const auto flags = arguments({"s", "shape", "nc", "noConnections", "r", "relative", "add", "addObject"}, &rest);
            const int child = m_scene.find(rest.value(0)), above = m_scene.find(rest.value(1));
            if (child >= 0 && above >= 0 && (flags.contains("add") || flags.contains("addObject")))
                m_scene.nodes[child].parents.append(above);
        } else if (name == "currentUnit") {
            const auto flags = arguments({}, &rest);
            if (flags.value("a").startsWith("rad") || flags.value("angle").startsWith("rad"))
                m_scene.angle = 1;
        } else if (name == "file") {
            arguments({"r", "reference"}, &rest);
            if (!rest.isEmpty() && !m_scene.references.contains(rest.last()))
                m_scene.references << rest.last();
        } else {
            skip();
        }
        return true;
    }

    void setAttr()
    {
        Kind k = next();
        for (; k == Word; k = next()) {
            // (flags before the name; only these stand alone)
            if (piece() != "-av" && piece() != "-alteredValue" && piece() != "-type")
                next();
        }
        if (k != Text)
            return k == End || k == Semicolon ? void() : skip();
        QString name = QString::fromUtf8(m_text);
        int node = m_node;
        if (const qsizetype dot = name.indexOf('.'); dot > 0) {
            node = m_scene.find(name.left(dot));
            name = name.mid(dot);
        }
        if (node < 0)
            return skip();
        Values v;
        bool faces = false;
        for (k = next(); k != Semicolon && k != End; k = next()) {
            if (k == Text) {
                v.words << QString::fromUtf8(m_text);
                continue;
            }
            const char c = *m_piece;
            if (c == '-' && m_length > 1 && std::isalpha(static_cast<unsigned char>(m_piece[1])) && m_piece[1] != 'i' && m_piece[1] != 'n') {
                const bool type = piece() == "-type";
                k = next();
                if (type && k == Text && m_text == "polyFaces") {
                    faces = true;
                    break;
                }
                continue;
            }
            bool ok = false;
            const double d = number(&ok);
            if (ok)
                v.numbers << d;
            else if (const auto w = piece(); w == "yes" || w == "on" || w == "true")
                v.numbers << 1;
            else if (w == "no" || w == "off" || w == "false")
                v.numbers << 0;
        }
        if (faces)
            polyFaces(m_scene.nodes[node].faces);
        else
            store(m_scene.nodes[node], name, v);
    }

    void polyFaces(Faces& f)
    {
        auto whole = [&] {
            if (next() != Word)
                throw Bad("its faces are damaged");
            return int(number());
        };
        for (Kind k = next(); k != Semicolon && k != End; k = next()) {
            const auto w = k == Word ? piece() : QByteArrayView();
            if (w == "f") {
                const int n = whole();
                for (int i = 0; i < n; ++i)
                    f.edges << whole();
                f.starts << int(f.edges.size());
            } else if (w == "mu") {
                const int set = whole(), n = whole();
                QVector<int>& to = f.uvs[set];
                const int from = f.starts.value(f.starts.size() - 2);
                const int size = int(f.edges.size()) - from;
                for (int i = 0; i < n; ++i) {
                    const int at = whole();
                    if (i < size) {
                        to.resize(std::max<qsizetype>(to.size(), from), -1);
                        to << at;
                    }
                }
            } else if (w == "h" || w == "fc" || w == "mf") {
                f.holes = f.holes || w == "h";
                for (int n = whole(); n > 0; --n)
                    whole();
            } else if (w == "mc") {
                whole();
                for (int n = whole(); n > 0; --n)
                    whole();
            }
        }
    }
};

// ---------------------------------------------------------------------------------------------------------------- .mb

class Binary {
public:
    Binary(const QByteArray& data, Scene& scene) : m_data(data), m_scene(scene), m_wide(data.startsWith("FOR8")) {}

    void read()
    {
        const qint64 head = m_wide ? 16 : 8;
        if (m_data.mid(head, 4) != "Maya")
            throw Bad("it isn't a Maya scene");
        m_scene.angle = 1;
        for (const Chunk& c : inside(head + 4, m_data.size())) {
            if (!c.group)
                continue;
            if (c.kind == "HEAD")
                header(c);
            else if (c.kind == "CONN" || c.kind == "CONS")
                connections(c);
            else if (c.kind == "SLCT")
                select(c);
            else
                node(c);
        }
    }

private:
    struct Chunk {
        QByteArray tag, kind;
        qint64 from = 0, to = 0;
        bool group = false;
    };
    const QByteArray& m_data;
    Scene& m_scene;
    bool m_wide;
    int m_version = 0;

    quint32 u32(qint64 at) const
    {
        if (at < 0 || at + 4 > m_data.size())
            throw Bad("it ends too early");
        return qFromBigEndian<quint32>(m_data.constData() + at);
    }
    template <class T> T value(qint64 at) const { return qFromBigEndian<T>(m_data.constData() + at); }

    QVector<Chunk> inside(qint64 at, qint64 end) const
    {
        QVector<Chunk> list;
        const qint64 head = m_wide ? 16 : 8, round = m_wide ? 8 : 4;
        while (at + head <= end) {
            Chunk c;
            c.tag = m_data.mid(at, 4);
            const quint64 size = m_wide ? value<quint64>(at + 8) : u32(at + 4);
            c.from = at + head;
            if (size > quint64(end - c.from))
                break; // (the file ends too early: what came before is good)
            c.to = c.from + qint64(size);
            const QByteArray three = c.tag.left(3);
            c.group = (three == "FOR" || three == "LIS" || three == "CAT" || three == "PRO") && size >= 4;
            at = c.from + ((qint64(size) + round - 1) & ~(round - 1));
            if (c.group) {
                c.kind = m_data.mid(c.from, 4);
                c.from += 4;
            }
            list.append(c);
        }
        return list;
    }

    QString text(qint64* at, qint64 end) const
    {
        const void* zero = *at < end ? std::memchr(m_data.constData() + *at, 0, size_t(end - *at)) : nullptr;
        const qint64 stop = zero ? static_cast<const char*>(zero) - m_data.constData() : end;
        const QString s = QString::fromUtf8(m_data.constData() + *at, std::max<qint64>(0, stop - *at));
        *at = stop + 1;
        return s;
    }

    void header(const Chunk& h)
    {
        for (const Chunk& c : inside(h.from, h.to)) {
            qint64 at = c.from;
            if (c.tag == "VERS")
                m_version = text(&at, c.to).left(4).toInt();
            else if (c.tag == "FREF" || c.tag == "RFRN") {
                QString last;
                while (at < c.to)
                    if (const QString s = text(&at, c.to); !s.isEmpty())
                        last = s;
                if (!last.isEmpty() && !m_scene.references.contains(last))
                    m_scene.references << last;
            }
        }
    }

    void connections(const Chunk& g)
    {
        for (const Chunk& c : inside(g.from, g.to)) {
            if (c.group) {
                connections(c);
            } else if (c.tag == "CWFL") {
                qint64 at = c.from + 1;
                const QString from = text(&at, c.to);
                m_scene.connections.append({from, text(&at, c.to)});
            }
        }
    }

    void select(const Chunk& g)
    {
        int node = -1;
        for (const Chunk& c : inside(g.from, g.to)) {
            if (c.group)
                continue;
            if (c.tag == "SLCT") {
                qint64 at = c.from;
                const QString name = text(&at, c.to);
                node = m_scene.find(name);
                if (node < 0)
                    node = m_scene.add(QString(), name.startsWith(':') ? name.mid(1) : name);
            } else if (node >= 0) {
                attribute(node, c);
            }
        }
    }

    static QString typeOf(const QByteArray& kind, const QString& name)
    {
        static const QHash<QByteArray, QString> known = {
            {"XFRM", "transform"}, {"JOIN", "joint"}, {"DMSH", "mesh"}, {"SHAD", "shadingEngine"}, {"RLAM", "lambert"}, {"RBLN", "blinn"},
            {"PCUB", "polyCube"}, {"TGEO", "transformGeometry"}, {"GRPP", "groupParts"}, {"GPID", "groupId"}, {"FSCL", "skinCluster"},
            {"FMPT", "tweak"}, {"OBST", "objectSet"}, {"NCRV", "nurbsCurve"}, {"NSRF", "nurbsSurface"},
        };
        if (known.contains(kind))
            return known[kind];
        // Nodes keep the name of their type unless somebody renamed them: "polySphere1", "file12".
        QString s = name.section(':', -1);
        while (!s.isEmpty() && s.back().isDigit())
            s.chop(1);
        if (s.endsWith("Shape"))
            s.chop(5);
        return s;
    }

    void node(const Chunk& g)
    {
        const QVector<Chunk> list = inside(g.from, g.to);
        if (list.isEmpty() || list[0].tag != "CREA" || list[0].to - list[0].from < 2)
            return;
        const Chunk& c = list[0];
        qint64 at = c.from + 1;
        const qint64 end = c.to - (m_version >= 2016 && c.to - c.from > 17 ? 16 : 0); // (the last 16 bytes are its number)
        const QString name = text(&at, end), parent = at < end ? text(&at, end) : QString();
        const int above = parent.isEmpty() ? -1 : m_scene.find(parent);
        const QString own = name.section('|', -1);
        const int node = m_scene.add(typeOf(g.kind, own), own);
        if (above >= 0)
            m_scene.nodes[node].parents.append(above);
        for (qsizetype i = 1; i < list.size(); ++i)
            if (!list[i].group && list[i].tag != "ATTR")
                attribute(node, list[i]);
    }

    void attribute(int node, const Chunk& c)
    {
        qint64 at = c.from;
        const QString name = text(&at, c.to);
        ++at; // (a byte of flags)
        if (name.isEmpty() || at > c.to)
            return;
        const qint64 size = c.to - at;
        Node& n = m_scene.nodes[node];
        Values v;
        if (c.tag == "MESH") {
            mesh(n, name, at, c.to);
            return;
        }
        if (c.tag == "STR ") {
            v.words << text(&at, c.to);
        } else if (c.tag == "CMP#") {
            // Parts of a shape: kind, how many ranges, the ranges.
            const quint32 kinds = u32(at);
            at += 4;
            for (quint32 k = 0; k < kinds && at + 8 <= c.to; ++k) {
                const bool faces = m_data.mid(at, 4) == "CMDF";
                const quint32 count = u32(at + 4);
                at += 8;
                for (quint32 i = 0; i < count && at + 8 <= c.to; ++i, at += 8)
                    if (faces)
                        v.words << (value<qint32>(at) < 0 ? QStringLiteral("f[*]") : QStringLiteral("f[%1:%2]").arg(u32(at)).arg(u32(at + 4)));
            }
        } else {
            const QByteArray three = c.tag.left(3);
            qint64 from = at;
            if (c.tag.endsWith('#'))
                from += 4; // (how many)
            auto all = [&](auto zero) {
                using T = decltype(zero);
                if ((c.to - from) % qint64(sizeof(T)))
                    return;
                for (qint64 p = from; p + qint64(sizeof(T)) <= c.to; p += sizeof(T))
                    v.numbers << double(value<T>(p));
            };
            if (three == "DBL" || c.tag == "MATR")
                all(double(0));
            else if (three == "FLT")
                all(float(0));
            else if (three == "INT" || three == "I32")
                all(qint32(0));
            else if (three == "SHR")
                all(qint16(0));
            else if (three == "BYT" || (c.tag == "FLGS" && size == 1))
                all(qint8(0));
            else
                return;
        }
        store(n, name, v);
    }

    // Points, edges (top bit = hard), corners (top bit = walked backwards, the next two = last of its face), normals, and
    // sets of texture places.
    void mesh(Node& n, const QString& name, qint64 at, qint64 end)
    {
        auto count = [&](qint64 size) {
            const quint32 c = u32(at);
            at += 4;
            if (qint64(c) * size > end - at)
                throw Bad("a shape in it is damaged");
            return qint64(c);
        };
        Values points, edges;
        qint64 c = count(4);
        for (; c > 0; --c, at += 4)
            points.numbers << double(value<float>(at));
        for (c = count(4) / 2; c > 0; --c, at += 8) {
            const quint32 a = u32(at);
            edges.numbers << (a & 0x7fffffffu) << (u32(at + 4) & 0x7fffffffu) << (a >> 31 ? 0 : 1);
        }
        Faces f;
        const qint64 corners = count(4);
        for (c = 0; c < corners; ++c, at += 4) {
            const quint32 e = u32(at);
            const int edge = int(e & 0x1fffffffu);
            f.edges << (e >> 31 ? -1 - edge : edge);
            if (((e >> 29) & 3) == 3)
                f.starts << int(f.edges.size());
        }
        c = count(4);
        at += c * 4;
        if (c) {
            c = count(4);
            at += c * 4;
        }
        const quint32 sets = u32(at);
        at += 4;
        for (quint32 s = 0; s < sets && at + 8 < end; ++s) {
            at += 4;
            Values title, places;
            title.words << text(&at, end);
            for (c = count(4); c > 0; --c, at += 4)
                places.numbers << double(value<float>(at));
            c = count(4);
            QVector<int>& to = f.uvs[int(s)];
            for (; c > 0; --c, at += 4)
                to << value<qint32>(at);
            n.attributes[QStringLiteral("uvst[%1].uvsn").arg(s)] = title;
            n.attributes[QStringLiteral("uvst[%1].uvsp").arg(s)] = places;
        }
        if (name == "o")
            n.attributes.remove("pt"); // (this shape has them in it already)
        n.attributes["vt"] = points;
        n.attributes["ed"] = edges;
        n.faces = f;
        n.attributes["mbShape"].numbers = {1};
    }
};

// ---------------------------------------------------------------------------------------------------------------- shapes

struct Shape {
    PolyMesh mesh;
    QVector<int> edges; // for each corner, without direction; empty = shapes made here
    QVector<bool> soft;
    QString set; // the set the texture places are from
};

// Steps that leave the shape as it is, or nearly.
bool harmless(const QString& type)
{
    static const QSet<QString> list = {
        "groupParts", "tweak", "skinCluster", "blendShape", "ffd", "cluster", "softMod", "wire", "wrap", "sculpt", "deltaMush", "nonLinear",
        "tension", "proximityWrap", "shrinkWrap", "jiggle", "morph", "solidify", "polyTweak", "transformGeometry", "polyTweakUV", "polyMapCut",
        "polyMapSew", "polyMapSewMove", "polyMapDel", "polySoftEdge", "polyNormal", "polyNormalizeUV", "polyPlanarProj", "polyAutoProj",
        "polyCylProj", "polySphProj", "polyProj", "polyLayoutUV", "polyFlipUV", "polyMoveUV", "polyMoveFacetUV", "polyPinUV", "polyCopyUV",
        "polyColorPerVertex", "polyColorMod", "polyColorDel", "createColorSet", "deleteColorSet", "createUVSet", "deleteUVSet",
        "polyNormalPerVertex", "polyFlipEdge", "polyTransfer", "polyContourProj", "polyCrease", "polyCreaseEdge", "polyBlindData", "polyHoleFace",
        "polyOptUvs", "polyForceUV", "polyStraightenUVBorder", "unfold3DUnfold", "u3dUnfold", "u3dLayout", "u3dOptimize", "Unfold3DUnfold", "polyIterOnPoly",
    };
    return list.contains(type) || type.startsWith("u3d", Qt::CaseInsensitive);
}

bool changesPlaces(const QString& type)
{
    return type.contains("UV") || type.contains("Proj") || type.startsWith("polyMap") || type.startsWith("u3d", Qt::CaseInsensitive);
}

void grid(PolyMesh& m, int across, int up, const std::function<int(int, int)>& point, const std::function<QVector2D(int, int)>& place)
{
    for (int y = 0; y < up; ++y)
        for (int x = 0; x < across; ++x) {
            const int c[4][2] = {{x, y}, {x + 1, y}, {x + 1, y + 1}, {x, y + 1}};
            for (const auto& p : c) {
                const int at = point(p[0], p[1]);
                // (rows at a tip are one point: a triangle)
                if (m.corners.size() > m.starts.last() && (m.corners.last() == at || m.corners[m.starts.last()] == at))
                    continue;
                m.corners << at;
                m.uvs << place(p[0], p[1]);
            }
            m.starts << int(m.corners.size());
        }
}

// The basic shapes, with their points in the same order as in Maya (later steps move them by number).
bool basic(const Node& n, Shape* out)
{
    PolyMesh& m = out->mesh;
    m = PolyMesh();
    m.starts << 0;
    m.smoothAngle = 30;
    auto count = [&](const char* key, int usual, int least) { return int(std::clamp(n.number(QLatin1String(key), usual), double(least), 2000.0)); };
    QVector3D axis = n.three("ax", 0);
    if (axis.isNull())
        axis = QVector3D(0, 1, 0);
    const float w = float(n.number("w", 1)), h = float(n.number("h", n.type == "polyPlane" ? 1 : n.type == "polyCube" ? 1 : 2));
    const float r = float(n.number("r", 1));
    auto ring = [&](int k, int around) { return -2 * kPi * (k + 1) / around; };
    if (n.type == "polyPlane") {
        const int sw = count("sw", 10, 1), sh = count("sh", 10, 1);
        for (int y = 0; y <= sh; ++y)
            for (int x = 0; x <= sw; ++x)
                m.points << QVector3D((float(x) / sw - 0.5f) * w, 0, (0.5f - float(y) / sh) * h);
        grid(m, sw, sh, [&](int x, int y) { return y * (sw + 1) + x; }, [&](int x, int y) { return QVector2D(float(x) / sw, 1 - float(y) / sh); });
    } else if (n.type == "polyCube") {
        const int sw = count("sw", 1, 1), sh = count("sh", 1, 1), sd = count("sd", 1, 1);
        const float d = float(n.number("d", 1));
        // Rows of points up the front, over the top, down the back and along the bottom; then the insides of the two ends.
        const int rows = 2 * (sh + sd);
        for (int y = 0; y < rows; ++y)
            for (int x = 0; x <= sw; ++x) {
                const float px = float(x) / sw - 0.5f;
                float py = 0, pz = 0;
                if (y < sh)
                    py = float(y) / sh - 0.5f, pz = 0.5f;
                else if (y < sh + sd)
                    py = 0.5f, pz = 0.5f - float(y - sh) / sd;
                else if (y < 2 * sh + sd)
                    py = 0.5f - float(y - sh - sd) / sh, pz = -0.5f;
                else
                    py = -0.5f, pz = float(y - 2 * sh - sd) / sd - 0.5f;
                m.points << QVector3D(px * w, py * h, pz * d);
            }
        auto at = [&](int x, int y) { return (y % rows) * (sw + 1) + x; };
        // The usual cross: 3/8 wide to the left, each side a quarter.
        grid(m, sw, rows, at, [&](int x, int y) {
            float v = 0;
            if (y <= sh)
                v = float(y) / sh;
            else if (y <= sh + sd)
                v = 1 + float(y - sh) / sd;
            else if (y <= 2 * sh + sd)
                v = 2 + float(y - sh - sd) / sh;
            else
                v = 3 + float(y - 2 * sh - sd) / sd;
            return QVector2D(0.375f + 0.25f * float(x) / sw, 1 - 0.25f * v);
        });
        for (int side = 0; side < 2; ++side) {
            // Right end from front to back, left end from back to front.
            const int x = side ? 0 : sw;
            const int first = int(m.points.size());
            for (int y = 1; y < sh; ++y)
                for (int z = 1; z < sd; ++z) {
                    const float pz = side ? float(z) / sd - 0.5f : 0.5f - float(z) / sd;
                    m.points << QVector3D((side ? -0.5f : 0.5f) * w, (float(y) / sh - 0.5f) * h, pz * d);
                }
            grid(m, sd, sh, [&](int z, int y) {
                     const int back = side ? sd - z : z; // from the front
                     if (y == 0)
                         return at(x, back == 0 ? 0 : 2 * sh + 2 * sd - back);
                     if (y == sh)
                         return at(x, sh + back);
                     if (back == 0)
                         return at(x, y);
                     if (back == sd)
                         return at(x, 2 * sh + sd - y);
                     return first + (y - 1) * (sd - 1) + z - 1;
                 },
                 [&](int z, int y) { return QVector2D((side ? 0.125f : 0.625f) + 0.25f * float(z) / sd, 1 - 0.25f * float(y) / sh); });
        }
    } else if (n.type == "polySphere") {
        const int sa = count("sa", 20, 3), sh = count("sh", 20, 2);
        for (int y = 1; y < sh; ++y)
            for (int x = 0; x < sa; ++x) {
                const double t = kPi * y / sh, a = ring(x, sa);
                m.points << QVector3D(float(r * std::sin(t) * std::cos(a)), float(-r * std::cos(t)), float(r * std::sin(t) * std::sin(a)));
            }
        const int low = int(m.points.size());
        m.points << QVector3D(0, -r, 0) << QVector3D(0, r, 0);
        auto at = [&](int x, int y) { return y == 0 ? low : y == sh ? low + 1 : (y - 1) * sa + x % sa; };
        auto place = [&](int x, int y) { return QVector2D(float(x) / sa, 1 - float(y) / sh); };
        grid(m, sa, sh - 2, [&](int x, int y) { return at(x, y + 1); }, [&](int x, int y) { return place(x, y + 1); });
        grid(m, sa, 1, at, place);
        grid(m, sa, 1, [&](int x, int y) { return at(x, y + sh - 1); }, [&](int x, int y) { return place(x, y + sh - 1); });
    } else if (n.type == "polyCylinder" || n.type == "polyCone") {
        const bool cone = n.type == "polyCone";
        const int sa = count("sa", 20, 3), sh = count("sh", 1, 1);
        for (int y = 0; y <= sh - (cone ? 1 : 0); ++y)
            for (int x = 0; x < sa; ++x) {
                const double a = ring(x, sa), at = cone ? r * (1 - double(y) / sh) : r;
                m.points << QVector3D(float(at * std::cos(a)), (float(y) / sh - 0.5f) * h, float(at * std::sin(a)));
            }
        const int tip = int(m.points.size());
        if (cone)
            m.points << QVector3D(0, h / 2, 0);
        grid(m, sa, sh, [&](int x, int y) { return cone && y == sh ? tip : y * sa + x % sa; },
             [&](int x, int y) { return QVector2D(0.375f + 0.25f * float(x) / sa, 0.6875f - 0.375f * float(y) / sh); });
        // The ends.
        for (int end = 0; end < (cone ? 1 : 2); ++end) {
            const int row = end ? sh * sa : 0;
            const QVector2D middle(0.5f, end ? 0.15625f : 0.84375f);
            const bool center = n.number("sc", cone ? 0 : 1) > 0;
            const int mid = int(m.points.size());
            if (center)
                m.points << QVector3D(0, end ? h / 2 : -h / 2, 0);
            auto edge = [&](int k) { return middle + QVector2D(float(std::cos(ring(k, sa))), float(std::sin(ring(k, sa)))) * 0.15625f; };
            for (int k = 0; k < (center ? sa : 1); ++k) {
                for (int j = 0; j < (center ? 2 : sa); ++j) {
                    const int i = end ? (k + j) % sa : (2 * sa - k - j) % sa;
                    m.corners << row + i;
                    m.uvs << edge(i);
                }
                if (center) {
                    m.corners << mid;
                    m.uvs << middle;
                }
                m.starts << int(m.corners.size());
            }
        }
    } else if (n.type == "polyTorus") {
        const int sa = count("sa", 20, 3), sh = count("sh", 20, 3);
        const double tube = n.number("sr", 0.5);
        for (int y = 0; y < sh; ++y)
            for (int x = 0; x < sa; ++x) {
                const double a = ring(x, sa), b = kPi + 2 * kPi * y / sh, at = r + tube * std::cos(b);
                m.points << QVector3D(float(at * std::cos(a)), float(-tube * std::sin(b)), float(at * std::sin(a)));
            }
        grid(m, sa, sh, [&](int x, int y) { return ((sh - y) % sh) * sa + x % sa; }, [&](int x, int y) { return QVector2D(float(x) / sa, float(y) / sh); });
    } else {
        return false;
    }
    if (!qFuzzyCompare(axis.normalized(), QVector3D(0, 1, 0))) {
        const QQuaternion q = QQuaternion::rotationTo(QVector3D(0, 1, 0), axis.normalized());
        for (QVector3D& p : m.points)
            p = q.rotatedVector(p);
    }
    return true;
}

QMatrix4x4 matrix(const QVector<double>& v)
{
    QMatrix4x4 m;
    if (v.size() >= 16)
        for (int i = 0; i < 16; ++i)
            m(i % 4, i / 4) = float(v[i]);
    return m;
}

class Builder {
public:
    Builder(Scene& scene, Model3d& model) : s(scene), m_model(model) {}

    void run()
    {
        for (int i = 0; i < s.nodes.size(); ++i) {
            const Node& n = s.nodes[i];
            if (n.type == "nurbsSurface" || n.type == "subdiv")
                m_smooth = true;
            if (n.type != "mesh" || n.number("io", 0) || !n.number("v", 1))
                continue;
            m_steps.clear();
            m_own.clear();
            m_places = false;
            Shape shape;
            if (!follow(i, &shape, 0)) {
                if (!m_steps.isEmpty())
                    m_undone << owner(i);
                continue;
            }
            if (m_places)
                m_movedPlaces << owner(i);
            const int count = int(std::max<qsizetype>(1, n.parents.size()));
            for (int k = 0; k < count; ++k) {
                bool shown = true;
                const QMatrix4x4 at = n.parents.isEmpty() ? QMatrix4x4() : world(n.parents[k], &shown, 0);
                if (!shown)
                    continue;
                materials(i, k, shape.mesh);
                m_model.parts << s.nodes[n.parents.value(k, i)].name.section(':', -1);
                shape.mesh.addTo(m_model, at, int(m_model.parts.size()) - 1);
            }
        }
        notes();
    }

private:
    Scene& s;
    Model3d& m_model;
    QStringList m_undone, m_movedPlaces;
    QStringList m_steps;
    QHash<int, int> m_materials; // shading group -> material
    bool m_places = false, m_smooth = false;

    QString owner(int shape) const { return s.nodes[s.nodes[shape].parents.value(0, shape)].name.section(':', -1); }

    static QString listed(const QStringList& l) { return l.mid(0, 6).join(", ") + (l.size() > 6 ? QStringLiteral(" and %1 more").arg(l.size() - 6) : QString()); }

    void notes()
    {
        if (!m_undone.isEmpty())
            m_model.needsWhy << QStringLiteral("These objects still depend on modeling steps that only Maya can carry out: %1. In Maya, choose "
                                               "Edit > Delete All by Type > History, save the scene and open it again.").arg(listed(m_undone));
        if (!m_movedPlaces.isEmpty())
            m_model.notes << QStringLiteral("The texture layout of these objects may differ from Maya, because it was changed in steps that are still "
                                            "in their history: %1.").arg(listed(m_movedPlaces));
        if (m_smooth)
            m_model.needsWhy << QStringLiteral("NURBS and subdivision surfaces were left out. In Maya, turn them into polygons first (Modify > Convert).");
        if (!s.references.isEmpty()) {
            QStringList files;
            for (const QString& f : std::as_const(s.references))
                files << f.section('/', -1);
            m_model.notes << QStringLiteral("This scene brings in other files that were left out: %1.").arg(listed(files));
        }
    }

    // The shape of node i, from its own data or the steps before it.
    bool follow(int i, Shape* out, int depth)
    {
        if (i < 0 || depth > 400)
            return false;
        const Node& n = s.nodes[i];
        if (n.type.startsWith("poly") && basic(n, out))
            return true;
        const bool own = n.type == "mesh" && n.faces.starts.size() > 1 && !n.attributes["vt"].numbers.isEmpty();
        int before = -1;
        for (int l : s.into.value(i)) {
            const QString& t = s.links[l].target;
            const QString last = t.section('.', -1);
            if (last == "i" || last == "ip" || last == "ig"
                || (last.startsWith("ip[") && !t.contains('.'))) {
                before = s.links[l].from;
                break;
            }
        }
        // (a mesh with steps before it keeps an old copy at most; without a way to follow them that is still the best there is)
        if (n.type == "mesh" && before >= 0) {
            Shape made;
            if (follow(before, &made, depth + 1)) {
                *out = made;
                tweak(n, "pt", out);
                finish(out);
                return true;
            }
            if (!own)
                return false;
        }
        if (own) {
            m_steps.clear();
            stored(n, out);
            finish(out);
            return true;
        }
        if (n.type == "mesh")
            return false;
        if (!harmless(n.type) || !follow(before, out, depth + 1)) {
            m_steps << n.type;
            return false;
        }
        m_places = m_places || changesPlaces(n.type);
        if (n.type == "polyTweak")
            tweak(n, "tk", out);
        else if (n.type == "tweak")
            tweak(n, "vl[0].vt", out);
        else if (n.type == "transformGeometry") {
            const QMatrix4x4 m = matrix(n.attributes.value("txf").numbers);
            for (QVector3D& p : out->mesh.points)
                p = m.map(p);
        }
        finish(out);
        return true;
    }

    static void tweak(const Node& n, const QString& key, Shape* out)
    {
        const auto it = n.attributes.constFind(key);
        if (it == n.attributes.constEnd())
            return;
        QVector<QVector3D>& p = out->mesh.points;
        for (qsizetype i = 0; i < p.size() && 3 * i + 2 < it->numbers.size(); ++i)
            p[i] += QVector3D(float(it->numbers[3 * i]), float(it->numbers[3 * i + 1]), float(it->numbers[3 * i + 2]));
    }

    void stored(const Node& n, Shape* out)
    {
        PolyMesh& m = out->mesh;
        m = PolyMesh();
        const QVector<double>& p = n.attributes["vt"].numbers;
        for (qsizetype i = 0; i + 2 < p.size(); i += 3)
            m.points << QVector3D(float(p[i]), float(p[i + 1]), float(p[i + 2]));
        tweak(n, "pt", out);
        const QVector<double>& e = n.attributes["ed"].numbers;
        const qsizetype edges = e.size() / 3;
        out->soft.resize(edges);
        for (qsizetype i = 0; i < edges; ++i)
            out->soft[i] = e[3 * i + 2] != 0;
        m.starts = n.faces.starts;
        m.corners.reserve(n.faces.edges.size());
        out->edges.reserve(n.faces.edges.size());
        for (int k : n.faces.edges) {
            const qint64 at = k < 0 ? -1 - qint64(k) : k;
            const bool ok = at < edges;
            m.corners << (ok ? int(e[3 * at + (k < 0 ? 1 : 0)]) : -1);
            out->edges << (ok ? int(at) : -1);
        }
        // The set in use, else the first with something in it.
        const QString current = n.word("cuvs");
        int set = -1;
        QList<int> sets = n.faces.uvs.keys();
        std::sort(sets.begin(), sets.end());
        for (int k : std::as_const(sets))
            if (set < 0 || (!current.isEmpty() && n.word(QStringLiteral("uvst[%1].uvsn").arg(k)) == current))
                set = k;
        const QVector<double> uv = n.attributes.value(QStringLiteral("uvst[%1].uvsp").arg(set)).numbers;
        const QVector<int> at = n.faces.uvs.value(set);
        if (set >= 0 && !uv.isEmpty()) {
            m.uvs.resize(m.corners.size());
            for (qsizetype i = 0; i < m.corners.size(); ++i) {
                const qint64 k = i < at.size() ? at[i] : -1;
                if (k >= 0 && 2 * k + 1 < uv.size())
                    m.uvs[i] = QVector2D(float(uv[2 * k]), 1 - float(uv[2 * k + 1]));
            }
        }
        // Normals somebody set by hand; 1e20 = not this one.
        const QVector<double> own = n.attributes.value("n").numbers;
        if (own.size() == m.corners.size() * 3)
            for (qsizetype i = 0; i < own.size(); i += 3)
                m_own << (own[i] < 1e19 ? QVector3D(float(own[i]), float(own[i + 1]), float(own[i + 2])) : QVector3D());
        else
            m_own.clear();
    }

    QVector<QVector3D> m_own;

    // Normals from the hard and soft edges.
    void finish(Shape* out)
    {
        PolyMesh& m = out->mesh;
        if (out->edges.size() != m.corners.size())
            return;
        const int corners = int(m.corners.size());
        QVector<int> same(corners);
        std::iota(same.begin(), same.end(), 0);
        auto root = [&](int i) {
            while (same[i] != i)
                i = same[i] = same[same[i]];
            return i;
        };
        auto after = [&](int c, int f) { return c + 1 < m.starts[f + 1] ? c + 1 : m.starts[f]; };
        QVector<QPair<int, int>> used(out->soft.size(), {-1, -1}); // the two ends of an edge in the face that had it first
        QVector<QVector3D> sum(corners);
        for (int f = 0; f < m.faces(); ++f) {
            const int a = m.starts[f], b = m.starts[f + 1];
            if (b - a < 3 || std::any_of(m.corners.begin() + a, m.corners.begin() + b, [&](int c) { return c < 0 || c >= m.points.size(); }))
                continue;
            QVector3D n;
            const QVector3D o = m.points[m.corners[a]];
            for (int c = a; c < b; ++c)
                n += QVector3D::crossProduct(m.points[m.corners[c]] - o, m.points[m.corners[after(c, f)]] - o);
            for (int c = a; c < b; ++c) {
                sum[c] = n;
                const int e = out->edges[c];
                if (e < 0 || !out->soft[e])
                    continue;
                const int d = after(c, f);
                if (used[e].first < 0) {
                    used[e] = {c, d};
                    continue;
                }
                const bool turned = m.corners[used[e].first] != m.corners[c];
                same[root(turned ? used[e].second : used[e].first)] = root(c);
                same[root(turned ? used[e].first : used[e].second)] = root(d);
            }
        }
        QVector<QVector3D> all(corners);
        for (int c = 0; c < corners; ++c)
            all[root(c)] += sum[c];
        m.normals.resize(corners);
        for (int c = 0; c < corners; ++c) {
            const QVector3D n = all[root(c)];
            m.normals[c] = n.lengthSquared() > 0 ? n.normalized() : sum[c].normalized();
        }
        if (m_own.size() == corners) {
            // (only when they fit the shape)
            int wrong = 0, set = 0;
            for (int c = 0; c < corners; ++c)
                if (!m_own[c].isNull()) {
                    ++set;
                    wrong += QVector3D::dotProduct(m_own[c], m.normals[c]) < 0.2f;
                }
            if (wrong * 10 < set)
                for (int c = 0; c < corners; ++c)
                    if (!m_own[c].isNull())
                        m.normals[c] = m_own[c].normalized();
        }
    }

    QMatrix4x4 world(int i, bool* shown, int depth)
    {
        if (i < 0 || depth > 500)
            return {};
        const Node& n = s.nodes[i];
        if (!n.number("v", 1))
            *shown = false;
        QMatrix4x4 m = n.parents.isEmpty() ? QMatrix4x4() : world(n.parents[0], shown, depth + 1);
        if (const auto it = n.attributes.constFind("opm"); it != n.attributes.constEnd())
            m *= matrix(it->numbers);
        auto turned = [&](const QVector3D& v, int order) {
            // Which axis turns first, second, third.
            static const int orders[6][3] = {{0, 1, 2}, {1, 2, 0}, {2, 0, 1}, {0, 2, 1}, {1, 0, 2}, {2, 1, 0}};
            QMatrix4x4 r;
            for (int k = 2; k >= 0; --k) {
                const int axis = orders[std::clamp(order, 0, 5)][k];
                r.rotate(float(v[axis] * s.angle * 180 / kPi), axis == 0, axis == 1, axis == 2);
            }
            return r;
        };
        const QVector3D rp = n.three("rp", 0), sp = n.three("sp", 0), sh = n.three("sh", 0);
        m.translate(n.three("t", 0) + n.three("rpt", 0) + rp);
        if (n.type == "joint")
            m *= turned(n.three("jo", 0), 0);
        m *= turned(n.three("r", 0), int(n.number("ro", 0)));
        m *= turned(n.three("ra", 0), 0);
        m.translate(-rp + n.three("spt", 0) + sp);
        const float shxy = float(n.number("shxy", sh.x())), shxz = float(n.number("shxz", sh.y())), shyz = float(n.number("shyz", sh.z()));
        m *= QMatrix4x4(1, shxy, shxz, 0, 0, 1, shyz, 0, 0, 0, 1, 0, 0, 0, 0, 1);
        m.scale(n.three("s", 1));
        m.translate(-sp);
        return m;
    }

    // ---- materials

    int source(int node, const QStringList& names, QString* attribute = nullptr) const
    {
        for (const QString& name : names)
            for (int l : s.into.value(node))
                if (s.links[l].target == name) {
                    if (attribute)
                        *attribute = s.links[l].source;
                    return s.links[l].from;
                }
        return -1;
    }

    void materials(int shape, int instance, PolyMesh& m)
    {
        m.materials.fill(0, m.faces());
        QVector<QPair<int, QString>> groups; // shading group, the object group ("" = all of it)
        const QString all = QStringLiteral("iog[%1]").arg(instance);
        for (int l : s.outOf.value(shape)) {
            const Link& k = s.links[l];
            if (!k.target.startsWith("dsm") || (s.nodes[k.to].type != "shadingEngine" && source(k.to, {"ss"}) < 0))
                continue;
            if (k.source == all || (instance == 0 && k.source == "iog"))
                groups.prepend({k.to, QString()});
            else if (k.source.startsWith(all + '.') || (instance == 0 && k.source.startsWith("iog.")))
                groups.append({k.to, k.source.section('.', 1)});
        }
        if (groups.isEmpty()) {
            m.materials.fill(material(-1), m.faces());
            return;
        }
        bool first = true;
        for (const auto& [group, part] : std::as_const(groups)) {
            const int number = material(group);
            if (first)
                m.materials.fill(number, m.faces()); // (faces nobody mentions)
            first = false;
            if (part.isEmpty())
                continue;
            QStringList faces;
            for (const QString& key : {all + '.' + part + ".gcl", "iog." + part + ".gcl"})
                if (faces.isEmpty())
                    faces = s.nodes[shape].attributes.value(key).words;
            if (faces.isEmpty()) {
                // The list is with the step that made the group.
                const int id = source(shape, {all + '.' + part + ".gid", "iog." + part + ".gid"});
                for (int l : s.outOf.value(id))
                    if (s.links[l].target == "gi" && faces.isEmpty())
                        faces = s.nodes[s.links[l].to].attributes.value("ic").words;
            }
            for (const QString& f : std::as_const(faces)) {
                if (!f.startsWith("f["))
                    continue;
                int a = 0, b = m.faces() - 1;
                if (f != "f[*]")
                    split(f, &a, &b);
                for (int i = std::max(0, a); i <= b && i < m.faces(); ++i)
                    m.materials[i] = number;
            }
        }
    }

    int material(int group)
    {
        const int shader = group < 0 ? -1 : source(group, {"ss", "aiSurfaceShader"});
        if (const auto it = m_materials.constFind(shader); it != m_materials.constEnd())
            return *it;
        Model3d::Material m;
        m.color = QColor(128, 128, 128);
        m.name = "lambert1";
        if (shader >= 0)
            describe(shader, &m);
        m_model.materials.append(m);
        return m_materials[shader] = int(m_model.materials.size()) - 1;
    }

    void describe(int shader, Model3d::Material* m)
    {
        const Node& n = s.nodes[shader];
        m->name = n.name;
        const bool physical = n.type.contains("tandardSurface") || n.type.contains("tingray") || n.type.startsWith("ai") || n.type.contains("openPBR");
        const QStringList color = {"bc", "base_color", "baseColor", "TEX_color_map", "c", "color", "oc"};
        const QStringList rough = {"sr", "specular_roughness", "specularRoughness", "TEX_roughness_map", "roughness", "rn"};
        const QStringList metal = {"m", "metalness", "TEX_metallic_map", "metallic"};
        const QStringList glow = {"ec", "emission_color", "emissionColor", "TEX_emissive_map", "ic", "incandescence"};
        auto given = [&](const QStringList& names) {
            for (const QString& k : names)
                if (const auto it = n.attributes.constFind(k); it != n.attributes.constEnd() && !it->numbers.isEmpty())
                    return it->numbers;
            return QVector<double>();
        };
        auto shown = [&](const QVector<double>& v) {
            auto one = [&](int i) {
                const double c = std::clamp(v[i], 0.0, 1.0);
                return float(!physical ? c : c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055);
            };
            return QColor::fromRgbF(one(0), one(1), one(2));
        };
        // (in the older materials "ec" is a size and "m" doesn't exist)
        if (const auto v = given(color); v.size() >= 3)
            m->color = shown(v);
        else if (physical)
            m->color = QColor(231, 231, 231);
        const QStringList lit = physical ? glow : QStringList{"ic"};
        if (const auto v = given(lit); v.size() >= 3 && (!physical || n.number("e", n.number("emission", 0)) > 0 || n.type.contains("tingray")))
            m->glow = shown(v);
        if (physical) {
            m->roughness = float(std::clamp(given(rough).value(0, 0.2), 0.0, 1.0));
            m->metal = float(std::clamp(given(metal).value(0, 0), 0.0, 1.0));
        } else if (n.type.startsWith("phong")) {
            m->roughness = float(std::sqrt(2 / (n.number("cp", n.number("cosp", 20)) + 2)));
        } else if (n.type == "blinn") {
            m->roughness = float(std::clamp(n.number("ec", 0.3), 0.05, 1.0));
        } else {
            m->roughness = 0.9f;
        }
        picture(shader, color, &m->maps[Model3d::Color], false);
        picture(shader, lit, &m->maps[Model3d::Glow], false);
        if (physical) {
            picture(shader, rough, &m->maps[Model3d::Roughness], true);
            picture(shader, metal, &m->maps[Model3d::Metal], true);
        }
        // Bumps go through a node of their own that says what kind they are.
        const int bump = source(shader, {"n", "normalCamera", "normal", "TEX_normal_map", "nc"});
        if (bump >= 0) {
            const Node& b = s.nodes[bump];
            const bool heights = b.type.startsWith("bump2d") ? b.number("bi", 0) == 0 : b.type.contains("ump2d");
            QSet<int> seen;
            Model3d::Picture& p = m->maps[heights ? Model3d::Bump : Model3d::Normal];
            search(bump, "", &p, heights, &seen);
            if (!heights)
                p.channel = -1;
        }
    }

    void picture(int shader, const QStringList& names, Model3d::Picture* p, bool grey)
    {
        QString from;
        const int node = source(shader, names, &from);
        QSet<int> seen;
        if (node >= 0)
            search(node, from, p, grey, &seen);
    }

    // The picture file behind a node: its own, or of what goes into it.
    bool search(int node, const QString& attribute, Model3d::Picture* p, bool grey, QSet<int>* seen)
    {
        if (seen->contains(node) || seen->size() > 60)
            return false;
        seen->insert(node);
        const Node& n = s.nodes[node];
        for (const char* key : {"ftn", "filename", "imageName"}) {
            QString file = n.word(QLatin1String(key));
            if (file.isEmpty())
                continue;
            if (n.number("uvt", 0) == 3)
                file.replace("1001", "<UDIM>");
            p->path = file;
            if (grey) {
                const QChar last = attribute.isEmpty() ? QChar() : attribute.back();
                if (attribute == "oa" || attribute == "outAlpha")
                    p->channel = n.number("ail", 0) ? 0 : 3;
                else
                    p->channel = last == 'g' || last == 'G' ? 1 : last == 'b' || last == 'B' ? 2 : 0;
            }
            return true;
        }
        if (n.type == "reverse" && grey)
            p->inverted = !p->inverted;
        // Colors before the numbers that only steer a node.
        QVector<int> links = s.into.value(node);
        auto rank = [&](int l) {
            const QString t = s.links[l].target.section('.', -1).toLower();
            return t.contains("in") || t.startsWith("c") || t.startsWith("bv") || t == "v" ? 0 : 1;
        };
        std::stable_sort(links.begin(), links.end(), [&](int a, int b) { return rank(a) < rank(b); });
        for (int l : std::as_const(links))
            if (s.nodes[s.links[l].from].type != "place2dTexture" && search(s.links[l].from, s.links[l].source, p, grey, seen))
                return true;
        return false;
    }
};

} // namespace

bool ModelImport::readMaya(const QString& path, Model3d& model, QString* error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("The file could not be opened: %1.").arg(f.errorString());
        return false;
    }
    const QByteArray data = f.readAll();
    Scene scene;
    try {
        if (data.startsWith("FOR4") || data.startsWith("FOR8"))
            Binary(data, scene).read();
        else if (data.left(200).contains("Maya ASCII") || data.left(20000).contains("createNode"))
            Ascii(data, scene).read();
        else
            throw Bad("it isn't a Maya scene");
        scene.connect();
        Builder(scene, model).run();
    } catch (const Bad& e) {
        if (error)
            *error = QStringLiteral("The Maya file could not be read: %1.").arg(QString::fromUtf8(e.what()));
        return false;
    }
    if (model.triangles.isEmpty()) {
        if (error)
            *error = QStringLiteral("There are no surfaces to paint on in this Maya file.");
        return false;
    }
    // (read() only shows these when nothing came in)
    model.notes += model.needsWhy;
    model.needsWhy.clear();
    return true;
}
