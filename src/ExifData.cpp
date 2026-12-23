#include "ExifData.h"

#include <QStringList>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ExifData {

namespace {

constexpr int kExifPointer = 34665, kGpsPointer = 34853;

int unitSize(int type) // how many bytes turn around together
{
    switch (type) {
    case 3: case 8: return 2;
    case 4: case 5: case 9: case 10: case 11: case 13: return 4;
    case 12: return 8;
    default: return 1;
    }
}

int valueSize(int type)
{
    return type == 5 || type == 10 ? 8 : type < 1 || type > 13 ? 0 : unitSize(type);
}

struct Bytes {
    const uchar* p;
    qint64 n;
    bool little;
    quint16 u16(qint64 at) const { return at < 0 || at + 2 > n ? 0 : little ? qFromLittleEndian<quint16>(p + at) : qFromBigEndian<quint16>(p + at); }
    quint32 u32(qint64 at) const { return at < 0 || at + 4 > n ? 0 : little ? qFromLittleEndian<quint32>(p + at) : qFromBigEndian<quint32>(p + at); }
};

bool open(const QByteArray& d, Bytes& b)
{
    if (d.size() < 14 || !(d.startsWith("II") || d.startsWith("MM")))
        return false;
    b = {reinterpret_cast<const uchar*>(d.constData()), d.size(), d.startsWith("II")};
    return true;
}

void put(QByteArray& o, quint32 v, int bytes, bool little)
{
    for (int i = 0; i < bytes; ++i)
        o.append(char((v >> (8 * (little ? i : bytes - 1 - i))) & 0xff));
}

QByteArray number(quint32 v, int bytes, bool little)
{
    QByteArray o;
    put(o, v, bytes, little);
    return o;
}

QByteArray turned(QByteArray d, int type)
{
    const int u = unitSize(type);
    if (u > 1)
        for (qsizetype i = 0; i + u <= d.size(); i += u)
            std::reverse(d.begin() + i, d.begin() + i + u);
    return d;
}

std::vector<Entry> readList(const Bytes& b, qint64 at)
{
    std::vector<Entry> out;
    if (at < 8 || at + 2 > b.n)
        return out;
    const int n = b.u16(at);
    if (n > 2000)
        return out;
    for (int i = 0; i < n; ++i) {
        const qint64 e = at + 2 + qint64(i) * 12;
        if (e + 12 > b.n)
            break;
        Entry t;
        t.tag = b.u16(e);
        t.type = b.u16(e + 2);
        t.count = b.u32(e + 4);
        const qint64 size = qint64(valueSize(t.type)) * t.count;
        const qint64 from = size <= 4 ? e + 8 : qint64(b.u32(e + 8));
        if (size <= 0 || size > (16 << 20) || from + size > b.n)
            continue;
        t.data = QByteArray(reinterpret_cast<const char*>(b.p + from), size);
        out.push_back(t);
    }
    return out;
}

// The list written for position `base` in a file: the list first, then its values.
QByteArray writeList(std::vector<Entry> list, qint64 base, bool little, quint32 next = 0)
{
    std::stable_sort(list.begin(), list.end(), [](const Entry& a, const Entry& b) { return a.tag < b.tag; });
    QByteArray head = number(quint32(list.size()), 2, little), values;
    const qint64 valuesAt = base + 2 + qint64(list.size()) * 12 + 4;
    for (const Entry& e : list) {
        put(head, e.tag, 2, little);
        put(head, e.type, 2, little);
        put(head, e.count, 4, little);
        if (e.data.size() <= 4) {
            head += e.data + QByteArray(4 - e.data.size(), '\0');
        } else {
            put(head, quint32(valuesAt + values.size()), 4, little);
            values += e.data;
            if (values.size() % 2)
                values.append('\0');
        }
    }
    put(head, next, 4, little);
    return head + values;
}

void drop(std::vector<Entry>& list, int tag)
{
    list.erase(std::remove_if(list.begin(), list.end(), [tag](const Entry& e) { return e.tag == tag; }), list.end());
}

bool describesPhoto(int tag)
{
    static const int keep[] = {270, 271, 272, 305, 306, 315, 33432, 0x9c9b, 0x9c9c, 0x9c9d, 0x9c9e, 0x9c9f, 18246};
    return std::find(std::begin(keep), std::end(keep), tag) != std::end(keep);
}

std::vector<Entry> photoTags(const std::vector<Entry>& all)
{
    std::vector<Entry> out;
    for (const Entry& e : all)
        if (describesPhoto(e.tag))
            out.push_back(e);
    return out;
}

std::vector<Entry> inOrder(std::vector<Entry> list, bool from, bool to)
{
    if (from != to)
        for (Entry& e : list)
            e.data = turned(e.data, e.type);
    return list;
}

Entry textEntry(int tag, const QString& text)
{
    const QByteArray d = text.toUtf8() + '\0';
    return {quint16(tag), 2, quint32(d.size()), d};
}

QByteArray join(const std::vector<Entry>& mainIn, const std::vector<Entry>& exif, const std::vector<Entry>& gps, bool little)
{
    std::vector<Entry> main = mainIn;
    if (!exif.empty())
        main.push_back({kExifPointer, 4, 1, QByteArray(4, '\0')});
    if (!gps.empty())
        main.push_back({kGpsPointer, 4, 1, QByteArray(4, '\0')});
    const qint64 exifAt = 8 + writeList(main, 8, little).size();
    const qint64 gpsAt = exifAt + (exif.empty() ? 0 : writeList(exif, exifAt, little).size());
    for (Entry& e : main) {
        if (e.tag == kExifPointer)
            e.data = number(quint32(exifAt), 4, little);
        if (e.tag == kGpsPointer)
            e.data = number(quint32(gpsAt), 4, little);
    }
    QByteArray out = little ? QByteArray("II") : QByteArray("MM");
    put(out, 42, 2, little);
    put(out, 8, 4, little);
    out += writeList(main, 8, little);
    if (!exif.empty())
        out += writeList(exif, exifAt, little);
    if (!gps.empty())
        out += writeList(gps, gpsAt, little);
    return out;
}

} // namespace

const Entry* Block::find(const std::vector<Entry>& list, int tag) const
{
    for (const Entry& e : list)
        if (e.tag == tag)
            return &e;
    return nullptr;
}

QString Block::text(const std::vector<Entry>& list, int tag) const
{
    const Entry* e = find(list, tag);
    if (!e)
        return {};
    QByteArray d = e->data;
    if (const int z = int(d.indexOf('\0')); z >= 0)
        d.truncate(z);
    const QString s = QString::fromUtf8(d);
    return (s.contains(QChar(0xfffd)) ? QString::fromLatin1(d) : s).trimmed();
}

double Block::number(const std::vector<Entry>& list, int tag, double def, int index) const
{
    const Entry* e = find(list, tag);
    const int size = e ? valueSize(e->type) : 0;
    if (!e || index < 0 || qint64(index + 1) * size > e->data.size())
        return def;
    const Bytes b{reinterpret_cast<const uchar*>(e->data.constData()), e->data.size(), little};
    const qint64 at = qint64(index) * size;
    switch (e->type) {
    case 1: case 7: return b.p[at];
    case 3: return b.u16(at);
    case 8: return qint16(b.u16(at));
    case 4: return b.u32(at);
    case 9: return qint32(b.u32(at));
    case 5: return b.u32(at + 4) ? double(b.u32(at)) / b.u32(at + 4) : def;
    case 10: return b.u32(at + 4) ? double(qint32(b.u32(at))) / qint32(b.u32(at + 4)) : def;
    default: return def;
    }
}

void Block::setText(std::vector<Entry>& list, int tag, const QString& text)
{
    drop(list, tag);
    if (!text.isEmpty())
        list.push_back(textEntry(tag, text));
}

void Block::setNumber(std::vector<Entry>& list, int tag, int value)
{
    drop(list, tag);
    list.push_back({quint16(tag), 3, 1, ExifData::number(quint32(value), 2, little)});
}

void Block::setRational(std::vector<Entry>& list, int tag, double value)
{
    drop(list, tag);
    quint32 a, b;
    if (value > 0 && value < 0.5) {
        a = 10;
        b = quint32(std::lround(10 / value));
    } else {
        a = quint32(std::lround(value * 100));
        b = 100;
    }
    list.push_back({quint16(tag), 5, 1, ExifData::number(a, 4, little) + ExifData::number(b, 4, little)});
}

Block parse(const QByteArray& tiff)
{
    Block out;
    Bytes b;
    if (!open(tiff, b))
        return out;
    out.little = b.little;
    out.main = readList(b, b.u32(4));
    if (const Entry* e = out.find(out.main, kExifPointer))
        out.exif = readList(b, qint64(out.number(out.main, e->tag)));
    if (const Entry* e = out.find(out.main, kGpsPointer))
        out.gps = readList(b, qint64(out.number(out.main, e->tag)));
    return out;
}

QByteArray build(const Block& b)
{
    std::vector<Entry> exif = b.exif;
    drop(exif, 37500);  // maker notes hold positions inside the old file
    drop(exif, 0xa005);
    const std::vector<Entry> main = photoTags(b.main);
    if (main.empty() && exif.empty() && b.gps.empty())
        return {};
    return join(main, exif, b.gps, b.little);
}

QByteArray withTexts(const QByteArray& tiff, const std::map<int, QString>& texts)
{
    Bytes b;
    if (!open(tiff, b)) {
        Block fresh;
        for (const auto& [tag, text] : texts)
            fresh.setText(fresh.main, tag, text);
        return build(fresh);
    }
    const qint64 at = b.u32(4);
    const int n = b.u16(at);
    const qint64 next = at + 2 + qint64(n) * 12;
    if (at < 8 || n > 2000 || next > b.n)
        return tiff;
    // A new main list at the end; values stay where they were.
    QByteArray out = tiff;
    std::vector<std::pair<int, QByteArray>> rows;
    for (int i = 0; i < n; ++i) {
        const qint64 e = at + 2 + qint64(i) * 12;
        const int tag = b.u16(e);
        const auto t = texts.find(tag);
        if (t == texts.end()) {
            rows.push_back({tag, tiff.mid(e, 12)});
        } else {
            // The old words must not stay behind.
            const qint64 size = qint64(valueSize(b.u16(e + 2))) * b.u32(e + 4), from = size <= 4 ? e + 8 : qint64(b.u32(e + 8));
            if (size > 0 && from + size <= out.size())
                std::memset(out.data() + from, 0, size_t(size));
        }
    }
    for (const auto& [tag, text] : texts) {
        if (text.isEmpty())
            continue;
        const Entry e = textEntry(tag, text);
        QByteArray row;
        put(row, e.tag, 2, b.little);
        put(row, e.type, 2, b.little);
        put(row, e.count, 4, b.little);
        if (e.data.size() <= 4) {
            row += e.data + QByteArray(4 - e.data.size(), '\0');
        } else {
            if (out.size() % 2)
                out.append('\0');
            put(row, quint32(out.size()), 4, b.little);
            out += e.data;
        }
        rows.push_back({tag, row});
    }
    std::stable_sort(rows.begin(), rows.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
    if (out.size() % 2)
        out.append('\0');
    const QByteArray where = number(quint32(out.size()), 4, b.little);
    std::copy(where.begin(), where.end(), out.begin() + 4);
    put(out, quint32(rows.size()), 2, b.little);
    for (const auto& r : rows)
        out += r.second;
    put(out, 0, 4, b.little);
    return out;
}

QByteArray clean(QByteArray d, QSize size)
{
    Bytes b;
    if (!open(d, b))
        return d;
    uchar* p = reinterpret_cast<uchar*>(d.data()); // (may move the bytes)
    b.p = p;
    auto set = [&](qint64 entry, quint32 v) {
        if (b.u16(entry + 2) == 3)
            b.little ? qToLittleEndian<quint16>(quint16(v), p + entry + 8) : qToBigEndian<quint16>(quint16(v), p + entry + 8);
        else if (b.u16(entry + 2) == 4)
            b.little ? qToLittleEndian<quint32>(v, p + entry + 8) : qToBigEndian<quint32>(v, p + entry + 8);
    };
    const qint64 ifd = b.u32(4);
    const int n = b.u16(ifd);
    const qint64 next = ifd + 2 + qint64(n) * 12;
    if (ifd < 8 || next + 4 > d.size())
        return d;
    qint64 exif = 0;
    for (int i = 0; i < n; ++i) {
        const qint64 e = ifd + 2 + qint64(i) * 12;
        if (b.u16(e) == 0x0112)
            set(e, 1);
        else if (b.u16(e) == kExifPointer)
            exif = b.u32(e + 8);
    }
    std::memset(p + next, 0, 4);
    if (size.isValid() && exif >= 8 && exif + 2 <= d.size()) {
        const int m = b.u16(exif);
        for (int i = 0; i < m && exif + 14 + qint64(i) * 12 <= d.size(); ++i) {
            const qint64 e = exif + 2 + qint64(i) * 12;
            const int tag = b.u16(e);
            if (tag == 0xa002 || tag == 0xa003) {
                const int v = tag == 0xa002 ? size.width() : size.height();
                if (b.u16(e + 2) == 4 || v < 65536)
                    set(e, quint32(v));
            }
        }
    }
    return d;
}

QList<QPair<QString, QString>> describe(const QByteArray& tiff)
{
    const Block b = parse(tiff);
    QList<QPair<QString, QString>> out;
    auto add = [&](const QString& k, const QString& v) {
        if (!v.trimmed().isEmpty())
            out.append({k, v.trimmed()});
    };
    const QString make = b.text(b.main, 271), model = b.text(b.main, 272);
    add("Camera", model.startsWith(make.section(' ', 0, 0), Qt::CaseInsensitive) ? model : make + ' ' + model);
    add("Lens", b.text(b.exif, 0xa434));
    QString taken = b.text(b.exif, 0x9003);
    if (taken.isEmpty())
        taken = b.text(b.exif, 0x9004);
    if (taken.isEmpty())
        taken = b.text(b.main, 306);
    if (taken.size() >= 10 && taken[4] == ':' && taken[7] == ':')
        taken[4] = taken[7] = '-';
    add("Date taken", taken);
    const double t = b.number(b.exif, 0x829a);
    if (t > 0)
        add("Exposure", t < 0.3 ? QString("1/%1 s").arg(std::lround(1 / t)) : QString::number(t, 'g', 3) + " s");
    if (const double f = b.number(b.exif, 0x829d); f > 0)
        add("Aperture", "f/" + QString::number(f, 'g', 3));
    if (const double iso = b.number(b.exif, 0x8827); iso > 0)
        add("ISO", QString::number(iso));
    if (const double mm = b.number(b.exif, 0x920a); mm > 0) {
        const double mm35 = b.number(b.exif, 0xa405);
        add("Focal length", QString::number(mm, 'g', 4) + " mm"
                                + (mm35 > 0 && std::fabs(mm35 - mm) > 1 ? QString(" (like %1 mm on full frame)").arg(mm35) : QString()));
    }
    if (b.find(b.exif, 0x9204))
        if (const double ev = b.number(b.exif, 0x9204); std::fabs(ev) > 0.01)
            add("Exposure change", (ev > 0 ? "+" : "") + QString::number(ev, 'g', 2) + " EV");
    if (b.find(b.exif, 0x9209))
        add("Flash", int(b.number(b.exif, 0x9209)) & 1 ? "Fired" : "Did not fire");
    static const QStringList programs{"", "Manual", "Automatic", "Aperture priority", "Shutter priority", "Creative", "Action", "Portrait", "Landscape"};
    add("Program", programs.value(int(b.number(b.exif, 0x8822))));
    static const std::map<int, QString> metering{{1, "Average"}, {2, "Center weighted"}, {3, "Spot"}, {4, "Multi-spot"}, {5, "Pattern"}, {6, "Partial"}};
    if (const auto m = metering.find(int(b.number(b.exif, 0x9207))); m != metering.end())
        add("Metering", m->second);
    add("Software", b.text(b.main, 305));
    if (b.find(b.gps, 2) && b.find(b.gps, 4)) {
        auto degrees = [&](int tag) { return b.number(b.gps, tag) + b.number(b.gps, tag, 0, 1) / 60 + b.number(b.gps, tag, 0, 2) / 3600; };
        add("Location", QString("%1° %2, %3° %4").arg(degrees(2), 0, 'f', 5).arg(b.text(b.gps, 1)).arg(degrees(4), 0, 'f', 5).arg(b.text(b.gps, 3)));
    }
    return out;
}

TiffExtras readTiff(const QByteArray& file)
{
    TiffExtras x;
    const Block b = parse(file);
    x.exif = build(b);
    if (const Entry* e = b.find(b.main, 700))
        x.xmp = e->data;
    if (const Entry* e = b.find(b.main, 33723))
        x.iptc = e->type == 4 && !b.little ? turned(e->data, 4) : e->data;
    if (const Entry* e = b.find(b.main, 34377))
        x.resources = e->data;
    return x;
}

bool addToTiff(QByteArray& file, const TiffExtras& x)
{
    Bytes b;
    if (!open(file, b) || b.u16(2) != 42 || file.size() > 0xf0000000LL)
        return false;
    const qint64 at = b.u32(4);
    const int n = b.u16(at);
    if (at < 8 || at + 2 + qint64(n) * 12 + 4 > b.n)
        return false;
    const quint32 next = b.u32(at + 2 + qint64(n) * 12);
    const Block src = parse(x.exif);
    std::vector<Entry> extra = inOrder(photoTags(src.main), src.little, b.little);
    const std::vector<Entry> gps = inOrder(src.gps, src.little, b.little);
    std::vector<Entry> exif = src.exif;
    drop(exif, 37500);
    drop(exif, 0xa005);
    exif = inOrder(exif, src.little, b.little);
    auto bytes = [&](int tag, int type, const QByteArray& d) {
        if (!d.isEmpty())
            extra.push_back({quint16(tag), quint16(type), quint32(d.size()), d});
    };
    bytes(700, 1, x.xmp);
    bytes(33723, 7, x.iptc);
    bytes(34377, 7, x.resources);
    QByteArray out = file;
    auto place = [&](const QByteArray& d) {
        if (out.size() % 2)
            out.append('\0');
        const quint32 where = quint32(out.size());
        out += d;
        return where;
    };
    auto align = [&] { return out.size() + out.size() % 2; };
    if (!exif.empty())
        extra.push_back({kExifPointer, 4, 1, number(place(writeList(exif, align(), b.little)), 4, b.little)});
    if (!gps.empty())
        extra.push_back({kGpsPointer, 4, 1, number(place(writeList(gps, align(), b.little)), 4, b.little)});
    if (extra.empty())
        return false;
    std::vector<std::pair<int, QByteArray>> rows;
    for (int i = 0; i < n; ++i) {
        const qint64 e = at + 2 + qint64(i) * 12;
        const int tag = b.u16(e);
        if (std::none_of(extra.begin(), extra.end(), [tag](const Entry& t) { return t.tag == tag; }))
            rows.push_back({tag, file.mid(e, 12)});
    }
    for (const Entry& e : extra) {
        QByteArray row;
        put(row, e.tag, 2, b.little);
        put(row, e.type, 2, b.little);
        put(row, e.count, 4, b.little);
        if (e.data.size() <= 4)
            row += e.data + QByteArray(4 - e.data.size(), '\0');
        else
            put(row, place(e.data), 4, b.little);
        rows.push_back({e.tag, row});
    }
    std::stable_sort(rows.begin(), rows.end(), [](const auto& p, const auto& q) { return p.first < q.first; });
    QByteArray list = number(quint32(rows.size()), 2, b.little);
    for (const auto& r : rows)
        list += r.second;
    put(list, next, 4, b.little);
    const QByteArray where = number(place(list), 4, b.little);
    std::copy(where.begin(), where.end(), out.begin() + 4);
    file = out;
    return true;
}

} // namespace ExifData
