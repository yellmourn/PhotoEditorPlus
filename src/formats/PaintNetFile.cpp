// Paint.NET pictures (.pdn): a short XML header, the document as .NET writes its objects (Microsoft's published MS-NRBF
// format), then the pixels of every layer in packed pieces.
#include "LayeredFiles.h"

#include "../Document.h"
#include "../model/Inflate.h"
#include "LayerPixels.h"

#include <QFile>
#include <QHash>
#include <QXmlStreamReader>
#include <QtEndian>

#include <cstring>

namespace {

struct Bytes {
    const QByteArray& d;
    qint64 at = 0;
    bool ok = true;

    const uchar* take(qint64 n)
    {
        if (!ok || n < 0 || n > d.size() - at) {
            ok = false;
            return nullptr;
        }
        const uchar* p = reinterpret_cast<const uchar*>(d.constData()) + at;
        at += n;
        return p;
    }
    int byte()
    {
        const uchar* p = take(1);
        return p ? *p : 0;
    }
    qint32 i32()
    {
        const uchar* p = take(4);
        return p ? qFromLittleEndian<qint32>(p) : 0;
    }
    quint32 be32()
    {
        const uchar* p = take(4);
        return p ? qFromBigEndian<quint32>(p) : 0;
    }
    QString text()
    {
        quint32 n = 0;
        for (int shift = 0; shift < 35; shift += 7) {
            const int b = byte();
            n |= quint32(b & 127) << shift;
            if (!(b & 128))
                break;
        }
        const uchar* p = take(n);
        return p ? QString::fromUtf8(reinterpret_cast<const char*>(p), qsizetype(n)) : QString();
    }
};

struct Value {
    enum Kind { Nothing, Number, Text, Ref } kind = Nothing;
    qint64 n = 0; // number, or the object referred to
    QString s;
};
struct Object {
    QString type;
    QHash<QString, Value> fields;
    QList<Value> items; // arrays
};
struct ClassInfo {
    QString name;
    QStringList members;
    QList<int> kinds;      // BinaryType; empty = unknown, every member is a record
    QList<int> primitives; // for kinds 0 and 7
};

// Everything .NET wrote, as objects by number.
class Graph
{
public:
    bool read(Bytes& b)
    {
        while (b.ok && !m_done) {
            Value v;
            int nulls = 1;
            record(b, v, nulls);
            if (++m_count > 2000000)
                return false;
        }
        return b.ok && m_done;
    }
    const Object* object(const Value& v) const
    {
        const auto it = m_objects.constFind(v.n);
        return v.kind == Value::Ref && it != m_objects.constEnd() ? &*it : nullptr;
    }
    const Object* object(qint64 id) const
    {
        const auto it = m_objects.constFind(id);
        return it == m_objects.constEnd() ? nullptr : &*it;
    }
    const Object* child(const Object* o, const char* field) const { return o ? object(get(o, field)) : nullptr; }
    // Members of a parent class are written as "Layer+width".
    static Value get(const Object* o, const char* field)
    {
        if (!o)
            return Value();
        const QString name = QString::fromLatin1(field);
        const auto it = o->fields.constFind(name);
        if (it != o->fields.constEnd())
            return *it;
        for (auto f = o->fields.constBegin(); f != o->fields.constEnd(); ++f)
            if (f.key().endsWith("+" + name))
                return *f;
        return Value();
    }
    QString string(const Value& v) const
    {
        return v.kind == Value::Text ? v.s : v.kind == Value::Ref ? m_strings.value(v.n) : QString();
    }
    qint64 root = 0;
    QList<qint64> order; // the objects as they came

private:
    void primitive(Bytes& b, int type, Value& v)
    {
        v.kind = Value::Number;
        switch (type) {
        case 1: case 2: case 10: v.n = type == 10 ? qint8(b.byte()) : b.byte(); break;
        case 3: { // a character, in UTF-8
            const int first = b.byte();
            v.n = first;
            b.take(first >= 0xf0 ? 3 : first >= 0xe0 ? 2 : first >= 0xc0 ? 1 : 0);
            break;
        }
        case 5: v.kind = Value::Text; v.s = b.text(); break; // a decimal number
        case 6: { const uchar* p = b.take(8); double d = 0; if (p) memcpy(&d, p, 8); v.n = d > -9e15 && d < 9e15 ? qint64(d) : 0; break; }
        case 7: { const uchar* p = b.take(2); v.n = p ? qFromLittleEndian<qint16>(p) : 0; break; }
        case 8: v.n = b.i32(); break;
        case 9: case 12: case 13: case 16: { const uchar* p = b.take(8); v.n = p ? qFromLittleEndian<qint64>(p) : 0; break; }
        case 11: { const uchar* p = b.take(4); float f = 0; if (p) memcpy(&f, p, 4); v.n = f > -9e15f && f < 9e15f ? qint64(f) : 0; break; }
        case 14: { const uchar* p = b.take(2); v.n = p ? qFromLittleEndian<quint16>(p) : 0; break; }
        case 15: v.n = quint32(b.i32()); break;
        case 18: v.kind = Value::Text; v.s = b.text(); break;
        default: b.ok = false;
        }
    }
    static void extra(Bytes& b, int kind, int& prim)
    {
        prim = 0;
        if (kind == 0 || kind == 7)
            prim = b.byte();
        else if (kind == 3)
            b.text();
        else if (kind == 4) {
            b.text();
            b.i32();
        } else if (kind < 0 || kind > 7)
            b.ok = false;
    }
    void value(Bytes& b, int kind, int prim, Value& v)
    {
        if (kind == 0) {
            primitive(b, prim, v);
            return;
        }
        int nulls = 1;
        // (a library can be named between two members)
        for (int i = 0; i < 100 && b.ok; ++i)
            if (record(b, v, nulls))
                return;
    }
    void members(Bytes& b, qint64 id, const ClassInfo& c)
    {
        Object o;
        o.type = c.name;
        order << id;
        for (int i = 0; i < c.members.size() && b.ok; ++i) {
            Value v;
            value(b, c.kinds.isEmpty() ? 2 : c.kinds[i], c.primitives.isEmpty() ? 0 : c.primitives[i], v);
            o.fields.insert(c.members[i], v);
        }
        m_objects.insert(id, o);
    }
    void items(Bytes& b, qint64 id, qint64 n, int kind, int prim)
    {
        if (n < 0 || n > b.d.size() - b.at + 1000000) {
            b.ok = false;
            return;
        }
        Object o;
        if (kind == 0 && (prim == 1 || prim == 2)) { // bytes: nothing we need
            b.take(n);
        } else {
            for (qint64 i = 0; i < n && b.ok;) {
                Value v;
                int nulls = 1;
                if (kind == 0)
                    primitive(b, prim, v);
                else if (!record(b, v, nulls))
                    continue;
                for (int k = 0; k < nulls && i < n; ++k, ++i)
                    o.items << v;
            }
        }
        m_objects.insert(id, o);
    }
    // False = this record was no value (a library, the header).
    bool record(Bytes& b, Value& v, int& nulls)
    {
        struct Deep { int& d; explicit Deep(int& x) : d(x) { ++d; } ~Deep() { --d; } } deep(m_depth);
        if (m_depth > 400) {
            b.ok = false;
            return true;
        }
        const int kind = b.byte();
        if (!b.ok)
            return true;
        switch (kind) {
        case 0: // the header
            root = b.i32();
            b.take(12);
            return false;
        case 1: { // another object of a class we met
            const qint32 id = b.i32(), like = b.i32();
            const auto it = m_classes.constFind(like);
            if (it == m_classes.constEnd()) {
                b.ok = false;
                return true;
            }
            const ClassInfo c = *it;
            m_classes.insert(id, c);
            v = {Value::Ref, id, QString()};
            members(b, id, c);
            return true;
        }
        case 2: case 3: case 4: case 5: {
            const qint32 id = b.i32();
            ClassInfo c;
            c.name = b.text();
            const qint32 n = b.i32();
            if (n < 0 || n > 10000) {
                b.ok = false;
                return true;
            }
            for (int i = 0; i < n && b.ok; ++i)
                c.members << b.text();
            if (kind >= 4) {
                for (int i = 0; i < n; ++i)
                    c.kinds << b.byte();
                for (int i = 0; i < n; ++i) {
                    int p = 0;
                    extra(b, c.kinds[i], p);
                    c.primitives << p;
                }
            }
            if (kind == 3 || kind == 5)
                b.i32();
            m_classes.insert(id, c);
            v = {Value::Ref, id, QString()};
            members(b, id, c);
            return true;
        }
        case 6: {
            const qint32 id = b.i32();
            m_strings.insert(id, b.text());
            v = {Value::Ref, id, QString()};
            return true;
        }
        case 7: {
            const qint32 id = b.i32();
            const int shape = b.byte(), rank = b.i32();
            qint64 n = 1;
            if (rank < 1 || rank > 8) {
                b.ok = false;
                return true;
            }
            for (int i = 0; i < rank; ++i) {
                n *= std::max(0, b.i32());
                if (n > (qint64(1) << 32))
                    b.ok = false;
            }
            if (shape >= 3)
                b.take(rank * 4);
            const int type = b.byte();
            int prim = 0;
            extra(b, type, prim);
            v = {Value::Ref, id, QString()};
            items(b, id, n, type, prim);
            return true;
        }
        case 8: primitive(b, b.byte(), v); return true;
        case 9: v = {Value::Ref, b.i32(), QString()}; return true;
        case 10: v = Value(); return true;
        case 11: m_done = true; return true;
        case 12: b.i32(); b.text(); return false;
        case 13: v = Value(); nulls = b.byte(); return true;
        case 14: v = Value(); nulls = std::max(1, b.i32()); return true;
        case 15: {
            const qint32 id = b.i32(), n = b.i32();
            const int prim = b.byte();
            v = {Value::Ref, id, QString()};
            items(b, id, n, 0, prim);
            return true;
        }
        case 16: case 17: {
            const qint32 id = b.i32(), n = b.i32();
            v = {Value::Ref, id, QString()};
            items(b, id, n, 2, 0);
            return true;
        }
        default: b.ok = false; return true;
        }
    }

    QHash<qint64, Object> m_objects;
    QHash<qint64, QString> m_strings;
    QHash<qint64, ClassInfo> m_classes;
    int m_depth = 0, m_count = 0;
    bool m_done = false;
};

struct Head {
    QByteArray xml;
    qint64 at = 0;
};
bool head(const QByteArray& d, Head& h)
{
    if (!d.startsWith("PDN3") || d.size() < 9)
        return false;
    const uchar* p = reinterpret_cast<const uchar*>(d.constData());
    const int n = p[4] | p[5] << 8 | p[6] << 16;
    if (7 + n + 2 > d.size())
        return false;
    h.xml = d.mid(7, n);
    h.at = 7 + n;
    return true;
}

} // namespace

QImage LayeredFiles::previewPaintNet(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return QImage();
    QByteArray d = f.read(7);
    if (d.size() < 7 || !d.startsWith("PDN3"))
        return QImage();
    const uchar* p = reinterpret_cast<const uchar*>(d.constData());
    d += f.read((p[4] | p[5] << 8 | p[6] << 16) + 2);
    Head h;
    if (!head(d, h))
        return QImage();
    QXmlStreamReader xml(h.xml);
    while (!xml.atEnd())
        if (xml.readNext() == QXmlStreamReader::StartElement && xml.name() == QLatin1String("thumb"))
            return QImage::fromData(QByteArray::fromBase64(xml.attributes().value("png").toLatin1()));
    return QImage();
}

Document* LayeredFiles::readPaintNet(const QString& path, QString* error, QObject* parent)
{
    const auto fail = [&](const QString& why) -> Document* {
        if (error)
            *error = why;
        return nullptr;
    };
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return fail(f.errorString());
    const QByteArray d = f.readAll();
    Head h;
    if (!head(d, h))
        return fail("This is not a Paint.NET picture, or it was saved by a very old version (before 3.0).");
    Bytes b{d, h.at};
    if (b.byte() != 0 || b.byte() != 1)
        return fail("This Paint.NET picture was saved by a very old version. Open it in Paint.NET and save it again.");
    Graph g;
    if (!g.read(b))
        return fail("The Paint.NET picture is damaged.");
    const Object* root = g.object(g.root);
    const QSize size(int(Graph::get(root, "width").n), int(Graph::get(root, "height").n));
    if (!root || !LayerPixels::sane(QRect(QPoint(0, 0), size)))
        return fail("The Paint.NET picture is damaged (bad size).");

    // Which block of memory belongs to which layer.
    struct Item {
        LayerPtr layer;
        qint64 memory, stride;
    };
    QList<Item> items;
    const Object* list = g.child(root, "layers");
    const Object* array = g.child(list, "_items");
    const qint64 count = Graph::get(list, "_size").n;
    static const BlendMode modes[] = {BlendMode::Normal, BlendMode::Multiply, BlendMode::LinearDodge, BlendMode::ColorBurn,
                                      BlendMode::ColorDodge, BlendMode::ColorDodge, BlendMode::ColorDodge, BlendMode::Overlay,
                                      BlendMode::Difference, BlendMode::Exclusion, BlendMode::Lighten, BlendMode::Darken,
                                      BlendMode::Screen, BlendMode::Difference};
    static const char* const names[] = {"Normal", "Multiply", "Additive", "ColorBurn", "ColorDodge", "Reflect", "Glow", "Overlay",
                                        "Difference", "Negation", "Lighten", "Darken", "Screen", "Xor"};
    QStringList notes;
    for (int i = 0; array && i < array->items.size() && i < count; ++i) {
        const Object* l = g.object(array->items[i]);
        const Object* surface = g.child(l, "surface");
        if (!surface)
            continue;
        const Object* common = nullptr; // name and so on; the layer's own class has "properties" too
        for (auto it = l->fields.constBegin(); it != l->fields.constEnd(); ++it)
            if (it.key().endsWith("properties"))
                if (const Object* p = g.object(it.value()); p && p->fields.contains("name"))
                    common = p;
        Item k;
        k.layer = Layer::createPixelLayer(g.string(Graph::get(common, "name")), QImage(), {});
        k.layer->visible = Graph::get(common, "visible").n != 0;
        k.layer->opacity = int(std::clamp<qint64>(Graph::get(common, "opacity").n, 0, 255));
        int mode = 0;
        const Value direct = Graph::get(common, "blendMode");
        if (direct.kind == Value::Number)
            mode = int(direct.n);
        else if (direct.kind == Value::Ref)
            mode = int(Graph::get(g.object(direct), "value__").n);
        else // files of older versions name a class: "PaintDotNet.UserBlendOps+MultiplyBlendOp"
            for (auto it = l->fields.constBegin(); it != l->fields.constEnd(); ++it)
                if (const Object* op = g.child(g.object(it.value()), "blendOp"))
                    for (int m = 0; m < 14; ++m)
                        if (op->type.endsWith("+" + QString(names[m]) + "BlendOp"))
                            mode = m;
        if (mode < 0 || mode > 13)
            mode = 0;
        k.layer->blend = modes[mode];
        if (mode == 5 || mode == 6 || mode == 9 || mode == 13)
            notes << QString("The blend mode “%1” of the layer “%2” doesn't exist here, the nearest one is used.").arg(names[mode], k.layer->name);
        k.memory = Graph::get(surface, "scan0").n;
        k.stride = Graph::get(surface, "stride").n;
        items << k;
    }
    if (items.isEmpty())
        return fail("No layers could be read from this Paint.NET picture.");

    auto doc = std::make_unique<Document>(size, parent);
    // The pixels, in the order the memory blocks were written.
    for (const qint64 id : g.order) {
        const Object* o = g.object(id);
        if (!o || !o->type.endsWith(".MemoryBlock") || !Graph::get(o, "deferred").n)
            continue;
        const qint64 length = Graph::get(o, "length64").n;
        const int packing = b.byte();
        const qint64 piece = b.be32();
        if (!b.ok || packing > 1 || piece <= 0 || length <= 0 || length > (qint64(1) << 32))
            return fail("The pixels of this Paint.NET picture are damaged.");
        QByteArray px(qsizetype(length), '\0');
        for (qint64 i = 0, n = (length + piece - 1) / piece; i < n; ++i) {
            const qint64 at = qint64(b.be32()) * piece, bytes = b.be32();
            const uchar* p = b.take(bytes);
            if (!p || at >= length)
                return fail("The pixels of this Paint.NET picture are damaged.");
            QByteArray raw = QByteArray::fromRawData(reinterpret_cast<const char*>(p), qsizetype(bytes));
            if (packing == 0)
                raw = Gz::unpack(raw);
            memcpy(px.data() + at, raw.constData(), size_t(std::min<qint64>(raw.size(), std::min(piece, length - at))));
        }
        for (const Item& k : items) {
            if (k.memory != id)
                continue;
            const int each = k.stride >= qint64(size.width()) * 4 ? 4 : 3;
            if (k.stride < qint64(size.width()) * each || k.stride * size.height() > length)
                return fail("The pixels of this Paint.NET picture are damaged.");
            QImage img(size, QImage::Format_ARGB32_Premultiplied);
            if (img.isNull())
                return fail("There isn't enough memory for this picture.");
            for (int y = 0; y < size.height(); ++y) {
                const uchar* s = reinterpret_cast<const uchar*>(px.constData()) + y * k.stride;
                QRgb* t = reinterpret_cast<QRgb*>(img.scanLine(y));
                for (int x = 0; x < size.width(); ++x, s += each)
                    t[x] = qPremultiply(qRgba(s[2], s[1], s[0], each == 4 ? s[3] : 255));
            }
            LayerPixels::set(k.layer.get(), img, {}, 8);
        }
    }
    for (const Item& k : items) {
        if (k.layer->image.isNull())
            LayerPixels::set(k.layer.get(), QImage(), {}, 8);
        doc->root()->addChild(k.layer); // the list starts at the bottom
    }
    doc->setActiveLayer(doc->root()->children.back().get());
    doc->loadWarnings() << notes;
    doc->refresh();
    return doc.release();
}
