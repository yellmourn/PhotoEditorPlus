#include "PhotoInfo.h"

#include "BoxFormats.h"
#include "ExifData.h"
#include "ExtraFormats.h"
#include "RawDecode.h"

#include <algorithm>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <QtEndian>

#include <cstring>
#include <functional>
#include <map>
#include <set>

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

QByteArray blockOf(int id, const QByteArray& data)
{
    return "8BIM" + be(quint32(id), 2) + QByteArray(2, '\0') + be(quint32(data.size()), 4) + data + (data.size() % 2 ? QByteArray(1, '\0') : QByteArray());
}

QByteArray get(const std::vector<PsdKeep::Resource>& info, int id)
{
    for (const PsdKeep::Resource& r : info)
        if (r.id == id)
            return r.data;
    return {};
}

void put(std::vector<PsdKeep::Resource>& info, int id, const QByteArray& data)
{
    for (size_t i = 0; i < info.size(); ++i)
        if (info[i].id == id) {
            if (data.isEmpty())
                info.erase(info.begin() + std::ptrdiff_t(i));
            else
                info[i].data = data;
            return;
        }
    if (!data.isEmpty())
        info.push_back({id, {}, data});
}

// ---- the older list of captions (IPTC): marker, group, number, length, text
struct Caption {
    int group = 2, number = 0;
    QByteArray data;
};

std::vector<Caption> readCaptions(const QByteArray& d, bool* utf8)
{
    std::vector<Caption> out;
    *utf8 = false;
    qint64 at = 0;
    while (at + 5 <= d.size() && uchar(d[at]) == 0x1c) {
        const int len = be16(d, at + 3);
        if (len & 0x8000 || at + 5 + len > d.size())
            break;
        Caption c{uchar(d[at + 1]), uchar(d[at + 2]), d.mid(at + 5, len)};
        if (c.group == 1 && c.number == 90)
            *utf8 = c.data == "\x1b%G";
        else
            out.push_back(c);
        at += 5 + len;
    }
    return out;
}

QByteArray writeCaptions(const std::vector<Caption>& list)
{
    if (list.empty())
        return {};
    QByteArray out;
    auto one = [&](int group, int number, const QByteArray& d) { out += be(0x1c, 1) + be(quint32(group), 1) + be(quint32(number), 1) + be(quint32(d.size()), 2) + d; };
    one(1, 90, "\x1b%G"); // text is UTF-8
    for (const Caption& c : list)
        one(c.group, c.number, c.data.left(32000));
    return out;
}

QString captionText(const QByteArray& d, bool utf8)
{
    const QString s = QString::fromUtf8(d);
    return utf8 || !s.contains(QChar(0xfffd)) ? s : QString::fromLatin1(d);
}

// ---- the newer form (XMP): names as they are written in practice
const QByteArray kXmpEmpty = "<?xpacket begin=\"\xef\xbb\xbf\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>\n"
                             "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\"></rdf:RDF></x:xmpmeta>\n"
                             "<?xpacket end=\"w\"?>";

std::map<QString, QStringList> readXmp(const QByteArray& xmp)
{
    std::map<QString, QStringList> out;
    QXmlStreamReader r(xmp);
    r.setNamespaceProcessing(false);
    int depth = 0, about = -1;
    QString prop, text;
    while (!r.atEnd()) {
        const auto t = r.readNext();
        if (t == QXmlStreamReader::StartElement) {
            ++depth;
            const QString name = r.qualifiedName().toString();
            if (name == "rdf:Description" && about < 0) {
                about = depth;
                for (const QXmlStreamAttribute& a : r.attributes())
                    out[a.qualifiedName().toString()] = {a.value().toString()};
            } else if (about > 0 && depth == about + 1) {
                prop = name;
            }
            text.clear();
        } else if (t == QXmlStreamReader::Characters) {
            text += r.text();
        } else if (t == QXmlStreamReader::EndElement) {
            const QString name = r.qualifiedName().toString();
            if (!prop.isEmpty() && (name == "rdf:li" || (depth == about + 1 && !out.count(prop))) && !text.trimmed().isEmpty())
                out[prop] << text.trimmed();
            text.clear();
            if (depth == about + 1)
                prop.clear();
            if (depth == about)
                about = -1;
            --depth;
        }
    }
    return out;
}

// Copies the XMP without the named properties and lets `add` write new ones.
QByteArray editXmp(const QByteArray& in, const std::function<bool(const QString&)>& remove, const std::function<void(QXmlStreamWriter&)>& add)
{
    const QByteArray source = in.isEmpty() ? kXmpEmpty : in;
    QByteArray out;
    QXmlStreamWriter w(&out);
    QXmlStreamReader r(source);
    r.setNamespaceProcessing(false);
    int skip = 0;
    bool added = false;
    while (!r.atEnd()) {
        const auto t = r.readNext();
        if (skip) {
            skip += t == QXmlStreamReader::StartElement ? 1 : t == QXmlStreamReader::EndElement ? -1 : 0;
            continue;
        }
        if (t == QXmlStreamReader::StartElement) {
            const QString name = r.qualifiedName().toString();
            if (remove(name)) {
                skip = 1;
                continue;
            }
            w.writeStartElement(name);
            for (const QXmlStreamAttribute& a : r.attributes())
                if (!remove(a.qualifiedName().toString()))
                    w.writeAttribute(a.qualifiedName().toString(), a.value().toString());
        } else if (t == QXmlStreamReader::EndElement) {
            if (r.qualifiedName().toString() == "rdf:RDF" && !added) {
                add(w);
                added = true;
            }
            w.writeEndElement();
        } else if (t == QXmlStreamReader::Characters) {
            w.writeCharacters(r.text().toString());
        } else if (t == QXmlStreamReader::ProcessingInstruction) {
            if (r.processingInstructionTarget().toString() != "xpacket")
                w.writeProcessingInstruction(r.processingInstructionTarget().toString(), r.processingInstructionData().toString());
        }
    }
    if (r.hasError() || !added) {
        // Not something we can read: start afresh rather than keep words that contradict the new ones.
        return in.isEmpty() ? QByteArray() : editXmp({}, remove, add);
    }
    return "<?xpacket begin=\"\xef\xbb\xbf\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>\n" + out.trimmed() + "\n<?xpacket end=\"w\"?>";
}

const std::set<QString> kOurXmp{"dc:title", "dc:creator", "dc:description", "dc:subject", "dc:rights", "xmpRights:Marked",
                                "xmpRights:WebStatement", "photoshop:City", "photoshop:State", "photoshop:Country", "xmp:Rating"};

QByteArray setXmp(const QByteArray& in, const Details& d)
{
    return editXmp(in, [](const QString& n) { return kOurXmp.count(n) > 0; }, [&](QXmlStreamWriter& w) {
        w.writeStartElement("rdf:Description");
        w.writeAttribute("rdf:about", "");
        w.writeAttribute("xmlns:dc", "http://purl.org/dc/elements/1.1/");
        w.writeAttribute("xmlns:xmp", "http://ns.adobe.com/xap/1.0/");
        w.writeAttribute("xmlns:xmpRights", "http://ns.adobe.com/xap/1.0/rights/");
        w.writeAttribute("xmlns:photoshop", "http://ns.adobe.com/photoshop/1.0/");
        auto list = [&](const char* name, const char* kind, const QStringList& v) {
            if (v.isEmpty() || (v.size() == 1 && v[0].isEmpty()))
                return;
            w.writeStartElement(name);
            w.writeStartElement(kind);
            for (const QString& s : v) {
                w.writeStartElement("rdf:li");
                if (kind == QLatin1String("rdf:Alt"))
                    w.writeAttribute("xml:lang", "x-default");
                w.writeCharacters(s);
                w.writeEndElement();
            }
            w.writeEndElement();
            w.writeEndElement();
        };
        auto plain = [&](const char* name, const QString& v) {
            if (!v.isEmpty())
                w.writeTextElement(name, v);
        };
        list("dc:title", "rdf:Alt", {d.title});
        list("dc:creator", "rdf:Seq", {d.author});
        list("dc:description", "rdf:Alt", {d.description});
        list("dc:subject", "rdf:Bag", d.keywords);
        list("dc:rights", "rdf:Alt", {d.notice});
        plain("xmpRights:Marked", d.copyright < 0 ? QString() : d.copyright ? "True" : "False");
        plain("xmpRights:WebStatement", d.url);
        plain("photoshop:City", d.city);
        plain("photoshop:State", d.state);
        plain("photoshop:Country", d.country);
        plain("xmp:Rating", d.rating > 0 ? QString::number(d.rating) : QString());
        w.writeEndElement();
    });
}

// ---- WebP: a list of chunks
QByteArray webpChunk(const char* type, const QByteArray& d)
{
    uchar n[4];
    qToLittleEndian<quint32>(quint32(d.size()), n);
    return QByteArray(type, 4) + QByteArray(reinterpret_cast<char*>(n), 4) + d + (d.size() % 2 ? QByteArray(1, '\0') : QByteArray());
}

void eachWebp(const QByteArray& f, const std::function<void(const QByteArray&, const QByteArray&)>& each)
{
    qint64 at = 12;
    while (at + 8 <= f.size()) {
        const quint32 n = qFromLittleEndian<quint32>(f.constData() + at + 4);
        if (at + 8 + qint64(n) > f.size())
            break;
        each(f.mid(at, 4), f.mid(at + 8, n));
        at += 8 + n + n % 2;
    }
}

bool isWebp(const QByteArray& f) { return f.startsWith("RIFF") && f.mid(8, 4) == "WEBP"; }

bool addToWebp(QByteArray& f, const QByteArray& exif, const QByteArray& xmp, QSize size)
{
    if (!isWebp(f))
        return false;
    QByteArray head, body;
    bool alpha = false;
    eachWebp(f, [&](const QByteArray& t, const QByteArray& d) {
        if (t == "VP8X")
            head = d;
        else if (t != "EXIF" && t != "XMP ")
            body += webpChunk(t.constData(), d);
        if (t == "ALPH" || (t == "VP8L" && d.size() > 4 && (uchar(d[4]) & 0x10)))
            alpha = true;
    });
    if (head.size() < 10) {
        if (!size.isValid())
            return false;
        head = QByteArray(10, '\0');
        head[0] = char(alpha ? 0x10 : 0);
        for (int i = 0; i < 3; ++i) {
            head[4 + i] = char(((size.width() - 1) >> (8 * i)) & 0xff);
            head[7 + i] = char(((size.height() - 1) >> (8 * i)) & 0xff);
        }
    }
    head[0] = char((uchar(head[0]) & ~0x0c) | (exif.isEmpty() ? 0 : 8) | (xmp.isEmpty() ? 0 : 4));
    body = "WEBP" + webpChunk("VP8X", head) + body;
    if (!exif.isEmpty())
        body += webpChunk("EXIF", exif);
    if (!xmp.isEmpty())
        body += webpChunk("XMP ", xmp);
    uchar n[4];
    qToLittleEndian<quint32>(quint32(body.size()), n);
    f = "RIFF" + QByteArray(reinterpret_cast<char*>(n), 4) + body;
    return true;
}

// A RAW file that isn't built like a TIFF: what LibRaw could make out.
QByteArray exifFromRaw(const QByteArray& file)
{
    const RawDecode::LensInfo i = RawDecode::lensInfo(file);
    if (i.make.isEmpty() && i.model.isEmpty())
        return {};
    ExifData::Block b;
    b.setText(b.main, 271, i.make);
    b.setText(b.main, 272, i.model);
    b.setText(b.main, 315, i.artist);
    b.setText(b.exif, 0xa434, i.lens);
    b.setText(b.exif, 0x9003, i.taken);
    b.setText(b.main, 306, i.taken);
    if (i.exposure > 0)
        b.setRational(b.exif, 0x829a, i.exposure);
    if (i.aperture > 0)
        b.setRational(b.exif, 0x829d, i.aperture);
    if (i.iso > 0 && i.iso < 65536)
        b.setNumber(b.exif, 0x8827, int(i.iso));
    if (i.focal > 0)
        b.setRational(b.exif, 0x920a, i.focal);
    if (i.focal35 > 0)
        b.setNumber(b.exif, 0xa405, int(i.focal35));
    return ExifData::build(b);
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
                out.push_back({kExif, {}, ExifData::clean(d.mid(kExifMark.size()))});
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
                out.push_back({kExif, {}, ExifData::clean(f.read(len))});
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
    } else {
        const QString suffix = QFileInfo(path).suffix().toLower();
        const bool raw = ExtraFormats::isRaw(suffix), tiff = head.startsWith("II*") || head.startsWith("MM\0*");
        if (!raw && !tiff && !BoxFormats::handles(suffix) && !head.startsWith("RIFF"))
            return out;
        const QByteArray d = f.readAll();
        if (raw || tiff) {
            const ExifData::TiffExtras x = ExifData::readTiff(d);
            QByteArray exif = x.exif;
            if (raw && ExifData::parse(exif).exif.empty())
                if (const QByteArray other = exifFromRaw(d); !other.isEmpty())
                    exif = other;
            put(out, kExif, exif);
            put(out, kXmp, x.xmp.isEmpty() ? x.xmp : cleanXmp(x.xmp));
            readResources(x.resources, out);
            if (get(out, kIptc).isEmpty())
                put(out, kIptc, x.iptc);
        } else if (isWebp(d)) {
            eachWebp(d, [&](const QByteArray& t, const QByteArray& c) {
                if (t == "EXIF")
                    put(out, kExif, ExifData::clean(c.startsWith(kExifMark) ? c.mid(kExifMark.size()) : c));
                else if (t == "XMP ")
                    put(out, kXmp, cleanXmp(c));
            });
        } else {
            const BoxFormats::Extras x = BoxFormats::readExtras(d);
            put(out, kExif, ExifData::clean(x.exif));
            put(out, kXmp, x.xmp.isEmpty() ? x.xmp : cleanXmp(x.xmp));
        }
    }
    return out;
}

QByteArray exif(const std::vector<PsdKeep::Resource>& info, QSize size) { return ExifData::clean(get(info, kExif), size); }
QByteArray xmp(const std::vector<PsdKeep::Resource>& info) { return get(info, kXmp); }

bool canHold(const QString& suffix)
{
    static const QStringList l{"psd", "psb", "jpg", "jpeg", "jpe", "png", "tif", "tiff", "webp", "heic", "heif", "avif", "jxl"};
    return l.contains(suffix.toLower());
}

Details details(const std::vector<PsdKeep::Resource>& info)
{
    Details d;
    const std::map<QString, QStringList> x = readXmp(get(info, kXmp));
    auto first = [&](const char* n) {
        const auto it = x.find(n);
        return it == x.end() || it->second.isEmpty() ? QString() : it->second.first();
    };
    d.title = first("dc:title");
    if (const auto it = x.find("dc:creator"); it != x.end())
        d.author = it->second.join("; ");
    d.description = first("dc:description");
    if (const auto it = x.find("dc:subject"); it != x.end())
        d.keywords = it->second;
    d.notice = first("dc:rights");
    d.url = first("xmpRights:WebStatement");
    d.city = first("photoshop:City");
    d.state = first("photoshop:State");
    d.country = first("photoshop:Country");
    d.rating = std::clamp(first("xmp:Rating").toInt(), 0, 5);
    const QString marked = first("xmpRights:Marked").toLower();
    d.copyright = marked == "true" ? 1 : marked == "false" ? 0 : -1;

    bool utf8 = false;
    std::map<int, QStringList> c;
    for (const Caption& k : readCaptions(get(info, kIptc), &utf8))
        if (k.group == 2)
            c[k.number] << captionText(k.data, utf8).trimmed();
    auto fill = [](QString& to, const QString& from) {
        if (to.isEmpty())
            to = from;
    };
    fill(d.title, c[5].value(0));
    fill(d.author, c[80].join("; "));
    fill(d.description, c[120].value(0));
    fill(d.notice, c[116].value(0));
    fill(d.city, c[90].value(0));
    fill(d.state, c[95].value(0));
    fill(d.country, c[101].value(0));
    if (d.keywords.isEmpty())
        d.keywords = c[25];
    const ExifData::Block e = ExifData::parse(get(info, kExif));
    fill(d.author, e.text(e.main, 315));
    fill(d.notice, e.text(e.main, 33432));
    fill(d.description, e.text(e.main, 270));
    fill(d.url, QString::fromLatin1(get(info, kUrl)).trimmed());
    if (d.copyright < 0 && get(info, kCopyright).startsWith('\1'))
        d.copyright = 1;
    return d;
}

std::vector<PsdKeep::Resource> withDetails(std::vector<PsdKeep::Resource> info, const Details& d)
{
    const bool blank = d == Details();
    if (!blank || !get(info, kXmp).isEmpty())
        put(info, kXmp, setXmp(get(info, kXmp), d));
    bool utf8 = false;
    std::vector<Caption> old = readCaptions(get(info, kIptc), &utf8), list;
    static const std::set<int> ours{5, 25, 80, 90, 95, 101, 116, 120}, binary{0, 200, 201, 202};
    for (Caption& c : old)
        if (c.group != 2) {
            list.push_back(c);
        } else if (!ours.count(c.number)) {
            if (!binary.count(c.number))
                c.data = captionText(c.data, utf8).toUtf8();
            list.push_back(c);
        }
    auto add = [&](int number, const QString& s) {
        if (!s.isEmpty())
            list.push_back({2, number, s.toUtf8()});
    };
    add(5, d.title);
    for (const QString& k : d.keywords)
        add(25, k);
    add(80, d.author);
    add(90, d.city);
    add(95, d.state);
    add(101, d.country);
    add(116, d.notice);
    add(120, d.description);
    put(info, kIptc, writeCaptions(list));
    put(info, kCopyright, d.copyright == 1 ? QByteArray(1, '\1') : QByteArray());
    put(info, kUrl, d.url.toLatin1());
    put(info, kExif, ExifData::withTexts(get(info, kExif), {{270, d.description}, {315, d.author}, {33432, d.notice}}));
    return info;
}

bool is360(const std::vector<PsdKeep::Resource>& info)
{
    const QByteArray x = get(info, kXmp);
    if (x.isEmpty())
        return false;
    const auto m = readXmp(x);
    const auto it = m.find("GPano:ProjectionType");
    return it != m.end() && !it->second.isEmpty() && it->second.first() == "equirectangular";
}

std::vector<PsdKeep::Resource> with360(std::vector<PsdKeep::Resource> info, QSize size, bool on)
{
    if (!on && !is360(info))
        return info;
    put(info, kXmp, editXmp(get(info, kXmp), [](const QString& n) { return n.startsWith("GPano:"); }, [&](QXmlStreamWriter& w) {
        if (!on)
            return;
        w.writeStartElement("rdf:Description");
        w.writeAttribute("rdf:about", "");
        w.writeAttribute("xmlns:GPano", "http://ns.google.com/photos/1.0/panorama/");
        const auto one = [&w](const char* k, const QString& v) { w.writeTextElement(QString("GPano:") + k, v); };
        const QString width = QString::number(size.width()), height = QString::number(size.height());
        one("ProjectionType", "equirectangular");
        one("UsePanoramaViewer", "True");
        one("FullPanoWidthPixels", width);
        one("FullPanoHeightPixels", height);
        one("CroppedAreaImageWidthPixels", width);
        one("CroppedAreaImageHeightPixels", height);
        one("CroppedAreaLeftPixels", "0");
        one("CroppedAreaTopPixels", "0");
        w.writeEndElement();
    }));
    return info;
}

std::map<QString, QStringList> xmpValues(const QByteArray& packet) { return readXmp(packet); }

QByteArray xmpWith(const QByteArray& packet, const QStringList& without, const std::function<void(QXmlStreamWriter&)>& add)
{
    return editXmp(packet, [&](const QString& n) { return std::any_of(without.begin(), without.end(), [&](const QString& w) { return n.startsWith(w); }); }, add);
}

QStringList glowNotes()
{
    return {"hdrgm:", "Container:", "GContainer:", "GCamera:MicroVideo", "GCamera:MotionPhoto", "xmlns:hdrgm", "xmlns:Container", "xmlns:Item", "xmlns:GContainer"};
}

std::vector<PsdKeep::Resource> withoutGlowNotes(std::vector<PsdKeep::Resource> info)
{
    const QByteArray x = get(info, kXmp);
    if (x.contains("hdrgm:") || x.contains("Container:Directory") || x.contains("GCamera:M"))
        put(info, kXmp, xmpWith(x, glowNotes(), [](QXmlStreamWriter&) {}));
    return info;
}

std::vector<PsdKeep::Resource> withoutLocation(const std::vector<PsdKeep::Resource>& info)
{
    Details d = details(info);
    d.city = d.state = d.country = QString();
    std::vector<PsdKeep::Resource> out = info;
    // Rebuilt, so that nothing of the old position stays in the file (camera makers' private notes go too).
    if (const QByteArray e = get(info, kExif); !e.isEmpty()) {
        ExifData::Block b = ExifData::parse(e);
        b.gps.clear();
        put(out, kExif, ExifData::build(b));
    }
    if (const QByteArray x = get(info, kXmp); !x.isEmpty())
        put(out, kXmp, editXmp(x, [](const QString& n) { return n.startsWith("exif:GPS") || n.startsWith("Iptc4xmpExt:Location") || n == "Iptc4xmpCore:Location"; },
                               [](QXmlStreamWriter&) {}));
    bool utf8 = false;
    std::vector<Caption> keep;
    for (const Caption& c : readCaptions(get(info, kIptc), &utf8))
        if (c.group != 2 || (c.number != 92 && c.number != 100))
            keep.push_back({c.group, c.number, c.group == 2 && c.number && c.number < 200 ? captionText(c.data, utf8).toUtf8() : c.data});
    put(out, kIptc, writeCaptions(keep));
    return withDetails(out, d);
}

std::vector<PsdKeep::Resource> withoutPreviews(const std::vector<PsdKeep::Resource>& info)
{
    std::vector<PsdKeep::Resource> out;
    for (const PsdKeep::Resource& r : info)
        if (r.id != 1033 && r.id != 1036) // thumbnails of a Photoshop file
            out.push_back(r);
    // Rebuilt: camera makers' private notes can hold a picture too.
    if (const QByteArray e = get(info, kExif); !e.isEmpty())
        put(out, kExif, ExifData::build(ExifData::parse(e)));
    if (const QByteArray x = get(info, kXmp); !x.isEmpty())
        put(out, kXmp, editXmp(x, [](const QString& n) { return n.startsWith("xmp:Thumbnails") || n.startsWith("xap:Thumbnails") || n.startsWith("GImage:"); },
                               [](QXmlStreamWriter&) {}));
    return out;
}

std::vector<PsdKeep::Resource> copyrightOnly(const std::vector<PsdKeep::Resource>& info)
{
    const Details all = details(info);
    Details d;
    d.author = all.author;
    d.notice = all.notice;
    d.url = all.url;
    d.copyright = all.copyright;
    return d == Details() ? std::vector<PsdKeep::Resource>() : withDetails({}, d);
}

bool embed(const QString& path, const std::vector<PsdKeep::Resource>& info, QSize size)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    const bool jpeg = suffix == "jpg" || suffix == "jpeg" || suffix == "jpe";
    const bool tiff = suffix == "tif" || suffix == "tiff", webp = suffix == "webp";
    if (!jpeg && !tiff && !webp && suffix != "png")
        return false;
    QByteArray exif, xmp, blocks;
    for (const PsdKeep::Resource& r : info) {
        if (r.id == kExif)
            exif = ExifData::clean(r.data, size);
        else if (r.id == kXmp)
            xmp = r.data;
        else if (r.id == kIptc || r.id == kCopyright || r.id == kUrl)
            blocks += blockOf(r.id, r.data);
    }
    if (exif.isEmpty() && xmp.isEmpty() && blocks.isEmpty())
        return false;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    QByteArray file = f.readAll();
    f.close();
    if (tiff || webp) {
        if (tiff ? !ExifData::addToTiff(file, {exif, xmp, get(info, kIptc), blocks}) : !addToWebp(file, exif, xmp, size))
            return false;
        QSaveFile o(path);
        return o.open(QIODevice::WriteOnly) && o.write(file) == file.size() && o.commit();
    }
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
