#include "UltraHdr.h"

#include "Channels.h"
#include "ColorProfiles.h"
#include "Compositor.h"
#include "Document.h"
#include "HighBit.h"
#include "Parallel.h"
#include "PhotoInfo.h"
#include "SafeFile.h"
#include "Watermark.h"

#include <QBuffer>
#include <QColorSpace>
#include <QFile>
#include <QImageReader>
#include <QImageWriter>
#include <QPainter>
#include <QXmlStreamWriter>

#include <algorithm>
#include <array>
#include <cmath>

namespace UltraHdr {
namespace {

const QByteArray kXmpMark("http://ns.adobe.com/xap/1.0/\0", 29);
const QByteArray kIsoMark("urn:iso:std:iso:ts:21496:-1\0", 28);
const QByteArray kMpfMark("MPF\0", 4);
const char* kGainNs = "http://ns.adobe.com/hdr-gain-map/1.0/";

QByteArray be(quint32 v, int bytes)
{
    QByteArray b;
    for (int i = bytes - 1; i >= 0; --i)
        b += char((v >> (8 * i)) & 0xff);
    return b;
}
quint32 num(const QByteArray& d, qint64 at, int bytes, bool little = false)
{
    if (at < 0 || at + bytes > d.size())
        return 0;
    quint32 v = 0;
    for (int i = 0; i < bytes; ++i)
        v = (v << 8) | uchar(d[at + (little ? bytes - 1 - i : i)]);
    return v;
}

QByteArray segment(int marker, const QByteArray& data)
{
    return data.size() + 2 > 65535 ? QByteArray() : QByteArray(1, char(0xff)) + char(marker) + be(quint32(data.size() + 2), 2) + data;
}

struct Segment {
    int marker = 0;
    qint64 at = 0;    // of its 0xff
    qint64 end = 0;
    QByteArray data;
};
// The parts before the pixels. `pixels` = where the first one that isn't an APPn or comment begins.
std::vector<Segment> segments(const QByteArray& d, qint64* pixels = nullptr)
{
    std::vector<Segment> out;
    if (!d.startsWith("\xff\xd8"))
        return out;
    qint64 at = 2, tables = 0;
    while (at + 4 <= d.size() && uchar(d[at]) == 0xff) {
        const int m = uchar(d[at + 1]);
        if (m == 0xff) { // padding
            ++at;
            continue;
        }
        const qint64 len = num(d, at + 2, 2);
        if (m == 0xda || m == 0xd9 || len < 2 || at + 2 + len > d.size())
            break;
        if (!tables && !(m >= 0xe0 && m <= 0xef) && m != 0xfe)
            tables = at;
        out.push_back({m, at, at + 2 + len, d.mid(at + 4, len - 2)});
        at += 2 + len;
    }
    if (pixels)
        *pixels = tables ? tables : at;
    return out;
}

const std::array<float, 256>& toLight() // sRGB (and Display P3) numbers -> linear light
{
    static const std::array<float, 256> t = [] {
        std::array<float, 256> a{};
        for (int i = 0; i < 256; ++i) {
            const double v = i / 255.;
            a[size_t(i)] = float(v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4));
        }
        return a;
    }();
    return t;
}
float fromLight(float v)
{
    v = std::clamp(v, 0.f, 1.f);
    return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f;
}

// ---- how the map is described
QByteArray isoText(const GainMap& g)
{
    const bool three = !g.map.isGrayscale();
    auto real = [](double v) { return be(quint32(qint32(std::lround(v * (1 << 20)))), 4) + be(1u << 20, 4); };
    QByteArray d = be(0, 2) + be(0, 2) + QByteArray(1, char((three ? 0x80 : 0) | 0x40)); // 0x40: worked out in the photo's own colors
    d += real(g.from) + real(g.full);
    for (int c = 0; c < (three ? 3 : 1); ++c)
        d += real(g.min[c]) + real(g.max[c]) + real(g.gamma[c]) + real(g.offsetSdr[c]) + real(g.offsetHdr[c]);
    return d;
}

bool readIso(const QByteArray& d, GainMap& g)
{
    if (d.size() < 5 + 16 + 40 || num(d, 0, 2) != 0)
        return false;
    const int flags = uchar(d[4]);
    const bool three = flags & 0x80;
    if (d.size() < 5 + 16 + (three ? 120 : 40))
        return false;
    qint64 at = 5;
    bool good = true;
    auto real = [&](bool sign) {
        const quint32 n = num(d, at, 4), of = num(d, at + 4, 4);
        at += 8;
        good = good && of;
        return of ? (sign ? double(qint32(n)) : double(n)) / of : 0.;
    };
    g.from = real(false);
    g.full = real(false);
    for (int c = 0; c < 3; ++c) {
        if (c && !three) {
            g.min[c] = g.min[0], g.max[c] = g.max[0], g.gamma[c] = g.gamma[0], g.offsetSdr[c] = g.offsetSdr[0], g.offsetHdr[c] = g.offsetHdr[0];
            continue;
        }
        g.min[c] = real(true);
        g.max[c] = real(true);
        g.gamma[c] = real(false);
        g.offsetSdr[c] = real(true);
        g.offsetHdr[c] = real(true);
    }
    return good && g.full > g.from; // (the other way round the photo itself would be the bright one)
}

QString text(double v) { return QString::number(v, 'f', 6); }

QByteArray gainXmp(const GainMap& g)
{
    return PhotoInfo::xmpWith({}, {}, [&](QXmlStreamWriter& w) {
        w.writeStartElement("rdf:Description");
        w.writeAttribute("rdf:about", "");
        w.writeAttribute("xmlns:hdrgm", kGainNs);
        w.writeAttribute("hdrgm:Version", "1.0");
        w.writeAttribute("hdrgm:BaseRenditionIsHDR", "False");
        w.writeAttribute("hdrgm:HDRCapacityMin", text(g.from));
        w.writeAttribute("hdrgm:HDRCapacityMax", text(g.full));
        const std::pair<const char*, const double*> all[] = {{"hdrgm:GainMapMin", g.min}, {"hdrgm:GainMapMax", g.max}, {"hdrgm:Gamma", g.gamma},
                                                             {"hdrgm:OffsetSDR", g.offsetSdr}, {"hdrgm:OffsetHDR", g.offsetHdr}};
        const auto one = [](const double* v) { return v[0] == v[1] && v[1] == v[2]; };
        if (std::all_of(std::begin(all), std::end(all), [&](const auto& a) { return one(a.second); })) // (Android 14 only reads this form)
            for (const auto& [name, v] : all)
                w.writeAttribute(name, text(v[0]));
        else
            for (const auto& [name, v] : all) {
                w.writeStartElement(name);
                w.writeStartElement("rdf:Seq");
                for (int c = 0; c < 3; ++c)
                    w.writeTextElement("rdf:li", text(v[c]));
                w.writeEndElement();
                w.writeEndElement();
            }
        w.writeEndElement();
    });
}

bool readXmp(const QByteArray& packet, GainMap& g)
{
    const std::map<QString, QStringList> x = PhotoInfo::xmpValues(packet);
    auto get = [&](const char* name, double* to, int n) {
        const auto it = x.find(name);
        if (it == x.end() || it->second.isEmpty())
            return false;
        for (int c = 0; c < n; ++c) {
            bool ok = false;
            to[c] = it->second.value(it->second.size() == 3 ? c : 0).toDouble(&ok);
            if (!ok)
                return false;
        }
        return true;
    };
    const auto hdr = x.find("hdrgm:BaseRenditionIsHDR");
    if (!x.count("hdrgm:Version") || (hdr != x.end() && hdr->second.value(0).compare("true", Qt::CaseInsensitive) == 0) || !get("hdrgm:GainMapMax", g.max, 3))
        return false;
    get("hdrgm:GainMapMin", g.min, 3);
    get("hdrgm:Gamma", g.gamma, 3);
    get("hdrgm:OffsetSDR", g.offsetSdr, 3);
    get("hdrgm:OffsetHDR", g.offsetHdr, 3);
    get("hdrgm:HDRCapacityMin", &g.from, 1);
    if (!get("hdrgm:HDRCapacityMax", &g.full, 1))
        g.full = std::max({g.max[0], g.max[1], g.max[2]});
    return g.full > g.from;
}

GainMap readMap(const QByteArray& jpeg)
{
    GainMap g;
    bool known = false;
    const std::vector<Segment> parts = segments(jpeg);
    for (const Segment& s : parts)
        if (s.marker == 0xe2 && s.data.startsWith(kIsoMark))
            known = known || readIso(s.data.mid(kIsoMark.size()), g);
    for (const Segment& s : parts)
        if (!known && s.marker == 0xe1 && s.data.startsWith(kXmpMark)) {
            g = {};
            known = readXmp(s.data.mid(kXmpMark.size()), g);
        }
    for (int c = 0; known && c < 3; ++c)
        known = std::isfinite(g.max[c]) && std::isfinite(g.min[c]) && g.max[c] >= g.min[c] && g.gamma[c] > 0.01 && std::abs(g.max[c]) < 20 && std::abs(g.min[c]) < 20;
    if (!known)
        return {};
    const QImage img = QImage::fromData(jpeg, "JPG");
    g.map = img.isNull() ? QImage() : img.convertToFormat(img.isGrayscale() ? QImage::Format_Grayscale8 : QImage::Format_RGB32);
    return g;
}

// The boost (in steps) for a stored value 0..255 of each color.
struct Steps {
    std::array<std::array<float, 256>, 3> t;
    explicit Steps(const GainMap& g)
    {
        for (int c = 0; c < 3; ++c)
            for (int i = 0; i < 256; ++i)
                t[size_t(c)][size_t(i)] = float(g.min[c] + (g.max[c] - g.min[c]) * std::pow(i / 255., 1 / g.gamma[c]));
    }
};

QImage spread(const GainMap& g, const QSize& size) // the map at the photo's size
{
    return g.map.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
}

QImage flat(const QImage& img)
{
    QImage out(img.size(), QImage::Format_RGB32);
    out.fill(Qt::white); // (a JPEG has no see-through parts)
    QPainter p(&out);
    p.drawImage(0, 0, img);
    return out;
}

// A small grey copy, to tell whether a kept map still lies over the same picture.
QImage outline(const QImage& img)
{
    return img.scaled(48, 48, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
}
double likeness(const QImage& a, const QImage& b)
{
    double sa = 0, sb = 0, aa = 0, bb = 0, ab = 0;
    const int n = a.width() * a.height();
    for (int y = 0; y < a.height(); ++y)
        for (int x = 0; x < a.width(); ++x) {
            const double u = a.constScanLine(y)[x], v = b.constScanLine(y)[x];
            sa += u, sb += v, aa += u * u, bb += v * v, ab += u * v;
        }
    const double va = aa - sa * sa / n, vb = bb - sb * sb / n;
    return va < n || vb < n ? (std::abs(va - vb) < n ? 1 : 0) : (ab - sa * sb / n) / std::sqrt(va * vb);
}

struct Kept {
    GainMap gain;
    QImage outline;
    QSize size;
};
constexpr const char* kKept = "pepKeptGlow";

} // namespace
} // namespace UltraHdr

Q_DECLARE_METATYPE(std::shared_ptr<const UltraHdr::Kept>)

namespace UltraHdr {

bool looksLike(const QByteArray& d) { return d.startsWith("\xff\xd8") && (d.contains("hdrgm:Version") || d.contains(kIsoMark)); }

GainMap read(const QByteArray& d)
{
    if (!looksLike(d))
        return {};
    std::vector<qint64> starts;
    for (const Segment& s : segments(d)) {
        if (s.marker != 0xe2 || !s.data.startsWith(kMpfMark) || s.data.size() < 16)
            continue;
        const QByteArray m = s.data.mid(4);
        const bool little = m.startsWith("II");
        const qint64 base = s.at + 8, dir = num(m, 4, 4, little);
        const int fields = int(num(m, dir, 2, little));
        for (int i = 0; i < std::min(fields, 32); ++i) {
            const qint64 f = dir + 2 + i * 12;
            if (num(m, f, 2, little) != 0xb002)
                continue;
            const qint64 list = num(m, f + 8, 4, little);
            for (int k = 1; k < std::min<int>(int(num(m, f + 4, 4, little) / 16), 32); ++k)
                if (const qint64 at = num(m, list + k * 16 + 8, 4, little); at > 0)
                    starts.push_back(base + at);
        }
    }
    // Programs that changed the front part didn't always correct the list: look for the next picture too.
    for (qint64 at = d.indexOf("\xff\xd9\xff\xd8\xff"); at >= 0 && starts.size() < 64; at = d.indexOf("\xff\xd9\xff\xd8\xff", at + 4))
        starts.push_back(at + 2);
    for (const qint64 at : starts)
        if (at < d.size() && num(d, at, 2) == 0xffd8)
            if (GainMap g = readMap(d.mid(at)); !g.isNull())
                return g;
    return {};
}

QByteArray join(const QByteArray& jpeg, const GainMap& g, int quality)
{
    QByteArray map;
    {
        QBuffer b(&map);
        b.open(QIODevice::WriteOnly);
        QImageWriter w(&b, "jpg");
        w.setQuality(quality);
        w.setOptimizedWrite(true);
        if (!w.write(g.map))
            return {};
    }
    auto afterJfif = [](const QByteArray& d) {
        const std::vector<Segment> s = segments(d);
        return s.empty() || s[0].marker != 0xe0 ? qint64(2) : s[0].end;
    };
    map.insert(afterJfif(map), segment(0xe1, kXmpMark + gainXmp(g)) + segment(0xe2, kIsoMark + isoText(g)));

    // The photo: its XMP also says that a map follows and how long it is, and the list of pictures (MPF) where.
    qint64 pixels = 0;
    const std::vector<Segment> parts = segments(jpeg, &pixels);
    if (parts.empty())
        return {};
    QByteArray old, head = jpeg.left(2);
    std::vector<QByteArray> before, after;
    for (const Segment& s : parts) {
        if (s.at >= pixels)
            break;
        if (s.marker == 0xe1 && s.data.startsWith(kXmpMark))
            old = s.data.mid(kXmpMark.size());
        else if (s.marker == 0xe2 && (s.data.startsWith(kMpfMark) || s.data.startsWith(kIsoMark)))
            continue;
        else
            (s.marker <= 0xe1 ? before : after).push_back(jpeg.mid(s.at, s.end - s.at));
    }
    auto photoXmp = [&](const QByteArray& packet) {
        return PhotoInfo::xmpWith(packet, PhotoInfo::glowNotes(), [&](QXmlStreamWriter& w) {
            w.writeStartElement("rdf:Description");
            w.writeAttribute("rdf:about", "");
            w.writeAttribute("xmlns:Container", "http://ns.google.com/photos/1.0/container/");
            w.writeAttribute("xmlns:Item", "http://ns.google.com/photos/1.0/container/item/");
            w.writeAttribute("xmlns:hdrgm", kGainNs);
            w.writeAttribute("hdrgm:Version", "1.0");
            w.writeStartElement("Container:Directory");
            w.writeStartElement("rdf:Seq");
            for (int i = 0; i < 2; ++i) {
                w.writeStartElement("rdf:li");
                w.writeAttribute("rdf:parseType", "Resource");
                w.writeStartElement("Container:Item");
                w.writeAttribute("Item:Semantic", i ? "GainMap" : "Primary");
                w.writeAttribute("Item:Mime", "image/jpeg");
                if (i)
                    w.writeAttribute("Item:Length", QString::number(map.size()));
                w.writeEndElement();
                w.writeEndElement();
            }
            w.writeEndElement();
            w.writeEndElement();
            w.writeEndElement();
        });
    };
    QByteArray xmp = segment(0xe1, kXmpMark + photoXmp(old));
    if (xmp.isEmpty()) // (notes that long don't fit into a JPEG)
        xmp = segment(0xe1, kXmpMark + photoXmp({}));
    for (const QByteArray& s : before)
        head += s;
    head += xmp + segment(0xe2, kIsoMark + be(0, 2) + be(0, 2));
    for (const QByteArray& s : after)
        head += s;
    const qint64 mpfSize = 4 + 4 + 82; // marker and length, "MPF", then the list itself
    const qint64 first = head.size() + mpfSize + (jpeg.size() - pixels);
    const qint64 base = head.size() + 8; // places are counted from here
    QByteArray list = kMpfMark + "MM" + be(42, 2) + be(8, 4) + be(3, 2);
    list += be(0xb000, 2) + be(7, 2) + be(4, 4) + "0100";
    list += be(0xb001, 2) + be(4, 2) + be(1, 4) + be(2, 4);
    list += be(0xb002, 2) + be(7, 2) + be(32, 4) + be(50, 4);
    list += be(0, 4);
    list += be(0x00030000, 4) + be(quint32(first), 4) + be(0, 4) + be(0, 4);
    list += be(0, 4) + be(quint32(map.size()), 4) + be(quint32(first - base), 4) + be(0, 4);
    return head + segment(0xe2, list) + jpeg.mid(pixels) + map;
}

int mapSize(const QSize& s)
{
    const int longest = std::max(s.width(), s.height());
    return longest <= 1600 ? longest : (longest + 1) / 2;
}

Photo of(const Document& doc)
{
    Photo p;
    const ColorSetup& cs = Channels::setup(&doc);
    p.sdr = flat(doc.composite8());
    p.icc = cs.mode == ColorMode::Grayscale ? QByteArray() : cs.icc;
    const QByteArray p3 = ColorProfiles::builtinRgb("p3"), srgb = ColorProfiles::builtinRgb("srgb");
    if (p.icc.isEmpty() || ColorProfiles::isSrgb(p.icc)) {
        p.icc = srgb;
    } else if (!ColorProfiles::sameColors(p.icc, p3)) {
        // Phones know sRGB and Display P3; anything else goes into the wider of the two.
        if (const auto t = ColorProfiles::transform(p.icc, p3, ColorProfiles::RelativeColorimetric, true)) {
            QImage img = p.sdr.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            ColorProfiles::convertImage(img, *t);
            p.sdr = img.convertToFormat(QImage::Format_RGB32);
            p.ownColors = false;
        }
        p.icc = p3;
    }
    if (cs.depth == 32)
        p.deep = Compositor::render32(*doc.root(), doc.size());
    if (doc.hasSelection())
        p.selection = doc.selection().convertToFormat(QImage::Format_Grayscale8);
    if (const auto k = doc.property(kKept).value<std::shared_ptr<const Kept>>()) {
        const double was = double(k->size.width()) / k->size.height(), is = double(p.sdr.width()) / p.sdr.height();
        if (std::abs(was / is - 1) < 0.01 && likeness(k->outline, outline(p.sdr)) > 0.8)
            p.kept = k->gain;
    }
    return p;
}

GainMap make(const Photo& photo, const QJsonObject& v, int longest)
{
    const QString source = v.value("source").toString();
    if (source == "kept")
        return photo.kept;
    const int w = photo.sdr.width(), h = photo.sdr.height();
    if (w < 1 || h < 1)
        return {};
    const double most = std::log2(std::clamp(v.value("times").toDouble(4), 1.1, 64.));
    const int step = std::max(1, int(std::ceil(double(std::max(w, h)) / std::max(16, longest))));
    const int mw = (w + step - 1) / step, mh = (h + step - 1) / step;
    const bool range = source == "range" && photo.deep.size() == photo.sdr.size();
    const int colors = range && photo.ownColors ? 3 : 1;
    const bool inside = v.value("inside").toBool() && photo.selection.size() == photo.sdr.size();
    std::vector<float> steps(size_t(mw) * mh * colors, 0.f);

    if (range) {
        // What lies above white is squeezed softly until the brightest place fits.
        float top = 1;
        for (int y = 0; y < h; ++y) {
            const float* s = reinterpret_cast<const float*>(photo.deep.constScanLine(y));
            for (int x = 0; x < w; ++x, s += 4)
                for (int c = 0; c < 3; ++c)
                    if (std::isfinite(s[c]))
                        top = std::max(top, s[c]);
        }
        const double highest = std::log2(HighBit::toLinear(top)), bend = highest > most ? 1 / most - 1 / highest : 0;
        parallelBands(0, mh - 1, mw * step * step * 8, [&](int y0, int y1) {
            for (int my = y0; my <= y1; ++my)
                for (int mx = 0; mx < mw; ++mx) {
                    double sdr[3] = {}, hdr[3] = {}, sel = 0;
                    bool above = false;
                    int n = 0;
                    for (int y = my * step; y < std::min(h, (my + 1) * step); ++y) {
                        const float* s = reinterpret_cast<const float*>(photo.deep.constScanLine(y)) + size_t(mx) * step * 4;
                        for (int x = mx * step; x < std::min(w, (mx + 1) * step); ++x, s += 4, ++n) {
                            const float paper = 1 - std::clamp(s[3], 0.f, 1.f);
                            if (inside)
                                sel += photo.selection.constScanLine(y)[x] / 255.;
                            for (int c = 0; c < 3; ++c) {
                                const float e = std::isfinite(s[c]) ? std::max(0.f, s[c] + paper) : 0.f;
                                const double base = HighBit::toLinear(std::min(e, 1.f));
                                sdr[c] += base;
                                if (e > 1.0005f) {
                                    const double l = std::log2(HighBit::toLinear(e));
                                    hdr[c] += std::exp2(l / (1 + l * bend));
                                    above = true;
                                } else {
                                    hdr[c] += base;
                                }
                            }
                        }
                    }
                    if (!above)
                        continue;
                    float g[3], best = 0;
                    for (int c = 0; c < 3; ++c) {
                        g[c] = float(std::log2((hdr[c] / n + 1 / 64.) / (sdr[c] / n + 1 / 64.)) * (inside ? sel / n : 1));
                        best = std::max(best, g[c]);
                    }
                    for (int c = 0; c < colors; ++c)
                        steps[(size_t(my) * mw + mx) * colors + c] = colors == 3 ? g[c] : best;
                }
        });
    } else {
        const float start = float(std::clamp(v.value("start").toDouble(75), 0., 99.) / 100.);
        const float top = v.value("colored").toBool() ? 1.f : 0.3f; // how much the strongest color counts instead of the brightness
        parallelBands(0, mh - 1, mw * step * step * 4, [&](int y0, int y1) {
            for (int my = y0; my <= y1; ++my)
                for (int mx = 0; mx < mw; ++mx) {
                    double key = 0, sel = 0;
                    int n = 0;
                    for (int y = my * step; y < std::min(h, (my + 1) * step); ++y) {
                        const QRgb* s = reinterpret_cast<const QRgb*>(photo.sdr.constScanLine(y));
                        for (int x = mx * step; x < std::min(w, (mx + 1) * step); ++x, ++n) {
                            const int r = qRed(s[x]), g = qGreen(s[x]), b = qBlue(s[x]);
                            key += (1 - top) * (0.2627 * r + 0.678 * g + 0.0593 * b) + top * std::max({r, g, b});
                            if (inside)
                                sel += photo.selection.constScanLine(y)[x] / 255.;
                        }
                    }
                    const float t = std::max(0.f, (float(key / n / 255.) - start) / (1 - start));
                    steps[size_t(my) * mw + mx] = float(most * t * t * (inside ? sel / n : 1));
                }
        });
    }

    GainMap g;
    float best[3] = {};
    for (size_t i = 0; i < steps.size(); ++i)
        best[i % size_t(colors)] = std::max(best[i % size_t(colors)], steps[i]);
    g.full = std::max({best[0], best[1], best[2]});
    g.max[0] = g.max[1] = g.max[2] = g.full;
    g.map = QImage(mw, mh, colors == 3 ? QImage::Format_RGB32 : QImage::Format_Grayscale8);
    auto stored = [&](size_t at, int c) { return g.max[c] > 0 ? std::clamp(int(steps[at] / g.max[c] * 255 + 0.5), 0, 255) : 0; };
    for (int y = 0; y < mh; ++y) {
        uchar* l = g.map.scanLine(y);
        for (int x = 0; x < mw; ++x) {
            const size_t at = (size_t(y) * mw + x) * colors;
            if (colors == 3)
                reinterpret_cast<QRgb*>(l)[x] = qRgb(stored(at, 0), stored(at + 1, 1), stored(at + 2, 2));
            else
                l[x] = uchar(stored(at, 0));
        }
    }
    return g;
}

QImage shown(const QImage& sdrIn, const GainMap& g, double weight)
{
    const QImage sdr = sdrIn.convertToFormat(QImage::Format_RGB32), map = g.isNull() ? QImage() : spread(g, sdr.size());
    QImage out(sdr.size(), QImage::Format_RGBX32FPx4);
    const Steps steps(g);
    const auto& light = toLight();
    for (int y = 0; y < sdr.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(sdr.constScanLine(y));
        const QRgb* m = map.isNull() ? nullptr : reinterpret_cast<const QRgb*>(map.constScanLine(y));
        float* o = reinterpret_cast<float*>(out.scanLine(y));
        for (int x = 0; x < sdr.width(); ++x, o += 4) {
            const int v[3] = {qRed(s[x]), qGreen(s[x]), qBlue(s[x])}, k[3] = {m ? qRed(m[x]) : 0, m ? qGreen(m[x]) : 0, m ? qBlue(m[x]) : 0};
            for (int c = 0; c < 3; ++c)
                o[c] = m ? std::max(0.f, (light[size_t(v[c])] + float(g.offsetSdr[c])) * float(std::exp2(steps.t[size_t(c)][size_t(k[c])] * weight)) - float(g.offsetHdr[c]))
                         : light[size_t(v[c])];
            o[3] = 1;
        }
    }
    return out;
}

QImage imitated(const QImage& sdr, const GainMap& g)
{
    const QImage f = shown(sdr, g);
    const float k = float(std::exp2(-0.75 * std::max(0., g.full)));
    QImage out(f.size(), QImage::Format_RGB32);
    for (int y = 0; y < f.height(); ++y) {
        const float* s = reinterpret_cast<const float*>(f.constScanLine(y));
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < f.width(); ++x, s += 4)
            o[x] = qRgb(int(fromLight(s[0] * k) * 255 + 0.5f), int(fromLight(s[1] * k) * 255 + 0.5f), int(fromLight(s[2] * k) * 255 + 0.5f));
    }
    return out;
}

QImage marked(const QImage& sdrIn, const GainMap& g)
{
    QImage out = sdrIn.convertToFormat(QImage::Format_RGB32);
    const QImage map = g.glows() ? spread(g, out.size()) : QImage();
    const Steps steps(g);
    for (int y = 0; y < out.height(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        const QRgb* m = map.isNull() ? nullptr : reinterpret_cast<const QRgb*>(map.constScanLine(y));
        for (int x = 0; x < out.width(); ++x) {
            const float up = m ? std::max({steps.t[0][size_t(qRed(m[x]))], steps.t[1][size_t(qGreen(m[x]))], steps.t[2][size_t(qBlue(m[x]))]}) : 0.f;
            const float a = up <= 0.02f ? 0.f : std::min(1.f, 0.15f + 0.85f * std::sqrt(up / float(g.full))); // (weak places can be seen too)
            const float grey = qGray(o[x]) * 0.55f;
            const float glow[3] = {255, 150 + 70 * a, 30 + 60 * a};
            auto mix = [&](int own, float to) { return std::clamp(int((own * 0.25f + grey * 0.75f) * (1 - a) + to * a), 0, 255); };
            o[x] = qRgb(mix(qRed(o[x]), glow[0]), mix(qGreen(o[x]), glow[1]), mix(qBlue(o[x]), glow[2]));
        }
    }
    return out;
}

double share(const GainMap& g)
{
    if (!g.glows())
        return 0;
    const QImage m = g.map.convertToFormat(QImage::Format_RGB32);
    const Steps steps(g);
    qint64 n = 0;
    for (int y = 0; y < m.height(); ++y) {
        const QRgb* l = reinterpret_cast<const QRgb*>(m.constScanLine(y));
        for (int x = 0; x < m.width(); ++x)
            n += std::max({steps.t[0][size_t(qRed(l[x]))], steps.t[1][size_t(qGreen(l[x]))], steps.t[2][size_t(qBlue(l[x]))]}) > 0.1f; // 7 % brighter
    }
    return double(n) / (double(m.width()) * m.height());
}

bool save(const Photo& photo, const GainMap& gain, const QString& path, const Options& o, QString* error)
{
    QImage img = photo.sdr;
    const int longest = std::max(img.width(), img.height());
    if (o.longest > 0 && o.longest < longest)
        img = img.scaled(QSize(std::max(1, qRound(double(img.width()) * o.longest / longest)), std::max(1, qRound(double(img.height()) * o.longest / longest))),
                         Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    GainMap g = gain;
    if (g.map.width() > img.width() || g.map.height() > img.height())
        g.map = g.map.scaled(img.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(g.map.format());
    img = Watermark::forExport(img).convertToFormat(QImage::Format_RGB32);
    const int dpm = qRound(o.dpi / 0.0254);
    img.setDotsPerMeterX(dpm);
    img.setDotsPerMeterY(dpm);
    img.setColorSpace(QColorSpace()); // (the profile is added below)
    return SafeFile::replace(path, [&](const QString& file) {
        auto failed = [&](const QString& why) {
            if (error)
                *error = why;
            return false;
        };
        {
            QImageWriter w(file, "jpg");
            w.setQuality(o.quality);
            w.setOptimizedWrite(true);
            if (!w.write(img))
                return failed(w.errorString());
        }
        ColorProfiles::embedInFile(file, photo.icc);
        if (!o.info.empty())
            PhotoInfo::embed(file, o.info, img.size());
        QFile f(file);
        if (!f.open(QIODevice::ReadOnly))
            return failed(f.errorString());
        const QByteArray plain = f.readAll();
        f.close();
        const QByteArray whole = join(plain, g, std::clamp(o.quality, 85, 95));
        if (whole.isEmpty())
            return failed("The glow could not be added to the file.");
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(whole) != whole.size() || !f.flush()) // (still the new file, not the old one)
            return failed(f.errorString());
        return true;
    }, error);
}

void keep(Document* doc, const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QByteArray d = f.readAll();
    GainMap g = read(d);
    if (!g.glows())
        return;
    // The photo was turned upright while opening, the map lies as the camera held it.
    QImageReader r(path);
    const auto turn = r.transformation();
    if (turn & QImageIOHandler::TransformationMirror)
        g.map = g.map.mirrored(true, false);
    if (turn & QImageIOHandler::TransformationFlip)
        g.map = g.map.mirrored(false, true);
    if (turn & QImageIOHandler::TransformationRotate90)
        g.map = g.map.transformed(QTransform().rotate(90));
    auto k = std::make_shared<Kept>();
    k->gain = g;
    k->outline = outline(flat(doc->composite8()));
    k->size = doc->size();
    doc->setProperty(kKept, QVariant::fromValue(std::shared_ptr<const Kept>(k)));
}

} // namespace UltraHdr
