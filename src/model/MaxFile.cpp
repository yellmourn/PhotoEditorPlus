// Reads 3ds Max scenes (.max) without 3ds Max. Autodesk never published the format; what is known here comes from
// MaxDrop by jsiovn (GPL-3.0-or-later, https://github.com/jsiovn/maxdrop), whose findings this reader is a C++ port of.
//
// A .max file is a compound file ("a disk in a file"); its "Scene" stream is a tree of chunks, one for each object, and
// objects point at each other by number. Meshes are stored whole, but modifiers are only stored as recipes: the common
// ones are worked out here, for the others the model shows what lies below them and `needsProgram` is set.
#include "Inflate.h"
#include "ModelImport.h"

#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMap>
#include <QSet>
#include <QtEndian>

#include <cmath>
#include <cstring>
#include <functional>

namespace {

struct Bad : std::runtime_error {
    using std::runtime_error::runtime_error;
};

using Id = QPair<quint32, quint32>;

// ---------------------------------------------------------------------------------------------------------------- compound file

class Compound {
public:
    explicit Compound(const QByteArray& d) : data(d)
    {
        if (data.size() < 1024 || !data.startsWith(QByteArray::fromHex("d0cf11e0a1b11ae1")))
            throw Bad("it isn't a 3ds Max scene");
        const int shift = u16(30);
        if ((shift != 9 && shift != 12) || u16(32) != 6)
            throw Bad("it is damaged");
        sector = 1 << shift;
        const quint32 fatCount = u32(44);
        QVector<quint32> fatSectors;
        for (int i = 0; i < 109 && quint32(fatSectors.size()) < fatCount; ++i)
            fatSectors << u32(76 + i * 4);
        quint32 next = u32(68);
        for (int guard = 0; quint32(fatSectors.size()) < fatCount && next < 0xFFFFFFFAu && guard < 1000000; ++guard) {
            const qint64 at = where(next);
            for (int i = 0; i < sector / 4 - 1 && quint32(fatSectors.size()) < fatCount; ++i)
                fatSectors << u32(at + i * 4);
            next = u32(at + sector - 4);
        }
        for (quint32 s : fatSectors) {
            if (s >= 0xFFFFFFFAu)
                break;
            const qint64 at = where(s);
            for (int i = 0; i < sector / 4; ++i)
                fat << (at + i * 4 + 4 <= data.size() ? u32(at + i * 4) : 0xFFFFFFFEu);
        }
        const QByteArray dir = chain(u32(48), -1);
        QByteArray mini;
        for (qint64 at = 0; at + 128 <= dir.size(); at += 128) {
            const char* e = dir.constData() + at;
            const int kind = e[66];
            if (kind != 2 && kind != 5)
                continue;
            const int length = std::min<int>(qFromLittleEndian<quint16>(e + 64), 64);
            QString name;
            for (int i = 0; i + 2 < length; i += 2)
                name += QChar(qFromLittleEndian<quint16>(e + i));
            quint64 size = qFromLittleEndian<quint64>(e + 120);
            if (sector == 512)
                size &= 0xFFFFFFFFu;
            const Entry entry{qFromLittleEndian<quint32>(e + 116), qint64(std::min<quint64>(size, quint64(data.size())))};
            if (kind == 5)
                root = entry;
            else if (!streams.contains(name.toLower()))
                streams.insert(name.toLower(), entry);
        }
        miniFat = chain(u32(60), -1);
        miniData = chain(root.start, root.size);
    }

    bool has(const QString& name) const { return streams.contains(name.toLower()); }
    QByteArray stream(const QString& name) const
    {
        const Entry e = streams.value(name.toLower());
        QByteArray out;
        if (e.size < 4096) {
            quint32 s = e.start;
            while (out.size() < e.size && s < 0xFFFFFFFAu) {
                if ((qint64(s) + 1) * 64 > miniData.size() || (qint64(s) + 1) * 4 > miniFat.size())
                    break;
                out += miniData.mid(qsizetype(s) * 64, 64);
                s = qFromLittleEndian<quint32>(miniFat.constData() + qsizetype(s) * 4);
            }
            out.truncate(e.size);
        } else {
            out = chain(e.start, e.size);
        }
        return out.startsWith("\x1f\x8b\x08") ? Gz::unpack(out) : out;
    }

private:
    struct Entry {
        quint32 start = 0xFFFFFFFEu;
        qint64 size = 0;
    };
    const QByteArray& data;
    int sector = 512;
    QVector<quint32> fat;
    QByteArray miniFat, miniData;
    QHash<QString, Entry> streams;
    Entry root;

    quint16 u16(qint64 at) const { return at + 2 <= data.size() ? qFromLittleEndian<quint16>(data.constData() + at) : throw Bad("it ends too early"); }
    quint32 u32(qint64 at) const { return at + 4 <= data.size() ? qFromLittleEndian<quint32>(data.constData() + at) : throw Bad("it ends too early"); }
    qint64 where(quint32 s) const { return (qint64(s) + 1) * sector; }
    QByteArray chain(quint32 s, qint64 size) const
    {
        QByteArray out;
        if (size > 0)
            out.reserve(size + sector);
        qint64 steps = 0;
        while (s < 0xFFFFFFFAu && (size < 0 || out.size() < size)) {
            if (qint64(s) >= fat.size() || where(s) >= data.size() || ++steps > fat.size())
                break;
            out += data.mid(where(s), sector);
            s = fat[int(s)];
        }
        if (size >= 0)
            out.truncate(size);
        return out;
    }
};

// ---------------------------------------------------------------------------------------------------------------- chunks

struct Chunk {
    const QByteArray* data = nullptr;
    int id = -1;
    qint64 at = 0, size = 0; // of the contents
    bool container = false;

    explicit operator bool() const { return data != nullptr; }
    void check(qint64 o, qint64 n) const
    {
        if (!data || o < 0 || n < 0 || o + n > size)
            throw Bad("a part of it is cut short");
    }
    const char* p(qint64 o, qint64 n) const { check(o, n); return data->constData() + at + o; }
    quint32 u32(qint64 o) const { return qFromLittleEndian<quint32>(p(o, 4)); }
    int i32(qint64 o) const { return int(u32(o)); }
    quint16 u16(qint64 o) const { return qFromLittleEndian<quint16>(p(o, 2)); }
    float f32(qint64 o) const { const quint32 v = u32(o); float f; std::memcpy(&f, &v, 4); return f; }
    QVector3D point(qint64 o) const { return QVector3D(f32(o), f32(o + 4), f32(o + 8)); }
    QByteArray bytes(qint64 o = 0, qint64 n = -1) const { return n < 0 ? QByteArray(p(o, size - o), size - o) : QByteArray(p(o, n), n); }

    QVector<Chunk> children() const
    {
        QVector<Chunk> out;
        if (!data || !container)
            return out;
        qint64 o = at;
        const qint64 end = at + size;
        while (end - o >= 6) {
            const char* h = data->constData() + o;
            Chunk c;
            c.data = data;
            c.id = qFromLittleEndian<quint16>(h);
            const quint32 raw = qFromLittleEndian<quint32>(h + 2);
            qint64 full = raw & 0x7FFFFFFFu, head = 6;
            c.container = raw >> 31;
            if (!raw) {
                if (end - o < 14)
                    break;
                const quint64 wide = qFromLittleEndian<quint64>(h + 6);
                full = qint64(wide & 0x7FFFFFFFFFFFFFFFull);
                c.container = wide >> 63;
                head = 14;
            }
            if (full < head || full > end - o)
                break;
            c.at = o + head;
            c.size = full - head;
            out.append(c);
            o += full;
        }
        return out;
    }
    Chunk first(int want) const
    {
        for (const Chunk& c : children())
            if (c.id == want)
                return c;
        return Chunk();
    }
};

// ---------------------------------------------------------------------------------------------------------------- small maths

// Rows are the axes, the last one the place: a point goes through as p * M, and A * B means "A, then B".
struct Mat {
    double m[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    Mat operator*(const Mat& o) const
    {
        Mat r;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) {
                r.m[i][j] = 0;
                for (int k = 0; k < 4; ++k)
                    r.m[i][j] += m[i][k] * o.m[k][j];
            }
        return r;
    }
    QVector3D map(const QVector3D& p) const
    {
        double r[3];
        for (int j = 0; j < 3; ++j)
            r[j] = p.x() * m[0][j] + p.y() * m[1][j] + p.z() * m[2][j] + m[3][j];
        return QVector3D(float(r[0]), float(r[1]), float(r[2]));
    }
    QVector3D turn(const QVector3D& p) const { return map(p) - QVector3D(float(m[3][0]), float(m[3][1]), float(m[3][2])); }
    QMatrix4x4 qt() const
    {
        QMatrix4x4 q;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                q(j, i) = float(m[i][j]);
        return q;
    }
    bool sane() const
    {
        for (const auto& row : m)
            for (double v : row)
                if (!std::isfinite(v))
                    return false;
        return true;
    }
    double determinant() const
    {
        return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
            + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    }
    Mat inverted(bool* ok = nullptr) const
    {
        const double d = determinant();
        const bool good = std::isfinite(d) && std::abs(d) > 1e-30;
        if (ok)
            *ok = good;
        Mat r;
        if (!good)
            return r;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) {
                const int a = (j + 1) % 3, b = (j + 2) % 3, c = (i + 1) % 3, e = (i + 2) % 3;
                r.m[i][j] = (m[a][c] * m[b][e] - m[a][e] * m[b][c]) / d;
            }
        for (int j = 0; j < 3; ++j)
            r.m[3][j] = -(m[3][0] * r.m[0][j] + m[3][1] * r.m[1][j] + m[3][2] * r.m[2][j]);
        return r;
    }
};
Mat shift(double x, double y, double z)
{
    Mat r;
    r.m[3][0] = x;
    r.m[3][1] = y;
    r.m[3][2] = z;
    return r;
}
Mat fromQuat(double x, double y, double z, double w)
{
    const double n = x * x + y * y + z * z + w * w;
    Mat r;
    if (!(n > 0))
        return r;
    const double s = 2 / n;
    const double a[3][3] = {{1 - s * (y * y + z * z), s * (x * y - z * w), s * (x * z + y * w)},
                            {s * (x * y + z * w), 1 - s * (x * x + z * z), s * (y * z - x * w)},
                            {s * (x * z - y * w), s * (y * z + x * w), 1 - s * (x * x + y * y)}};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            r.m[i][j] = a[i][j];
    return r;
}
Mat turnAbout(int axis, double angle)
{
    const double c = std::cos(angle), s = std::sin(angle);
    Mat r;
    const int a = (axis + 1) % 3, b = (axis + 2) % 3;
    r.m[a][a] = c;
    r.m[a][b] = s;
    r.m[b][a] = -s;
    r.m[b][b] = c;
    return r;
}
// Bigger or smaller along axes that are themselves turned.
Mat scaled(double x, double y, double z, const Mat& axes = Mat())
{
    Mat s;
    s.m[0][0] = x;
    s.m[1][1] = y;
    s.m[2][2] = z;
    return axes.inverted() * s * axes;
}

// ---------------------------------------------------------------------------------------------------------------- scene

enum : quint32 {
    ScNode = 0x1, ScOldBlock = 0x8, ScGeometry = 0x10, ScShape = 0x40, ScBlock = 0x82, ScModifier = 0x810, ScWorldModifier = 0x820,
    ScMaterial = 0xC00, ScTexmap = 0xC10, ScTexmaps = 0x1080, ScShader = 0x10B0, ScLayer = 0x10F0,
    ScFloat = 0x9003, ScPoint = 0x9005, ScMatrix = 0x9008, ScPosition = 0x900B, ScRotation = 0x900C, ScScale = 0x900D
};
const Id kEditableMesh(0xE44F10B3, 0), kEditablePoly(0x1BF8338D, 0x192F6098), kPrs(0x2005, 0), kPositionXyz(0x118F7E02, 0xFFEE238A),
    kEulerXyz(0x2012, 0), kScaleXyz(0x118F7C01, 0xFEEE238B), kStandard(2, 0), kMulti(0x200, 0), kPhysical(0x3D6B1CEC, 0xDEADC001),
    kVray(0x37BF3F2F, 0x7034695C), kCoronaPhysical(0x6912AB89, 0x87151720), kCoronaLegacy(0x70BE6506, 0x448931DD), kBitmap(0x240, 0),
    kCoronaBitmap(0xABBA5784, 0x65484244), kVrayBitmap(0x6769144B, 0x02C1017D), kNormalBump(0x243E22C6, 0x63F6A014),
    kVrayNormal(0x71FA6E51, 0x72057C2F), kCoronaNormal(0x2870CEAA, 0xCC18437C), kUvwMap(0x000F72B1, 0), kTurboSmooth(0x0D727B3E, 0x491D29A7),
    kMeshSmooth(0x32, 0x7F9E), kSymmetry(0x2D7E702B, 0x0BE41A6E), kSmooth(0x000F8613, 0), kEditMesh(0x50, 0),
    kEditPoly(0x79AA6E1D, 0x71A075B7), kXform(0x25215824, 0);

struct Class {
    Id id;
    quint32 super = 0;
    QString name;
};

// A value of a parameter block.
struct Value {
    enum Kind { None, Number, Reference, Controller, Asset } kind = None;
    QVector<double> v;
    int index = -1;
    QByteArray guid;
    QString text;
    double number(double other) const { return kind == Number && !v.isEmpty() && std::isfinite(v[0]) ? v[0] : other; }
};
struct Params {
    int block = 0;
    QHash<int, QVector<Value>> values;
    Value get(int id, int element = 0) const { return values.value(id).value(element); }
    double number(int id, double other) const { return get(id).number(other); }
};

class Scene {
public:
    explicit Scene(const QByteArray& file)
    {
        Compound cf(file);
        if (!cf.has("Scene"))
            throw Bad("it isn't a 3ds Max scene");
        data = cf.stream("Scene");
        classData = cf.stream(cf.has("ClassDirectory3") ? "ClassDirectory3" : "ClassDirectory");
        // Names are 8-bit up to 3ds Max 2012; class names tell which it is.
        Chunk all{&classData, 0, 0, classData.size(), true};
        const auto entries = all.children();
        int wideVotes = 0, narrowVotes = 0;
        for (const Chunk& c : entries)
            if (const Chunk n = c.id == 0x2040 ? c.first(0x2042) : Chunk(); n && n.size > 2) {
                const QByteArray raw = n.bytes();
                if (raw[raw.size() - 1] == 0 && raw.count('\0') == 1)
                    ++narrowVotes;
                else if (raw[1] == 0 && raw.size() % 2 == 0)
                    ++wideVotes;
            }
        wide = wideVotes >= narrowVotes;
        for (const Chunk& c : entries) {
            if (c.id != 0x2040)
                continue;
            Class k;
            if (const Chunk ids = c.first(0x2060); ids && ids.size >= 16) {
                k.id = Id(ids.u32(4), ids.u32(8));
                k.super = ids.u32(12);
            }
            k.name = text(c.first(0x2042));
            classes.append(k);
        }
        if (classes.isEmpty())
            throw Bad("it is damaged or incomplete");
        const Chunk top{&data, 0, 0, data.size(), true};
        const auto roots = top.children();
        if (roots.isEmpty())
            throw Bad("it is damaged or incomplete");
        objects = roots.first().children();
        for (const char* name : {"FileAssetMetaData3", "FileAssetMetaData2"})
            if (cf.has(name)) {
                readAssets(cf.stream(name), name[17] == '3');
                break;
            }
    }

    QByteArray data, classData;
    bool wide = true;
    QVector<Class> classes;
    QVector<Chunk> objects;
    QHash<QByteArray, QStringList> assets; // id -> where 3ds Max found the file, and what was typed

    QString text(const Chunk& c) const
    {
        if (!c)
            return QString();
        const QByteArray raw = c.bytes();
        return decode(raw);
    }
    QString decode(const QByteArray& raw) const
    {
        QString s;
        if (wide) {
            for (qsizetype i = 0; i + 1 < raw.size(); i += 2)
                s += QChar(qFromLittleEndian<quint16>(raw.constData() + i));
        } else {
            const QByteArray cut = raw.left(raw.indexOf('\0') < 0 ? raw.size() : raw.indexOf('\0'));
            s = QString::fromUtf8(cut);
            if (s.contains(QChar::ReplacementCharacter))
                s = QString::fromLocal8Bit(cut);
        }
        const qsizetype end = s.indexOf(QChar(0));
        return end < 0 ? s : s.left(end);
    }

    bool valid(int i) const { return i >= 0 && i < objects.size(); }
    const Class* type(int i) const { return valid(i) && objects[i].id < classes.size() ? &classes[objects[i].id] : nullptr; }
    bool derived(int i) const { return valid(i) && !type(i) && (objects[i].id == 0x2032 || objects[i].id == 0x2033); }
    quint32 super(int i) const { const Class* c = type(i); return c ? c->super : 0; }
    bool is(int i, quint32 super, const Id& id) const { const Class* c = type(i); return c && c->super == super && c->id == id; }

    QMap<int, int> refs(int i) const
    {
        QMap<int, int> out;
        if (!valid(i))
            return out;
        const Chunk list = objects[i].first(0x2034), pairs = objects[i].first(0x2035);
        if (list)
            for (qint64 k = 0; (k + 1) * 4 <= list.size; ++k)
                if (const int v = list.i32(k * 4); valid(v))
                    out.insert(int(k), v);
        if (pairs)
            for (qint64 o = 4; o + 8 <= pairs.size; o += 8)
                if (const int v = pairs.i32(o + 4); valid(v))
                    out.insert(pairs.i32(o), v);
        return out;
    }

    // ---- parameter blocks
    Params block(int i, int owner) const;
    Params oldBlock(int i) const;
    // The block with this number among the references of an object.
    Params blockOf(int owner, int number) const
    {
        for (int r : refs(owner))
            if (super(r) == ScBlock) {
                const Params p = block(r, owner);
                if (p.block == number)
                    return p;
            }
        return Params();
    }

    // ---- controllers, at the first frame
    double number(int i, double other) const;
    QVector3D position(int i) const;
    Mat rotation(int i) const;
    Mat scale(int i) const;
    Mat matrix(int i) const;
    double value(const Value& v, double other) const { return v.kind == Value::Controller ? number(v.index, other) : v.number(other); }

private:
    QVector<double> keyframe(int i) const;
    // The entries of a list controller, each with how much it counts.
    QVector<QPair<int, double>> listed(int i) const;
    mutable int depth = 0;
    struct Deeper {
        int& d;
        explicit Deeper(int& x) : d(x) { if (++d > 200) { --d; throw Bad("its controllers go round in circles"); } }
        ~Deeper() { --d; }
    };
    void readAssets(const QByteArray& s, bool three);
};

void Scene::readAssets(const QByteArray& s, bool three)
{
    qsizetype at = 0;
    auto string = [&](QString& out) {
        if (at + 4 > s.size())
            return false;
        const quint32 n = qFromLittleEndian<quint32>(s.constData() + at);
        if (n > 65536 || at + 4 + (qsizetype(n) + 1) * 2 > s.size())
            return false;
        out.clear();
        for (quint32 k = 0; k < n; ++k)
            out += QChar(qFromLittleEndian<quint16>(s.constData() + at + 4 + k * 2));
        at += 4 + (qsizetype(n) + 1) * 2;
        return true;
    };
    while (at + 16 < s.size()) {
        const QByteArray guid = s.mid(at, 16);
        at += 16;
        QString kind, path, resolved;
        if (!string(kind) || !string(path) || (three && !string(resolved)))
            return;
        if (!assets.contains(guid))
            assets.insert(guid, {resolved, path});
    }
}

Params Scene::block(int i, int owner) const
{
    if (super(i) == ScOldBlock) // the basic shapes in scenes from before 3ds Max 2010
        return oldBlock(i);
    Params out;
    if (!valid(i))
        return out;
    const QMap<int, int> own = refs(i), owned = refs(owner);
    const auto parts = objects[i].children();
    QHash<int, int> slot; // parameter -> reference of the owner
    for (const Chunk& c : parts) {
        const int skip = c.id == 0x0009 ? 0 : c.id == 0x000B ? 8 : -1;
        if (skip >= 0 && c.size >= skip + 6)
            out.block = c.u16(skip + 4);
        if (c.id == 0x0013 && c.size >= 4)
            for (qint64 o = 4; o + 6 <= c.size; o += 6)
                if (!slot.contains(c.u16(o)))
                    slot.insert(c.u16(o), c.u16(o + 2));
    }
    int next = 0; // references of the block itself are handed out in order
    QVector<QPair<int, int>> waiting; // values whose file name follows
    for (const Chunk& c : parts) {
        if (c.id == 0x100E || c.id == 0x000E) {
            waiting.clear();
            if (c.size < 15)
                continue;
            const int id = c.u16(0);
            const quint32 type = c.u32(2), flags = c.u32(6);
            const int base = int(type & ~0x800u);
            const bool stored = flags & 0x300;
            QVector<Value> list;
            qint64 o = 14;
            quint32 count = 1;
            if (type & 0x800) {
                count = c.u32(15);
                o = 19;
                if (qint64(count) > c.size)
                    continue;
            }
            bool ok = true;
            for (quint32 k = 0; ok && k < count; ++k) {
                if (o >= c.size) {
                    ok = false;
                    break;
                }
                const int tag = uchar(*c.p(o++, 1));
                Value v;
                static const QSet<int> references = {14, 15, 17, 18, 21}, floats = {0, 5, 6, 7, 11}, ints = {1, 4, 12, 13, 19};
                static const QHash<int, int> vectors = {{2, 3}, {3, 3}, {10, 3}, {22, 4}, {23, 4}, {30, 2}, {20, 12}};
                if (tag & 0x80 && !(tag & 0x40)) {
                    v.kind = Value::Controller;
                    v.index = own.value(next++, -1);
                } else if (references.contains(base)) {
                    v.kind = Value::Reference;
                    if (!stored) {
                        v.index = own.value(next++, -1);
                    } else {
                        v.index = c.i32(o);
                        o += 4;
                        if (flags & 0x200 && slot.contains(id))
                            v.index = owned.value(slot[id] + int(k), -1);
                    }
                } else if (floats.contains(base) || ints.contains(base)) {
                    v.kind = Value::Number;
                    v.v = {floats.contains(base) ? double(c.f32(o)) : double(c.i32(o))};
                    o += 4;
                } else if (vectors.contains(base)) {
                    v.kind = Value::Number;
                    for (int n = 0; n < vectors[base]; ++n, o += 4)
                        v.v << double(c.f32(o));
                    if (base == 20)
                        o += 4;
                } else if (base == 8) {
                    const quint32 n = c.u32(o);
                    o += 4;
                    if (n != 0xFFFFFFFFu) {
                        v.text = decode(c.bytes(o, n));
                        o += n;
                    }
                } else if (base == 9 || base == 16) {
                    const int mark = base == 9 ? c.i32(o) : *c.p(o, 1);
                    o += base == 9 ? 4 : 1;
                    if (base == 9 ? mark == -2 : mark != 0)
                        waiting.append({id, int(k)});
                } else {
                    ok = false;
                }
                list.append(v);
            }
            if (!out.values.contains(id))
                out.values.insert(id, list);
        } else if (!waiting.isEmpty() && (c.id == 0x000F || c.id == 0x0003)) {
            const Chunk guid = c.id == 0x000F ? c.first(0x0002) : c.first(0x1260).first(0x0002);
            const auto w = waiting.takeFirst();
            if (guid && guid.size == 16 && w.second < out.values[w.first].size()) {
                Value& v = out.values[w.first][w.second];
                v.kind = Value::Asset;
                v.guid = guid.bytes();
            }
        }
    }
    return out;
}

Params Scene::oldBlock(int i) const
{
    Params out;
    if (!valid(i))
        return out;
    const QMap<int, int> own = refs(i);
    QVector<int> animated;
    for (const Chunk& c : objects[i].children()) {
        if (c.id != 0x0002)
            continue;
        const Chunk index = c.first(0x0003);
        if (!index)
            continue;
        Value v;
        for (const Chunk& x : c.children()) {
            if (x.id >= 0x0200 && x.id <= 0x0204) {
                animated << index.i32(0);
                break;
            }
            if (x.id < 0x0100 || x.id > 0x0104)
                continue;
            const int t = x.id - 0x0100;
            v.kind = Value::Number;
            if (t == 2 || t == 3)
                v.v = {double(x.f32(0)), double(x.f32(4)), double(x.f32(8))};
            else
                v.v = {t == 0 ? double(x.f32(0)) : double(x.i32(0))};
            break;
        }
        out.values.insert(index.i32(0), {v});
    }
    std::sort(animated.begin(), animated.end());
    for (int k = 0; k < animated.size(); ++k) {
        Value v;
        v.kind = Value::Controller;
        v.index = own.value(k, -1);
        out.values[animated[k]] = {v};
    }
    return out;
}

// ---- controllers

QVector<double> Scene::keyframe(int i) const
{
    struct Layout {
        int value, count, keys, size;
    };
    static const QHash<quint32, Layout> layouts = {
        {0x2001, {0x2501, 1, 0x2511, 12}}, {0x442311, {0x2501, 1, 0x2520, 40}}, {0x2007, {0x2501, 1, 0x2525, 28}},
        {0x2002, {0x2503, 3, 0x2513, 20}}, {0x442312, {0x2503, 3, 0x2521, 64}}, {0x2008, {0x2503, 3, 0x2526, 80}},
        {0x2003, {0x2504, 4, 0x2514, 24}}, {0x442313, {0x2504, 4, 0x2522, 92}}, {0x2009, {0x2504, 4, 0x2527, 88}},
        {0x2004, {0x2505, 7, 0x2515, 36}}, {0x442315, {0x2505, 7, 0x2523, 112}}, {0x2010, {0x2505, 7, 0x2528, 148}},
        {0x2011, {0x2501, 3, 0x2526, 80}}};
    const Class* k = type(i);
    if (!k || k->id.second != 0 || !layouts.contains(k->id.first))
        return {};
    const Layout l = layouts[k->id.first];
    const Chunk self = objects[i];
    QVector<double> saved;
    int from = 0, to = -1;
    Chunk keys;
    for (const Chunk& h : {self, self.first(0x7127)}) {
        if (!h)
            continue;
        const Chunk v = h.first(l.value);
        if (saved.isEmpty() && v) {
            const int stored = l.count == 7 && v.size < 28 ? 3 : l.count;
            for (int n = 0; n < stored; ++n)
                saved << double(v.f32(n * 4));
            if (stored != l.count)
                saved << 0 << 0 << 0 << 1;
            if (const Chunk t = h.first(0x2500); t && t.size >= 8) {
                from = t.i32(0);
                to = t.i32(4);
            }
        }
        if (!keys)
            keys = h.first(l.keys);
    }
    const qint64 n = keys ? keys.size / l.size : 0;
    if (!n || (!saved.isEmpty() && from <= 0 && to >= 0))
        return saved;
    // Between two keys in a straight line: curves only matter for models that are moving at the first frame.
    qint64 a = 0;
    while (a + 1 < n && keys.i32((a + 1) * l.size) <= 0)
        ++a;
    auto key = [&](qint64 q) {
        QVector<double> v;
        for (int c = 0; c < l.count; ++c)
            v << double(keys.f32(q * l.size + 8 + c * 4));
        return v;
    };
    QVector<double> v = key(a);
    const int t0 = keys.i32(a * l.size);
    if (t0 < 0 && a + 1 < n) {
        const QVector<double> w = key(a + 1);
        const double f = double(-t0) / std::max(1, keys.i32((a + 1) * l.size) - t0);
        for (int c = 0; c < l.count; ++c)
            v[c] += (w[c] - v[c]) * f;
    }
    return v;
}

QVector<QPair<int, double>> Scene::listed(int i) const
{
    QVector<int> entries;
    Params p;
    for (int r : refs(i)) {
        if (super(r) == ScBlock)
            p = block(r, i);
        else
            entries << r;
    }
    QVector<QPair<int, double>> out;
    double total = 0;
    for (int k = 0; k < entries.size(); ++k) {
        const double weight = value(p.get(0, k), 1);
        total += weight;
        out << qMakePair(entries[k], weight);
    }
    if (p.number(1, 0) != 0 && total > 1e-9)
        for (auto& e : out)
            e.second /= total;
    return out;
}

double Scene::number(int i, double other) const
{
    Deeper d(depth);
    if (super(i) != ScFloat)
        return other;
    if (type(i)->id == Id(0x4B4B1000, 0)) {
        double sum = 0;
        for (const auto& e : listed(i))
            sum += number(e.first, 0) * e.second;
        return sum;
    }
    const auto v = keyframe(i);
    return v.isEmpty() || !std::isfinite(v[0]) ? other : v[0];
}

QVector3D Scene::position(int i) const
{
    Deeper d(depth);
    if (super(i) != ScPosition)
        return QVector3D();
    const Id id = type(i)->id;
    const auto r = refs(i);
    if (id == kPositionXyz)
        return QVector3D(float(number(r.value(0, -1), 0)), float(number(r.value(1, -1), 0)), float(number(r.value(2, -1), 0)));
    if (id == Id(0x4B4B1002, 0)) {
        QVector3D sum;
        for (const auto& e : listed(i))
            sum += position(e.first) * float(e.second);
        return sum;
    }
    const auto v = keyframe(i);
    return v.size() < 3 ? QVector3D() : QVector3D(float(v[0]), float(v[1]), float(v[2]));
}

Mat Scene::rotation(int i) const
{
    Deeper d(depth);
    if (super(i) != ScRotation)
        return Mat();
    const Id id = type(i)->id;
    const auto r = refs(i);
    if (id == kEulerXyz) {
        int order = 0;
        if (const Chunk c = objects[i].first(0x1003))
            order = c.i32(0);
        if (order >= 100)
            order -= 100;
        static const int orders[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 2, 0}, {1, 0, 2}, {2, 0, 1}, {2, 1, 0}};
        const int* o = orders[order >= 0 && order < 6 ? order : 0];
        Mat m;
        for (int k = 0; k < 3; ++k)
            m = m * turnAbout(o[k], number(r.value(o[k], -1), 0));
        return m;
    }
    if (id == Id(0x4B4B1003, 0)) {
        Mat m;
        for (const auto& e : listed(i))
            if (e.second > 0.5)
                m = rotation(e.first) * m;
        return m;
    }
    const auto v = keyframe(i);
    return v.size() < 4 ? Mat() : fromQuat(v[0], v[1], v[2], v[3]);
}

Mat Scene::scale(int i) const
{
    Deeper d(depth);
    if (super(i) != ScScale)
        return Mat();
    const Id id = type(i)->id;
    const auto r = refs(i);
    if (id == kScaleXyz)
        return scaled(number(r.value(0, -1), 1), number(r.value(1, -1), 1), number(r.value(2, -1), 1));
    if (id == Id(0x4B4B1004, 0)) {
        Mat m;
        for (const auto& e : listed(i))
            if (e.second > 0.5)
                m = scale(e.first) * m;
        return m;
    }
    const auto v = keyframe(i);
    return v.size() < 7 ? Mat() : scaled(v[0], v[1], v[2], fromQuat(v[3], v[4], v[5], v[6]));
}

Mat Scene::matrix(int i) const
{
    Deeper d(depth);
    if (!is(i, ScMatrix, kPrs))
        return Mat();
    const auto r = refs(i);
    const QVector3D p = position(r.value(0, -1));
    const Mat m = scale(r.value(2, -1)) * rotation(r.value(1, -1)) * shift(p.x(), p.y(), p.z());
    return m.sane() ? m : Mat();
}

// ---------------------------------------------------------------------------------------------------------------- meshes

struct Shape {
    PolyMesh mesh;
    bool original = false; // points and faces are numbered as 3ds Max numbers them (edits can be repeated)
    QVector<bool> inner;   // for each corner: the edge that starts there only cuts a bigger face in triangles
    QHash<int, QVector<QVector2D>> maps; // UV channel -> a place for each corner (v up, as in 3ds Max)
};

quint32 countOf(const Chunk& c, qint64 each)
{
    const quint32 n = c.u32(0);
    if (4 + qint64(n) * each > c.size)
        throw Bad("a mesh in it is damaged");
    return n;
}

QVector<QVector3D> pointsOf(const Chunk& c)
{
    const quint32 n = countOf(c, 12);
    QVector<QVector3D> out(n);
    for (quint32 i = 0; i < n; ++i)
        out[i] = c.point(4 + qint64(i) * 12);
    return out;
}

Shape editableMesh(const Chunk& object)
{
    Shape s;
    const Chunk geo = object.first(0x08FE);
    if (!geo)
        throw Bad("a mesh in it is damaged");
    int channel = -1;
    QVector<QVector3D> places;
    const auto parts = geo.children();
    for (const Chunk& c : parts)
        if (c.id == 0x0914)
            s.mesh.points = pointsOf(c);
    for (const Chunk& c : parts) {
        if (c.id == 0x0912) {
            const quint32 n = countOf(c, 20);
            s.mesh.starts.resize(n + 1);
            s.mesh.corners.resize(qsizetype(n) * 3);
            s.mesh.smoothing.resize(n);
            s.mesh.materials.resize(n);
            s.inner.resize(qsizetype(n) * 3);
            for (quint32 i = 0; i < n; ++i) {
                const qint64 o = 4 + qint64(i) * 20;
                s.mesh.starts[i + 1] = int(i + 1) * 3;
                for (int k = 0; k < 3; ++k) {
                    s.mesh.corners[qsizetype(i) * 3 + k] = c.i32(o + k * 4);
                    s.inner[qsizetype(i) * 3 + k] = !(c.u32(o + 16) >> k & 1);
                }
                s.mesh.smoothing[i] = c.u32(o + 12);
                s.mesh.materials[i] = int(c.u32(o + 16) >> 16);
            }
        } else if (c.id == 0x0959) {
            channel = c.i32(0);
        } else if (c.id == 0x2394) {
            places = pointsOf(c);
        } else if (c.id == 0x2396 && channel > 0) {
            const quint32 n = countOf(c, 12);
            QVector<QVector2D> uv(qsizetype(n) * 3);
            for (qsizetype k = 0; k < uv.size(); ++k)
                uv[k] = places.value(c.i32(4 + k * 4)).toVector2D();
            s.maps.insert(channel, uv);
        }
    }
    s.original = true;
    return s;
}

// Puts triangles back together to the faces they were cut from: smoothing works on those.
void joinTriangles(Shape& s)
{
    PolyMesh& m = s.mesh;
    const int faces = m.faces();
    if (s.inner.size() != m.corners.size() || !s.inner.contains(true))
        return;
    QHash<quint64, int> edges; // corner where an inner edge starts
    for (int c = 0; c < s.inner.size(); ++c)
        if (s.inner[c])
            edges.insert(quint64(quint32(m.corners[c])) << 32 | quint32(m.corners[c - c % 3 + (c + 1) % 3]), c);
    QVector<int> twin(m.corners.size(), -1);
    for (auto it = edges.constBegin(); it != edges.constEnd(); ++it)
        twin[it.value()] = edges.value(it.key() << 32 | it.key() >> 32, -1);
    QVector<bool> done(faces, false);
    Shape r;
    r.mesh.points = m.points;
    r.mesh.starts << 0;
    for (int f = 0; f < faces; ++f) {
        if (done[f])
            continue;
        QVector<int> group = {f};
        done[f] = true;
        for (int g = 0; g < group.size() && group.size() < 512; ++g)
            for (int k = 0; k < 3; ++k)
                if (const int t = twin[group[g] * 3 + k]; t >= 0 && !done[t / 3]) {
                    done[t / 3] = true;
                    group << t / 3;
                }
        // Around the outside of the group.
        QVector<int> outline;
        int c = -1, edgesOut = 0;
        for (int g : group)
            for (int k = 0; k < 3; ++k)
                if (twin[g * 3 + k] < 0 || !group.contains(twin[g * 3 + k] / 3)) {
                    c = c < 0 ? g * 3 + k : c;
                    ++edgesOut;
                }
        const int first = c;
        while (c >= 0 && outline.size() <= edgesOut) {
            outline << c;
            c = c - c % 3 + (c + 1) % 3;
            for (int guard = 0; guard < 600 && twin[c] >= 0 && group.contains(twin[c] / 3); ++guard)
                c = twin[c] - twin[c] % 3 + (twin[c] + 1) % 3;
            if (c == first)
                break;
        }
        const bool whole = outline.size() == edgesOut && edgesOut == group.size() + 2;
        auto add = [&](const QVector<int>& from, int face) {
            for (int q : from) {
                r.mesh.corners << m.corners[q];
                for (auto it = s.maps.constBegin(); it != s.maps.constEnd(); ++it)
                    r.maps[it.key()] << (*it)[q];
            }
            r.mesh.starts << int(r.mesh.corners.size());
            r.mesh.smoothing << m.smoothing.value(face);
            r.mesh.materials << m.materials.value(face);
        };
        if (whole)
            add(outline, f);
        else
            for (int g : group)
                add({g * 3, g * 3 + 1, g * 3 + 2}, g);
    }
    s = r;
}

Shape editablePoly(const Chunk& object)
{
    Shape s;
    const Chunk geo = object.first(0x08FE);
    const Chunk verts = geo.first(0x0100), faces = geo.first(0x011A);
    if (!verts || !faces)
        throw Bad("a mesh in it is damaged");
    QVector<int> live; // stored number -> number here
    qint64 o = 4;
    const quint32 n = verts.u32(0);
    if (qint64(n) * 4 > verts.size)
        throw Bad("a mesh in it is damaged");
    live.fill(-1, n);
    bool dead = false;
    for (quint32 i = 0; i < n; ++i) {
        if (verts.u32(o) & 2) {
            o += 4;
            dead = true;
            continue;
        }
        live[i] = int(s.mesh.points.size());
        s.mesh.points.append(verts.point(o + 4));
        o += 16;
    }
    const quint32 fn = faces.u32(0);
    if (qint64(fn) * 6 > faces.size)
        throw Bad("a mesh in it is damaged");
    QVector<int> degree(fn);
    QVector<bool> alive(fn, false);
    s.mesh.starts = {0};
    o = 4;
    for (quint32 i = 0; i < fn; ++i) {
        const quint32 deg = faces.u32(o);
        const qint64 start = o + 4;
        faces.check(start, qint64(deg) * 4);
        o = start + qint64(deg) * 4;
        const int mask = faces.u16(o);
        o += 2;
        quint32 flags = 0, smooth = 0;
        int material = 0;
        if (mask & 0x01) { flags = faces.u32(o); o += 4; }
        if (mask & 0x08) { material = faces.u16(o); o += 2; }
        if (mask & 0x10) { smooth = faces.u32(o); o += 4; }
        if (mask & 0x20) o += 8 * (qint64(deg) - 3);
        degree[i] = int(deg);
        if (deg < 3 || flags & 2) {
            dead = true;
            continue;
        }
        alive[i] = true;
        for (quint32 k = 0; k < deg; ++k)
            s.mesh.corners.append(live.value(faces.i32(start + k * 4), -1));
        s.mesh.starts.append(int(s.mesh.corners.size()));
        s.mesh.smoothing.append(smooth);
        s.mesh.materials.append(material);
    }
    int channel = -1;
    QVector<QVector3D> places;
    for (const Chunk& c : geo.children()) {
        if (c.id == 0x0124) {
            channel = c.i32(0);
        } else if (c.id == 0x0128) {
            places = pointsOf(c);
        } else if (c.id == 0x012B && channel > 0) {
            QVector<QVector2D> uv;
            uv.reserve(s.mesh.corners.size());
            qint64 q = 0;
            bool ok = true;
            for (quint32 i = 0; ok && i < fn; ++i) {
                const quint32 deg = c.u32(q);
                c.check(q + 4, qint64(deg) * 4);
                if (alive[i]) {
                    ok = int(deg) == degree[i];
                    for (quint32 k = 0; ok && k < deg; ++k)
                        uv.append(places.value(c.i32(q + 4 + k * 4)).toVector2D());
                }
                q += 4 + qint64(deg) * 4;
            }
            if (ok)
                s.maps.insert(channel, uv);
        }
    }
    s.original = !dead;
    return s;
}

// ---- the basic shapes

struct Builder {
    Shape s;
    QVector<QVector2D> uv;
    QHash<QString, int> known; // points at the same place are one point
    float grain = 1e-4f;

    int point(const QVector3D& p)
    {
        const QString key = QString::number(std::llround(double(p.x()) / grain)) + ' ' + QString::number(std::llround(double(p.y()) / grain)) + ' '
            + QString::number(std::llround(double(p.z()) / grain));
        const auto it = known.constFind(key);
        if (it != known.constEnd())
            return *it;
        const int i = int(s.mesh.points.size());
        s.mesh.points.append(p);
        known.insert(key, i);
        return i;
    }
    // A sheet of nu x nv faces; `at` gives the place for (0..1, 0..1), seen from outside with u to the right and v up.
    void sheet(int nu, int nv, const std::function<QVector3D(double, double)>& at, int material, quint32 smooth, double su = 1, double sv = 1)
    {
        nu = std::clamp(nu, 1, 1000);
        nv = std::clamp(nv, 1, 1000);
        for (int j = 0; j < nv; ++j)
            for (int i = 0; i < nu; ++i) {
                const double u[4] = {double(i) / nu, double(i + 1) / nu, double(i + 1) / nu, double(i) / nu};
                const double v[4] = {double(j) / nv, double(j) / nv, double(j + 1) / nv, double(j + 1) / nv};
                int c[4];
                for (int k = 0; k < 4; ++k)
                    c[k] = point(at(u[k], v[k]));
                QVector<int> used;
                for (int k = 0; k < 4; ++k)
                    if (c[k] != c[(k + 3) % 4])
                        used << k;
                if (used.size() < 3)
                    continue;
                for (int k : used) {
                    s.mesh.corners << c[k];
                    uv << QVector2D(float(u[k] * su), float(v[k] * sv));
                }
                if (s.mesh.starts.isEmpty())
                    s.mesh.starts << 0;
                s.mesh.starts << int(s.mesh.corners.size());
                s.mesh.materials << material;
                s.mesh.smoothing << smooth;
            }
    }
    Shape done(bool mapped)
    {
        // Negative sizes turn a shape inside out.
        double volume = 0;
        for (int f = 0; f < s.mesh.faces(); ++f)
            for (int c = s.mesh.starts[f] + 1; c + 1 < s.mesh.starts[f + 1]; ++c)
                volume += double(QVector3D::dotProduct(s.mesh.points[s.mesh.corners[s.mesh.starts[f]]],
                                                       QVector3D::crossProduct(s.mesh.points[s.mesh.corners[c]], s.mesh.points[s.mesh.corners[c + 1]])));
        if (volume < 0)
            for (int f = 0; f < s.mesh.faces(); ++f) {
                std::reverse(s.mesh.corners.begin() + s.mesh.starts[f], s.mesh.corners.begin() + s.mesh.starts[f + 1]);
                std::reverse(uv.begin() + s.mesh.starts[f], uv.begin() + s.mesh.starts[f + 1]);
            }
        if (mapped)
            s.maps.insert(1, uv);
        return s;
    }
};

bool primitive(const Scene& scene, int i, Shape& out)
{
    const Class* k = scene.type(i);
    if (!k || k->super != ScGeometry)
        return false;
    static const QHash<Id, int> kinds = {{Id(0x10, 0), 0}, {Id(0x11, 0), 1}, {Id(0x12, 0), 2}, {Id(0x20, 0), 3}, {Id(0xA86C23DD, 0), 4}, {Id(0x7B21, 0), 5},
                                         {Id(0, 0x7F9E), 6}, {Id(0x081F1DFC, 0x77566F65), 7}, {Id(0x76BF318A, 0x4BF37B10), 8}};
    if (!kinds.contains(k->id))
        return false;
    const Params p = scene.block(scene.refs(i).value(0, -1), i);
    auto f = [&](int id, double other = 0) { return scene.value(p.get(id), other); };
    auto n = [&](int id, int other) { return std::clamp(int(std::lround(scene.value(p.get(id), other))), 1, 1000); };
    const double tau = 6.283185307179586;
    Builder b;
    const double size = std::max({std::abs(f(0)), std::abs(f(1)), std::abs(f(2)), 1e-6});
    b.grain = float(size * 1e-6);
    auto V = [](double x, double y, double z) { return QVector3D(float(x), float(y), float(z)); };
    // Turned shapes run around from the +Y side, as in 3ds Max.
    double from = 0, arc = tau, first = tau / 4;
    auto slice = [&](int on, int start, int end) {
        if (f(on) == 0)
            return;
        arc = std::fmod(f(start) - f(end), tau);
        if (arc <= 0)
            arc += tau;
        from = std::fmod(f(end), tau);
    };
    auto around = [&](double u) { return from + u * arc + first; };
    switch (kinds[k->id]) {
    case 0: {
        const double l = f(0), w = f(1), h = f(2);
        const int nx = n(3, 1), ny = n(4, 1), nz = n(5, 1);
        b.sheet(nx, ny, [&](double u, double v) { return V(w / 2 - w * u, -l / 2 + l * v, 0); }, 1, 2);
        b.sheet(nx, ny, [&](double u, double v) { return V(-w / 2 + w * u, -l / 2 + l * v, h); }, 0, 4);
        b.sheet(nx, nz, [&](double u, double v) { return V(-w / 2 + w * u, -l / 2, h * v); }, 4, 8);
        b.sheet(ny, nz, [&](double u, double v) { return V(w / 2, -l / 2 + l * u, h * v); }, 3, 16);
        b.sheet(nx, nz, [&](double u, double v) { return V(w / 2 - w * u, l / 2, h * v); }, 5, 32);
        b.sheet(ny, nz, [&](double u, double v) { return V(-w / 2, l / 2 - l * u, h * v); }, 2, 64);
        out = b.done(f(6, 1) != 0);
        return true;
    }
    case 1: {
        const double r = f(0), hemi = std::clamp(f(3), 0., 0.9999), cut = (1 - hemi) * tau / 2;
        const int segs = std::max(4, n(1, 32));
        slice(7, 8, 9);
        const int rows = std::max(2, hemi > 0 && f(4) == 0 ? int(std::ceil(cut / (tau / segs))) : segs / 2);
        const double lift = f(5) != 0 ? (hemi > 0 ? -r * std::cos(cut) : r) : 0;
        const quint32 smooth = f(2, 1) != 0 ? 1 : 0;
        b.sheet(segs, rows, [&](double u, double v) {
            const double a = (1 - v) * cut, t = around(u);
            const double ring = v == 0 && hemi <= 0 ? 0 : v == 1 ? 0 : r * std::sin(a);
            return V(ring * std::cos(t), ring * std::sin(t), r * std::cos(a) + lift);
        }, 1, smooth);
        if (hemi > 0)
            b.sheet(segs, 1, [&](double u, double v) {
                const double t = around(1 - u), ring = v == 0 ? 0 : r * std::sin(cut);
                return V(ring * std::cos(t), ring * std::sin(t), r * std::cos(cut) + lift);
            }, 0, 2);
        out = b.done(f(6, 1) != 0);
        return true;
    }
    case 2:
    case 4: {
        const bool cone = kinds[k->id] == 4;
        const int c = cone ? 1 : 0; // a cone has one more radius in front
        const double r1 = f(0), r2 = cone ? f(1) : r1, h = f(1 + c);
        const int hs = n(2 + c, 5), caps = n(3 + c, 1), sides = std::max(3, n(4 + c, 18));
        const quint32 smooth = f(5 + c, 1) != 0 ? 1 : 0;
        slice(6 + c, 7 + c, 8 + c);
        if (f(6 + c) == 0)
            first = 0;
        b.sheet(sides, hs, [&](double u, double v) { const double r = r1 + (r2 - r1) * v; return V(r * std::cos(around(u)), r * std::sin(around(u)), h * v); }, 2, smooth ? 8 : 0);
        auto cap = [&](double r, double z, bool top) {
            const qsizetype before = b.uv.size();
            b.sheet(sides, caps, [&](double u, double v) { const double t = around(top ? u : 1 - u), q = r * (1 - v); return V(q * std::cos(t), q * std::sin(t), z); }, top ? 1 : 0, 1);
            for (qsizetype q = before; q < b.uv.size(); ++q) {
                const QVector3D x = b.s.mesh.points[b.s.mesh.corners[q]];
                b.uv[q] = QVector2D(float(0.5 + (top ? 1 : -1) * x.x() / (2 * std::max(1e-9, std::abs(r)))), float(0.5 + x.y() / (2 * std::max(1e-9, std::abs(r)))));
            }
        };
        cap(r1, 0, false);
        cap(r2, h, true);
        out = b.done(f(9 + c, 1) != 0);
        return true;
    }
    case 5: {
        const double ro = std::max(f(0), f(1)), ri = std::min(f(0), f(1)), h = f(2);
        const int sides = std::max(3, n(3, 18)), caps = n(4, 1), hs = n(5, 5);
        slice(7, 8, 9);
        const quint32 smooth = f(6, 1) != 0 ? 8 : 0;
        b.sheet(sides, hs, [&](double u, double v) { return V(ro * std::cos(around(u)), ro * std::sin(around(u)), h * v); }, 2, smooth);
        b.sheet(sides, hs, [&](double u, double v) { return V(ri * std::cos(around(1 - u)), ri * std::sin(around(1 - u)), h * v); }, 3, smooth);
        b.sheet(sides, caps, [&](double u, double v) { const double r = ro + (ri - ro) * v; return V(r * std::cos(around(u)), r * std::sin(around(u)), h); }, 0, 1);
        b.sheet(sides, caps, [&](double u, double v) { const double r = ro + (ri - ro) * v; return V(r * std::cos(around(1 - u)), r * std::sin(around(1 - u)), 0); }, 1, 1);
        out = b.done(f(10, 1) != 0);
        return true;
    }
    case 3: {
        const double r1 = f(0), r2 = f(1), turn = f(2), twist = f(3);
        const int segs = std::max(3, n(4, 24)), sides = std::max(3, n(5, 12));
        const int smooth = int(f(6, 2));
        slice(7, 9, 8);
        b.sheet(segs, sides, [&](double u, double v) {
            const double a = v * tau + turn + twist * u, t = around(u), r = r1 + r2 * std::cos(a);
            return V(r * std::cos(t), r * std::sin(t), r2 * std::sin(a));
        }, 0, smooth == 0 ? 0 : 1);
        out = b.done(f(10, 1) != 0);
        return true;
    }
    case 6: {
        // A ball of triangles, from a solid with 4, 8 or 20 sides.
        const double r = f(0);
        const int segs = std::clamp(n(1, 4), 1, 200), base = int(f(2, 2));
        QVector<QVector3D> v;
        QVector<int> t;
        if (base == 0) {
            const double s = std::sqrt(8.) / 3, a = tau / 3;
            v << V(0, 0, 1);
            for (int q = 0; q < 3; ++q)
                v << V(s * std::cos(a * q), s * std::sin(a * q), -1. / 3);
            t = {0, 1, 2, 0, 2, 3, 0, 3, 1, 1, 3, 2};
        } else if (base == 1) {
            v << V(0, 0, 1) << V(1, 0, 0) << V(0, 1, 0) << V(-1, 0, 0) << V(0, -1, 0) << V(0, 0, -1);
            t = {0, 1, 2, 0, 2, 3, 0, 3, 4, 0, 4, 1, 5, 2, 1, 5, 3, 2, 5, 4, 3, 5, 1, 4};
        } else {
            const double z = 1 / std::sqrt(5.), s = 2 * z;
            v << V(0, 0, 1);
            for (int q = 0; q < 5; ++q)
                v << V(s * std::cos(tau * q / 5), s * std::sin(tau * q / 5), z);
            for (int q = 0; q < 5; ++q)
                v << V(s * std::cos(tau * (q + 0.5) / 5), s * std::sin(tau * (q + 0.5) / 5), -z);
            v << V(0, 0, -1);
            for (int q = 0; q < 5; ++q)
                t << 0 << 1 + q << 1 + (q + 1) % 5 << 1 + q << 6 + q << 1 + (q + 1) % 5 << 1 + (q + 1) % 5 << 6 + q << 6 + (q + 1) % 5 << 11 << 6 + (q + 1) % 5 << 6 + q;
        }
        const bool half = f(3) != 0;
        const double lift = f(5) != 0 && !half ? r : 0;
        b.s.mesh.starts << 0;
        for (int q = 0; q + 2 < t.size(); q += 3) {
            auto at = [&](int x, int y) {
                const QVector3D w = v[t[q]] * float(segs - x - y) + v[t[q + 1]] * float(x) + v[t[q + 2]] * float(y);
                QVector3D d = w.normalized();
                if (half && d.z() < 0) // points just below the cut move up to it
                    d = QVector3D(d.x(), d.y(), 0).normalized();
                return b.point(d * float(r) + V(0, 0, lift));
            };
            for (int y = 0; y < segs; ++y)
                for (int x = 0; x + y < segs; ++x) {
                    auto tri = [&](int c0, int c1, int c2) {
                        if (half) { // cut off below the middle
                            float top = -1;
                            for (int c : {c0, c1, c2})
                                top = std::max(top, b.s.mesh.points[c].z() - float(lift));
                            if (top <= b.grain * 10)
                                return;
                        }
                        double u0 = 0;
                        for (int c : {c0, c1, c2}) {
                            const QVector3D d = (b.s.mesh.points[c] - V(0, 0, lift)).normalized();
                            double u = 0.5 + std::atan2(double(d.x()), -double(d.y())) / tau;
                            if (c != c0)
                                u -= std::round(u - u0);
                            else
                                u0 = u;
                            b.s.mesh.corners << c;
                            b.uv << QVector2D(float(u), float(0.5 + std::asin(std::clamp(double(d.z()), -1., 1.)) / (tau / 2)));
                        }
                        b.s.mesh.starts << int(b.s.mesh.corners.size());
                        b.s.mesh.materials << 0;
                        b.s.mesh.smoothing << (f(4, 1) != 0 ? 1u : 0u);
                    };
                    tri(at(x, y), at(x + 1, y), at(x, y + 1));
                    if (x + y + 1 < segs)
                        tri(at(x + 1, y), at(x + 1, y + 1), at(x, y + 1));
                }
        }
        out = b.done(f(6, 1) != 0);
        return true;
    }
    case 7: {
        const double l = f(0), w = f(1);
        b.sheet(n(2, 4), n(3, 4), [&](double u, double v) { return V(-w / 2 + w * u, -l / 2 + l * v, 0); }, 0, 1);
        out = b.done(f(6, 1) != 0);
        return true;
    }
    case 8: {
        const double w = f(0), d = f(1), h = f(2);
        const int nw = n(3, 1), nd = n(4, 1), nh = n(5, 1);
        const double cx[5] = {-w / 2, w / 2, w / 2, -w / 2, -w / 2}, cy[5] = {-d / 2, -d / 2, d / 2, d / 2, -d / 2};
        for (int q = 0; q < 4; ++q)
            b.sheet(q % 2 ? nd : nw, nh, [&](double u, double v) {
                return V((cx[q] + (cx[q + 1] - cx[q]) * u) * (1 - v), (cy[q] + (cy[q + 1] - cy[q]) * u) * (1 - v), h * v);
            }, 0, 2u << q);
        b.sheet(nw, nd, [&](double u, double v) { return V(w / 2 - w * u, -d / 2 + d * v, 0); }, 0, 1);
        out = b.done(f(6, 1) != 0);
        return true;
    }
    }
    return false;
}

// ---------------------------------------------------------------------------------------------------------------- modifiers

struct Modifier {
    int index = -1;
    Mat context;
    Chunk data; // what it keeps for this object
    bool worldSpace = false;
};

// Repeats what an Edit Poly did, as far as it only moved, removed or marked things. False = it did more than that.
bool editPoly(Shape& s, const Modifier& m, QString* why)
{
    struct Step {
        int op = 0;
        QHash<int, quint32> params;
        QVector<bool> picked;
        bool selection = false;
        Chunk offsets;
    };
    static const QHash<int, QString> names = {{9, "Cap"}, {14, "Split"}, {20, "Slice"}, {22, "Weld"}, {27, "MeshSmooth"}, {28, "Tessellate"}, {32, "Bevel"},
                                              {33, "Chamfer"}, {34, "Chamfer"}, {35, "Cut"}, {38, "Inset"}, {39, "Extrude"}, {40, "Extrude"}, {41, "Extrude"},
                                              {43, "Connect"}, {49, "Remove"}, {50, "Remove"}, {51, "Outline"}, {82, "Bridge"}, {80, "Relax"}};
    if (!m.data)
        return true;
    QVector<Step> steps;
    for (const Chunk& c : m.data.children()) {
        if (c.id == 0x0230) {
            steps.append(Step());
            steps.last().op = c.i32(0);
        } else if (c.id == 0x0234 && !steps.isEmpty()) {
            for (const Chunk& x : c.first(0x0600).children()) {
                if (x.id == 0x0410 && x.size >= 8)
                    steps.last().params.insert(x.i32(0), x.u32(4));
                if (x.id == 0x0400)
                    if (const Chunk bits = x.first(0x2700)) {
                        const quint32 n = bits.u32(0);
                        bits.check(4, (qint64(n) + 7) / 8);
                        steps.last().selection = true;
                        steps.last().picked.resize(n);
                        for (quint32 i = 0; i < n; ++i)
                            steps.last().picked[i] = *bits.p(4 + i / 8, 1) >> (i % 8) & 1;
                    }
            }
        } else if (c.id == 0x0238 && !steps.isEmpty()) {
            steps.last().offsets = c.first(0x12C4);
        }
    }
    for (const Step& t : steps) {
        const bool nothing = t.selection && !t.picked.contains(true);
        if (t.op == 53 || t.op == 70 || t.op == 69 || t.op == 30 || t.op == 11 || (t.op == 41 && nothing))
            continue;
        *why = names.value(t.op);
        return false;
    }
    if (!steps.isEmpty() && !s.original)
        return false;
    Shape r = s;
    PolyMesh& p = r.mesh;
    for (const Step& t : steps) {
        if (t.op == 53) {
            if (!t.offsets || t.offsets.size != qint64(p.points.size()) * 12)
                return false;
            for (int i = 0; i < p.points.size(); ++i)
                p.points[i] += t.offsets.point(qint64(i) * 12);
            continue;
        }
        if (!t.picked.contains(true))
            continue;
        if (t.picked.size() != p.faces())
            return false;
        if (t.op == 11) {
            Shape q;
            q.mesh.points = p.points;
            q.mesh.starts << 0;
            for (int f = 0; f < p.faces(); ++f) {
                if (t.picked[f])
                    continue;
                q.mesh.corners += p.corners.mid(p.starts[f], p.starts[f + 1] - p.starts[f]);
                for (auto it = r.maps.begin(); it != r.maps.end(); ++it)
                    q.maps[it.key()] += it->mid(p.starts[f], p.starts[f + 1] - p.starts[f]);
                q.mesh.starts << int(q.mesh.corners.size());
                q.mesh.smoothing << p.smoothing[f];
                q.mesh.materials << p.materials[f];
            }
            if (t.params.value(26, 0)) { // points nobody uses go too
                QVector<int> to(p.points.size(), -1);
                for (int c : q.mesh.corners)
                    to[c] = 0;
                QVector<QVector3D> kept;
                for (int i = 0; i < to.size(); ++i)
                    if (!to[i]) {
                        to[i] = int(kept.size());
                        kept << q.mesh.points[i];
                    }
                for (int& c : q.mesh.corners)
                    c = to[c];
                q.mesh.points = kept;
            }
            q.original = true;
            r = q;
            continue;
        }
        for (int f = 0; f < p.faces(); ++f) {
            if (!t.picked[f])
                continue;
            if (t.op == 70)
                p.materials[f] = int(t.params.value(58, 0));
            else if (t.op == 69)
                p.smoothing[f] = (p.smoothing[f] & ~t.params.value(57, 0)) | t.params.value(56, 0);
            else if (t.op == 30) {
                std::reverse(p.corners.begin() + p.starts[f] + 1, p.corners.begin() + p.starts[f + 1]);
                for (auto it = r.maps.begin(); it != r.maps.end(); ++it)
                    std::reverse(it->begin() + p.starts[f] + 1, it->begin() + p.starts[f + 1]);
            }
        }
    }
    s = r;
    return true;
}

// UVW Map: flat, round or box-shaped wrapping paper around the object.
bool uvwMap(const Scene& scene, Shape& s, const Modifier& m)
{
    const auto refs = scene.refs(m.index);
    const Params p = scene.oldBlock(refs.value(1, -1));
    auto f = [&](int i, double other) { return scene.value(p.get(i), other); };
    const int kind = int(f(0, 0));
    if (kind != 0 && kind != 1 && kind != 2 && kind != 4)
        return false;
    const double tile[2] = {f(1, 1), f(2, 1)};
    const bool flip[2] = {f(4, 0) != 0, f(5, 0) != 0}, cap = f(7, 0) != 0;
    const double length = f(9, 1), width = f(10, 1), height = f(11, 1);
    const int axis = std::clamp(int(f(12, 2)), 0, 2), channel = f(8, 0) != 0 ? 0 : int(f(13, 1));
    if (channel <= 0)
        return channel == 0; // vertex colors
    if (length == 0 || width == 0 || height == 0)
        return false;
    bool ok = false;
    const Mat to = m.context * scene.matrix(refs.value(0, -1)).inverted(&ok);
    if (!ok)
        return false;
    const bool round = kind == 1 || kind == 2;
    static const int flat[3][3][2] = {{{2, 1}, {1, -1}, {0, 1}}, {{0, -1}, {2, 1}, {1, 1}}, {{0, -1}, {1, -1}, {2, 1}}};
    static const int turned[3][3][2] = {{{0, -1}, {2, -1}, {1, -1}}, {{2, 1}, {1, -1}, {0, 1}}, {{0, -1}, {1, -1}, {2, 1}}};
    const auto& frame = round ? turned[axis] : flat[axis];
    auto framed = [&](const QVector3D& q) {
        return std::array<double, 3>{double(q[frame[0][0]]) * frame[0][1], double(q[frame[1][0]]) * frame[1][1], double(q[frame[2][0]]) * frame[2][1]};
    };
    const double tau = 6.283185307179586;
    QVector<QVector2D> uv(s.mesh.corners.size());
    for (int face = 0; face < s.mesh.faces(); ++face) {
        const int a = s.mesh.starts[face], e = s.mesh.starts[face + 1];
        QVector3D n;
        for (int c = a + 1; c + 1 < e; ++c)
            n += QVector3D::crossProduct(s.mesh.points.value(s.mesh.corners[c]) - s.mesh.points.value(s.mesh.corners[a]),
                                         s.mesh.points.value(s.mesh.corners[c + 1]) - s.mesh.points.value(s.mesh.corners[a]));
        const auto fn = framed(to.turn(n));
        int side = 2;
        double sign = 1;
        bool capped = false;
        if (kind == 4) {
            const double w[3] = {fn[0] / width, fn[1] / length, fn[2] / height};
            side = std::abs(w[0]) >= std::abs(w[1]) && std::abs(w[0]) >= std::abs(w[2]) ? 0 : std::abs(w[1]) >= std::abs(w[2]) ? 1 : 2;
            sign = w[side] < 0 ? -1 : 1;
        } else if (kind == 1 && cap) {
            capped = std::abs(fn[2] / height) > std::max(std::abs(fn[0] / (length / 2)), std::abs(fn[1] / (width / 2)));
        }
        double low = 1e9, high = -1e9, sum = 0;
        int angled = 0;
        QVector<bool> pole(e - a, false);
        for (int c = a; c < e; ++c) {
            const auto q = framed(to.map(s.mesh.points.value(s.mesh.corners[c])));
            double u = 0, v = 0;
            if (kind == 0) {
                u = q[0] / width + 0.5;
                v = q[1] / length + 0.5;
            } else if (kind == 4) {
                const double x = q[0] / width, y = q[1] / length, z = q[2] / height;
                u = 0.5 + (side == 0 ? sign * y : side == 1 ? -sign * x : sign * x);
                v = 0.5 + (side == 2 ? y : z);
            } else {
                const double x = q[0] / (length / 2), y = q[1] / (width / 2), z = q[2] / (height / 2);
                if (capped) {
                    u = 0.5 - y / 2;
                    v = 0.5 + x / 2;
                } else {
                    u = 0.5 + std::atan2(x, -y) / tau;
                    const double r = std::sqrt(x * x + y * y + z * z);
                    v = kind == 1 ? q[2] / height + 0.5 : 0.5 + (r > 0 ? std::asin(std::clamp(z / r, -1., 1.)) : 0) / (tau / 2);
                    pole[c - a] = std::hypot(x, y) < 1e-4 * (kind == 1 ? 1 : std::max(r, 1e-9));
                    if (!pole[c - a]) {
                        low = std::min(low, u);
                        high = std::max(high, u);
                    }
                }
            }
            uv[c] = QVector2D(float(u), float(v));
        }
        if (round && !capped) {
            // A face over the seam must not run backwards through the whole picture.
            const bool seam = high - low > 0.5;
            for (int c = a; c < e; ++c)
                if (!pole[c - a]) {
                    if (seam && uv[c].x() > 0.5f)
                        uv[c].setX(uv[c].x() - 1);
                    sum += uv[c].x();
                    ++angled;
                }
            for (int c = a; c < e; ++c)
                if (pole[c - a])
                    uv[c].setX(kind == 1 || !angled ? 0.5f : float(sum / angled));
        }
        for (int c = a; c < e; ++c)
            for (int k = 0; k < 2; ++k)
                uv[c][k] = float((flip[k] ? 1 - double(uv[c][k]) : double(uv[c][k])) * tile[k]);
    }
    s.maps.insert(channel, uv);
    return true;
}

// Symmetry: one half is cut off and replaced by the mirrored other half.
bool symmetry(const Scene& scene, Shape& s, const Modifier& m)
{
    const auto refs = scene.refs(m.index);
    const Params p = scene.block(refs.value(0, -1), m.index);
    const int axis = int(scene.value(p.get(0), 0));
    if (axis < 0 || axis > 2)
        return false;
    const bool cut = scene.value(p.get(1), 1) != 0, weld = scene.value(p.get(2), 1) != 0, flip = scene.value(p.get(4), 0) != 0;
    const float near = weld ? float(std::max(1e-6, scene.value(p.get(3), 0.1))) : 0;
    bool ok = false;
    const Mat to = m.context * (refs.contains(1) ? scene.matrix(refs[1]) : Mat()).inverted(&ok);
    bool back = false;
    const Mat from = to.inverted(&back);
    if (!ok || !back)
        return false;
    const float keep = flip ? -1 : 1;
    PolyMesh q;
    QHash<int, QVector<QVector2D>> maps;
    QVector<QVector3D> at(s.mesh.points.size());
    for (int i = 0; i < at.size(); ++i)
        at[i] = to.map(s.mesh.points[i]);
    q.starts << 0;
    QHash<quint64, int> onEdge;
    q.points = at;
    const float tiny = near > 0 ? std::min(near, 1e-3f) : 1e-5f;
    for (int f = 0; f < s.mesh.faces(); ++f) {
        const int a = s.mesh.starts[f], n = s.mesh.starts[f + 1] - a;
        int made = 0;
        const qsizetype before = q.corners.size();
        for (int k = 0; k < n; ++k) {
            const int c = a + k, d = a + (k + 1) % n, v = s.mesh.corners[c], w = s.mesh.corners[d];
            if (v < 0 || w < 0)
                return false;
            const float x = at[v][axis] * keep, y = at[w][axis] * keep;
            auto put = [&](int point, float t) {
                q.corners << point;
                for (auto it = s.maps.constBegin(); it != s.maps.constEnd(); ++it)
                    maps[it.key()] << (*it)[c] + ((*it)[d] - (*it)[c]) * t;
                ++made;
            };
            if (!cut || x >= -tiny)
                put(v, 0);
            if (cut && ((x > tiny && y < -tiny) || (x < -tiny && y > tiny))) {
                const quint64 key = quint64(std::min(v, w)) << 32 | quint64(std::max(v, w));
                const float t = x / (x - y);
                if (!onEdge.contains(key)) {
                    onEdge.insert(key, int(q.points.size()));
                    q.points << at[v] + (at[w] - at[v]) * t;
                }
                put(onEdge[key], t);
            }
        }
        bool inside = false;
        for (qsizetype c = before; c < q.corners.size(); ++c)
            inside |= q.points[q.corners[c]][axis] * keep > tiny;
        if (made < 3 || (cut && !inside)) {
            q.corners.resize(before);
            for (auto it = maps.begin(); it != maps.end(); ++it)
                it->resize(before);
            continue;
        }
        q.starts << int(q.corners.size());
        q.smoothing << s.mesh.smoothing.value(f, 1);
        q.materials << s.mesh.materials.value(f, 0);
    }
    const int faces = q.faces(), points = int(q.points.size());
    QVector<int> twin(points);
    for (int i = 0; i < points; ++i) {
        QVector3D x = q.points[i];
        if (std::abs(x[axis]) <= near) {
            x[axis] = 0;
            q.points[i] = x;
            twin[i] = i;
            continue;
        }
        x[axis] = -x[axis];
        twin[i] = int(q.points.size());
        q.points << x;
    }
    for (int f = 0; f < faces; ++f) {
        for (int c = q.starts[f + 1] - 1; c >= q.starts[f]; --c) {
            q.corners << twin[q.corners[c]];
            for (auto it = maps.begin(); it != maps.end(); ++it)
                it->append(QVector2D((*it)[c]));
        }
        q.starts << int(q.corners.size());
        q.smoothing << quint32(q.smoothing[f]);
        q.materials << int(q.materials[f]);
    }
    for (QVector3D& x : q.points)
        x = from.map(x);
    s.mesh = q;
    s.maps = maps;
    s.original = false;
    return true;
}

// ---------------------------------------------------------------------------------------------------------------- the scene

class Reader {
public:
    Reader(const Scene& s, Model3d& m) : scene(s), model(m) {}
    void run();

private:
    const Scene& scene;
    Model3d& model;
    QHash<QString, QSet<QString>> open;
    QHash<QPair<int, int>, int> materialOf; // (material, number of a part) -> number in the model
    QHash<int, Mat> worlds;
    bool lostLayout = false, smoothed = false;

    Mat world(int node, int depth = 0);
    bool hidden(int node) const;
    void node(int i);
    bool base(int i, Shape& s, const QString& name);
    void modify(Shape& s, const Modifier& m, const QString& name);
    int material(int i, int part, const QColor& wire, int depth = 0);
    void bitmap(int map, Model3d::Picture& to, int depth = 0, bool* normal = nullptr) const;
    QString nameOf(int i) const;
};

Mat Reader::world(int i, int depth)
{
    if (const auto it = worlds.constFind(i); it != worlds.constEnd())
        return *it;
    Mat m = scene.matrix(scene.refs(i).value(0, -1));
    const Chunk p = scene.objects[i].first(0x0960);
    if (const int parent = p && p.size >= 4 ? p.i32(0) : -1; depth < 1000 && parent != i && scene.is(parent, ScNode, Id(1, 0)))
        m = m * world(parent, depth + 1);
    worlds.insert(i, m);
    return m;
}

bool Reader::hidden(int i) const
{
    const Chunk p = scene.objects[i].first(0x0960);
    if (p && p.size >= 8 && p.u32(4) & 0x100000)
        return true;
    const int layer = scene.refs(i).value(6, -1);
    if (scene.super(layer) != ScLayer)
        return false;
    const Chunk f = scene.objects[layer].first(0x1020);
    return f && f.size >= 4 && f.u32(0) & 0x100000;
}

QString Reader::nameOf(int i) const
{
    for (const Chunk& c : scene.objects[i].children())
        if (c.container)
            if (const Chunk n = c.first(0x4001))
                return scene.text(n);
    return QString();
}

void Reader::bitmap(int map, Model3d::Picture& to, int depth, bool* normal) const
{
    const Class* k = scene.type(map);
    if (!k || k->super != ScTexmap || depth > 8)
        return;
    const int file = k->id == kBitmap ? 13 : k->id == kCoronaBitmap || k->id == kVrayBitmap ? 0 : -1;
    if (k->id == kBitmap || k->id == kCoronaBitmap || k->id == kVrayBitmap) {
        const Params p = scene.blockOf(map, 0);
        QStringList paths;
        if (const Value v = p.get(file); v.kind == Value::Asset)
            paths = scene.assets.value(v.guid);
        if (paths.isEmpty()) // the numbers differ between versions: any file will do
            for (const auto& list : p.values)
                for (const Value& v : list)
                    if (paths.isEmpty() && v.kind == Value::Asset)
                        paths = scene.assets.value(v.guid);
        for (const QString& path : paths) {
            if (path.isEmpty())
                continue;
            if (to.path.isEmpty())
                to.path = path;
            if (!path.startsWith("\\\\") && !path.startsWith("//") && QFileInfo(path).isFile()) {
                to.path = path;
                break;
            }
        }
        return;
    }
    if (normal && (k->id == kNormalBump || k->id == kVrayNormal || k->id == kCoronaNormal))
        *normal = true;
    // Color corrections, mixes and the like: the first picture inside.
    QVector<int> next;
    for (int r : scene.refs(map)) {
        if (scene.super(r) == ScTexmap)
            next << r;
        else if (scene.super(r) == ScBlock)
            for (int q : scene.refs(r))
                if (scene.super(q) == ScTexmap)
                    next << q;
    }
    for (int r : next) {
        bitmap(r, to, depth + 1, normal);
        if (!to.empty())
            return;
    }
}

int Reader::material(int i, int part, const QColor& wire, int depth)
{
    const Class* k = scene.type(i);
    if (k && k->super == ScMaterial && depth < 8) {
        if (k->id == kMulti) {
            // The parts are found by number; 3ds Max goes round when there are fewer.
            const Params p = scene.blockOf(i, 0);
            const auto subs = p.values.value(0), numbers = p.values.value(3);
            int found = -1;
            for (int q = 0; q < numbers.size(); ++q)
                if (int(numbers[q].number(-1)) == part)
                    found = subs.value(q).index;
            if (found < 0 && !subs.isEmpty())
                found = subs[part % int(subs.size())].index;
            if (found < 0)
                for (int r : scene.refs(i))
                    if (found < 0 && scene.super(r) == ScMaterial)
                        found = r;
            return material(found, part, wire, depth + 1);
        }
    }
    const bool known = k && k->super == ScMaterial;
    const QPair<int, int> key = known ? qMakePair(i, 0) : qMakePair(-1, int(wire.rgb() & 0xFFFFFF));
    if (const auto it = materialOf.constFind(key); it != materialOf.constEnd())
        return *it;
    Model3d::Material m;
    m.color = wire;
    if (known) {
        m.name = nameOf(i);
        m.color = QColor(150, 150, 150);
        const auto refs = scene.refs(i);
        auto color = [](const Value& v, const QColor& other) {
            if (v.kind != Value::Number || v.v.size() < 3)
                return other;
            return QColor::fromRgbF(float(std::clamp(v.v[0], 0., 1.)), float(std::clamp(v.v[1], 0., 1.)), float(std::clamp(v.v[2], 0., 1.)));
        };
        auto map = [&](int index, Model3d::Map kind, bool inverted = false) {
            Model3d::Picture p;
            bool normal = false;
            bitmap(index, p, 0, kind == Model3d::Bump ? &normal : nullptr);
            if (p.empty())
                return;
            p.inverted = inverted;
            m.maps[normal ? Model3d::Normal : kind] = p;
        };
        if (k->id == kStandard) {
            for (int r : refs) {
                if (scene.super(r) == ScShader) {
                    const bool strauss = scene.type(r)->id == Id(0x2857F450, 0);
                    m.color = color(scene.blockOf(r, 0).get(strauss ? 0 : 1), m.color);
                    if (!scene.blockOf(r, 0).values.isEmpty())
                        continue;
                    for (int q : scene.refs(r)) // 3ds Max 9 and older
                        if (scene.super(q) == ScOldBlock)
                            m.color = color(scene.oldBlock(q).get(1), m.color);
                } else if (scene.super(r) == ScTexmaps) {
                    const auto maps = scene.refs(r);
                    const Chunk on = scene.objects[r].first(0x5003);
                    const quint32 enabled = on ? on.u32(0) : 0xFFFFFFFFu;
                    if (enabled >> 1 & 1)
                        map(maps.value(3, -1), Model3d::Color);
                    if (enabled >> 5 & 1)
                        map(maps.value(11, -1), Model3d::Glow);
                    if (enabled >> 8 & 1)
                        map(maps.value(17, -1), Model3d::Bump);
                }
            }
        } else if (k->id == kPhysical) {
            const Params p = scene.blockOf(i, 0);
            m.color = color(p.get(2), m.color);
            m.roughness = float(std::clamp(p.number(4, 0.3), 0., 1.));
            const bool inverted = p.number(5, 0) != 0;
            if (inverted)
                m.roughness = 1 - m.roughness;
            m.metal = float(std::clamp(p.number(6, 0), 0., 1.));
            for (const auto& x : {std::pair(101, Model3d::Color), std::pair(104, Model3d::Roughness), std::pair(105, Model3d::Metal),
                                  std::pair(117, Model3d::Glow), std::pair(130, Model3d::Bump)})
                if (p.number(x.first + 50, 1) != 0)
                    map(p.get(x.first).index, x.second, x.second == Model3d::Roughness && inverted);
        } else if (k->id == kVray) {
            const Params p = scene.blockOf(i, 1);
            m.color = color(p.get(1), m.color);
            const bool rough = scene.blockOf(i, 2).number(89, 0) != 0;
            const double gloss = std::clamp(p.number(3, 1), 0., 1.);
            m.roughness = float(rough ? gloss : 1 - gloss);
            const Params maps = scene.blockOf(i, 4);
            auto slot = [&](int id) { const Value v = maps.get(id); return v.index >= 0 ? v.index : refs.value(id - 93, -1); };
            map(slot(100), Model3d::Color);
            map(slot(104), Model3d::Roughness, !rough);
        } else if (k->id == kCoronaPhysical || k->id == kCoronaLegacy) {
            const Params p = scene.blockOf(i, 0);
            const bool legacy = k->id == kCoronaLegacy;
            m.color = color(p.get(legacy ? 101 : 102), m.color);
            map(p.get(legacy ? 141 : 103).index, Model3d::Color);
            if (!legacy)
                map(p.get(132).index, Model3d::Roughness);
        }
        if (m.maps[Model3d::Color].empty() && k->id != kStandard && k->id != kPhysical && k->id != kVray) {
            // A material of a plug-in: its first picture is nearly always the color.
            QVector<int> next;
            for (int r : refs) {
                if (scene.super(r) == ScTexmap)
                    next << r;
                else if (scene.super(r) == ScMaterial)
                    return material(r, part, wire, depth + 1);
            }
            for (int r : next)
                if (m.maps[Model3d::Color].empty())
                    map(r, Model3d::Color);
        }
    }
    const int index = int(model.materials.size());
    model.materials.append(m);
    materialOf.insert(key, index);
    return index;
}

bool Reader::base(int i, Shape& s, const QString& name)
{
    const Class* k = scene.type(i);
    if (!k)
        return false;
    if (k->super == ScGeometry) {
        if (k->id == kEditableMesh)
            s = editableMesh(scene.objects[i]);
        else if (k->id == kEditablePoly)
            s = editablePoly(scene.objects[i]);
        else if (!primitive(scene, i, s)) {
            // (the thing a camera or a light points at is no shape)
            if (k->id != Id(0x1020, 0))
                open[k->name.isEmpty() ? QStringLiteral("a plug-in object") : k->name].insert(name);
            return false;
        }
        return s.mesh.faces() > 0;
    }
    return false;
}

void Reader::modify(Shape& s, const Modifier& m, const QString& name)
{
    const Class* k = scene.type(m.index);
    if (!k || (k->super != ScModifier && k->super != ScWorldModifier))
        return;
    if (const Chunk info = scene.objects[m.index].first(0x39BF); info && (info.first(0x0110) || info.first(0x0120)))
        return; // switched off
    if (k->super == ScModifier) {
        if (k->id == kTurboSmooth || k->id == kMeshSmooth) {
            const Params p = scene.block(scene.refs(m.index).value(0, -1), m.index);
            joinTriangles(s);
            const int times = std::clamp(int(scene.value(p.get(k->id == kTurboSmooth ? 0 : 4), 1)), 0, 3);
            for (int t = 0; t < times && s.mesh.corners.size() * 2 + model.triangles.size() < 1200000; ++t) {
                // (every UV channel is a picture of the corners, so each goes through on its own)
                Shape r;
                QHash<int, QVector<QVector2D>> maps;
                r.mesh = s.mesh.subdivided(true);
                for (auto it = s.maps.constBegin(); it != s.maps.constEnd(); ++it) {
                    PolyMesh q = s.mesh;
                    q.uvs = *it;
                    maps.insert(it.key(), q.subdivided(true).uvs);
                }
                s.mesh = r.mesh;
                s.maps = maps;
                s.original = false;
                smoothed = true;
            }
            return;
        }
        if (k->id == kUvwMap && uvwMap(scene, s, m))
            return;
        if (k->id == kSymmetry && symmetry(scene, s, m))
            return;
        if (k->id == kXform) {
            const auto refs = scene.refs(m.index);
            QVector3D center;
            const int c = refs.value(1, -1);
            if (scene.super(c) == ScPosition)
                center = scene.position(c);
            else
                for (int q = 0; q < 3; ++q)
                    center[q] = float(scene.number(scene.refs(c).value(q, -1), 0));
            const Mat full = m.context * shift(center.x(), center.y(), center.z()) * scene.matrix(refs.value(0, -1)) * m.context.inverted();
            if (full.sane()) {
                for (QVector3D& p : s.mesh.points)
                    p = full.map(p);
                return;
            }
        }
        QString what;
        if (k->id == kEditPoly) {
            if (editPoly(s, m, &what))
                return;
            open[what.isEmpty() ? QStringLiteral("Edit Poly") : QStringLiteral("Edit Poly: ") + what].insert(name);
            s.original = false;
            return;
        }
        if (k->id == kEditMesh) {
            bool edits = false;
            for (const Chunk& c : m.data.first(0x4000).children())
                edits |= c.id != 0x0100 && c.id != 0x0110 && (c.id < 0x0300 || c.id >= 0x0330) && c.id < 0x0400;
            if (!edits)
                return;
        }
        if (k->id == kSmooth)
            return; // only how the light falls
    }
    const QString lower = k->name.toLower();
    // These pose the object, pick parts of it or change how it is shown; the shape at rest is what gets painted.
    for (const char* harmless : {"skin", "morph", "physique", "attribute", "edit normals", "select", "vertexpaint", "vertex paint", "material", "normal",
                                 "stl check", "cloth", "camera map", "vertex weld info", "data channel info", "preserve", "level of detail", "multires info", "hair"})
        if (lower.contains(harmless))
            return;
    if (lower.contains("unwrap"))
        lostLayout = true;
    open[k->name.isEmpty() ? QStringLiteral("a modifier of a plug-in") : k->name].insert(name);
    if (!lower.contains("uv") && !lower.contains("map"))
        s.original = false;
}

void Reader::node(int i)
{
    const auto refs = scene.refs(i);
    const Chunk& self = scene.objects[i];
    const QString name = scene.text(self.first(0x0962));
    // Down through the stack of modifiers to the object they work on.
    QVector<Modifier> stack; // top first
    int object = refs.value(1, -1);
    for (int guard = 0; scene.derived(object) && guard < 64; ++guard) {
        const auto r = scene.refs(object);
        if (r.isEmpty())
            return;
        QHash<int, Chunk> contexts;
        int c = 0;
        for (const Chunk& x : scene.objects[object].children())
            if (x.id == 0x2500)
                contexts.insert(c++, x);
        const int last = r.lastKey();
        for (auto it = r.begin(); it != r.end(); ++it) {
            if (it.key() == last)
                continue;
            Modifier m;
            m.index = it.value();
            m.worldSpace = scene.objects[object].id == 0x2033;
            if (const Chunk ctx = contexts.value(it.key())) {
                if (const Chunk tm = ctx.first(0x2510); tm && tm.size >= 48)
                    for (int a = 0; a < 4; ++a)
                        for (int b = 0; b < 3; ++b)
                            m.context.m[a][b] = double(tm.f32((a * 3 + b) * 4));
                m.data = ctx.first(0x2512);
            }
            if (!m.context.sane())
                m.context = Mat();
            stack.append(m);
        }
        object = r.last();
    }
    const quint32 kind = scene.super(object);
    if (kind == ScShape) {
        // A drawn line only becomes a surface through modifiers (Extrude, Lathe...).
        for (const Modifier& m : stack)
            if (const Class* k = scene.type(m.index); k && k->super == ScModifier && !k->name.contains("Spline"))
                open[k->name].insert(name);
        return;
    }
    if (kind != ScGeometry)
        return;
    Shape s;
    if (!base(object, s, name))
        return;
    for (int k = int(stack.size()) - 1; k >= 0; --k)
        modify(s, stack[k], name);

    // The object can sit away from its pivot point.
    Mat offset;
    if (const Chunk c = self.first(0x096C); c && c.size >= 12)
        offset = c.size >= 28 ? scaled(double(c.f32(0)), double(c.f32(4)), double(c.f32(8)), fromQuat(double(c.f32(12)), double(c.f32(16)), double(c.f32(20)), double(c.f32(24))))
                              : scaled(double(c.f32(0)), double(c.f32(4)), double(c.f32(8)));
    if (const Chunk c = self.first(0x096B); c && c.size >= 16)
        offset = offset * fromQuat(double(c.f32(0)), double(c.f32(4)), double(c.f32(8)), double(c.f32(12)));
    if (const Chunk c = self.first(0x096A); c && c.size >= 12)
        offset = offset * shift(double(c.f32(0)), double(c.f32(4)), double(c.f32(8)));
    Mat place = offset * world(i);
    if (!place.sane())
        place = Mat();

    // Color of the wires, for objects without a material.
    QColor wire(204, 204, 204);
    if (const Chunk c = self.first(0x0974); c && c.size == 4)
        wire = QColor(int(c.u32(0) & 255), int(c.u32(0) >> 8 & 255), int(c.u32(0) >> 16 & 255));
    const int mtl = refs.value(3, -1);
    QHash<int, int> cache;
    for (int& id : s.mesh.materials) {
        auto it = cache.constFind(id);
        if (it == cache.constEnd())
            it = cache.insert(id, material(mtl, id, wire));
        id = *it;
    }
    // The first UV channel is the one pictures use.
    QVector<QVector2D> uv = s.maps.value(1);
    if (uv.size() != s.mesh.corners.size()) {
        uv.clear();
        for (const auto& other : s.maps)
            if (uv.isEmpty() && other.size() == s.mesh.corners.size())
                uv = other;
    }
    for (QVector2D& u : uv)
        u.setY(1 - u.y());
    s.mesh.uvs = uv;
    model.parts << (name.isEmpty() ? QStringLiteral("Object %1").arg(model.parts.size() + 1) : name);
    s.mesh.addTo(model, place.qt(), int(model.parts.size()) - 1);
}

void Reader::run()
{
    QVector<int> shown, away;
    for (int i = 0; i < scene.objects.size(); ++i)
        if (scene.is(i, ScNode, Id(1, 0)))
            (hidden(i) ? away : shown) << i;
    int damaged = 0;
    auto take = [&](const QVector<int>& list) {
        for (int i : list) {
            try {
                node(i);
            } catch (const Bad&) {
                ++damaged;
            }
        }
        return !model.triangles.isEmpty();
    };
    if (!take(shown)) {
        open.clear();
        take(away);
    } else if (!away.isEmpty()) {
        model.notes << QStringLiteral("Objects that are hidden in the 3ds Max scene are left out.");
    }
    if (damaged)
        model.notes << QStringLiteral("%1 damaged object(s) could not be read.").arg(damaged);
    if (smoothed)
        model.notes << QStringLiteral("TurboSmooth and MeshSmooth were applied.");
    if (lostLayout)
        model.notes << QStringLiteral("The texture layout made with Unwrap UVW can only be read by 3ds Max itself. Export the model from 3ds Max as FBX or "
                                      "OBJ to keep that layout, or collapse the modifiers there and save again.");
    if (!open.isEmpty()) {
        model.needsProgram = "3dsmax";
        QStringList names = open.keys();
        names.sort();
        for (const QString& n : names) {
            QStringList objects(open[n].begin(), open[n].end());
            objects.sort();
            const int more = int(objects.size()) - 3;
            model.needsWhy << QStringLiteral("%1 (%2)").arg(n, QStringList(objects.mid(0, 3)).join(", ") + (more > 0 ? QStringLiteral(" and %1 more").arg(more) : QString()));
        }
    }
}

} // namespace

bool ModelImport::readMax(const QString& path, Model3d& model, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = file.errorString();
        return false;
    }
    const QByteArray data = file.readAll();
    try {
        const Scene scene(data);
        Reader(scene, model).run();
    } catch (const Bad& e) {
        if (error)
            *error = QStringLiteral("The 3ds Max scene could not be read: %1.").arg(QString::fromUtf8(e.what()));
        return false;
    }
    model.zUpToYUp();
    if (model.triangles.isEmpty() && error)
        *error = QStringLiteral("There are no surfaces in this 3ds Max scene that can be read without 3ds Max. Export the model there as FBX or OBJ.");
    return !model.triangles.isEmpty();
}
