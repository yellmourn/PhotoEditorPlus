#include "PhotoInfo.h"

#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QtEndian>

#include <cstring>

namespace PhotoInfo {

namespace {

const QByteArray kExifMark("Exif\0\0", 6);
const QByteArray kXmpMark("http://ns.adobe.com/xap/1.0/\0", 29);
const QByteArray kResourceMark("Photoshop 3.0\0", 14);
const QByteArray kPngXmp("XML:com.adobe.xmp");
const QByteArray kPngStart("\x89PNG\r\n\x1a\n", 8);

quint32 be32(const QByteArray& d, qint64 at) { return qFromBigEndian<quint32>(reinterpret_cast<const uchar*>(d.constData() + at)); }
quint16 be16(const QByteArray& d, qint64 at) { return qFromBigEndian<quint16>(reinterpret_cast<const uchar*>(d.constData() + at)); }

QByteArray be(quint32 v, int bytes)
{
    QByteArray out;
    for (int i = bytes - 1; i >= 0; --i)
        out.append(char((v >> (8 * i)) & 0xff));
    return out;
}

// Orientation "as is", and no preview picture (it would show the picture before editing).
QByteArray cleanExif(QByteArray d)
{
    if (d.size() < 14)
        return d;
    const bool little = d.startsWith("II");
    if (!little && !d.startsWith("MM"))
        return d;
    uchar* p = reinterpret_cast<uchar*>(d.data());
    auto u16 = [&](qint64 at) { return little ? qFromLittleEndian<quint16>(p + at) : qFromBigEndian<quint16>(p + at); };
    auto u32 = [&](qint64 at) { return little ? qFromLittleEndian<quint32>(p + at) : qFromBigEndian<quint32>(p + at); };
    const qint64 ifd = u32(4);
    if (ifd < 8 || ifd + 2 > d.size())
        return d;
    const int n = u16(ifd);
    const qint64 next = ifd + 2 + qint64(n) * 12;
    if (next + 4 > d.size())
        return d;
    for (int i = 0; i < n; ++i) {
        const qint64 e = ifd + 2 + qint64(i) * 12;
        if (u16(e) == 0x0112 && u16(e + 2) == 3) {
            if (little)
                qToLittleEndian<quint16>(1, p + e + 8);
            else
                qToBigEndian<quint16>(1, p + e + 8);
        }
    }
    std::memset(p + next, 0, 4);
    return d;
}

QByteArray cleanXmp(const QByteArray& xmp)
{
    QString s = QString::fromUtf8(xmp);
    static const QRegularExpression attr("tiff:Orientation\\s*=\\s*[\"']\\K\\d+"), elem("<tiff:Orientation>\\K\\d+");
    s.replace(attr, "1");
    s.replace(elem, "1");
    return s.toUtf8();
}

void readResources(const QByteArray& d, std::vector<PsdKeep::Resource>& out)
{
    qint64 at = 0;
    while (at + 12 <= d.size() && d.mid(at, 4) == "8BIM") {
        const int id = be16(d, at + 4);
        const int nameLen = uchar(d[int(at + 6)]);
        const qint64 sizeAt = at + 7 + nameLen + ((nameLen + 1) % 2);
        if (sizeAt + 4 > d.size())
            break;
        const qint64 size = be32(d, sizeAt);
        if (sizeAt + 4 + size > d.size())
            break;
        if (id == kIptc || id == kCopyright || id == kUrl)
            out.push_back({id, {}, d.mid(sizeAt + 4, size)});
        at = sizeAt + 4 + size + (size % 2);
    }
}

quint32 crc32(const QByteArray& d)
{
    quint32 c = 0xffffffffu;
    for (char ch : d) {
        c ^= uchar(ch);
        for (int k = 0; k < 8; ++k)
            c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
    }
    return c ^ 0xffffffffu;
}

QByteArray pngChunk(const QByteArray& type, const QByteArray& data)
{
    return be(quint32(data.size()), 4) + type + data + be(crc32(type + data), 4);
}

} // namespace

std::vector<PsdKeep::Resource> read(const QString& path)
{
    std::vector<PsdKeep::Resource> out;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return out;
    const QByteArray head = f.peek(8);
    if (head.startsWith("\xff\xd8")) {
        // Everything sits before the picture itself: walk the segments one by one.
        f.seek(2);
        QByteArray resources;
        while (true) {
            QByteArray m = f.read(4);
            if (m.size() < 4 || uchar(m[0]) != 0xff)
                break;
            const int marker = uchar(m[1]);
            if (marker == 0xda || marker == 0xd9)
                break;
            const int len = be16(m, 2);
            const QByteArray d = f.read(len - 2);
            if (len < 2 || d.size() != len - 2)
                break;
            if (marker == 0xe1 && d.startsWith(kExifMark))
                out.push_back({kExif, {}, cleanExif(d.mid(kExifMark.size()))});
            else if (marker == 0xe1 && d.startsWith(kXmpMark))
                out.push_back({kXmp, {}, cleanXmp(d.mid(kXmpMark.size()))});
            else if (marker == 0xed && d.startsWith(kResourceMark))
                resources += d.mid(kResourceMark.size());
        }
        readResources(resources, out);
    } else if (head == kPngStart) {
        f.seek(8);
        while (true) {
            const QByteArray h = f.read(8);
            if (h.size() < 8)
                break;
            const qint64 len = be32(h, 0);
            const QByteArray type = h.mid(4);
            if (type == "IEND" || len > (64 << 20)) {
                break;
            } else if (type == "eXIf") {
                out.push_back({kExif, {}, f.read(len)});
                f.skip(4);
            } else if (type == "iTXt") {
                const QByteArray d = f.read(len);
                f.skip(4);
                // keyword 0, compressed?, method, language 0, translated keyword 0, text
                if (d.startsWith(kPngXmp + '\0') && d.size() > kPngXmp.size() + 5 && d[kPngXmp.size() + 1] == 0) {
                    const qint64 lang = d.indexOf('\0', kPngXmp.size() + 3);
                    const qint64 word = lang < 0 ? -1 : d.indexOf('\0', lang + 1);
                    if (word > 0)
                        out.push_back({kXmp, {}, d.mid(word + 1)});
                }
            } else {
                f.skip(len + 4);
            }
        }
    }
    return out;
}

bool embed(const QString& path, const std::vector<PsdKeep::Resource>& info)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    const bool jpeg = suffix == "jpg" || suffix == "jpeg";
    if (!jpeg && suffix != "png")
        return false;
    QByteArray exif, xmp, blocks;
    for (const PsdKeep::Resource& r : info) {
        if (r.id == kExif)
            exif = cleanExif(r.data);
        else if (r.id == kXmp)
            xmp = r.data;
        else if (r.id == kIptc || r.id == kCopyright || r.id == kUrl)
            blocks += "8BIM" + be(quint32(r.id), 2) + QByteArray(2, '\0') + be(quint32(r.data.size()), 4) + r.data
                      + (r.data.size() % 2 ? QByteArray(1, '\0') : QByteArray());
    }
    if (exif.isEmpty() && xmp.isEmpty() && blocks.isEmpty())
        return false;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QByteArray file = f.readAll();
    f.close();
    QByteArray insert;
    qint64 at = 0;
    if (jpeg) {
        if (!file.startsWith("\xff\xd8"))
            return false;
        at = 2;
        if (file.size() > 6 && uchar(file[2]) == 0xff && uchar(file[3]) == 0xe0)
            at += 2 + be16(file, 4); // after the JFIF header
        auto segment = [&insert](int marker, const QByteArray& mark, const QByteArray& data) {
            const qint64 len = mark.size() + data.size() + 2;
            if (!data.isEmpty() && len <= 65535) // (a segment can't be larger)
                insert += QByteArray(1, char(0xff)) + QByteArray(1, char(marker)) + be(quint32(len), 2) + mark + data;
        };
        segment(0xe1, kExifMark, exif);
        if (kXmpMark.size() + xmp.size() + 2 > 65535)
            xmp = QString::fromUtf8(xmp).simplified().toUtf8(); // mostly padding
        segment(0xe1, kXmpMark, xmp);
        segment(0xed, kResourceMark, blocks);
    } else {
        if (!file.startsWith(kPngStart) || file.size() < 33)
            return false;
        at = 33; // after the header chunk
        if (!exif.isEmpty())
            insert += pngChunk("eXIf", exif);
        if (!xmp.isEmpty())
            insert += pngChunk("iTXt", kPngXmp + QByteArray(5, '\0') + xmp);
    }
    if (insert.isEmpty() || at > file.size())
        return false;
    QSaveFile o(path);
    if (!o.open(QIODevice::WriteOnly))
        return false;
    o.write(file.left(at));
    o.write(insert);
    o.write(file.mid(at));
    return o.commit();
}

} // namespace PhotoInfo
