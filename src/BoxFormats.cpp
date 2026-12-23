#include "BoxFormats.h"

#include "ColorProfiles.h"
#include "VideoFFmpeg.h"

#include <QBuffer>
#include <QColorSpace>
#include <QFile>
#include <QImageReader>
#include <QProcess>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <vector>

namespace BoxFormats {

namespace {

const QByteArray kJxlStart("\0\0\0\x0cJXL \r\n\x87\n", 12);

quint32 u32(const QByteArray& d, qint64 at) { return at < 0 || at + 4 > d.size() ? 0 : qFromBigEndian<quint32>(d.constData() + at); }
quint32 u16(const QByteArray& d, qint64 at) { return at < 0 || at + 2 > d.size() ? 0 : qFromBigEndian<quint16>(d.constData() + at); }

QByteArray be(quint64 v, int bytes)
{
    QByteArray o;
    for (int i = bytes - 1; i >= 0; --i)
        o.append(char((v >> (8 * i)) & 0xff));
    return o;
}

QByteArray box(const char* type, const QByteArray& body) { return be(quint64(body.size()) + 8, 4) + QByteArray(type, 4) + body; }
QByteArray fullBox(const char* type, int version, int flags, const QByteArray& body) { return box(type, be(quint64(version), 1) + be(quint64(flags), 3) + body); }

// Calls f(type, start, size) for the boxes in [from, to).
void eachBox(const QByteArray& d, qint64 from, qint64 to, const std::function<void(const QByteArray&, qint64, qint64)>& f)
{
    to = std::min<qint64>(to, d.size());
    while (from + 8 <= to) {
        qint64 size = u32(d, from), head = 8;
        if (size == 1 && from + 16 <= to) {
            size = qint64((quint64(u32(d, from + 8)) << 32) | u32(d, from + 12));
            head = 16;
        } else if (size == 0) {
            size = to - from;
        }
        if (size < head || from + size > to)
            break;
        f(d.mid(from + 4, 4), from + head, size - head);
        from += size;
    }
}

bool findBox(const QByteArray& d, qint64 from, qint64 to, const char* type, qint64* start, qint64* size)
{
    bool found = false;
    eachBox(d, from, to, [&](const QByteArray& t, qint64 s, qint64 n) {
        if (!found && t == type) {
            found = true;
            *start = s;
            *size = n;
        }
    });
    return found;
}

bool runFFmpeg(const QStringList& args, const QByteArray& input, QString* why)
{
    if (!canWrite()) {
        if (why)
            *why = "This needs the bundled FFmpeg, which is missing from this installation.";
        return false;
    }
    QProcess p;
    p.start(VideoFFmpeg::ffmpegPath(), QStringList{"-v", "error", "-y"} + args);
    if (!p.waitForStarted(10000)) {
        if (why)
            *why = "FFmpeg could not be started.";
        return false;
    }
    p.write(input);
    p.closeWriteChannel();
    // Large pictures can take minutes; only a program that stops working altogether is given up on.
    if (!p.waitForFinished(15 * 60 * 1000)) {
        p.kill();
        p.waitForFinished(2000);
        if (why)
            *why = "Compressing the picture took too long.";
        return false;
    }
    if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
        if (why) {
            *why = QString::fromUtf8(p.readAllStandardError()).trimmed().section('\n', -1);
            if (why->isEmpty())
                *why = "FFmpeg could not make this file.";
        }
        return false;
    }
    return true;
}

struct Coded {
    QByteArray config; // hvcC / av1C
    QByteArray data;
};

// One still picture as a one-frame video, taken apart again.
bool compress(const QByteArray& pixels, QSize size, bool deep, bool gray, bool hevc, int quality, Coded* out, QString* why)
{
    QTemporaryDir dir;
    const QString file = dir.filePath("p.mp4");
    const bool fullColour = !hevc && !gray && quality >= 90;
    QString pix = gray ? (hevc ? "gray" : "yuv420p") : fullColour ? "yuv444p" : "yuv420p";
    if (deep)
        pix += "10le";
    QStringList a{"-f", "rawvideo", "-pix_fmt", gray ? (deep ? "gray16le" : "gray") : (deep ? "rgba64le" : "rgba"), "-s",
                  QString("%1x%2").arg(size.width()).arg(size.height()), "-r", "1", "-i", "-", "-frames:v", "1", "-vf",
                  QString("scale=out_color_matrix=bt601:out_range=pc:flags=accurate_rnd+full_chroma_int,format=%1").arg(pix),
                  "-color_range", "pc", "-colorspace", "smpte170m", "-color_primaries", "bt709", "-color_trc", "iec61966-2-1"};
    if (hevc) {
        const double crf = std::clamp(4 + (100 - quality) * 0.42, 0.0, 51.0);
        a << "-c:v" << "libx265" << "-preset" << "medium" << "-crf" << QString::number(crf) << "-x265-params"
          << "log-level=error:keyint=1:info=0" << "-tag:v" << "hvc1";
    } else {
        const int crf = std::clamp(int(std::lround((100 - quality) * 0.63)), 0, 63);
        a << "-c:v" << "libaom-av1" << "-still-picture" << "1" << "-crf" << QString::number(crf) << "-b:v" << "0" << "-cpu-used" << "6"
          << "-row-mt" << "1" << "-tiles" << (size.width() * size.height() > 2000000 ? "2x2" : "1x1");
    }
    a << "-f" << "mp4" << file;
    if (!dir.isValid() || !runFFmpeg(a, pixels, why))
        return false;
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QByteArray d = f.readAll();
    qint64 at = 0, n = d.size();
    for (const char* t : {"moov", "trak", "mdia", "minf", "stbl"})
        if (!findBox(d, at, at + n, t, &at, &n))
            return false;
    qint64 s = 0, z = 0;
    if (!findBox(d, at, at + n, "stsd", &s, &z))
        return false;
    // version+flags, count, then the entry: its header is 8 + 78 bytes long
    qint64 c = 0, cz = 0;
    if (!findBox(d, s + 8 + 86, s + z, hevc ? "hvcC" : "av1C", &c, &cz))
        return false;
    out->config = d.mid(c, cz);
    if (!findBox(d, at, at + n, "stsz", &s, &z))
        return false;
    const qint64 bytes = u32(d, s + 4) ? u32(d, s + 4) : u32(d, s + 12);
    qint64 from = 0;
    if (findBox(d, at, at + n, "stco", &s, &z))
        from = u32(d, s + 8);
    else if (findBox(d, at, at + n, "co64", &s, &z))
        from = qint64((quint64(u32(d, s + 8)) << 32) | u32(d, s + 12));
    out->data = d.mid(from, bytes);
    if (from <= 0 || bytes <= 0 || out->data.size() != bytes) {
        if (why)
            *why = "The compressed picture could not be read back.";
        return false;
    }
    return true;
}

bool encodeHeif(const QImage& src, bool hevc, int quality, const Extras& x, QByteArray* out, QString* why)
{
    const bool deep = src.depth() > 32;
    const QImage img = src.convertToFormat(deep ? QImage::Format_RGBA64 : QImage::Format_RGBA8888);
    const int w = img.width(), h = img.height();
    if (w < 1 || h < 1 || w > 16384 || h > 16384) {
        if (why)
            *why = "This format holds pictures up to 16384 pixels on a side.";
        return false;
    }
    // HEVC wants even sizes: the last column or row is repeated, and the file says to cut it off.
    const int least = hevc ? 16 : 1;
    const int pw = std::max(hevc ? w + w % 2 : w, least), ph = std::max(hevc ? h + h % 2 : h, least);
    const int step = deep ? 8 : 4, one = deep ? 2 : 1;
    QByteArray colour(qsizetype(pw) * ph * step, Qt::Uninitialized), alpha(qsizetype(pw) * ph * one, Qt::Uninitialized);
    bool clear = false;
    for (int y = 0; y < ph; ++y) {
        const uchar* s = img.constScanLine(std::min(y, h - 1));
        char* c = colour.data() + qsizetype(y) * pw * step;
        char* a = alpha.data() + qsizetype(y) * pw * one;
        for (int x0 = 0; x0 < pw; ++x0) {
            const uchar* q = s + std::min(x0, w - 1) * step;
            std::copy(q, q + step, c + x0 * step);
            std::copy(q + step - one, q + step, a + x0 * one);
            clear = clear || q[step - 1] != 255;
        }
    }
    if (deep) {
        // Colours are straight; FFmpeg must not see the transparency.
        for (qsizetype i = 0; i < colour.size(); i += 8)
            colour[i + 6] = colour[i + 7] = char(0xff);
    } else {
        for (qsizetype i = 3; i < colour.size(); i += 4)
            colour[i] = char(0xff);
    }
    Coded main, mask;
    if (!compress(colour, {pw, ph}, deep, false, hevc, quality, &main, why)
        || (clear && !compress(alpha, {pw, ph}, deep, true, hevc, std::max(quality, 85), &mask, why)))
        return false;

    struct Item {
        int id;
        QByteArray info;
        QByteArray data;
    };
    const char* codec = hevc ? "hvc1" : "av01";
    std::vector<Item> items;
    auto pictureItem = [&](int id, const QByteArray& data, const char* name) {
        items.push_back({id, fullBox("infe", 2, 0, be(quint64(id), 2) + be(0, 2) + QByteArray(codec, 4) + QByteArray(name) + '\0'), data});
    };
    pictureItem(1, main.data, "Color");
    QByteArray refs;
    if (clear) {
        pictureItem(2, mask.data, "Alpha");
        refs += box("auxl", be(2, 2) + be(1, 2) + be(1, 2));
    }
    if (!x.exif.isEmpty()) {
        items.push_back({3, fullBox("infe", 2, 1, be(3, 2) + be(0, 2) + QByteArray("Exif") + '\0'),
                         hevc ? be(6, 4) + QByteArray("Exif\0\0", 6) + x.exif : be(0, 4) + x.exif});
        refs += box("cdsc", be(3, 2) + be(1, 2) + be(1, 2));
    }
    if (!x.xmp.isEmpty()) {
        items.push_back({4, fullBox("infe", 2, 1, be(4, 2) + be(0, 2) + QByteArray("mime") + '\0' + QByteArray("application/rdf+xml") + '\0'), x.xmp});
        refs += box("cdsc", be(4, 2) + be(1, 2) + be(1, 2));
    }
    // Properties, numbered from 1.
    QByteArray props;
    int count = 0;
    auto prop = [&](const QByteArray& b) {
        props += b;
        return ++count;
    };
    QByteArray first, second; // associations: high bit = must be understood
    auto use = [](QByteArray& list, int index, bool must) { list.append(char(index | (must ? 0x80 : 0))); };
    const char* config = hevc ? "hvcC" : "av1C";
    const int bits = deep ? 10 : 8;
    use(first, prop(box(config, main.config)), true);
    const int extent = prop(fullBox("ispe", 0, 0, be(quint64(pw), 4) + be(quint64(ph), 4)));
    use(first, extent, false);
    use(first, prop(fullBox("pixi", 0, 0, be(3, 1) + be(quint64(bits), 1) + be(quint64(bits), 1) + be(quint64(bits), 1))), false);
    if (!x.icc.isEmpty())
        use(first, prop(box("colr", QByteArray("prof") + x.icc)), false);
    use(first, prop(box("colr", QByteArray("nclx") + be(x.icc.isEmpty() ? 1 : 2, 2) + be(x.icc.isEmpty() ? 13 : 2, 2) + be(6, 2) + be(0x80, 1))), false);
    if (clear) {
        use(second, prop(box(config, mask.config)), true);
        use(second, extent, false);
        use(second, prop(fullBox("pixi", 0, 0, be(1, 1) + be(quint64(bits), 1))), false);
        use(second, prop(fullBox("auxC", 0, 0, QByteArray(hevc ? "urn:mpeg:hevc:2015:auxid:1" : "urn:mpeg:mpegB:cicp:systems:auxiliary:alpha") + '\0')), true);
    }
    if (pw != w || ph != h) {
        const int cut = prop(box("clap", be(quint64(w), 4) + be(1, 4) + be(quint64(h), 4) + be(1, 4) + be(quint32(w - pw), 4) + be(2, 4)
                                             + be(quint32(h - ph), 4) + be(2, 4)));
        use(first, cut, true);
        if (clear)
            use(second, cut, true);
    }
    QByteArray assoc = be(clear ? 2 : 1, 4) + be(1, 2) + be(quint64(first.size()), 1) + first;
    if (clear)
        assoc += be(2, 2) + be(quint64(second.size()), 1) + second;
    QByteArray infos = be(quint64(items.size()), 2);
    for (const Item& i : items)
        infos += i.info;
    const QByteArray ftyp = hevc ? box("ftyp", QByteArray("heic") + be(0, 4) + "mif1" + "heic" + "miaf")
                                 : box("ftyp", QByteArray("avif") + be(0, 4) + "avif" + "mif1" + "miaf");
    auto meta = [&](qint64 dataAt) {
        QByteArray loc = be(0x44, 1) + be(0, 1) + be(quint64(items.size()), 2);
        for (const Item& i : items) {
            loc += be(quint64(i.id), 2) + be(0, 2) + be(1, 2) + be(quint64(dataAt), 4) + be(quint64(i.data.size()), 4);
            dataAt += i.data.size();
        }
        return fullBox("meta", 0, 0,
                       fullBox("hdlr", 0, 0, be(0, 4) + "pict" + QByteArray(12, '\0') + '\0') + fullBox("pitm", 0, 0, be(1, 2))
                           + fullBox("iloc", 0, 0, loc) + fullBox("iinf", 0, 0, infos) + (refs.isEmpty() ? QByteArray() : fullBox("iref", 0, 0, refs))
                           + box("iprp", box("ipco", props) + fullBox("ipma", 0, 0, assoc)));
    };
    const qint64 at = ftyp.size() + meta(0).size() + 8;
    QByteArray body;
    for (const Item& i : items)
        body += i.data;
    *out = ftyp + meta(at) + box("mdat", body);
    return true;
}

QByteArray asPng(const QImage& img, const QByteArray& icc, const QString& path)
{
    QImage plain = img;
    plain.setColorSpace(QColorSpace());
    if (!plain.save(path, "PNG", 100)) // quick, not small
        return {};
    if (!icc.isEmpty())
        ColorProfiles::embedInFile(path, icc);
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

bool encodeJxl(const QImage& src, int quality, const Extras& x, QByteArray* out, QString* why)
{
    QTemporaryDir dir;
    const bool deep = src.depth() > 32 || src.format() == QImage::Format_Grayscale16, clear = src.hasAlphaChannel();
    QImage img = src;
    if (src.format() != QImage::Format_Grayscale8 && src.format() != QImage::Format_Grayscale16)
        img = src.convertToFormat(deep ? (clear ? QImage::Format_RGBA64 : QImage::Format_RGBX64) : clear ? QImage::Format_ARGB32 : QImage::Format_RGB32);
    const QByteArray png = asPng(img, x.icc, dir.filePath("in.png"));
    const QString file = dir.filePath("out.jxl");
    // The encoder's own scale: 0 = exact, 1 = no difference to the eye, 15 = poor.
    const double distance = quality >= 100 ? 0 : quality >= 30 ? 0.1 + (100 - quality) * 0.09 : 6.4 + (30 - quality) * 0.28;
    if (png.isEmpty()
        || !runFFmpeg({"-f", "png_pipe", "-i", "-", "-frames:v", "1", "-c:v", "libjxl", "-distance", QString::number(distance), "-effort",
                       "7", "-f", "image2", "-update", "1", file},
                      png, why))
        return false;
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    QByteArray d = f.readAll();
    if (x.exif.isEmpty() && x.xmp.isEmpty()) {
        *out = d;
        return true;
    }
    if (!d.startsWith(kJxlStart))
        d = kJxlStart + box("ftyp", QByteArray("jxl ") + be(0, 4) + "jxl ") + box("jxlc", d);
    // The notes go right after the two opening boxes.
    qint64 at = 12;
    if (d.mid(16, 4) == "ftyp")
        at += u32(d, 12);
    QByteArray notes;
    if (!x.exif.isEmpty())
        notes += box("Exif", be(0, 4) + x.exif);
    if (!x.xmp.isEmpty())
        notes += box("xml ", x.xmp);
    *out = d.left(at) + notes + d.mid(at);
    return true;
}

} // namespace

bool handles(const QString& suffix)
{
    const QString s = suffix.toLower();
    return s == "heic" || s == "heif" || s == "avif" || s == "jxl";
}

bool canWrite() { return !VideoFFmpeg::ffmpegPath().isEmpty(); }

bool encode(const QImage& img, const QString& suffix, int quality, const Extras& x, QByteArray* out, QString* why)
{
    const QString s = suffix.toLower();
    quality = std::clamp(quality, 0, 100);
    if (img.isNull())
        return false;
    if (s == "jxl")
        return encodeJxl(img, quality, x, out, why);
    return encodeHeif(img, s != "avif", quality, x, out, why);
}

bool write(const QImage& img, const QString& path, int quality, const Extras& x, QString* why)
{
    QByteArray d;
    if (!encode(img, path.section('.', -1), quality, x, &d, why)) {
        if (why && why->isEmpty())
            *why = "The picture could not be compressed.";
        return false;
    }
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(d) != d.size() || !f.commit()) {
        if (why)
            *why = f.errorString();
        return false;
    }
    return true;
}

Extras readExtras(const QByteArray& d)
{
    Extras x;
    auto exifFrom = [](const QByteArray& b) {
        QByteArray e = b.mid(4 + qint64(std::min<quint32>(u32(b, 0), 1024)));
        if (e.startsWith("Exif"))
            e = e.mid(6);
        return e;
    };
    if (d.startsWith(kJxlStart)) {
        eachBox(d, 12, d.size(), [&](const QByteArray& t, qint64 s, qint64 n) {
            if (t == "Exif")
                x.exif = exifFrom(d.mid(s, n));
            else if (t == "xml ")
                x.xmp = d.mid(s, n);
        });
        return x;
    }
    qint64 m = 0, mz = 0;
    if (d.mid(4, 4) != "ftyp" || !findBox(d, 0, d.size(), "meta", &m, &mz))
        return x;
    const qint64 end = m + mz;
    m += 4;
    qint64 s = 0, z = 0, idat = 0, idatSize = 0;
    findBox(d, m, end, "idat", &idat, &idatSize);
    std::map<quint32, QByteArray> wanted; // item -> type
    if (findBox(d, m, end, "iinf", &s, &z))
        eachBox(d, s + (d[s] ? 8 : 6), s + z, [&](const QByteArray& t, qint64 a, qint64 n) {
            if (t != "infe" || n < 12 || d[a] < 2)
                return;
            const bool wide = d[a] > 2;
            const quint32 id = wide ? u32(d, a + 4) : u16(d, a + 4);
            const qint64 type = a + (wide ? 10 : 8);
            const QByteArray what = d.mid(type, 4);
            if (what == "Exif" || (what == "mime" && d.mid(type + 4, a + n - type - 4).contains("rdf+xml")))
                wanted[id] = what;
        });
    if (!wanted.empty() && findBox(d, m, end, "iloc", &s, &z)) {
        const int version = d[s];
        const int sizes = uchar(d[s + 4]), sizes2 = uchar(d[s + 5]);
        const int offSize = sizes >> 4, lenSize = sizes & 15, baseSize = sizes2 >> 4, indexSize = version ? sizes2 & 15 : 0;
        qint64 p = s + 6;
        auto take = [&](int n) {
            quint64 v = 0;
            for (int i = 0; i < n && p < s + z; ++i)
                v = v << 8 | uchar(d[p++]);
            return qint64(v);
        };
        const qint64 n = take(version < 2 ? 2 : 4);
        for (qint64 i = 0; i < n && p < s + z; ++i) {
            const quint32 id = quint32(take(version < 2 ? 2 : 4));
            const int method = version ? int(take(2)) & 15 : 0;
            take(2);
            const qint64 base = take(baseSize);
            const qint64 parts = take(2);
            QByteArray data;
            for (qint64 k = 0; k < parts && p < s + z; ++k) {
                take(indexSize);
                const qint64 off = take(offSize), len = take(lenSize);
                const qint64 from = base + off + (method == 1 ? idat : 0);
                if (wanted.count(id) && method < 2 && from >= 0 && len >= 0 && len < (64 << 20) && from + len <= d.size())
                    data += d.mid(from, len);
            }
            if (const auto it = wanted.find(id); it != wanted.end() && !data.isEmpty())
                (it->second == "Exif" ? x.exif : x.xmp) = it->second == "Exif" ? exifFrom(data) : data;
        }
    }
    if (findBox(d, m, end, "iprp", &s, &z) && findBox(d, s, s + z, "ipco", &s, &z))
        eachBox(d, s, s + z, [&](const QByteArray& t, qint64 a, qint64 n) {
            const QByteArray kind = d.mid(a, 4);
            if (t == "colr" && (kind == "prof" || kind == "rICC") && x.icc.isEmpty())
                x.icc = d.mid(a + 4, n - 4);
        });
    return x;
}

QImage decode(const QByteArray& file, const QString& suffix, QString* why)
{
    QTemporaryDir dir;
    const QString in = dir.filePath("in." + suffix.toLower()), out = dir.filePath("out.png");
    QFile f(in);
    if (!dir.isValid() || !f.open(QIODevice::WriteOnly) || f.write(file) != file.size())
        return {};
    f.close();
    if (!runFFmpeg({"-i", in, "-frames:v", "1", "-compression_level", "1", "-f", "image2", "-update", "1", out}, {}, why))
        return {};
    QImageReader r(out);
    QImage img = r.read();
    if (img.isNull()) {
        if (why)
            *why = r.errorString();
        return img;
    }
    // Which colours the numbers mean: the file's own profile, or the named kind the decoder chose.
    if (const QByteArray icc = ColorProfiles::readEmbedded(out); !icc.isEmpty()) {
        img.setColorSpace(QColorSpace::fromIccProfile(icc));
    } else {
        const auto [primaries, transfer] = VideoFFmpeg::colorNames(in);
        const bool linear = transfer == "linear";
        const QColorSpace::TransferFunction tf = linear ? QColorSpace::TransferFunction::Linear : QColorSpace::TransferFunction::SRgb;
        if (primaries == "bt2020")
            img.setColorSpace(QColorSpace({0.3127, 0.3290}, {0.708, 0.292}, {0.170, 0.797}, {0.131, 0.046}, tf));
        else if (primaries == "smpte432")
            img.setColorSpace(QColorSpace(QColorSpace::Primaries::DciP3D65, tf));
        else if (linear)
            img.setColorSpace(QColorSpace(QColorSpace::Primaries::SRgb, tf));
        else
            img.setColorSpace(QColorSpace());
    }
    return img;
}

} // namespace BoxFormats
