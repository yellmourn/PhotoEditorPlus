#include "HdrFormats.h"

#include "HighBit.h"

#include <QFile>
#include <QtConcurrent>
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
    bool logStored = false; // (B44 only)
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

// ---- PIZ: a wavelet, then a Huffman code
struct BitReader {
    const uchar *p, *end;
    quint64 acc = 0;
    int have = 0;
    quint32 bits(int n)
    {
        while (have < n) {
            acc = acc << 8 | (p < end ? *p : 0);
            ++p;
            have += 8;
        }
        have -= n;
        return quint32(acc >> have) & ((1u << n) - 1);
    }
};

bool unHuffman(const uchar* src, qint64 len, std::vector<quint16>& out)
{
    constexpr int kCodes = 65537, kQuick = 13;
    if (len < 20)
        return out.empty();
    const quint32 im = qFromLittleEndian<quint32>(src), iM = qFromLittleEndian<quint32>(src + 4);
    const quint32 nBits = qFromLittleEndian<quint32>(src + 12);
    if (im >= kCodes || iM >= kCodes || im > iM)
        return false;
    // Code lengths, runs of zeros squeezed.
    std::vector<uchar> length(kCodes, 0);
    BitReader b{src + 20, src + len};
    for (quint32 i = im; i <= iM; ++i) {
        const quint32 l = b.bits(6);
        if (l >= 59) {
            const quint32 run = l == 63 ? b.bits(8) + 6 : l - 59 + 2;
            if (i + run > iM + 1)
                return false;
            i += run - 1;
        } else {
            length[i] = uchar(l);
        }
    }
    const uchar* data = b.p;
    if (data > src + len)
        return false;
    // Codes are numbered from the longest to the shortest.
    quint64 count[59] = {}, first[59] = {};
    for (uchar l : length)
        ++count[l];
    quint64 c = 0;
    for (int i = 58; i > 0; --i) {
        first[i] = c;
        c = (c + count[i]) >> 1;
    }
    std::vector<std::vector<quint32>> symbols(59);
    struct Quick { uchar len = 0; quint32 sym = 0; };
    std::vector<Quick> quick(size_t(1) << kQuick);
    int longest = 0;
    for (quint32 i = im; i <= iM; ++i) {
        const int l = length[i];
        if (!l)
            continue;
        const quint64 code = first[l] + symbols[size_t(l)].size();
        symbols[size_t(l)].push_back(i);
        longest = std::max(longest, l);
        if (l <= kQuick) {
            const quint64 from = code << (kQuick - l), to = from + (quint64(1) << (kQuick - l));
            if (to > quick.size())
                return false;
            for (quint64 k = from; k < to; ++k)
                quick[size_t(k)] = {uchar(l), i};
        }
    }
    if (longest > 56)
        return false;
    quint64 acc = 0;
    int have = 0;
    const uchar *p = data, *end = src + len;
    qint64 left = nBits;
    auto fill = [&] {
        while (have <= 56) {
            acc |= quint64(p < end ? *p : 0) << (56 - have);
            ++p;
            have += 8;
        }
    };
    size_t at = 0;
    while (at < out.size()) {
        fill();
        const Quick& q = quick[size_t(acc >> (64 - kQuick))];
        int l = q.len;
        quint32 sym = q.sym;
        if (!l) {
            for (l = kQuick + 1; l <= longest; ++l) {
                const quint64 v = (acc >> (64 - l)) - first[l];
                if ((acc >> (64 - l)) >= first[l] && v < symbols[size_t(l)].size()) {
                    sym = symbols[size_t(l)][size_t(v)];
                    break;
                }
            }
            if (l > longest)
                return false;
        }
        acc <<= l;
        have -= l;
        left -= l;
        if (sym == iM) { // repeat the last value
            fill();
            const size_t run = size_t(acc >> 56);
            acc <<= 8;
            have -= 8;
            left -= 8;
            if (!at || at + run > out.size())
                return false;
            std::fill_n(out.begin() + std::ptrdiff_t(at), run, out[at - 1]);
            at += run;
        } else {
            out[at++] = quint16(sym);
        }
        if (left < 0)
            return false;
    }
    return true;
}

void unWavelet(quint16* in, int nx, int ox, int ny, int oy, quint16 most)
{
    const bool small = most < (1 << 14);
    auto pair = [small](quint16 l, quint16 h, quint16& a, quint16& b) {
        if (small) {
            const int hi = qint16(h), ai = qint16(l) + (hi & 1) + (hi >> 1);
            a = quint16(ai);
            b = quint16(ai - hi);
        } else {
            const int bb = (int(l) - (int(h) >> 1)) & 0xffff;
            b = quint16(bb);
            a = quint16((int(h) + bb - 0x8000) & 0xffff);
        }
    };
    const int n = std::min(nx, ny);
    int p = 1;
    while (p <= n)
        p <<= 1;
    p >>= 1;
    int p2 = p;
    p >>= 1;
    while (p >= 1) {
        const qint64 ox1 = qint64(ox) * p, oy1 = qint64(oy) * p;
        int y = 0;
        for (; y + p2 <= ny; y += p2) {
            int x = 0;
            quint16* row = in + qint64(y) * oy;
            for (; x + p2 <= nx; x += p2) {
                quint16* q = row + qint64(x) * ox;
                quint16 a, b, c, d;
                pair(q[0], q[oy1], a, c);
                pair(q[ox1], q[oy1 + ox1], b, d);
                pair(a, b, q[0], q[ox1]);
                pair(c, d, q[oy1], q[oy1 + ox1]);
            }
            if (nx & p) {
                quint16* q = row + qint64(x) * ox;
                quint16 a, c;
                pair(q[0], q[oy1], a, c);
                q[0] = a;
                q[oy1] = c;
            }
        }
        if (ny & p) {
            quint16* row = in + qint64(y) * oy;
            for (int x = 0; x + p2 <= nx; x += p2) {
                quint16* q = row + qint64(x) * ox;
                quint16 a, b;
                pair(q[0], q[ox1], a, b);
                q[0] = a;
                q[ox1] = b;
            }
        }
        p2 = p;
        p >>= 1;
    }
}

// From "each channel on its own" to "line by line, channel by channel", as uncompressed files have it.
void interleave(const std::vector<uchar>& planar, const std::vector<ExrChannel>& channels, int w, int lines, std::vector<uchar>& out)
{
    out.resize(planar.size());
    uchar* o = out.data();
    for (int y = 0; y < lines; ++y) {
        size_t start = 0;
        for (const ExrChannel& c : channels) {
            const size_t row = size_t(w) * c.bytes();
            std::memcpy(o, planar.data() + start + row * size_t(y), row);
            o += row;
            start += row * size_t(lines);
        }
    }
}

bool unPiz(const uchar* src, qint64 len, const std::vector<ExrChannel>& channels, int w, int lines, std::vector<uchar>& out, size_t expected)
{
    if (len < 4)
        return false;
    const int lo = qFromLittleEndian<quint16>(src), hi = qFromLittleEndian<quint16>(src + 2);
    qint64 at = 4;
    std::vector<uchar> used(8192, 0);
    if (hi >= 8192)
        return false;
    if (lo <= hi) {
        if (at + hi - lo + 1 > len)
            return false;
        std::copy(src + at, src + at + (hi - lo + 1), used.begin() + lo);
        at += hi - lo + 1;
    }
    std::vector<quint16> table(65536, 0);
    int k = 0;
    for (int i = 0; i < 65536; ++i)
        if (i == 0 || (used[size_t(i >> 3)] & (1 << (i & 7))))
            table[size_t(k++)] = quint16(i);
    if (at + 4 > len)
        return false;
    const qint32 size = qFromLittleEndian<qint32>(src + at);
    at += 4;
    std::vector<quint16> v(expected / 2);
    if (size < 0 || at + size > len || !unHuffman(src + at, size, v))
        return false;
    quint16* p = v.data();
    for (const ExrChannel& c : channels) {
        const int parts = c.bytes() / 2;
        for (int j = 0; j < parts; ++j)
            unWavelet(p + j, w, parts, lines, w * parts, quint16(k - 1));
        p += size_t(w) * parts * size_t(lines);
    }
    std::vector<uchar> planar(expected);
    for (size_t i = 0; i < v.size(); ++i)
        qToLittleEndian<quint16>(table[v[i]], planar.data() + i * 2);
    interleave(planar, channels, w, lines, out);
    return true;
}

// ---- PXR24: floats cut to 24 bits, stored as differences, one byte plane after the other
bool unPxr24(const uchar* src, qint64 len, const std::vector<ExrChannel>& channels, int w, int lines, std::vector<uchar>& out, size_t expected)
{
    size_t packed = 0;
    for (const ExrChannel& c : channels)
        packed += size_t(c.type == 0 ? 4 : c.type == 1 ? 2 : 3) * size_t(w) * size_t(lines);
    std::vector<uchar> t;
    if (!inflateTo(src, len, t, packed))
        return false;
    out.resize(expected);
    const uchar* p = t.data();
    uchar* o = out.data();
    for (int y = 0; y < lines; ++y)
        for (const ExrChannel& c : channels) {
            quint32 v = 0;
            for (int x = 0; x < w; ++x) {
                if (c.type == 1) {
                    v += quint32(p[x]) << 8 | p[w + x];
                    qToLittleEndian<quint16>(quint16(v), o);
                    o += 2;
                } else {
                    v += quint32(p[x]) << 24 | quint32(p[w + x]) << 16 | quint32(p[2 * size_t(w) + x]) << 8 | (c.type == 0 ? p[3 * size_t(w) + x] : 0);
                    qToLittleEndian<quint32>(v, o);
                    o += 4;
                }
            }
            p += size_t(w) * (c.type == 0 ? 4 : c.type == 1 ? 2 : 3);
        }
    return true;
}

// ---- B44: blocks of 4 x 4 halves in 14 bytes (or 3 when they are all the same)
bool unB44(const uchar* src, qint64 len, const std::vector<ExrChannel>& channels, int w, int lines, std::vector<uchar>& out, size_t expected)
{
    std::vector<uchar> planar(expected);
    const uchar *p = src, *end = src + len;
    size_t start = 0;
    for (const ExrChannel& c : channels) {
        const size_t bytes = size_t(w) * c.bytes() * size_t(lines);
        if (c.type != 1) {
            if (size_t(end - p) < bytes)
                return false;
            std::copy(p, p + bytes, planar.begin() + std::ptrdiff_t(start));
            p += bytes;
            start += bytes;
            continue;
        }
        for (int y = 0; y < lines; y += 4)
            for (int x = 0; x < w; x += 4) {
                quint16 s[16]; // row by row
                if (end - p < 3)
                    return false;
                s[0] = quint16(p[0] << 8 | p[1]);
                if (p[2] >= (13 << 2)) {
                    std::fill(s, s + 16, s[0]);
                    p += 3;
                } else {
                    if (end - p < 14)
                        return false;
                    const int shift = p[2] >> 2, bias = 0x20 << shift;
                    // Fifteen steps of 6 bits: down the first column, then across.
                    quint32 acc = p[2] & 3;
                    int have = 2, at = 3;
                    auto step = [&] {
                        while (have < 6) {
                            acc = acc << 8 | p[at++];
                            have += 8;
                        }
                        have -= 6;
                        return (int((acc >> have) & 0x3f) << shift) - bias;
                    };
                    for (int r = 1; r < 4; ++r)
                        s[r * 4] = quint16(s[(r - 1) * 4] + step());
                    for (int col = 1; col < 4; ++col)
                        for (int r = 0; r < 4; ++r)
                            s[r * 4 + col] = quint16(s[r * 4 + col - 1] + step());
                    p += 14;
                }
                for (int r = 0; r < 4 && y + r < lines; ++r)
                    for (int col = 0; col < 4 && x + col < w; ++col) {
                        quint16 v = s[r * 4 + col];
                        v = v & 0x8000 ? v & 0x7fff : quint16(~v);
                        if (c.logStored) {
                            qfloat16 h;
                            std::memcpy(&h, &v, 2);
                            const float f = (v & 0x7c00) == 0x7c00 ? 0.f : std::min(65504.f, std::exp(float(h) / 8));
                            h = qfloat16(f);
                            std::memcpy(&v, &h, 2);
                        }
                        qToLittleEndian<quint16>(v, planar.data() + start + (size_t(y + r) * size_t(w) + size_t(x + col)) * 2);
                    }
            }
        start += bytes;
    }
    interleave(planar, channels, w, lines, out);
    return true;
}

bool unpackBlock(int compression, const uchar* src, qint64 size, const std::vector<ExrChannel>& channels, int w, int lines, std::vector<uchar>& out)
{
    size_t expected = 0;
    for (const ExrChannel& c : channels)
        expected += size_t(c.bytes()) * size_t(w) * size_t(lines);
    if (size_t(size) == expected || compression == 0) {
        out.assign(src, src + std::min<size_t>(size_t(size), expected));
        out.resize(expected, 0);
        return true;
    }
    switch (compression) {
    case 1:
        if (!unRle(src, size, out, expected))
            return false;
        unpredict(out);
        return true;
    case 2: case 3:
        if (!inflateTo(src, size, out, expected))
            return false;
        unpredict(out);
        return true;
    case 4: return unPiz(src, size, channels, w, lines, out, expected);
    case 5: return unPxr24(src, size, channels, w, lines, out, expected);
    case 6: case 7: return unB44(src, size, channels, w, lines, out, expected);
    default: return false;
    }
}

struct ExrPart {
    std::vector<ExrChannel> channels;
    int compression = 0;
    int xMin = 0, yMin = 0, xMax = -1, yMax = -1;
    bool haveWindow = false, tiled = false, deep = false;
    qint64 tileW = 0, tileH = 0;
    qint64 chunks = 0; // as the header says (0 = not said)
    QByteArray name;
    int find(const char* nm) const // plain names first, then "layer.R"
    {
        for (size_t i = 0; i < channels.size(); ++i)
            if (channels[i].name == nm)
                return int(i);
        const QByteArray suffix = QByteArray(".") + nm;
        for (size_t i = 0; i < channels.size(); ++i)
            if (channels[i].name.endsWith(suffix))
                return int(i);
        return -1;
    }
};

QImage readExr(const QByteArray& data, QString* why)
{
    const uchar* d = reinterpret_cast<const uchar*>(data.constData());
    const qint64 n = data.size();
    if (n < 8 || qFromLittleEndian<quint32>(d) != 20000630u) {
        fail(why, "This is not an OpenEXR file.");
        return QImage();
    }
    const quint32 version = qFromLittleEndian<quint32>(d + 4);
    const bool multi = version & 0x1000;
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
    std::vector<ExrPart> parts;
    for (;;) {
        ExrPart part;
        part.tiled = !multi && (version & 0x200);
        part.deep = version & 0x800 && !multi;
        bool any = false;
        for (;;) {
            QByteArray name, type;
            if (!readStr(name))
                return fail(why, "The OpenEXR header is damaged."), QImage();
            if (name.isEmpty())
                break;
            any = true;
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
                    c.logStored = v[p + 4];
                    c.xs = qFromLittleEndian<qint32>(v + p + 8);
                    c.ys = qFromLittleEndian<qint32>(v + p + 12);
                    p += 16;
                    part.channels.push_back(c);
                }
            } else if (name == "compression" && size >= 1) {
                part.compression = v[0];
            } else if (name == "dataWindow" && size >= 16) {
                part.xMin = qFromLittleEndian<qint32>(v);
                part.yMin = qFromLittleEndian<qint32>(v + 4);
                part.xMax = qFromLittleEndian<qint32>(v + 8);
                part.yMax = qFromLittleEndian<qint32>(v + 12);
                part.haveWindow = true;
            } else if (name == "tiles" && size >= 9) {
                part.tileW = qFromLittleEndian<quint32>(v);
                part.tileH = qFromLittleEndian<quint32>(v + 4);
            } else if (name == "type" && multi) {
                const QByteArray t(reinterpret_cast<const char*>(v), size);
                part.tiled = t.startsWith("tiled");
                part.deep = t.startsWith("deep");
            } else if (name == "chunkCount" && size >= 4) {
                part.chunks = qFromLittleEndian<qint32>(v);
            } else if (name == "name") {
                part.name = QByteArray(reinterpret_cast<const char*>(v), size);
            }
            pos += size;
        }
        if (any)
            parts.push_back(part);
        if (!any || !multi)
            break;
        if (parts.size() > 4096)
            return fail(why, "The OpenEXR header is damaged."), QImage();
    }
    if (parts.empty())
        return fail(why, "The OpenEXR header is incomplete."), QImage();
    // Of several pictures in one file: the first one in colour, or else the first one at all.
    int pick = -1;
    for (const bool colour : {true, false})
        for (size_t i = 0; i < parts.size() && pick < 0; ++i)
            if (!parts[i].deep && (!colour || parts[i].find("R") >= 0))
                pick = int(i);
    if (pick < 0) {
        fail(why, "Deep OpenEXR files (with several depths per pixel) aren't supported.");
        return QImage();
    }
    const ExrPart& part = parts[size_t(pick)];
    const std::vector<ExrChannel>& channels = part.channels;
    if (!part.haveWindow || channels.empty())
        return fail(why, "The OpenEXR header is incomplete."), QImage();
    if (part.compression > 7) {
        const QString nm = part.compression == 8 ? "DWAA" : part.compression == 9 ? "DWAB" : QString::number(part.compression);
        fail(why, QString("This OpenEXR file uses %1 compression, which isn't supported. "
                          "Files saved with any of the other kinds (such as PIZ, ZIP or none) open.").arg(nm));
        return QImage();
    }
    for (const ExrChannel& c : channels)
        if (c.xs != 1 || c.ys != 1 || c.type < 0 || c.type > 2)
            return fail(why, "This OpenEXR file uses subsampled channels, which aren't supported."), QImage();
    const qint64 wide = qint64(part.xMax) - part.xMin + 1, high = qint64(part.yMax) - part.yMin + 1;
    if (wide < 1 || high < 1 || wide > 1000000 || high > 1000000)
        return fail(why, "The image size in this OpenEXR file is invalid or too large."), QImage();
    const int w = int(wide), h = int(high);
    if (part.tiled && (part.tileW < 1 || part.tileH < 1 || part.tileW > 1000000 || part.tileH > 1000000))
        return fail(why, "The OpenEXR header is damaged."), QImage();
    const int lpb = linesPerBlock(part.compression);
    const qint64 across = part.tiled ? (w + part.tileW - 1) / part.tileW : 1;
    const qint64 chunks = part.tiled ? across * ((h + part.tileH - 1) / part.tileH) : (h + lpb - 1) / lpb;
    // The tables of where each piece starts follow the headers, part after part. The full-size
    // picture comes first, before smaller copies of it.
    for (int i = 0; i < pick; ++i) {
        if (parts[size_t(i)].chunks < 1)
            return fail(why, "The OpenEXR header is incomplete."), QImage();
        pos += parts[size_t(i)].chunks * 8;
    }
    if (pos + chunks * 8 > n)
        return fail(why, "The OpenEXR file is truncated."), QImage();
    QImage img = newImage(w, h);
    if (img.isNull())
        return fail(why, "The image size in this OpenEXR file is invalid or too large."), QImage();
    img.fill(Qt::transparent);

    int ci[4] = {part.find("R"), part.find("G"), part.find("B"), part.find("A")};
    if (ci[0] < 0 && ci[1] < 0 && ci[2] < 0) {
        int y = part.find("Y");
        if (y < 0)
            y = 0;
        ci[0] = ci[1] = ci[2] = y;
    }
    for (int k = 0; k < 3; ++k)
        if (ci[k] < 0)
            ci[k] = ci[0] >= 0 ? ci[0] : (ci[1] >= 0 ? ci[1] : ci[2]);
    std::vector<qint64> chanOffset(channels.size());
    qint64 pixelBytes = 0;
    for (size_t i = 0; i < channels.size(); ++i) {
        chanOffset[i] = pixelBytes; // times the width of the piece
        pixelBytes += channels[i].bytes();
    }
    uchar* bits = img.bits();
    const qint64 stride = img.bytesPerLine();
    std::vector<qint64> list(static_cast<size_t>(chunks));
    for (qint64 i = 0; i < chunks; ++i)
        list[size_t(i)] = i;
    QtConcurrent::blockingMap(list, [&](const qint64& c) {
        const quint64 where = qFromLittleEndian<quint64>(d + pos + c * 8);
        const int head = (multi ? 4 : 0) + (part.tiled ? 20 : 8);
        if (where > quint64(n) || where + quint64(head) > quint64(n))
            return;
        const uchar* s = d + where + (multi ? 4 : 0);
        int x0 = 0, y0, bw = w, lines;
        if (part.tiled) {
            const qint32 tx = qFromLittleEndian<qint32>(s), ty = qFromLittleEndian<qint32>(s + 4);
            if (qFromLittleEndian<qint32>(s + 8) || qFromLittleEndian<qint32>(s + 12) || tx < 0 || ty < 0 || tx >= across
                || qint64(ty) * part.tileH >= h)
                return;
            x0 = int(tx * part.tileW);
            y0 = int(ty * part.tileH);
            bw = int(std::min<qint64>(part.tileW, w - x0));
            lines = int(std::min<qint64>(part.tileH, h - y0));
            s += 16;
        } else {
            const qint64 y = qint64(qFromLittleEndian<qint32>(s)) - part.yMin;
            if (y < 0 || y >= h)
                return;
            y0 = int(y);
            lines = std::min(lpb, h - y0);
            s += 4;
        }
        const qint32 size = qFromLittleEndian<qint32>(s);
        s += 4;
        std::vector<uchar> block;
        if (size < 0 || size > d + n - s || !unpackBlock(part.compression, s, size, channels, bw, lines, block))
            return;
        for (int ly = 0; ly < lines; ++ly) {
            const uchar* line = block.data() + qint64(ly) * pixelBytes * bw;
            float* o = reinterpret_cast<float*>(bits + stride * (y0 + ly)) + qint64(x0) * 4;
            for (int k = 0; k < 4; ++k) {
                if (ci[k] < 0) {
                    for (int x = 0; x < bw; ++x)
                        o[x * 4 + k] = 1.f;
                    continue;
                }
                const ExrChannel& ch = channels[size_t(ci[k])];
                const uchar* p = line + chanOffset[size_t(ci[k])] * bw;
                for (int x = 0; x < bw; ++x) {
                    float v = sampleAt(p + qint64(x) * ch.bytes(), ch.type);
                    if (!std::isfinite(v))
                        v = 0.f;
                    o[x * 4 + k] = k == 3 ? std::clamp(v, 0.f, 1.f) : v;
                }
            }
        }
    });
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
