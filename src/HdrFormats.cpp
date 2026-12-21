#include "HdrFormats.h"

#include "HighBit.h"

#include <QFile>
#include <QSaveFile>
#include <QtEndian>
#include <QFloat16>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <vector>

namespace HdrFormats {
namespace {

void fail(QString* why, const QString& msg)
{
    if (why)
        *why = msg;
}

QImage newImage(int w, int h)
{
    if (w <= 0 || h <= 0 || qint64(w) * h > 400LL * 1000 * 1000)
        return QImage();
    return QImage(w, h, QImage::Format_RGBA32FPx4);
}

// ------------------------------------------------------------------ OpenEXR
struct ExrChannel {
    QByteArray name;
    int type = 1; // 0 uint, 1 half, 2 float
    int xs = 1, ys = 1;
    int bytes() const { return type == 1 ? 2 : 4; }
};

int linesPerBlock(int compression)
{
    switch (compression) {
    case 0: case 1: case 2: return 1;   // none, RLE, ZIPS
    case 3: case 5: return 16;          // ZIP, PXR24
    default: return 32;                 // PIZ, B44, B44A
    }
}

// Undo ZIP/RLE's byte predictor and the even/odd split.
void unpredict(std::vector<uchar>& t)
{
    for (size_t i = 1; i < t.size(); ++i)
        t[i] = uchar(int(t[i - 1]) + int(t[i]) - 128);
    std::vector<uchar> out(t.size());
    const size_t half = (t.size() + 1) / 2;
    for (size_t i = 0, a = 0, b = half; i < t.size(); ++i)
        out[i] = (i % 2 == 0) ? t[a++] : t[b++];
    t.swap(out);
}

std::vector<uchar> predict(const uchar* raw, size_t n)
{
    std::vector<uchar> t(n);
    const size_t half = (n + 1) / 2;
    for (size_t i = 0, a = 0, b = half; i < n; ++i) {
        if (i % 2 == 0)
            t[a++] = raw[i];
        else
            t[b++] = raw[i];
    }
    for (size_t i = n; i-- > 1;)
        t[i] = uchar(int(t[i]) - int(t[i - 1]) + 128 + 256);
    return t;
}

bool inflateTo(const uchar* src, qint64 len, std::vector<uchar>& out, size_t expected)
{
    QByteArray in;
    in.reserve(int(len + 4));
    uchar sz[4];
    qToBigEndian<quint32>(quint32(expected), sz);
    in.append(reinterpret_cast<const char*>(sz), 4);
    in.append(reinterpret_cast<const char*>(src), int(len));
    const QByteArray o = qUncompress(in);
    if (size_t(o.size()) != expected)
        return false;
    out.assign(o.begin(), o.end());
    return true;
}

bool unRle(const uchar* src, qint64 len, std::vector<uchar>& out, size_t expected)
{
    out.clear();
    out.reserve(expected);
    const uchar* end = src + len;
    while (src < end && out.size() < expected) {
        const int count = int(static_cast<signed char>(*src++));
        if (count < 0) {
            if (end - src < -count)
                return false;
            out.insert(out.end(), src, src - count);
            src += -count;
        } else {
            if (src >= end)
                return false;
            out.insert(out.end(), size_t(count + 1), *src++);
        }
    }
    return out.size() == expected;
}

float sampleAt(const uchar* p, int type)
{
    if (type == 1) {
        quint16 b = qFromLittleEndian<quint16>(p);
        qfloat16 h;
        std::memcpy(&h, &b, 2);
        return float(h);
    }
    if (type == 2) {
        quint32 b = qFromLittleEndian<quint32>(p);
        float f;
        std::memcpy(&f, &b, 4);
        return f;
    }
    return float(qFromLittleEndian<quint32>(p));
}

QImage readExr(const QByteArray& data, QString* why)
{
    const uchar* d = reinterpret_cast<const uchar*>(data.constData());
    const qint64 n = data.size();
    if (n < 8 || qFromLittleEndian<quint32>(d) != 20000630u) {
        fail(why, "This is not an OpenEXR file.");
        return QImage();
    }
    const quint32 version = qFromLittleEndian<quint32>(d + 4);
    if (version & 0x1000) {
        fail(why, "Multi-part OpenEXR files aren't supported yet.");
        return QImage();
    }
    if (version & 0x800) {
        fail(why, "Deep OpenEXR files aren't supported.");
        return QImage();
    }
    if (version & 0x200) {
        fail(why, "Tiled OpenEXR files aren't supported yet. Save the file with scanlines instead.");
        return QImage();
    }
    qint64 pos = 8;
    auto readStr = [&](QByteArray& out) {
        const qint64 start = pos;
        while (pos < n && d[pos])
            ++pos;
        if (pos >= n)
            return false;
        out = QByteArray(reinterpret_cast<const char*>(d + start), int(pos - start));
        ++pos;
        return true;
    };
    std::vector<ExrChannel> channels;
    int compression = 0;
    int xMin = 0, yMin = 0, xMax = -1, yMax = -1;
    bool haveWindow = false;
    for (;;) {
        QByteArray name, type;
        if (!readStr(name))
            return fail(why, "The OpenEXR header is damaged."), QImage();
        if (name.isEmpty())
            break;
        if (!readStr(type) || pos + 4 > n)
            return fail(why, "The OpenEXR header is damaged."), QImage();
        const qint32 size = qFromLittleEndian<qint32>(d + pos);
        pos += 4;
        if (size < 0 || pos + size > n)
            return fail(why, "The OpenEXR header is damaged."), QImage();
        const uchar* v = d + pos;
        if (name == "channels" && type == "chlist") {
            qint64 p = 0;
            while (p < size && v[p]) {
                ExrChannel c;
                const qint64 s0 = p;
                while (p < size && v[p])
                    ++p;
                c.name = QByteArray(reinterpret_cast<const char*>(v + s0), int(p - s0));
                ++p;
                if (p + 16 > size)
                    break;
                c.type = qFromLittleEndian<qint32>(v + p);
                c.xs = qFromLittleEndian<qint32>(v + p + 8);
                c.ys = qFromLittleEndian<qint32>(v + p + 12);
                p += 16;
                channels.push_back(c);
            }
        } else if (name == "compression" && size >= 1) {
            compression = v[0];
        } else if (name == "dataWindow" && size >= 16) {
            xMin = qFromLittleEndian<qint32>(v);
            yMin = qFromLittleEndian<qint32>(v + 4);
            xMax = qFromLittleEndian<qint32>(v + 8);
            yMax = qFromLittleEndian<qint32>(v + 12);
            haveWindow = true;
        }
        pos += size;
    }
    if (!haveWindow || channels.empty())
        return fail(why, "The OpenEXR header is incomplete."), QImage();
    if (compression > 3) {
        static const char* names[] = {"none", "RLE", "ZIPS", "ZIP", "PIZ", "PXR24", "B44", "B44A", "DWAA", "DWAB"};
        const QString nm = compression < 10 ? names[compression] : QString::number(compression);
        fail(why, QString("This OpenEXR file uses %1 compression, which isn't supported yet. "
                          "Files saved with ZIP, ZIPS, RLE or no compression open.").arg(nm));
        return QImage();
    }
    for (const ExrChannel& c : channels)
        if (c.xs != 1 || c.ys != 1 || c.type < 0 || c.type > 2)
            return fail(why, "This OpenEXR file uses subsampled channels, which aren't supported."), QImage();
    const int w = xMax - xMin + 1, h = yMax - yMin + 1;
    QImage img = newImage(w, h);
    if (img.isNull())
        return fail(why, "The image size in this OpenEXR file is invalid or too large."), QImage();
    img.fill(Qt::transparent);

    // Which channel is red, green, blue, alpha (plain names first, then "layer.R").
    auto find = [&](const char* nm) -> int {
        for (size_t i = 0; i < channels.size(); ++i)
            if (channels[i].name == nm)
                return int(i);
        const QByteArray suffix = QByteArray(".") + nm;
        for (size_t i = 0; i < channels.size(); ++i)
            if (channels[i].name.endsWith(suffix))
                return int(i);
        return -1;
    };
    int ci[4] = {find("R"), find("G"), find("B"), find("A")};
    if (ci[0] < 0 && ci[1] < 0 && ci[2] < 0) {
        int y = find("Y");
        if (y < 0)
            y = 0;
        ci[0] = ci[1] = ci[2] = y;
    }
    for (int k = 0; k < 3; ++k)
        if (ci[k] < 0)
            ci[k] = ci[0] >= 0 ? ci[0] : (ci[1] >= 0 ? ci[1] : ci[2]);
    std::vector<qint64> chanOffset(channels.size());
    qint64 lineBytes = 0;
    for (size_t i = 0; i < channels.size(); ++i) {
        chanOffset[i] = lineBytes * 1; // per-line start of channel i, times w later
        lineBytes += channels[i].bytes();
    }
    lineBytes *= w;

    const int lpb = linesPerBlock(compression);
    const int chunks = (h + lpb - 1) / lpb;
    if (pos + qint64(chunks) * 8 > n)
        return fail(why, "The OpenEXR file is truncated."), QImage();
    std::vector<uchar> block;
    for (int c = 0; c < chunks; ++c) {
        const quint64 off = qFromLittleEndian<quint64>(d + pos + qint64(c) * 8);
        if (off + 8 > quint64(n))
            continue;
        const int y0 = qFromLittleEndian<qint32>(d + off) - yMin;
        const qint32 size = qFromLittleEndian<qint32>(d + off + 4);
        if (size < 0 || off + 8 + quint64(size) > quint64(n) || y0 < 0 || y0 >= h)
            continue;
        const int lines = std::min(lpb, h - y0);
        const size_t expected = size_t(lineBytes) * lines;
        const uchar* src = d + off + 8;
        if (size_t(size) == expected || compression == 0) {
            block.assign(src, src + std::min<size_t>(size_t(size), expected));
            block.resize(expected, 0);
        } else if (compression == 1) {
            if (!unRle(src, size, block, expected))
                continue;
            unpredict(block);
        } else {
            if (!inflateTo(src, size, block, expected))
                continue;
            unpredict(block);
        }
        for (int ly = 0; ly < lines; ++ly) {
            const uchar* line = block.data() + qint64(ly) * lineBytes;
            float* o = reinterpret_cast<float*>(img.scanLine(y0 + ly));
            for (int k = 0; k < 4; ++k) {
                if (ci[k] < 0) {
                    for (int x = 0; x < w; ++x)
                        o[x * 4 + k] = 1.f;
                    continue;
                }
                const ExrChannel& ch = channels[size_t(ci[k])];
                const uchar* p = line + chanOffset[size_t(ci[k])] * w;
                for (int x = 0; x < w; ++x) {
                    float v = sampleAt(p + qint64(x) * ch.bytes(), ch.type);
                    if (!std::isfinite(v))
                        v = 0.f;
                    o[x * 4 + k] = k == 3 ? std::clamp(v, 0.f, 1.f) : v;
                }
            }
        }
    }
    // OpenEXR colour is premultiplied by alpha: make it straight.
    if (ci[3] >= 0) {
        for (int y = 0; y < h; ++y) {
            float* o = reinterpret_cast<float*>(img.scanLine(y));
            for (int x = 0; x < w; ++x, o += 4)
                if (o[3] > 0.f && o[3] < 1.f)
                    for (int k = 0; k < 3; ++k)
                        o[k] /= o[3];
        }
    }
    return img;
}

void put32(QByteArray& b, qint32 v)
{
    uchar t[4];
    qToLittleEndian<qint32>(v, t);
    b.append(reinterpret_cast<const char*>(t), 4);
}

void attr(QByteArray& b, const char* name, const char* type, const QByteArray& value)
{
    b.append(name).append('\0').append(type).append('\0');
    put32(b, qint32(value.size()));
    b.append(value);
}

bool writeExr(const QImage& imgIn, const QString& path, QString* why)
{
    const QImage img = imgIn.convertToFormat(QImage::Format_RGBA32FPx4);
    const int w = img.width(), h = img.height();
    bool alpha = false;
    for (int y = 0; y < h && !alpha; ++y) {
        const float* s = reinterpret_cast<const float*>(img.constScanLine(y));
        for (int x = 0; x < w; ++x)
            if (s[x * 4 + 3] < 1.f) {
                alpha = true;
                break;
            }
    }
    const char* names[] = {"A", "B", "G", "R"}; // sorted, as the format wants
    const int src[] = {3, 2, 1, 0};
    const int first = alpha ? 0 : 1;
    const int nch = 4 - first;

    QByteArray head;
    uchar t[4];
    qToLittleEndian<quint32>(20000630u, t);
    head.append(reinterpret_cast<const char*>(t), 4);
    qToLittleEndian<quint32>(2u, t);
    head.append(reinterpret_cast<const char*>(t), 4);
    QByteArray ch;
    for (int i = first; i < 4; ++i) {
        ch.append(names[i]).append('\0');
        put32(ch, 1); // half
        ch.append(char(0)).append(3, '\0');
        put32(ch, 1);
        put32(ch, 1);
    }
    ch.append('\0');
    attr(head, "channels", "chlist", ch);
    attr(head, "compression", "compression", QByteArray(1, char(3))); // ZIP
    QByteArray box;
    put32(box, 0);
    put32(box, 0);
    put32(box, w - 1);
    put32(box, h - 1);
    attr(head, "dataWindow", "box2i", box);
    attr(head, "displayWindow", "box2i", box);
    attr(head, "lineOrder", "lineOrder", QByteArray(1, '\0'));
    QByteArray one;
    const float f1 = 1.f, f0 = 0.f;
    quint32 bits;
    std::memcpy(&bits, &f1, 4);
    put32(one, qint32(bits));
    attr(head, "pixelAspectRatio", "float", one);
    QByteArray center;
    std::memcpy(&bits, &f0, 4);
    put32(center, qint32(bits));
    put32(center, qint32(bits));
    attr(head, "screenWindowCenter", "v2f", center);
    attr(head, "screenWindowWidth", "float", one);
    head.append('\0');

    const int lpb = 16;
    const int chunks = (h + lpb - 1) / lpb;
    std::vector<QByteArray> bodies(static_cast<size_t>(chunks));
    const qint64 lineBytes = qint64(w) * 2 * nch;
    for (int c = 0; c < chunks; ++c) {
        const int y0 = c * lpb, lines = std::min(lpb, h - y0);
        std::vector<uchar> raw(size_t(lineBytes * lines));
        for (int ly = 0; ly < lines; ++ly) {
            const float* s = reinterpret_cast<const float*>(img.constScanLine(y0 + ly));
            uchar* o = raw.data() + qint64(ly) * lineBytes;
            for (int i = first; i < 4; ++i)
                for (int x = 0; x < w; ++x) {
                    float v = s[x * 4 + src[i]];
                    if (i > 0)
                        v *= s[x * 4 + 3]; // premultiplied, as OpenEXR stores colour
                    const qfloat16 hv(std::clamp(v, -65504.f, 65504.f));
                    quint16 hb;
                    std::memcpy(&hb, &hv, 2);
                    qToLittleEndian<quint16>(hb, o);
                    o += 2;
                }
        }
        const std::vector<uchar> pred = predict(raw.data(), raw.size());
        const QByteArray z = qCompress(reinterpret_cast<const uchar*>(pred.data()), int(pred.size()), 6).mid(4);
        QByteArray body;
        put32(body, y0);
        if (z.size() < qint64(raw.size())) {
            put32(body, qint32(z.size()));
            body.append(z);
        } else {
            put32(body, qint32(raw.size()));
            body.append(reinterpret_cast<const char*>(raw.data()), int(raw.size()));
        }
        bodies[size_t(c)] = body;
    }
    QByteArray out = head;
    quint64 off = quint64(head.size()) + quint64(chunks) * 8;
    for (int c = 0; c < chunks; ++c) {
        uchar o8[8];
        qToLittleEndian<quint64>(off, o8);
        out.append(reinterpret_cast<const char*>(o8), 8);
        off += quint64(bodies[size_t(c)].size());
    }
    for (const QByteArray& b : bodies)
        out.append(b);
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(out) != out.size() || !f.commit()) {
        fail(why, f.errorString());
        return false;
    }
    return true;
}

// ------------------------------------------------------------------ Radiance RGBE
void rgbeToFloat(const uchar* e, float* o)
{
    if (e[3] == 0) {
        o[0] = o[1] = o[2] = 0.f;
    } else {
        const float f = std::ldexp(1.f, int(e[3]) - (128 + 8));
        o[0] = (e[0] + 0.5f) * f;
        o[1] = (e[1] + 0.5f) * f;
        o[2] = (e[2] + 0.5f) * f;
    }
    o[3] = 1.f;
}

void floatToRgbe(const float* c, uchar* e)
{
    const float v = std::max({c[0], c[1], c[2]});
    if (!(v > 1e-32f)) {
        e[0] = e[1] = e[2] = e[3] = 0;
        return;
    }
    int ex;
    const float m = std::frexp(v, &ex) * 256.f / v;
    e[0] = uchar(std::clamp(c[0], 0.f, v) * m);
    e[1] = uchar(std::clamp(c[1], 0.f, v) * m);
    e[2] = uchar(std::clamp(c[2], 0.f, v) * m);
    e[3] = uchar(std::clamp(ex + 128, 0, 255));
}

QImage readHdr(const QByteArray& data, QString* why)
{
    const uchar* d = reinterpret_cast<const uchar*>(data.constData());
    const qint64 n = data.size();
    if (!data.startsWith("#?")) {
        fail(why, "This is not a Radiance HDR file.");
        return QImage();
    }
    qint64 pos = 0;
    auto line = [&]() {
        const qint64 s = pos;
        while (pos < n && d[pos] != '\n')
            ++pos;
        QByteArray l(reinterpret_cast<const char*>(d + s), int(pos - s));
        if (pos < n)
            ++pos;
        return l.trimmed();
    };
    line();
    for (;;) {
        if (pos >= n)
            return fail(why, "The Radiance HDR header is damaged."), QImage();
        const QByteArray l = line();
        if (l.isEmpty())
            break;
        if (l.startsWith("FORMAT=") && l != "FORMAT=32-bit_rle_rgbe")
            return fail(why, "Only RGB Radiance HDR files are supported (not XYZ)."), QImage();
    }
    const QList<QByteArray> res = line().split(' ');
    if (res.size() != 4 || !res[0].endsWith('Y') || res[2] != "+X")
        return fail(why, "This Radiance HDR file has an unusual pixel order that isn't supported."), QImage();
    const bool flip = res[0] == "+Y";
    const int h = res[1].toInt(), w = res[3].toInt();
    QImage img = newImage(w, h);
    if (img.isNull())
        return fail(why, "The image size in this Radiance HDR file is invalid."), QImage();
    std::vector<uchar> scan(size_t(w) * 4);
    for (int y = 0; y < h; ++y) {
        if (w >= 8 && w < 32768 && pos + 4 <= n && d[pos] == 2 && d[pos + 1] == 2 && ((d[pos + 2] << 8) | d[pos + 3]) == w) {
            pos += 4;
            for (int c = 0; c < 4; ++c) {
                int x = 0;
                while (x < w && pos < n) {
                    int count = d[pos++];
                    if (count > 128) {
                        count -= 128;
                        if (pos >= n)
                            break;
                        const uchar v = d[pos++];
                        for (int k = 0; k < count && x < w; ++k)
                            scan[size_t(x++) * 4 + c] = v;
                    } else {
                        for (int k = 0; k < count && x < w && pos < n; ++k)
                            scan[size_t(x++) * 4 + c] = d[pos++];
                    }
                }
            }
        } else {
            // Flat pixels (with the old run marker 1,1,1,count).
            int x = 0;
            while (x < w && pos + 4 <= n) {
                if (d[pos] == 1 && d[pos + 1] == 1 && d[pos + 2] == 1 && x > 0) {
                    const int count = d[pos + 3];
                    for (int k = 0; k < count && x < w; ++k, ++x)
                        std::memcpy(&scan[size_t(x) * 4], &scan[size_t(x - 1) * 4], 4);
                } else {
                    std::memcpy(&scan[size_t(x) * 4], d + pos, 4);
                    ++x;
                }
                pos += 4;
            }
        }
        float* o = reinterpret_cast<float*>(img.scanLine(flip ? h - 1 - y : y));
        for (int x = 0; x < w; ++x)
            rgbeToFloat(&scan[size_t(x) * 4], o + size_t(x) * 4);
    }
    return img;
}

void rleChannel(const uchar* v, int w, QByteArray& out)
{
    int x = 0;
    while (x < w) {
        // Look for a run of at least 4 equal bytes.
        int run = 1;
        while (x + run < w && run < 127 && v[x + run] == v[x])
            ++run;
        if (run >= 4) {
            out.append(char(128 + run)).append(char(v[x]));
            x += run;
            continue;
        }
        int lit = 0;
        while (x + lit < w && lit < 128) {
            int r = 1;
            while (x + lit + r < w && r < 4 && v[x + lit + r] == v[x + lit])
                ++r;
            if (r >= 4)
                break;
            ++lit;
        }
        out.append(char(lit));
        out.append(reinterpret_cast<const char*>(v + x), lit);
        x += lit;
    }
}

bool writeHdr(const QImage& imgIn, const QString& path, QString* why)
{
    const QImage img = imgIn.convertToFormat(QImage::Format_RGBA32FPx4);
    const int w = img.width(), h = img.height();
    QByteArray out = QString("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\nSOFTWARE=PhotoEditorPlus\n\n-Y %1 +X %2\n").arg(h).arg(w).toLatin1();
    std::vector<uchar> e(static_cast<size_t>(w) * 4), ch(static_cast<size_t>(w));
    for (int y = 0; y < h; ++y) {
        const float* s = reinterpret_cast<const float*>(img.constScanLine(y));
        for (int x = 0; x < w; ++x) {
            const float a = s[x * 4 + 3];
            const float c[3] = {s[x * 4] * a, s[x * 4 + 1] * a, s[x * 4 + 2] * a}; // no alpha in RGBE: over black
            floatToRgbe(c, &e[size_t(x) * 4]);
        }
        if (w < 8 || w >= 32768) {
            out.append(reinterpret_cast<const char*>(e.data()), int(e.size()));
            continue;
        }
        out.append(char(2)).append(char(2)).append(char(w >> 8)).append(char(w & 255));
        for (int c = 0; c < 4; ++c) {
            for (int x = 0; x < w; ++x)
                ch[size_t(x)] = e[size_t(x) * 4 + c];
            rleChannel(ch.data(), w, out);
        }
    }
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(out) != out.size() || !f.commit()) {
        fail(why, f.errorString());
        return false;
    }
    return true;
}

// ------------------------------------------------------------------ PFM
QImage readPfm(const QByteArray& data, QString* why)
{
    qint64 pos = 0;
    auto token = [&]() {
        while (pos < data.size() && std::isspace(uchar(data[pos])))
            ++pos;
        const qint64 s = pos;
        while (pos < data.size() && !std::isspace(uchar(data[pos])))
            ++pos;
        return data.mid(s, pos - s);
    };
    const QByteArray magic = token();
    if (magic != "PF" && magic != "Pf")
        return fail(why, "This is not a Portable Float Map file."), QImage();
    const int w = token().toInt(), h = token().toInt();
    const double scale = token().toDouble();
    ++pos; // one whitespace byte
    const int nc = magic == "PF" ? 3 : 1;
    QImage img = newImage(w, h);
    if (img.isNull() || pos + qint64(w) * h * nc * 4 > data.size())
        return fail(why, "The Portable Float Map file is damaged."), QImage();
    const bool little = scale < 0;
    const uchar* d = reinterpret_cast<const uchar*>(data.constData()) + pos;
    for (int y = 0; y < h; ++y) {
        float* o = reinterpret_cast<float*>(img.scanLine(h - 1 - y)); // stored bottom to top
        for (int x = 0; x < w; ++x) {
            for (int c = 0; c < 3; ++c) {
                const uchar* p = d + (qint64(y) * w * nc + qint64(x) * nc + (nc == 3 ? c : 0)) * 4;
                const quint32 b = little ? qFromLittleEndian<quint32>(p) : qFromBigEndian<quint32>(p);
                float f;
                std::memcpy(&f, &b, 4);
                o[x * 4 + c] = std::isfinite(f) ? f : 0.f;
            }
            o[x * 4 + 3] = 1.f;
        }
    }
    return img;
}

bool writePfm(const QImage& imgIn, const QString& path, QString* why)
{
    const QImage img = imgIn.convertToFormat(QImage::Format_RGBA32FPx4);
    const int w = img.width(), h = img.height();
    QByteArray out = QString("PF\n%1 %2\n-1.0\n").arg(w).arg(h).toLatin1();
    const qint64 head = out.size();
    out.resize(int(head + qint64(w) * h * 12));
    uchar* o = reinterpret_cast<uchar*>(out.data()) + head;
    for (int y = h - 1; y >= 0; --y) {
        const float* s = reinterpret_cast<const float*>(img.constScanLine(y));
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) {
                const float v = s[x * 4 + c] * s[x * 4 + 3];
                quint32 b;
                std::memcpy(&b, &v, 4);
                qToLittleEndian<quint32>(b, o);
                o += 4;
            }
    }
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(out) != out.size() || !f.commit()) {
        fail(why, f.errorString());
        return false;
    }
    return true;
}

QString suffixOf(const QString& path)
{
    const int dot = path.lastIndexOf('.');
    return dot < 0 ? QString() : path.mid(dot + 1).toLower();
}

} // namespace

QStringList suffixes()
{
    return {"exr", "hdr", "pfm"};
}

bool handles(const QString& suffix)
{
    return suffixes().contains(suffix.toLower());
}

QImage read(const QString& path, QString* why)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        fail(why, f.errorString());
        return QImage();
    }
    const QByteArray data = f.readAll();
    if (data.startsWith("#?"))
        return readHdr(data, why);
    if (data.startsWith("PF") || data.startsWith("Pf"))
        return readPfm(data, why);
    if (data.size() >= 4 && qFromLittleEndian<quint32>(data.constData()) == 20000630u)
        return readExr(data, why);
    fail(why, "This file isn't a supported HDR image.");
    return QImage();
}

bool write(const QImage& linear, const QString& path, QString* why)
{
    const QString s = suffixOf(path);
    if (s == "exr")
        return writeExr(linear, path, why);
    if (s == "hdr")
        return writeHdr(linear, path, why);
    if (s == "pfm")
        return writePfm(linear, path, why);
    fail(why, "Unknown HDR format.");
    return false;
}

QImage toLinearStraight(const QImage& encIn)
{
    const QImage enc = encIn.convertToFormat(QImage::Format_RGBA32FPx4_Premultiplied);
    QImage out(enc.size(), QImage::Format_RGBA32FPx4);
    for (int y = 0; y < enc.height(); ++y) {
        const float* s = reinterpret_cast<const float*>(enc.constScanLine(y));
        float* o = reinterpret_cast<float*>(out.scanLine(y));
        for (int x = 0; x < enc.width(); ++x, s += 4, o += 4) {
            const float a = s[3];
            const float inv = a > 0.f ? 1.f / a : 0.f;
            for (int c = 0; c < 3; ++c)
                o[c] = HighBit::toLinear(s[c] * inv);
            o[3] = a;
        }
    }
    return out;
}

QImage fromLinearStraight(const QImage& linIn)
{
    const QImage lin = linIn.convertToFormat(QImage::Format_RGBA32FPx4);
    QImage out(lin.size(), QImage::Format_RGBA32FPx4_Premultiplied);
    for (int y = 0; y < lin.height(); ++y) {
        const float* s = reinterpret_cast<const float*>(lin.constScanLine(y));
        float* o = reinterpret_cast<float*>(out.scanLine(y));
        for (int x = 0; x < lin.width(); ++x, s += 4, o += 4) {
            const float a = std::clamp(s[3], 0.f, 1.f);
            for (int c = 0; c < 3; ++c)
                o[c] = HighBit::fromLinear(s[c]) * a;
            o[3] = a;
        }
    }
    return out;
}

} // namespace HdrFormats
