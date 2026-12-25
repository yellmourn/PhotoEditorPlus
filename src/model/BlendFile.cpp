// Reads Blender's own files (2.4x to 5.x). A .blend file is a memory dump with a description of every structure in it
// ("DNA"), so fields are looked up by name and old and new files go through the same code.
#include "Inflate.h"
#include "ModelImport.h"

#include <zstd.h>

#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QQuaternion>
#include <QSet>
#include <QtEndian>

#include <cmath>
#include <cstring>



namespace {

struct Bad : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Field {
    QByteArray name; // without stars and brackets
    int type = 0; // index in the type list
    int offset = 0;
    int size = 0; // of all of it
    int count = 1;
    bool pointer = false;
};
struct Struct {
    int type = 0;
    int size = 0;
    QHash<QByteArray, Field> fields;
};
struct Block {
    quint32 code = 0;
    quint64 old = 0;
    qint64 at = 0, length = 0;
    int structure = 0;
    qint64 count = 0;
};

class Blend {
public:
    QByteArray data;
    bool big = false, wide = true;
    int version = 0;
    QVector<Block> blocks;
    QHash<quint64, int> byAddress;
    QVector<QByteArray> types;
    QVector<int> typeSizes;
    QVector<Struct> structs;
    QHash<QByteArray, int> structOf;

    quint16 u16(qint64 at) const { check(at, 2); return big ? qFromBigEndian<quint16>(data.constData() + at) : qFromLittleEndian<quint16>(data.constData() + at); }
    quint32 u32(qint64 at) const { check(at, 4); return big ? qFromBigEndian<quint32>(data.constData() + at) : qFromLittleEndian<quint32>(data.constData() + at); }
    quint64 u64(qint64 at) const { check(at, 8); return big ? qFromBigEndian<quint64>(data.constData() + at) : qFromLittleEndian<quint64>(data.constData() + at); }
    float f32(qint64 at) const { const quint32 v = u32(at); float f; std::memcpy(&f, &v, 4); return f; }
    quint64 ptr(qint64 at) const { return wide ? u64(at) : u32(at); }
    int ptrSize() const { return wide ? 8 : 4; }
    void check(qint64 at, qint64 n) const
    {
        if (at < 0 || n < 0 || at > data.size() - n)
            throw Bad("it ends too early");
    }

    void open(const QString& path);

private:
    void readDna(const Block& b);
};

// One structure in the file.
struct Ref {
    const Blend* f = nullptr;
    int s = -1;
    qint64 at = 0;

    explicit operator bool() const { return f && s >= 0; }
    const Field* field(const char* name) const
    {
        if (!*this)
            return nullptr;
        const auto& h = f->structs[s].fields;
        const auto it = h.constFind(QByteArray::fromRawData(name, qsizetype(std::strlen(name))));
        return it == h.constEnd() ? nullptr : &*it;
    }
    const Field* field(std::initializer_list<const char*> names) const
    {
        for (const char* n : names)
            if (const Field* x = field(n))
                return x;
        return nullptr;
    }
    double number(std::initializer_list<const char*> names, double other = 0, int index = 0) const
    {
        const Field* x = field(names);
        return x ? read(*x, index) : other;
    }
    double number(const char* name, double other = 0, int index = 0) const { return number({name}, other, index); }
    int integer(std::initializer_list<const char*> names, int other = 0, int index = 0) const { return int(number(names, other, index)); }
    int integer(const char* name, int other = 0, int index = 0) const { return int(number({name}, other, index)); }
    double read(const Field& x, int index) const
    {
        if (x.pointer || index >= x.count)
            return 0;
        const QByteArray& t = f->types[x.type];
        const int size = x.size / x.count;
        const qint64 p = at + x.offset + qint64(index) * size;
        if (t == "float")
            return double(f->f32(p));
        if (t == "double") {
            const quint64 v = f->u64(p);
            double d;
            std::memcpy(&d, &v, 8);
            return d;
        }
        switch (size) {
        case 1: f->check(p, 1); return double(qint8(f->data[p]));
        case 2: return t.startsWith('u') ? double(f->u16(p)) : double(qint16(f->u16(p)));
        case 4: return t.startsWith('u') ? double(f->u32(p)) : double(qint32(f->u32(p)));
        case 8: return double(qint64(f->u64(p)));
        }
        return 0;
    }
    QVector3D vector(std::initializer_list<const char*> names, const QVector3D& other = QVector3D()) const
    {
        const Field* x = field(names);
        if (!x || x->count < 3)
            return other;
        return QVector3D(float(read(*x, 0)), float(read(*x, 1)), float(read(*x, 2)));
    }
    QString text(std::initializer_list<const char*> names) const
    {
        const Field* x = field(names);
        if (!x || x->pointer)
            return QString();
        f->check(at + x->offset, x->size);
        const char* p = f->data.constData() + at + x->offset;
        return QString::fromUtf8(p, qsizetype(qstrnlen(p, uint(x->size))));
    }
    quint64 address(std::initializer_list<const char*> names, int index = 0) const
    {
        const Field* x = field(names);
        if (!x || !x->pointer || index >= x->count)
            return 0;
        return f->ptr(at + x->offset + index * f->ptrSize());
    }
    quint64 address(const char* name) const { return address({name}); }
    Ref follow(std::initializer_list<const char*> names) const { return go(address(names)); }
    Ref follow(const char* name) const { return go(address(name)); }
    Ref go(quint64 a, qint64 index = 0) const
    {
        const auto it = f && a ? f->byAddress.constFind(a) : QHash<quint64, int>::const_iterator();
        if (!f || !a || it == f->byAddress.constEnd())
            return Ref();
        const Block& b = f->blocks[*it];
        const int size = f->structs[b.structure].size;
        if (index < 0 || (index + 1) * size > b.length)
            return Ref();
        return Ref{f, b.structure, b.at + index * size};
    }
    const Block* block(quint64 a) const
    {
        const auto it = f->byAddress.constFind(a);
        return !a || it == f->byAddress.constEnd() ? nullptr : &f->blocks[*it];
    }
    QString pointedText(std::initializer_list<const char*> names) const
    {
        const Block* b = *this ? block(address(names)) : nullptr;
        if (!b)
            return QString();
        const char* p = f->data.constData() + b->at;
        return QString::fromUtf8(p, qsizetype(qstrnlen(p, uint(std::min<qint64>(b->length, 1024)))));
    }
    // A structure inside this one.
    Ref inner(std::initializer_list<const char*> names) const
    {
        const Field* x = field(names);
        if (!x || x->pointer)
            return Ref();
        const int st = f->structOf.value(f->types[x->type], -1);
        return st < 0 ? Ref() : Ref{f, st, at + x->offset};
    }
    Ref inner(const char* name) const { return inner({name}); }
    // All of a linked list.
    QVector<Ref> list(std::initializer_list<const char*> names) const
    {
        QVector<Ref> out;
        const Field* x = field(names);
        if (!x || x->pointer || x->size < f->ptrSize())
            return out;
        quint64 a = f->ptr(at + x->offset); // ListBase: first, last
        QSet<quint64> seen;
        while (a && !seen.contains(a) && out.size() < 1000000) {
            seen.insert(a);
            const Ref r = go(a);
            if (!r)
                break;
            out.append(r);
            a = f->ptr(r.at); // every list item starts with "next"
        }
        return out;
    }
    QString idName() const // "MEBody" -> "Body"
    {
        return inner("id").text({"name"}).mid(2);
    }
};

void Blend::open(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        throw Bad(file.errorString().toStdString());
    data = file.readAll();
    if (data.startsWith("\x1f\x8b")) {
        data = Gz::unpack(data);
        if (data.isEmpty())
            throw Bad("it could not be unpacked");
    } else if (data.size() > 4 && qFromLittleEndian<quint32>(data.constData()) == 0xFD2FB528u) {
        // Pieces of about a megabyte, one after the other, and a table at the end.
        QByteArray out;
        ZSTD_DCtx* ctx = ZSTD_createDCtx();
        ZSTD_inBuffer in{data.constData(), size_t(data.size()), 0};
        QByteArray buffer(int(ZSTD_DStreamOutSize()) * 8, Qt::Uninitialized);
        bool ok = true;
        while (ok && in.pos < in.size) {
            ZSTD_outBuffer o{buffer.data(), size_t(buffer.size()), 0};
            const size_t r = ZSTD_decompressStream(ctx, &o, &in);
            ok = !ZSTD_isError(r) && qint64(out.size()) + qint64(o.pos) < (qint64(8) << 30);
            if (ok)
                out.append(buffer.constData(), qsizetype(o.pos));
        }
        ZSTD_freeDCtx(ctx);
        if (out.isEmpty())
            throw Bad("it could not be unpacked");
        data = out;
    }
    if (!data.startsWith("BLENDER"))
        throw Bad("it isn't a Blender file");
    check(0, 17);
    qint64 at = 12;
    bool large = false;
    if (data[7] == '_' || data[7] == '-') {
        wide = data[7] == '-';
        big = data[8] == 'V';
        version = data.mid(9, 3).toInt();
    } else {
        at = data.mid(7, 2).toInt();
        if (at < 17 || data.mid(10, 2).toInt() != 1)
            throw Bad("it was saved by a newer Blender than this program knows");
        large = true;
        version = data.mid(13, 4).toInt();
    }
    int dna = -1;
    while (at + 16 <= data.size()) {
        Block b;
        b.code = qFromBigEndian<quint32>(data.constData() + at);
        qint64 count = 0;
        if (large) {
            check(at, 32);
            b.structure = int(u32(at + 4));
            b.old = u64(at + 8);
            b.length = qint64(u64(at + 16));
            count = qint64(u64(at + 24));
            at += 32;
        } else {
            check(at, wide ? 24 : 20);
            b.length = u32(at + 4);
            b.old = ptr(at + 8);
            b.structure = int(u32(at + 8 + ptrSize()));
            count = u32(at + 12 + ptrSize());
            at += 16 + ptrSize();
        }
        if (b.code == 0x454e4442) // ENDB
            break;
        if (b.length < 0 || b.length > data.size() - at)
            break; // cut off: use what there is
        b.at = at;
        b.count = count;
        at += b.length;
        if (b.code == 0x444e4131) // DNA1
            dna = int(blocks.size());
        else if (b.old && !byAddress.contains(b.old))
            byAddress.insert(b.old, int(blocks.size()));
        blocks.append(b);
    }
    if (dna < 0)
        throw Bad("it is damaged or incomplete");
    readDna(blocks[dna]);
    for (Block& b : blocks)
        if (b.structure < 0 || b.structure >= structs.size())
            b.structure = 0;
}

void Blend::readDna(const Block& b)
{
    qint64 at = b.at;
    const qint64 end = b.at + b.length;
    auto mark = [&](const char* m) {
        while (at < end && (at - b.at) % 4)
            ++at;
        check(at, 4);
        if (std::memcmp(data.constData() + at, m, 4) != 0)
            throw Bad("its description is damaged");
        at += 4;
    };
    auto strings = [&] {
        QVector<QByteArray> out;
        const quint32 n = u32(at);
        at += 4;
        if (n > 1000000)
            throw Bad("its description is damaged");
        for (quint32 i = 0; i < n; ++i) {
            const qint64 e = data.indexOf('\0', at);
            if (e < 0 || e >= end)
                throw Bad("its description is damaged");
            out.append(data.mid(at, e - at));
            at = e + 1;
        }
        return out;
    };
    mark("SDNA");
    mark("NAME");
    const QVector<QByteArray> names = strings();
    mark("TYPE");
    types = strings();
    mark("TLEN");
    for (int i = 0; i < types.size(); ++i, at += 2)
        typeSizes.append(u16(at));
    mark("STRC");
    const quint32 n = u32(at);
    at += 4;
    if (n > 100000)
        throw Bad("its description is damaged");
    for (quint32 i = 0; i < n; ++i) {
        Struct s;
        s.type = u16(at);
        const int fields = u16(at + 2);
        at += 4;
        if (s.type >= types.size())
            throw Bad("its description is damaged");
        s.size = typeSizes[s.type];
        int offset = 0;
        for (int k = 0; k < fields; ++k, at += 4) {
            Field x;
            x.type = u16(at);
            const int name = u16(at + 2);
            if (x.type >= types.size() || name >= names.size())
                throw Bad("its description is damaged");
            QByteArray t = names[name];
            x.pointer = t.startsWith('*') || t.startsWith('(');
            for (int p = 0; (p = int(t.indexOf('[', p))) >= 0; ++p)
                x.count *= std::max(1, t.mid(p + 1, t.indexOf(']', p) - p - 1).toInt());
            const int bracket = int(t.indexOf('['));
            if (bracket >= 0)
                t.truncate(bracket);
            t.replace('*', "").replace('(', "").replace(')', "");
            x.name = t;
            x.offset = offset;
            x.size = x.count * (x.pointer ? ptrSize() : typeSizes[x.type]);
            offset += x.size;
            s.fields.insert(x.name, x);
        }
        structOf.insert(types[s.type], int(structs.size()));
        structs.append(s);
    }
    if (structs.isEmpty())
        throw Bad("its description is damaged");
}

// ----------------------------------------------------------------------------------------------------------------

const char* const kModifiers[] = {
    "", "Subdivision Surface", "Lattice", "Curve", "Build", "Mirror", "Decimate", "Wave", "Armature", "Hook", "Soft Body", "Boolean",
    "Array", "Edge Split", "Displace", "UV Project", "Smooth", "Cast", "Mesh Deform", "Particle System", "Particle Instance", "Explode",
    "Cloth", "Collision", "Bevel", "Shrinkwrap", "Fluid", "Mask", "Simple Deform", "Multiresolution", "Surface", "Smoke", "Shape Key",
    "Solidify", "Screw", "Warp", "Vertex Weight Edit", "Vertex Weight Mix", "Vertex Weight Proximity", "Ocean", "Dynamic Paint", "Remesh",
    "Skin", "Smooth Laplacian", "Triangulate", "UV Warp", "Mesh Cache", "Laplacian Deform", "Wireframe", "Data Transfer", "Normal Edit",
    "Corrective Smooth", "Mesh Sequence Cache", "Surface Deform", "Weighted Normal", "Weld", "Fluid", "Geometry Nodes", "Mesh to Volume",
    "Volume Displace", "Volume to Mesh"};
enum { ModSubsurf = 1, ModMirror = 5 };
// These only pose the model or leave its shape alone; the shape at rest is even better to paint on.
const QSet<int> kHarmless = {8, 9, 10, 13, 19, 22, 23, 26, 27, 29, 30, 31, 32, 36, 37, 38, 40, 44, 49, 50, 51, 54, 56, 58, 59};

class Reader {
public:
    Reader(const Blend& f, Model3d& m) : file(f), model(m) {}
    void run();

private:
    const Blend& file;
    Model3d& model;
    QHash<quint64, int> materialOf; // address of a material -> number in the model
    QHash<quint64, QMatrix4x4> worlds;
    QHash<QString, QSet<QString>> open; // modifier -> objects that use it
    int plain = -1;
    int bevelled = 0, subdivided = 0;
    int others = 0; // curves, text...

    quint64 addressOf(const Ref& r) const
    {
        // (objects are blocks of their own)
        for (auto it = file.byAddress.constBegin(); it != file.byAddress.constEnd(); ++it)
            if (file.blocks[it.value()].at == r.at)
                return it.key();
        return 0;
    }
    QMatrix4x4 world(const Ref& ob, quint64 address, int depth = 0);
    QMatrix4x4 matrix(const Ref& r, std::initializer_list<const char*> names, bool* found = nullptr) const;
    void object(const Ref& ob, const QMatrix4x4& at, int depth);
    void mesh(const Ref& ob, const Ref& me, const QMatrix4x4& at);
    bool readMesh(const Ref& me, PolyMesh& out) const;
    void mirror(PolyMesh& p, const Ref& mod, const QMatrix4x4& at) const;
    int material(quint64 address);
    int noMaterial();
    void picture(const Ref& image, Model3d::Picture& to) const;
    void nodes(const Ref& tree, Model3d::Material& m) const;
};

QMatrix4x4 Reader::matrix(const Ref& r, std::initializer_list<const char*> names, bool* found) const
{
    QMatrix4x4 m;
    const Field* x = r.field(names);
    bool ok = x && !x->pointer && x->count == 16;
    if (ok) {
        for (int c = 0; c < 4; ++c)
            for (int k = 0; k < 4; ++k)
                m(k, c) = float(r.read(*x, c * 4 + k)); // kept column by column
        const double d = m.determinant();
        ok = std::isfinite(d) && std::abs(d) > 1e-30;
    }
    if (found)
        *found = ok;
    return ok ? m : QMatrix4x4();
}

QMatrix4x4 Reader::world(const Ref& ob, quint64 address, int depth)
{
    if (const auto it = worlds.constFind(address); it != worlds.constEnd())
        return *it;
    bool saved = false;
    QMatrix4x4 m = matrix(ob, {"obmat", "object_to_world"}, &saved);
    if (!saved && depth < 256) {
        const QVector3D loc = ob.vector({"loc"}) + ob.vector({"dloc"});
        const QVector3D size = ob.vector({"size", "scale"}, QVector3D(1, 1, 1)) * ob.vector({"dscale"}, QVector3D(1, 1, 1));
        QMatrix4x4 local;
        local.translate(loc);
        const int mode = ob.integer("rotmode");
        if (mode == 0) {
            const Field* q = ob.field("quat");
            const Field* dq = ob.field("dquat");
            if (q && q->count == 4) {
                auto quat = [&](const Field& x) { return QQuaternion(float(ob.read(x, 0)), float(ob.read(x, 1)), float(ob.read(x, 2)), float(ob.read(x, 3))); };
                QQuaternion v = quat(*q);
                if (dq && quat(*dq).lengthSquared() > 0)
                    v = quat(*dq) * v;
                if (v.lengthSquared() > 0)
                    local.rotate(v.normalized());
            }
        } else if (mode < 0) {
            const QVector3D axis = ob.vector({"rotAxis"}, QVector3D(0, 1, 0));
            if (axis.lengthSquared() > 0)
                local.rotate(QQuaternion::fromAxisAndAngle(axis.normalized(), float(ob.number("rotAngle") * 180 / 3.14159265358979)));
        } else {
            const QVector3D r = (ob.vector({"rot"}) + ob.vector({"drot"})) * float(180 / 3.14159265358979);
            const QQuaternion turn[3] = {QQuaternion::fromAxisAndAngle(1, 0, 0, r.x()), QQuaternion::fromAxisAndAngle(0, 1, 0, r.y()),
                                         QQuaternion::fromAxisAndAngle(0, 0, 1, r.z())};
            static const int order[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
            const int* o = order[std::clamp(mode, 1, 6) - 1];
            local.rotate(turn[o[2]] * turn[o[1]] * turn[o[0]]); // "XYZ" = first about X
        }
        local.scale(size);
        const quint64 parent = ob.address("parent");
        const Ref p = ob.go(parent);
        m = p ? world(p, parent, depth + 1) * matrix(ob, {"parentinv"}) * local : local;
    }
    worlds.insert(address, m);
    return m;
}

void Reader::picture(const Ref& image, Model3d::Picture& to) const
{
    if (!image)
        return;
    to.path = image.text({"name", "filepath"});
    if (to.path.startsWith("//"))
        to.path = to.path.mid(2); // "next to the file"
    Ref packed = image.follow("packedfile");
    if (!packed) {
        const auto list = image.list({"packedfiles"});
        if (!list.isEmpty())
            packed = list.first().follow("packedfile");
    }
    if (packed)
        if (const Block* b = packed.block(packed.address({"data"})))
            to.data = file.data.mid(b->at, std::min<qint64>(b->length, std::max<qint64>(0, qint64(packed.number("size", double(b->length))))));
}

void Reader::nodes(const Ref& tree, Model3d::Material& m) const
{
    struct Link {
        quint64 from = 0, fromSocket = 0, to = 0, toSocket = 0;
    };
    QVector<Link> links;
    for (const Ref& l : tree.list({"links"}))
        links.append({l.address("fromnode"), l.address("fromsock"), l.address("tonode"), l.address("tosock")});
    const Field* first = tree.field("nodes");
    if (!first)
        return;
    // The node plugged into the output; without one, the first that describes a surface.
    quint64 shader = 0, fallback = 0;
    quint64 a = file.ptr(tree.at + first->offset);
    QSet<quint64> seen;
    QVector<quint64> outputs;
    while (a && !seen.contains(a)) {
        seen.insert(a);
        const Ref n = tree.go(a);
        if (!n)
            break;
        const QString id = n.text({"idname"});
        if (id == "ShaderNodeOutputMaterial")
            outputs << a;
        if (!fallback && (id == "ShaderNodeBsdfPrincipled" || id == "ShaderNodeBsdfDiffuse" || id == "ShaderNodeEmission"))
            fallback = a;
        a = file.ptr(n.at);
    }
    auto walk = [&](auto&& self, quint64 node, int depth) -> quint64 {
        if (!node || depth > 12)
            return 0;
        const QString id = tree.go(node).text({"idname"});
        if (id == "ShaderNodeBsdfPrincipled" || id == "ShaderNodeBsdfDiffuse")
            return node;
        for (const Link& l : links)
            if (l.to == node)
                if (const quint64 r = self(self, l.from, depth + 1))
                    return r;
        return 0;
    };
    for (quint64 o : outputs)
        if (!shader)
            shader = walk(walk, o, 0);
    if (!shader)
        shader = fallback;
    const Ref bsdf = tree.go(shader);
    if (!bsdf)
        return;
    // Follows a wire back to the picture it comes from.
    auto image = [&](quint64 socket, Model3d::Picture& to, bool* normal = nullptr) {
        int channel = -1;
        bool inverted = false;
        auto back = [&](auto&& self, quint64 sock, quint64 node, int depth) -> bool {
            if (depth > 12)
                return false;
            for (const Link& l : links) {
                if (sock ? l.toSocket != sock : l.to != node)
                    continue;
                const Ref n = tree.go(l.from);
                const QString id = n.text({"idname"});
                if (id == "ShaderNodeTexImage") {
                    picture(n.follow("id"), to);
                    if (const Ref s = tree.go(l.fromSocket); s && s.text({"name"}) == "Alpha")
                        channel = 3;
                    return !to.empty();
                }
                if (id == "ShaderNodeSeparateRGB" || id == "ShaderNodeSeparateColor") {
                    const QString s = tree.go(l.fromSocket).text({"name"});
                    channel = s.startsWith('G') ? 1 : s.startsWith('B') ? 2 : 0;
                }
                if (id == "ShaderNodeInvert")
                    inverted = !inverted;
                if (id == "ShaderNodeNormalMap" && normal)
                    *normal = true;
                if (self(self, 0, l.from, depth + 1))
                    return true;
            }
            return false;
        };
        const bool found = back(back, socket, 0, 0);
        to.channel = found ? channel : -1;
        to.inverted = found && inverted;
        return found;
    };
    const Field* in = bsdf.field("inputs");
    if (!in)
        return;
    quint64 s = file.ptr(bsdf.at + in->offset);
    QSet<quint64> met;
    double strength = 1;
    while (s && !met.contains(s)) {
        met.insert(s);
        const Ref socket = bsdf.go(s);
        if (!socket)
            break;
        const QString name = socket.text({"name"});
        const Ref value = socket.follow("default_value");
        auto color = [&] {
            auto g = [](double v) { return float(std::pow(std::clamp(std::isfinite(v) ? v : 0., 0., 1.), 1 / 2.2)); };
            return QColor::fromRgbF(g(value.number("value", 0.8, 0)), g(value.number("value", 0.8, 1)), g(value.number("value", 0.8, 2)));
        };
        if (name == "Base Color" || name == "Color") {
            if (value)
                m.color = color();
            image(s, m.maps[Model3d::Color]);
        } else if (name == "Roughness") {
            m.roughness = float(std::clamp(value.number("value", 0.5), 0., 1.));
            image(s, m.maps[Model3d::Roughness]);
        } else if (name == "Metallic") {
            m.metal = float(std::clamp(value.number("value"), 0., 1.));
            image(s, m.maps[Model3d::Metal]);
        } else if (name == "Emission" || name == "Emission Color") {
            if (value)
                m.glow = color();
            image(s, m.maps[Model3d::Glow]);
        } else if (name == "Emission Strength") {
            strength = value.number("value", 1);
        } else if (name == "Normal") {
            Model3d::Picture p;
            bool normal = false;
            if (image(s, p, &normal))
                m.maps[normal ? Model3d::Normal : Model3d::Bump] = p;
        }
        s = file.ptr(socket.at);
    }
    if (strength <= 0) {
        m.glow = Qt::black;
        m.maps[Model3d::Glow] = Model3d::Picture();
    }
}

int Reader::noMaterial()
{
    if (plain < 0) {
        plain = int(model.materials.size());
        model.materials.append(Model3d::Material());
    }
    return plain;
}

int Reader::material(quint64 address)
{
    if (const auto it = materialOf.constFind(address); it != materialOf.constEnd())
        return *it;
    Ref any{&file, 0, 0};
    const Ref ma = any.go(address);
    if (!ma)
        return noMaterial();
    Model3d::Material m;
    m.name = ma.idName();
    m.color = QColor::fromRgbF(float(std::clamp(ma.number("r", 0.8), 0., 1.)), float(std::clamp(ma.number("g", 0.8), 0., 1.)),
                               float(std::clamp(ma.number("b", 0.8), 0., 1.)));
    if (ma.field("roughness"))
        m.roughness = float(std::clamp(ma.number("roughness"), 0., 1.));
    if (ma.field("metallic"))
        m.metal = float(std::clamp(ma.number("metallic"), 0., 1.));
    const Ref tree = ma.follow("nodetree");
    if (ma.integer("use_nodes", tree ? 1 : 0) && tree) {
        nodes(tree, m);
    } else if (const Field* slots_ = ma.field("mtex"); slots_ && slots_->pointer) {
        // Blender 2.7 and older.
        for (int i = 0; i < slots_->count; ++i) {
            const Ref mt = ma.go(ma.address({"mtex"}, i));
            const Ref tex = mt.follow("tex");
            if (!tex || tex.integer("type") != 8) // 8 = picture
                continue;
            const int mapto = mt.integer("mapto");
            if (mapto & 1 && m.maps[Model3d::Color].empty())
                picture(tex.follow("ima"), m.maps[Model3d::Color]);
            else if (mapto & 2)
                picture(tex.follow("ima"), m.maps[tex.integer("imaflag") & (1 << 5) ? Model3d::Normal : Model3d::Bump]);
        }
    }
    const int index = int(model.materials.size());
    model.materials.append(m);
    materialOf.insert(address, index);
    return index;
}

bool Reader::readMesh(const Ref& me, PolyMesh& out) const
{
    const int vertCount = me.integer({"totvert", "verts_num"});
    const int faceCount = me.integer({"totpoly", "faces_num"});
    const int loopCount = me.integer({"totloop", "corners_num"});
    const int oldFaces = me.integer({"totface", "totface_legacy"});
    if (vertCount <= 0 || vertCount > 200000000 || (faceCount <= 0 && oldFaces <= 0))
        return false;

    struct Layer {
        int type = 0;
        QString name;
        quint64 data = 0;
        bool active = false;
        bool single = false;
    };
    auto layers = [&](std::initializer_list<const char*> names) {
        QVector<Layer> list;
        const Ref cd = me.inner(names);
        if (!cd)
            return list;
        const quint64 a = cd.address("layers");
        const int n = cd.integer("totlayer");
        for (int i = 0; i < n && i < 10000; ++i) {
            const Ref l = cd.go(a, i);
            if (!l)
                break;
            Layer x;
            x.type = l.integer("type");
            x.name = l.text({"name"});
            x.data = l.address("data");
            x.active = l.integer("active_rnd") == int(std::count_if(list.begin(), list.end(), [&](const Layer& o) { return o.type == x.type; }));
            list.append(x);
        }
        return list;
    };
    QVector<Layer> vert = layers({"vdata", "vert_data"}), loop = layers({"ldata", "corner_data"}), poly = layers({"pdata", "face_data"}),
                   face = layers({"fdata", "fdata_legacy"});
    // Blender 5 keeps everything in one list. (Its kinds of data are given the numbers of the older lists here.)
    if (const Ref store = me.inner("attribute_storage")) {
        const quint64 a = store.address("dna_attributes");
        const int n = store.integer("dna_attributes_num");
        const QString uvName = me.pointedText({"default_uv_map_attribute"});
        for (int i = 0; i < n && i < 10000; ++i) {
            const Ref at = store.go(a, i);
            if (!at)
                break;
            Layer x;
            x.name = at.pointedText({"name"});
            static const QHash<int, int> kinds = {{0, 50}, {1, 45}, {3, 11}, {5, 10}, {6, 49}, {7, 48}};
            x.type = kinds.value(at.integer("data_type"), -1);
            const Ref array = at.follow("data");
            x.single = at.integer("storage_type") == 1 || array.integer("is_single") == 1;
            x.data = array.address("data");
            x.active = x.name == uvName;
            const int domain = at.integer("domain");
            (domain == 0 ? vert : domain == 3 ? loop : domain == 2 ? poly : face).append(x);
        }
    }
    auto find = [](const QVector<Layer>& list, int type, const char* name = nullptr) {
        const Layer* best = nullptr;
        for (const Layer& l : list)
            if (l.type == type && l.data && (name ? l.name == QLatin1String(name) : (!best || l.active)))
                best = &l;
        return best;
    };
    auto raw = [&](quint64 address, qint64 bytes) -> qint64 {
        const Block* b = me.block(address);
        return b && b->length >= bytes ? b->at : -1;
    };

    // Points.
    out.points.resize(vertCount);
    qint64 at = -1;
    if (const Layer* l = find(vert, 48, "position"); l && (at = raw(l->data, qint64(vertCount) * 12)) >= 0) {
        for (int i = 0; i < vertCount; ++i, at += 12)
            out.points[i] = QVector3D(file.f32(at), file.f32(at + 4), file.f32(at + 8));
    } else {
        const Layer* old = find(vert, 0);
        const quint64 a = old ? old->data : me.address("mvert");
        const Ref v = me.go(a);
        const Field* co = v.field("co");
        const Block* b = me.block(a);
        if (!co || !b)
            return false;
        const int size = file.structs[v.s].size;
        if (qint64(size) * vertCount > b->length)
            return false;
        for (int i = 0; i < vertCount; ++i) {
            const qint64 p = v.at + qint64(i) * size + co->offset;
            out.points[i] = QVector3D(file.f32(p), file.f32(p + 4), file.f32(p + 8));
        }
    }

    out.starts = {0};
    if (faceCount > 0) {
        if (loopCount <= 0 || loopCount > 800000000)
            return false;
        // Corners.
        out.corners.resize(loopCount);
        at = -1;
        if (const Layer* l = find(loop, 11, ".corner_vert"); l && (at = raw(l->data, qint64(loopCount) * 4)) >= 0) {
            for (int i = 0; i < loopCount; ++i)
                out.corners[i] = int(file.u32(at + qint64(i) * 4));
        } else {
            const Layer* old = find(loop, 26);
            const Ref l0 = me.go(old ? old->data : me.address("mloop"));
            const Field* v = l0.field("v");
            const int size = l0 ? file.structs[l0.s].size : 0;
            if (!v || raw(old ? old->data : me.address("mloop"), qint64(size) * loopCount) < 0)
                return false;
            for (int i = 0; i < loopCount; ++i)
                out.corners[i] = int(file.u32(l0.at + qint64(i) * size + v->offset));
        }
        // Faces.
        out.starts.resize(faceCount + 1);
        out.smoothing.resize(faceCount);
        out.materials.fill(0, faceCount);
        const quint64 offsets = me.address({"poly_offset_indices", "face_offset_indices"});
        if ((at = raw(offsets, qint64(faceCount + 1) * 4)) >= 0) {
            for (int i = 0; i <= faceCount; ++i)
                out.starts[i] = int(file.u32(at + qint64(i) * 4));
            out.smoothing.fill(1);
        } else {
            const Layer* old = find(poly, 25);
            const quint64 a = old ? old->data : me.address("mpoly");
            const Ref p0 = me.go(a);
            const Field *ls = p0.field("loopstart"), *tl = p0.field("totloop");
            const Field *mat = p0.field({"mat_nr", "mat_nr_legacy"}), *flag = p0.field({"flag", "flag_legacy"});
            const int size = p0 ? file.structs[p0.s].size : 0;
            if (!ls || !tl || raw(a, qint64(size) * faceCount) < 0)
                return false;
            // (put in a row: the starts don't have to be in order)
            QVector<int> corners;
            corners.reserve(loopCount);
            for (int i = 0; i < faceCount; ++i) {
                const qint64 p = p0.at + qint64(i) * size;
                const int s = int(file.u32(p + ls->offset)), n = int(file.u32(p + tl->offset));
                if (s != out.starts[i] || n < 0 || qint64(s) + n > loopCount)
                    return false;
                out.starts[i + 1] = s + n;
                out.materials[i] = mat ? qint16(file.u16(p + mat->offset)) : 0;
                out.smoothing[i] = flag && !(file.data[p + flag->offset] & 1) ? 0 : 1;
            }
        }
        if (const Layer* l = find(poly, 11, "material_index"); l && (at = raw(l->data, qint64(l->single ? 1 : faceCount) * 4)) >= 0)
            for (int i = 0; i < faceCount; ++i)
                out.materials[i] = int(file.u32(at + (l->single ? 0 : qint64(i) * 4)));
        if (const Layer* l = find(poly, 50, "sharp_face"); l && (at = raw(l->data, l->single ? 1 : faceCount)) >= 0) {
            for (int i = 0; i < faceCount; ++i)
                out.smoothing[i] = file.data[at + (l->single ? 0 : i)] ? 0 : 1;
        }
        // Places in the texture.
        if (const Layer* l = find(loop, 49); l && (at = raw(l->data, qint64(loopCount) * 8)) >= 0) {
            out.uvs.resize(loopCount);
            for (int i = 0; i < loopCount; ++i, at += 8)
                out.uvs[i] = QVector2D(file.f32(at), 1 - file.f32(at + 4));
        } else {
            const Layer* old = find(loop, 16);
            const quint64 a = old ? old->data : me.address("mloopuv");
            const Ref u0 = me.go(a);
            const Field* uv = u0.field("uv");
            const int size = u0 ? file.structs[u0.s].size : 0;
            if (uv && raw(a, qint64(size) * loopCount) >= 0) {
                out.uvs.resize(loopCount);
                for (int i = 0; i < loopCount; ++i) {
                    const qint64 p = u0.at + qint64(i) * size + uv->offset;
                    out.uvs[i] = QVector2D(file.f32(p), 1 - file.f32(p + 4));
                }
            }
        }
    } else {
        // Before Blender 2.63: faces of three or four corners.
        const Layer* old = find(face, 4);
        const quint64 a = old ? old->data : me.address("mface");
        const Ref f0 = me.go(a);
        const Field *v1 = f0.field("v1"), *v4 = f0.field("v4"), *mat = f0.field("mat_nr"), *flag = f0.field("flag");
        const int size = f0 ? file.structs[f0.s].size : 0;
        if (!v1 || !v4 || raw(a, qint64(size) * oldFaces) < 0)
            return false;
        const Layer* tf = find(face, 5);
        const quint64 ta = tf ? tf->data : me.address({"mtface", "tface"});
        const Ref t0 = me.go(ta);
        const Field* uv = t0.field("uv");
        const int tsize = t0 ? file.structs[t0.s].size : 0;
        const bool hasUv = uv && raw(ta, qint64(tsize) * oldFaces) >= 0;
        for (int i = 0; i < oldFaces; ++i) {
            const qint64 p = f0.at + qint64(i) * size;
            int v[4];
            for (int k = 0; k < 4; ++k)
                v[k] = int(file.u32(p + v1->offset + k * 4));
            const int n = v[3] ? 4 : 3;
            for (int k = 0; k < n; ++k) {
                out.corners.append(v[k]);
                if (hasUv) {
                    const qint64 q = t0.at + qint64(i) * tsize + uv->offset + k * 8;
                    out.uvs.append(QVector2D(file.f32(q), 1 - file.f32(q + 4)));
                }
            }
            out.starts.append(int(out.corners.size()));
            const Field* m = mat;
            out.materials.append(m ? (m->size == 1 ? int(file.data[p + m->offset]) : int(qint16(file.u16(p + m->offset)))) : 0);
            out.smoothing.append(flag && !(file.data[p + flag->offset] & 1) ? 0 : 1);
        }
    }
    const int flags = me.integer("flag");
    if (flags & (1 << 5) && me.field({"smoothresh", "smoothresh_legacy"})) {
        const double v = me.number({"smoothresh", "smoothresh_legacy"}, 180);
        out.smoothAngle = float(v > 3.2 ? v : v * 180 / 3.14159265); // (degrees in very old files)
    }
    return true;
}

void Reader::mirror(PolyMesh& p, const Ref& mod, const QMatrix4x4& at) const
{
    const int flags = mod.integer("flag");
    const float near = float(mod.number("tolerance", 0.001));
    QMatrix4x4 to; // where the mirror stands
    if (const quint64 a = mod.address("mirror_ob"))
        if (const Ref o = mod.go(a))
            to = const_cast<Reader*>(this)->world(o, a).inverted() * at;
    const QMatrix4x4 from = to.inverted();
    int axes = flags >> 3 & 7;
    if (!axes && mod.field("axis"))
        axes = 1 << std::clamp(mod.integer("axis"), 0, 2);
    for (int axis = 0; axis < 3; ++axis) {
        if (!(axes & 1 << axis) || p.corners.size() > 100000000)
            continue;
        const int points = int(p.points.size()), faces = p.faces();
        QVector<int> twin(points);
        for (int i = 0; i < points; ++i) {
            QVector3D q = to.map(p.points[i]);
            if (!(flags & 1 << 7) && std::abs(q[axis]) <= near) {
                twin[i] = i;
                continue;
            }
            q[axis] = -q[axis];
            twin[i] = int(p.points.size());
            p.points.append(from.map(q));
        }
        const bool uv = p.uvs.size() == p.corners.size();
        for (int f = 0; f < faces; ++f) {
            for (int c = p.starts[f + 1] - 1; c >= p.starts[f]; --c) {
                const int v = p.corners[c];
                p.corners.append(v >= 0 && v < points ? twin[v] : -1);
                if (uv) {
                    QVector2D t = p.uvs[c];
                    if (flags & 2)
                        t.setX(1 - t.x() + float(mod.number("uv_offset", 0, 0)));
                    if (flags & 4)
                        t.setY(1 - t.y() - float(mod.number("uv_offset", 0, 1)));
                    t += QVector2D(float(mod.number("uv_offset_copy", 0, 0)), -float(mod.number("uv_offset_copy", 0, 1)));
                    p.uvs.append(t);
                }
            }
            p.starts.append(int(p.corners.size()));
            p.smoothing.append(p.smoothing[f]);
            p.materials.append(p.materials[f]);
        }
    }
}

void Reader::mesh(const Ref& ob, const Ref& me, const QMatrix4x4& at)
{
    PolyMesh p;
    if (!readMesh(me, p))
        return;
    const QString name = ob.idName();
    // What the object does to its shape.
    int smooth = 0;
    bool toLimit = false;
    for (const Ref& item : ob.list({"modifiers"})) {
        const Ref head = item.field("modifier") ? item.inner("modifier") : item;
        const int type = head.integer("type");
        if (!(head.integer("mode", 1) & 1) || type <= 0) // off in the 3D view
            continue;
        if (type == ModMirror)
            mirror(p, item, at);
        else if (type == ModSubsurf) {
            if (item.integer({"subdivType"}, 0) == 1) // "simple" only adds faces
                continue;
            smooth = std::max(smooth, item.integer({"levels"}, 1));
            toLimit = !(item.integer({"flags"}, 0) & (1 << 6)); // "Use Limit Surface"
        }
        else if (!kHarmless.contains(type))
            open[type < int(std::size(kModifiers)) ? QString::fromLatin1(kModifiers[type]) : QStringLiteral("a newer modifier")].insert(name);
    }
    const Block* own = ob.block(ob.address({"mat"}));
    const Block* shared = me.block(me.address({"mat"}));
    const Block* bits = ob.block(ob.address({"matbits"}));
    QHash<int, int> cache;
    auto slot = [&](int i) {
        if (const auto it = cache.constFind(i); it != cache.constEnd())
            return *it;
        const Block* from = bits && i < bits->length && file.data[bits->at + i] ? own : shared;
        quint64 a = 0;
        // (a face with too high a number gets the last material, as in Blender)
        for (int k = std::max(0, i); k >= 0 && from; --k)
            if ((qint64(k) + 1) * file.ptrSize() <= from->length) {
                a = file.ptr(from->at + k * file.ptrSize());
                break;
            }
        const int m = a ? material(a) : noMaterial();
        cache.insert(i, m);
        return m;
    };
    for (int& m : p.materials)
        m = slot(m);
    // Smoothing by subdivision, as far as it stays quick to paint on.
    for (int i = 0; i < std::min(smooth, 3); ++i) {
        if (p.corners.size() * 2 + model.triangles.size() > 1200000)
            break;
        p = p.subdivided();
        ++subdivided;
        if (toLimit && i + 1 == std::min(smooth, 3))
            p.toLimit();
    }
    model.parts << name;
    p.addTo(model, at, int(model.parts.size()) - 1);
}

void Reader::object(const Ref& ob, const QMatrix4x4& at, int depth)
{
    const int type = ob.integer("type");
    const Ref data = ob.follow("data");
    if (type == 1 && data) {
        mesh(ob, data, at);
    } else if (type >= 2 && type <= 5) {
        ++others;
        static const char* const names[] = {"", "", "curves", "surfaces", "text", "metaballs"};
        open[QString::fromLatin1(names[type])].insert(ob.idName());
    }
    if (depth < 8 && ob.integer("transflag") & 1 << 8) {
        // An empty that stands for a whole collection.
        const Ref group = ob.follow({"dup_group", "instance_collection"});
        const QVector3D offset = group.vector({"dupli_ofs", "instance_offset"});
        QMatrix4x4 shift = at;
        shift.translate(-offset);
        auto members = [&](auto&& self, const Ref& c, int d) -> void {
            if (!c || d > 32)
                return;
            for (const Ref& item : c.list({"gobject"})) {
                const quint64 a = item.address("ob");
                if (const Ref o = item.go(a))
                    object(o, shift * world(o, a), depth + 1);
            }
            for (const Ref& child : c.list({"children"}))
                self(self, child.follow("collection"), d + 1);
        };
        members(members, group, 0);
    }
}

void Reader::run()
{
    Ref any{&file, 0, 0};
    // What the current scene shows.
    Ref scene;
    for (const Block& b : file.blocks)
        if (b.code == 0x474c4f42) // GLOB
            scene = Ref{&file, b.structure, b.at}.follow("curscene");
    if (!scene)
        for (const Block& b : file.blocks)
            if (b.code == 0x53430000) { // SC
                scene = Ref{&file, b.structure, b.at};
                break;
            }
    QVector<quint64> shown, all, everything;
    if (scene) {
        QVector<Ref> bases;
        for (const Ref& l : scene.list({"view_layers"}))
            bases += l.list({"object_bases"});
        const bool old = bases.isEmpty();
        if (old)
            bases = scene.list({"base"});
        const quint32 visible = quint32(qint64(scene.number("lay", -1)));
        QSet<quint64> seen;
        for (const Ref& b : bases) {
            const quint64 a = b.address("object");
            const Ref ob = b.go(a);
            if (!ob || seen.contains(a))
                continue;
            seen.insert(a);
            all << a;
            const bool hidden = ob.integer({"restrictflag", "visibility_flag"}) & 1;
            const bool there = old ? (quint32(qint64(b.number("lay", -1))) & visible) != 0 : (b.integer("flag") & (1 << 1 | 1 << 4)) != 0;
            if (!hidden && there)
                shown << a;
        }
    }
    for (const Block& b : file.blocks)
        if (b.code == 0x4f420000) // OB
            everything << b.old;
    auto take = [&](const QVector<quint64>& list) {
        for (quint64 a : list)
            if (const Ref ob = any.go(a))
                object(ob, world(ob, a), 0);
        return !model.triangles.isEmpty();
    };
    if (!take(shown)) {
        open.clear();
        if (!take(all)) {
            open.clear();
            take(everything);
        }
    } else if (shown.size() < all.size()) {
        model.notes << QStringLiteral("Objects that are hidden in the Blender file are left out.");
    }
    if (subdivided)
        model.notes << QStringLiteral("Smoothing by subdivision was applied.");
    if (!open.isEmpty()) {
        model.needsProgram = "blender";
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

bool ModelImport::readBlend(const QString& path, Model3d& model, QString* error)
{
    Blend file;
    try {
        file.open(path);
        Reader(file, model).run();
    } catch (const Bad& e) {
        if (error)
            *error = QStringLiteral("The Blender file could not be read: %1.").arg(QString::fromUtf8(e.what()));
        if (model.triangles.isEmpty())
            return false;
        model.notes << QStringLiteral("The end of the file is damaged; this is what could be read.");
    }
    model.zUpToYUp();
    if (model.triangles.isEmpty() && error)
        *error = QStringLiteral("There are no surfaces to paint on in this Blender file.");
    return !model.triangles.isEmpty();
}
