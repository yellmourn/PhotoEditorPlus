#pragma once

#include <QByteArray>
#include <QString>
#include <QVariant>
#include <QtEndian>

#include <cstring>

// Reads Photoshop "descriptor" structures (type layers, adjustment layers, layer effects).
struct PsdDescReader {
    const QByteArray& d;
    int pos = 0;
    bool ok = true;

    bool need(int n)
    {
        if (pos + n > d.size()) {
            ok = false;
            return false;
        }
        return true;
    }
    quint32 u32()
    {
        if (!need(4))
            return 0;
        const quint32 v = qFromBigEndian<quint32>(reinterpret_cast<const uchar*>(d.constData() + pos));
        pos += 4;
        return v;
    }
    quint16 u16()
    {
        if (!need(2))
            return 0;
        const quint16 v = qFromBigEndian<quint16>(reinterpret_cast<const uchar*>(d.constData() + pos));
        pos += 2;
        return v;
    }
    double f64()
    {
        if (!need(8))
            return 0;
        quint64 v = qFromBigEndian<quint64>(reinterpret_cast<const uchar*>(d.constData() + pos));
        pos += 8;
        double r;
        memcpy(&r, &v, 8);
        return r;
    }
    QByteArray bytes(int n)
    {
        if (n < 0 || !need(n))
            return {};
        const QByteArray b = d.mid(pos, n);
        pos += n;
        return b;
    }
    QString unicode()
    {
        const quint32 n = u32();
        if (n > 1000000 || !need(int(n) * 2))
            return {};
        QString s;
        for (quint32 i = 0; i < n; ++i)
            s += QChar(u16());
        while (s.endsWith(QChar(0)))
            s.chop(1);
        return s;
    }
    QString id()
    {
        const quint32 n = u32();
        return QString::fromLatin1(bytes(n == 0 ? 4 : int(n)));
    }
    QVariant value(const QByteArray& type)
    {
        if (type == "Objc" || type == "GlbO")
            return descriptor();
        if (type == "VlLs") {
            QVariantList list;
            const quint32 n = u32();
            for (quint32 i = 0; i < n && ok; ++i)
                list << value(bytes(4));
            return list;
        }
        if (type == "doub")
            return f64();
        if (type == "UntF") {
            bytes(4);
            return f64();
        }
        if (type == "TEXT")
            return unicode();
        if (type == "enum") {
            id();
            return id();
        }
        if (type == "long")
            return int(u32());
        if (type == "comp") {
            const quint64 hi = u32(), lo = u32();
            return qlonglong((hi << 32) | lo);
        }
        if (type == "bool")
            { const QByteArray b1 = bytes(1); return !b1.isEmpty() && b1[0] != 0; }
        if (type == "type" || type == "GlbC") {
            unicode();
            return id();
        }
        if (type == "alis" || type == "tdta" || type == "Pth ")
            return bytes(int(u32()));
        if (type == "UnFl") {
            bytes(4);
            const quint32 n = u32();
            QVariantList l;
            for (quint32 i = 0; i < n && ok; ++i)
                l << f64();
            return l;
        }
        if (type == "obj ") {
            // A reference (actions): a list of items pointing at a document, layer, channel...
            QVariantList list;
            const quint32 n = u32();
            for (quint32 i = 0; i < n && ok && n < 1000; ++i) {
                const QByteArray form = bytes(4);
                QVariantMap item;
                item["form"] = QString::fromLatin1(form);
                if (form == "prop") {
                    unicode();
                    item["class"] = id();
                    item["key"] = id();
                } else if (form == "Clss") {
                    unicode();
                    item["class"] = id();
                } else if (form == "Enmr") {
                    unicode();
                    item["class"] = id();
                    id();
                    item["value"] = id();
                } else if (form == "rele") {
                    unicode();
                    item["class"] = id();
                    item["value"] = int(u32());
                } else if (form == "Idnt" || form == "indx") {
                    item["value"] = int(u32());
                } else if (form == "name") {
                    unicode();
                    item["class"] = id();
                    item["value"] = unicode();
                } else {
                    ok = false;
                }
                list << item;
            }
            return list;
        }
        if (type == "ObAr") {
            ok = false; // object arrays (rare in actions)
            return {};
        }
        ok = false; // other rare types are not needed
        return {};
    }
    QVariantMap descriptor()
    {
        QVariantMap m;
        unicode();
        id();
        const quint32 n = u32();
        for (quint32 i = 0; i < n && ok && n < 100000; ++i) {
            const QString key = id();
            const QByteArray type = bytes(4);
            m.insert(key, value(type));
        }
        return m;
    }
};


// Writes Photoshop descriptors. Call begin() with the number of items, then one
// key + value call per item.
struct PsdDescWriter {
    QByteArray d;

    void u32(quint32 v) { char b[4]; qToBigEndian<quint32>(v, b); d.append(b, 4); }
    void u16(quint16 v) { char b[2]; qToBigEndian<quint16>(v, b); d.append(b, 2); }
    void f64(double v) { quint64 u; std::memcpy(&u, &v, 8); char b[8]; qToBigEndian<quint64>(u, b); d.append(b, 8); }
    void unicode(const QString& s)
    {
        u32(quint32(s.size() + 1));
        for (QChar c : s)
            u16(c.unicode());
        u16(0);
    }
    void id(const QByteArray& s)
    {
        if (s.size() == 4) {
            u32(0);
            d.append(s);
        } else {
            u32(quint32(s.size()));
            d.append(s);
        }
    }
    void begin(const QByteArray& classId, int count, const QString& name = {})
    {
        unicode(name);
        id(classId);
        u32(quint32(count));
    }
    void key(const QByteArray& k) { id(k); }
    void doub(const QByteArray& k, double v) { key(k); d.append("doub"); f64(v); }
    void unitF(const QByteArray& k, const QByteArray& unit, double v) { key(k); d.append("UntF"); d.append(unit); f64(v); }
    void lng(const QByteArray& k, int v) { key(k); d.append("long"); u32(quint32(v)); }
    void boolean(const QByteArray& k, bool v) { key(k); d.append("bool"); d.append(char(v ? 1 : 0)); }
    void enumv(const QByteArray& k, const QByteArray& type, const QByteArray& v) { key(k); d.append("enum"); id(type); id(v); }
    void text(const QByteArray& k, const QString& v) { key(k); d.append("TEXT"); unicode(v); }
    // Starts a nested object item; follow with its items.
    void object(const QByteArray& k, const QByteArray& classId, int count) { key(k); d.append("Objc"); begin(classId, count); }
    void list(const QByteArray& k, int count) { key(k); d.append("VlLs"); u32(quint32(count)); }
    // RGB colour object (values 0..255).
    void rgb(const QByteArray& k, int r, int g, int b)
    {
        object(k, "RGBC", 3);
        doub("Rd  ", r);
        doub("Grn ", g);
        doub("Bl  ", b);
    }
};
