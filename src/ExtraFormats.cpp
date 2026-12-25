// Decoders for picture formats Qt doesn't read. Ported from PhotoViewerPlus (same author/owner).
#include "ExtraFormats.h"
#include "Pdf.h"

#include "BoxFormats.h"
#include "HdrFormats.h"
#include "RawDecode.h"
#include "formats/Jpeg2000.h"
#include "formats/LayeredFiles.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QSvgRenderer>
#include <QTransform>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#endif

namespace ExtraFormats {

namespace {

struct Fail : std::runtime_error {
    using std::runtime_error::runtime_error;
};

using Bytes = const uint8_t*;

struct Buf {
    Bytes d;
    long long n;
    explicit Buf(const QByteArray& a) : d(reinterpret_cast<Bytes>(a.constData())), n(a.size()) {}
    void need(long long end, const char* what) const
    {
        if (end > n || end < 0)
            throw Fail(std::string("The file is truncated or damaged (") + what + ").");
    }
    int u16(long long p) const { return d[p] | (d[p + 1] << 8); }
    int u16be(long long p) const { return (d[p] << 8) | d[p + 1]; }
    uint32_t u32(long long p) const { return uint32_t(d[p]) | (uint32_t(d[p + 1]) << 8) | (uint32_t(d[p + 2]) << 16) | (uint32_t(d[p + 3]) << 24); }
    uint32_t u32be(long long p) const { return (uint32_t(d[p]) << 24) | (uint32_t(d[p + 1]) << 16) | (uint32_t(d[p + 2]) << 8) | uint32_t(d[p + 3]); }
    bool starts(const char* s) const
    {
        const size_t l = strlen(s);
        return n >= (long long)l && memcmp(d, s, l) == 0;
    }
};

inline uint32_t argb(int a, int r, int g, int b)
{
    return (uint32_t(a & 255) << 24) | (uint32_t(r & 255) << 16) | (uint32_t(g & 255) << 8) | uint32_t(b & 255);
}

void checkSize(long long w, long long h)
{
    if (w <= 0 || h <= 0)
        throw Fail("The file reports an empty image.");
    if (w * h > 400000000LL)
        throw Fail("The image is too large.");
}

QImage toImage(int w, int h, const std::vector<uint32_t>& px)
{
    QImage img(w, h, QImage::Format_ARGB32);
    for (int y = 0; y < h; ++y)
        memcpy(img.scanLine(y), px.data() + size_t(y) * w, size_t(w) * 4);
    return img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

// ------------------------------------------------------------------ TGA

uint32_t tgaTrue(const Buf& b, long long p, int bits, int alphaBits)
{
    switch (bits) {
    case 15:
    case 16: {
        const int v = b.u16(p);
        const int r = (v >> 10) & 31, g = (v >> 5) & 31, bl = v & 31;
        const int a = (bits == 16 && alphaBits > 0) ? ((v & 0x8000) ? 255 : 0) : 255;
        return argb(a, r * 255 / 31, g * 255 / 31, bl * 255 / 31);
    }
    case 24: return argb(255, b.d[p + 2], b.d[p + 1], b.d[p]);
    case 32: return argb(b.d[p + 3], b.d[p + 2], b.d[p + 1], b.d[p]);
    default: throw Fail(std::to_string(bits) + "-bit TGA pixels are not supported.");
    }
}

uint32_t tgaPixel(const Buf& b, long long p, int baseType, int bpp, int alphaBits, const std::vector<uint32_t>& pal)
{
    if (baseType == 1) {
        const int idx = bpp == 8 ? b.d[p] : b.u16(p);
        return idx < int(pal.size()) ? pal[size_t(idx)] : 0xFF000000u;
    }
    if (baseType == 3) {
        const int g = b.d[p];
        return argb(bpp == 16 ? b.d[p + 1] : 255, g, g, g);
    }
    return tgaTrue(b, p, bpp, alphaBits);
}

QImage tga(const QByteArray& data, QString* format)
{
    const Buf d(data);
    if (d.n < 18)
        throw Fail("The file is too small to be a TGA image.");
    const int idLen = d.d[0], cmType = d.d[1], type = d.d[2];
    const int cmFirst = d.u16(3), cmLen = d.u16(5), cmBits = d.d[7];
    const int w = d.u16(12), h = d.u16(14), bpp = d.d[16], desc = d.d[17];
    const bool rle = type >= 9 && type <= 11;
    const int baseType = rle ? type - 8 : type;
    if (cmType > 1)
        throw Fail("This is not a valid TGA file.");
    if (baseType < 1 || baseType > 3)
        throw Fail("This TGA image type is not supported.");
    checkSize(w, h);
    const int alphaBits = desc & 0x0F;
    long long pos = 18 + idLen;
    std::vector<uint32_t> pal;
    if (cmType == 1 && cmLen > 0) {
        const int eb = (cmBits + 7) / 8;
        if (eb < 2 || eb > 4)
            throw Fail("This TGA color map is not supported.");
        d.need(pos + (long long)cmLen * eb, "color map");
        pal.assign(size_t(cmFirst + cmLen), 0xFF000000u);
        for (int i = 0; i < cmLen; ++i)
            pal[size_t(cmFirst + i)] = tgaTrue(d, pos + i * eb, cmBits, alphaBits);
        pos += (long long)cmLen * eb;
    }
    if (baseType == 1 && (pal.empty() || (bpp != 8 && bpp != 16)))
        throw Fail("Color-mapped TGA without a usable color map.");
    if (baseType == 2 && bpp != 15 && bpp != 16 && bpp != 24 && bpp != 32)
        throw Fail("This TGA bit depth is not supported.");
    if (baseType == 3 && bpp != 8 && bpp != 16)
        throw Fail("This grayscale TGA bit depth is not supported.");
    const int bpx = (bpp + 7) / 8;
    const long long n = (long long)w * h;
    std::vector<uint32_t> src(size_t(n), 0);
    long long i2 = 0;
    if (!rle) {
        for (; i2 < n && pos + bpx <= d.n; ++i2, pos += bpx)
            src[size_t(i2)] = tgaPixel(d, pos, baseType, bpp, alphaBits, pal);
    } else {
        while (i2 < n && pos < d.n) {
            const int hdr = d.d[pos++];
            const int cnt = (hdr & 0x7F) + 1;
            if (hdr & 0x80) {
                if (pos + bpx > d.n)
                    break;
                const uint32_t c = tgaPixel(d, pos, baseType, bpp, alphaBits, pal);
                pos += bpx;
                for (int k = 0; k < cnt && i2 < n; ++k)
                    src[size_t(i2++)] = c;
            } else {
                for (int k = 0; k < cnt && i2 < n && pos + bpx <= d.n; ++k, pos += bpx)
                    src[size_t(i2++)] = tgaPixel(d, pos, baseType, bpp, alphaBits, pal);
            }
        }
    }
    // Many writers leave alpha all zero, or a TGA 2.0 footer says "no alpha": show those opaque.
    bool forceOpaque = false;
    if (alphaBits == 0 && d.n >= 18 + 26) {
        const long long f = d.n - 26;
        if (memcmp(d.d + f + 8, "TRUEVISION-XFILE", 16) == 0) {
            const long long ext = d.u32(f);
            if (ext >= 18 && ext + 495 <= d.n && d.d[ext + 494] == 0)
                forceOpaque = true;
        }
    }
    if (!forceOpaque)
        forceOpaque = std::none_of(src.begin(), src.end(), [](uint32_t c) { return (c >> 24) != 0; });
    const bool topDown = desc & 0x20, rightToLeft = desc & 0x10;
    std::vector<uint32_t> px(static_cast<size_t>(n));
    const uint32_t orMask = forceOpaque ? 0xFF000000u : 0;
    for (int y = 0; y < h; ++y) {
        const int sy = topDown ? y : h - 1 - y;
        for (int x = 0; x < w; ++x) {
            const int sx = rightToLeft ? w - 1 - x : x;
            px[size_t(y) * w + x] = src[size_t(sy) * w + sx] | orMask;
        }
    }
    if (format)
        *format = QString("TGA (%1-bit %2%3)").arg(bpp).arg(baseType == 1 ? "color-mapped" : baseType == 3 ? "grayscale" : "true color", rle ? ", RLE" : "");
    return toImage(w, h, px);
}

// ------------------------------------------------------------------ BC1-BC5

enum { BC1 = 1, BC2, BC3, BC4, BC5 };

const char* dxtName(int f)
{
    switch (f) {
    case BC1: return "BC1/DXT1";
    case BC2: return "BC2/DXT3";
    case BC3: return "BC3/DXT5";
    case BC4: return "BC4/ATI1";
    default: return "BC5/ATI2";
    }
}

void colorBlock(const Buf& d, long long p, uint32_t* o, bool bc1)
{
    uint32_t c[4];
    const int c0 = d.u16(p), c1 = d.u16(p + 2);
    const int r0 = ((c0 >> 11) & 31) * 255 / 31, g0 = ((c0 >> 5) & 63) * 255 / 63, b0 = (c0 & 31) * 255 / 31;
    const int r1 = ((c1 >> 11) & 31) * 255 / 31, g1 = ((c1 >> 5) & 63) * 255 / 63, b1 = (c1 & 31) * 255 / 31;
    c[0] = argb(255, r0, g0, b0);
    c[1] = argb(255, r1, g1, b1);
    if (!bc1 || c0 > c1) {
        c[2] = argb(255, (2 * r0 + r1) / 3, (2 * g0 + g1) / 3, (2 * b0 + b1) / 3);
        c[3] = argb(255, (r0 + 2 * r1) / 3, (g0 + 2 * g1) / 3, (b0 + 2 * b1) / 3);
    } else {
        c[2] = argb(255, (r0 + r1) / 2, (g0 + g1) / 2, (b0 + b1) / 2);
        c[3] = 0;
    }
    const uint32_t bits = d.u32(p + 4);
    for (int i = 0; i < 16; ++i)
        o[i] = c[(bits >> (2 * i)) & 3];
}

void alphaBlock(const Buf& d, long long p, int* o)
{
    int v[8];
    const int a0 = d.d[p], a1 = d.d[p + 1];
    v[0] = a0;
    v[1] = a1;
    if (a0 > a1) {
        for (int i = 1; i <= 6; ++i)
            v[i + 1] = ((7 - i) * a0 + i * a1) / 7;
    } else {
        for (int i = 1; i <= 4; ++i)
            v[i + 1] = ((5 - i) * a0 + i * a1) / 5;
        v[6] = 0;
        v[7] = 255;
    }
    uint64_t bits = 0;
    for (int i = 0; i < 6; ++i)
        bits |= uint64_t(d.d[p + 2 + i]) << (8 * i);
    for (int i = 0; i < 16; ++i)
        o[i] = v[(bits >> (3 * i)) & 7];
}

void bc7Block(const uint8_t* src, uint32_t* dst);

std::vector<uint32_t> blockDecode(const Buf& d, long long off, int w, int h, int f, bool bc7 = false)
{
    const int bw = (w + 3) / 4, bh = (h + 3) / 4, bs = bc7 ? 16 : (f == BC1 || f == BC4) ? 8 : 16;
    d.need(off + (long long)bw * bh * bs, "compressed pixel data");
    std::vector<uint32_t> px(size_t(w) * h);
    uint32_t blk[16];
    int a1[16], a2[16];
    for (int by = 0; by < bh; ++by)
        for (int bx = 0; bx < bw; ++bx) {
            const long long p = off + ((long long)by * bw + bx) * bs;
            if (bc7) {
                bc7Block(d.d + p, blk);
            } else {
                switch (f) {
                case BC1: colorBlock(d, p, blk, true); break;
                case BC2:
                    colorBlock(d, p + 8, blk, false);
                    for (int i = 0; i < 16; ++i) {
                        const int v = (d.d[p + i / 2] >> ((i & 1) * 4)) & 15;
                        blk[i] = (blk[i] & 0xFFFFFF) | (uint32_t(v * 17) << 24);
                    }
                    break;
                case BC3:
                    colorBlock(d, p + 8, blk, false);
                    alphaBlock(d, p, a1);
                    for (int i = 0; i < 16; ++i)
                        blk[i] = (blk[i] & 0xFFFFFF) | (uint32_t(a1[i]) << 24);
                    break;
                case BC4:
                    alphaBlock(d, p, a1);
                    for (int i = 0; i < 16; ++i)
                        blk[i] = argb(255, a1[i], a1[i], a1[i]);
                    break;
                default:
                    alphaBlock(d, p, a1);
                    alphaBlock(d, p + 8, a2);
                    for (int i = 0; i < 16; ++i) {
                        const double nx = a1[i] / 127.5 - 1, ny = a2[i] / 127.5 - 1;
                        const double nz = 1 - nx * nx - ny * ny;
                        const int b = nz > 0 ? int(std::lround((std::sqrt(nz) * 0.5 + 0.5) * 255)) : 128;
                        blk[i] = argb(255, a1[i], a2[i], b);
                    }
                    break;
                }
            }
            for (int y = 0; y < 4; ++y) {
                const int yy = by * 4 + y;
                if (yy >= h)
                    break;
                for (int x = 0; x < 4; ++x) {
                    const int xx = bx * 4 + x;
                    if (xx < w)
                        px[size_t(yy) * w + xx] = blk[y * 4 + x];
                }
            }
        }
    return px;
}

// ------------------------------------------------------------------ BC7 (after bimg's decoder, BSD 2-clause, Branimir Karadzic)

const uint16_t kP2[64] = {0xCCCC, 0x8888, 0xEEEE, 0xECC8, 0xC880, 0xFEEC, 0xFEC8, 0xEC80, 0xC800, 0xFFEC, 0xFE80, 0xE800, 0xFFE8,
                          0xFF00, 0xFFF0, 0xF000, 0xF710, 0x8E,   0x7100, 0x8CE,  0x8C,   0x7310, 0x3100, 0x8CCE, 0x88C,  0x3110,
                          0x6666, 0x366C, 0x17E8, 0xFF0,  0x718E, 0x399C, 0xAAAA, 0xF0F0, 0x5A5A, 0x33CC, 0x3C3C, 0x55AA, 0x9696,
                          0xA55A, 0x73CE, 0x13C8, 0x324C, 0x3BDC, 0x6996, 0xC33C, 0x9966, 0x660,  0x272,  0x4E4,  0x4E40, 0x2720,
                          0xC936, 0x936C, 0x39C6, 0x639C, 0x9336, 0x9CC6, 0x817E, 0xE718, 0xCCF0, 0xFCC,  0x7744, 0xEE22};
const uint8_t kA2[64] = {15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 2, 8, 2, 2, 8, 8, 15, 2, 8, 2, 2, 8, 8, 2, 2,
                         15, 15, 6, 8, 2, 8, 15, 15, 2, 8, 2, 2, 2, 15, 15, 6, 6, 2, 6, 8, 15, 15, 2, 2, 15, 15, 15, 15, 15, 2, 2, 15};
const uint32_t kP3[64] = {0xAA685050, 0x6A5A5040, 0x5A5A4200, 0x5450A0A8, 0xA5A50000, 0xA0A05050, 0x5555A0A0, 0x5A5A5050,
                          0xAA550000, 0xAA555500, 0xAAAA5500, 0x90909090, 0x94949494, 0xA4A4A4A4, 0xA9A59450, 0x2A0A4250,
                          0xA5945040, 0x0A425054, 0xA5A5A500, 0x55A0A0A0, 0xA8A85454, 0x6A6A4040, 0xA4A45000, 0x1A1A0500,
                          0x0050A4A4, 0xAAA59090, 0x14696914, 0x69691400, 0xA08585A0, 0xAA821414, 0x50A4A450, 0x6A5A0200,
                          0xA9A58000, 0x5090A0A8, 0xA8A09050, 0x24242424, 0x00AA5500, 0x24924924, 0x24499224, 0x50A50A50,
                          0x500AA550, 0xAAAA4444, 0x66660000, 0xA5A0A5A0, 0x50A050A0, 0x69286928, 0x44AAAA44, 0x66666600,
                          0xAA444444, 0x54A854A8, 0x95809580, 0x96969600, 0xA85454A8, 0x80959580, 0xAA141414, 0x96960000,
                          0xAAAA1414, 0xA05050A0, 0xA0A5A5A0, 0x96000000, 0x40804080, 0xA9A8A9A8, 0xAAAAAA44, 0x2A4A5254};
const uint8_t kA3[128] = {3,  3,  15, 15, 8,  3,  15, 15, 8,  8,  6,  6,  6,  5,  3,  3,  3,  3,  8,  15, 3,  3,  6,  10, 5,  8,
                          8,  6,  8,  5,  15, 15, 8,  15, 3,  5,  6,  10, 8,  15, 15, 3,  15, 5,  15, 15, 15, 15, 3,  15, 5,  5,
                          5,  8,  5,  10, 5,  10, 8,  13, 15, 12, 3,  3,  15, 8,  8,  3,  15, 15, 3,  8,  15, 15, 15, 15, 15, 15,
                          15, 8,  15, 8,  15, 3,  15, 8,  15, 8,  3,  15, 6,  10, 15, 15, 10, 8,  15, 3,  15, 10, 10, 8,  9,  10,
                          6,  15, 8,  15, 3,  6,  6,  8,  15, 3,  15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 3,  15, 15, 8};
const int kW2[4] = {0, 21, 43, 64}, kW3[8] = {0, 9, 18, 27, 37, 46, 55, 64},
          kW4[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
const int* weights(int bits) { return bits == 2 ? kW2 : bits == 3 ? kW3 : kW4; }
// numSubsets, partitionBits, rotationBits, indexSelectionBits, colorBits, alphaBits, endpointPBits, sharedPBits, indexBits0, indexBits1
const int kBc7Modes[8][10] = {{3, 4, 0, 0, 4, 0, 1, 0, 3, 0}, {2, 6, 0, 0, 6, 0, 0, 1, 3, 0}, {3, 6, 0, 0, 5, 0, 0, 0, 2, 0},
                              {2, 6, 0, 0, 7, 0, 1, 0, 2, 0}, {1, 0, 2, 1, 5, 6, 0, 0, 2, 3}, {1, 0, 2, 0, 7, 8, 0, 0, 2, 2},
                              {1, 0, 0, 0, 7, 7, 1, 0, 4, 0}, {2, 6, 0, 0, 5, 5, 1, 0, 2, 0}};

struct BitReader {
    uint64_t lo, hi;
    int pos = 0;
    explicit BitReader(const uint8_t* p)
    {
        lo = hi = 0;
        for (int i = 0; i < 8; ++i) {
            lo |= uint64_t(p[i]) << (8 * i);
            hi |= uint64_t(p[8 + i]) << (8 * i);
        }
    }
    int peek(int offset, int bits) const
    {
        if (bits == 0)
            return 0;
        const int p = pos + offset;
        if (p >= 128)
            return 0;
        const uint64_t v = p == 0 ? lo : p < 64 ? (lo >> p) | (hi << (64 - p)) : hi >> (p - 64);
        return int(v & ((uint64_t(1) << bits) - 1));
    }
    int read(int bits)
    {
        const int v = peek(0, bits);
        pos += bits;
        return v;
    }
};

int expandBits(int v, int bits)
{
    v = (v << (8 - bits)) & 0xFF;
    return v | (v >> bits);
}

void bc7Block(const uint8_t* src, uint32_t* dst)
{
    BitReader br(src);
    int mode = 0;
    while (mode < 8 && br.read(1) == 0)
        ++mode;
    if (mode == 8) {
        std::fill(dst, dst + 16, 0u);
        return;
    }
    const int* m = kBc7Modes[mode];
    const int ns = m[0], pb = m[1], rb = m[2], isb = m[3], cb = m[4], ab = m[5], epb = m[6], spb = m[7], ib0 = m[8], ib1 = m[9];
    const int modePBits = epb != 0 ? epb : spb;
    const int part = br.read(pb), rot = br.read(rb), sel = br.read(isb);
    int r[6] = {}, g[6] = {}, b[6] = {}, a[6] = {};
    for (int* ch : {r, g, b})
        for (int i = 0; i < ns; ++i) {
            ch[i * 2] = (br.read(cb) << modePBits) & 0xFF;
            ch[i * 2 + 1] = (br.read(cb) << modePBits) & 0xFF;
        }
    if (ab != 0) {
        for (int i = 0; i < ns; ++i) {
            a[i * 2] = (br.read(ab) << modePBits) & 0xFF;
            a[i * 2 + 1] = (br.read(ab) << modePBits) & 0xFF;
        }
    } else {
        for (int& v : a)
            v = 0xFF;
    }
    if (modePBits != 0)
        for (int i = 0; i < ns; ++i) {
            const int pa = br.read(modePBits);
            const int pbb = spb == 0 ? br.read(modePBits) : pa;
            for (int* ch : {r, g, b, a}) {
                ch[i * 2] |= pa;
                ch[i * 2 + 1] |= pbb;
            }
        }
    const int cbits = cb + modePBits;
    for (int i = 0; i < ns * 2; ++i) {
        r[i] = expandBits(r[i], cbits);
        g[i] = expandBits(g[i], cbits);
        b[i] = expandBits(b[i], cbits);
    }
    if (ab != 0) {
        const int abits = ab + modePBits;
        for (int i = 0; i < ns * 2; ++i)
            a[i] = expandBits(a[i], abits);
    }
    const bool has1 = ib1 != 0;
    const int* f0 = weights(ib0);
    const int* f1 = has1 ? weights(ib1) : f0;
    int off0 = 0, off1 = ns * (16 * ib0 - 1);
    for (int idx = 0; idx < 16; ++idx) {
        int subset = 0, anchorIdx = 0;
        if (ns == 2) {
            subset = (kP2[part] >> idx) & 1;
            anchorIdx = subset ? kA2[part] : 0;
        } else if (ns == 3) {
            subset = int((kP3[part] >> (2 * idx)) & 3);
            anchorIdx = subset ? kA3[(subset - 1) * 64 + part] : 0;
        }
        const int anchor = idx == anchorIdx ? 1 : 0;
        const int n0 = ib0 - anchor, n1 = has1 ? ib1 - anchor : 0;
        const int i0 = br.peek(off0, n0);
        const int i1 = has1 ? br.peek(off1, n1) : i0;
        off0 += n0;
        off1 += n1;
        const int fc = sel == 0 ? f0[i0] : f1[i1];
        const int fa = sel == 0 ? f1[i1] : f0[i0];
        const int s2 = subset * 2;
        int rr = ((r[s2] * (64 - fc) + r[s2 + 1] * fc + 32) & 0xFFFF) >> 6;
        int gg = ((g[s2] * (64 - fc) + g[s2 + 1] * fc + 32) & 0xFFFF) >> 6;
        int bb = ((b[s2] * (64 - fc) + b[s2 + 1] * fc + 32) & 0xFFFF) >> 6;
        int aa = ((a[s2] * (64 - fa) + a[s2 + 1] * fa + 32) & 0xFFFF) >> 6;
        switch (rot) {
        case 1: std::swap(aa, rr); break;
        case 2: std::swap(aa, gg); break;
        case 3: std::swap(aa, bb); break;
        default: break;
        }
        dst[idx] = argb(aa, rr, gg, bb);
    }
}

// ------------------------------------------------------------------ DDS

int maskShift(uint32_t m)
{
    if (m == 0)
        return 0;
    int s = 0;
    while (((m >> s) & 1) == 0)
        ++s;
    return s;
}

int maskChannel(uint32_t v, uint32_t mask, int shift)
{
    if (mask == 0)
        return 0;
    const uint32_t max = mask >> shift;
    return int(uint64_t((v & mask) >> shift) * 255 / max);
}

QImage ddsRaw(const Buf& d, long long off, int w, int h, int bits, uint32_t rm, uint32_t gm, uint32_t bm, uint32_t am, bool lum)
{
    const int bpp = bits / 8;
    d.need(off + (long long)w * h * bpp, "pixel data");
    const bool noColor = rm == 0 && gm == 0 && bm == 0;
    const int rs = maskShift(rm), gs = maskShift(gm), bs = maskShift(bm), as = maskShift(am);
    std::vector<uint32_t> px(size_t(w) * h);
    long long p = off;
    for (size_t i = 0; i < px.size(); ++i, p += bpp) {
        uint32_t v = 0;
        for (int k = 0; k < bpp; ++k)
            v |= uint32_t(d.d[p + k]) << (8 * k);
        int r = noColor ? 255 : maskChannel(v, rm, rs);
        int g = noColor ? 255 : maskChannel(v, gm, gs);
        int b = noColor ? 255 : maskChannel(v, bm, bs);
        if (lum)
            g = b = r;
        px[i] = argb(am == 0 ? 255 : maskChannel(v, am, as), r, g, b);
    }
    return toImage(w, h, px);
}


// ------------------------------------------------------------------ BC6H (HDR; layouts from the format description)

struct Bc6Mode {
    int code;          // mode bits (2 or 5)
    int epBits;        // endpoint precision
    int delta[3];      // delta bits for R, G, B
    bool transformed;  // endpoints after the first are deltas
    int regions;       // 1 or 2
    const char* layout;
};

const Bc6Mode kBc6Modes[14] = {
    {0x00, 10, {5, 5, 5}, true, 2, "gy4 by4 bz4 rw9:0 gw9:0 bw9:0 rx4:0 gz4 gy3:0 gx4:0 bz0 gz3:0 bx4:0 bz1 by3:0 ry4:0 bz2 rz4:0 bz3 d4:0"},
    {0x01, 7, {6, 6, 6}, true, 2, "gy5 gz4 gz5 rw6:0 bz0 bz1 by4 gw6:0 by5 bz2 gy4 bw6:0 bz3 bz5 bz4 rx5:0 gy3:0 gx5:0 gz3:0 bx5:0 by3:0 ry5:0 rz5:0 d4:0"},
    {0x02, 11, {5, 4, 4}, true, 2, "rw9:0 gw9:0 bw9:0 rx4:0 rw10 gy3:0 gx3:0 gw10 bz0 gz3:0 bx3:0 bw10 bz1 by3:0 ry4:0 bz2 rz4:0 bz3 d4:0"},
    {0x06, 11, {4, 5, 4}, true, 2, "rw9:0 gw9:0 bw9:0 rx3:0 rw10 gz4 gy3:0 gx4:0 gw10 gz3:0 bx3:0 bw10 bz1 by3:0 ry3:0 bz0 bz2 rz3:0 gy4 bz3 d4:0"},
    {0x0a, 11, {4, 4, 5}, true, 2, "rw9:0 gw9:0 bw9:0 rx3:0 rw10 by4 gy3:0 gx3:0 gw10 bz0 gz3:0 bx4:0 bw10 by3:0 ry3:0 bz1 bz2 rz3:0 bz4 bz3 d4:0"},
    {0x0e, 9, {5, 5, 5}, true, 2, "rw8:0 by4 gw8:0 gy4 bw8:0 bz4 rx4:0 gz4 gy3:0 gx4:0 bz0 gz3:0 bx4:0 bz1 by3:0 ry4:0 bz2 rz4:0 bz3 d4:0"},
    {0x12, 8, {6, 5, 5}, true, 2, "rw7:0 gz4 by4 gw7:0 bz2 gy4 bw7:0 bz3 bz4 rx5:0 gy3:0 gx4:0 bz0 gz3:0 bx4:0 bz1 by3:0 ry5:0 rz5:0 d4:0"},
    {0x16, 8, {5, 6, 5}, true, 2, "rw7:0 bz0 by4 gw7:0 gy5 gy4 bw7:0 gz5 bz4 rx4:0 gz4 gy3:0 gx5:0 gz3:0 bx4:0 bz1 by3:0 ry4:0 bz2 rz4:0 bz3 d4:0"},
    {0x1a, 8, {5, 5, 6}, true, 2, "rw7:0 bz1 by4 gw7:0 by5 gy4 bw7:0 bz5 bz4 rx4:0 gz4 gy3:0 gx4:0 bz0 gz3:0 bx5:0 by3:0 ry4:0 bz2 rz4:0 bz3 d4:0"},
    {0x1e, 6, {6, 6, 6}, false, 2, "rw5:0 gz4 bz0 bz1 by4 gw5:0 gy5 by5 bz2 gy4 bw5:0 gz5 bz3 bz5 bz4 rx5:0 gy3:0 gx5:0 gz3:0 bx5:0 by3:0 ry5:0 rz5:0 d4:0"},
    {0x03, 10, {10, 10, 10}, false, 1, "rw9:0 gw9:0 bw9:0 rx9:0 gx9:0 bx9:0"},
    {0x07, 11, {9, 9, 9}, true, 1, "rw9:0 gw9:0 bw9:0 rx8:0 rw10 gx8:0 gw10 bx8:0 bw10"},
    {0x0b, 12, {8, 8, 8}, true, 1, "rw9:0 gw9:0 bw9:0 rx7:0 rw11 rw10 gx7:0 gw11 gw10 bx7:0 bw11 bw10"},
    {0x0f, 16, {4, 4, 4}, true, 1, "rw9:0 gw9:0 bw9:0 rx3:0 rw10:15 gx3:0 gw10:15 bx3:0 bw10:15"},
};

// One read step: channel (0..2 r g b, 3 = partition), endpoint (w x y z = 0..3), bit.
struct Bc6Step {
    uint8_t ch, ep, bit;
};

const std::vector<Bc6Step>& bc6Steps(int mode)
{
    static std::vector<Bc6Step> steps[14];
    static bool built = false;
    if (!built) {
        for (int m = 0; m < 14; ++m) {
            const QList<QByteArray> toks = QByteArray(kBc6Modes[m].layout).split(' ');
            for (const QByteArray& t : toks) {
                const uint8_t ch = t[0] == 'r' ? 0 : t[0] == 'g' ? 1 : t[0] == 'b' ? 2 : 3;
                uint8_t ep = 0;
                QByteArray range;
                if (ch == 3) {
                    range = t.mid(1);
                } else {
                    ep = uint8_t(t[1] == 'w' ? 0 : t[1] == 'x' ? 1 : t[1] == 'y' ? 2 : 3);
                    range = t.mid(2);
                }
                const int colon = range.indexOf(':');
                int first, last;
                if (colon < 0) {
                    first = last = range.toInt();
                } else {
                    // a:b reads bit b first, then towards a ("9:0" = bits 0..9, "10:15" = bits 15..10).
                    last = range.left(colon).toInt();
                    first = range.mid(colon + 1).toInt();
                }
                const int step = last >= first ? 1 : -1;
                for (int b = first;; b += step) {
                    steps[m].push_back({ch, ep, uint8_t(b)});
                    if (b == last)
                        break;
                }
            }
        }
        built = true;
    }
    return steps[mode];
}

int bc6SignExtend(int v, int bits) { return bits >= 32 ? v : int(uint32_t(v) << (32 - bits)) >> (32 - bits); }

int bc6Unquantize(int v, int bits, bool sgn)
{
    if (!sgn) {
        if (bits >= 15)
            return v;
        if (v == 0)
            return 0;
        if (v == (1 << bits) - 1)
            return 0xFFFF;
        return ((v << 16) + 0x8000) >> bits;
    }
    if (bits >= 16)
        return v;
    bool neg = false;
    if (v < 0) {
        neg = true;
        v = -v;
    }
    int u;
    if (v == 0)
        u = 0;
    else if (v >= (1 << (bits - 1)) - 1)
        u = 0x7FFF;
    else
        u = ((v << 15) + 0x4000) >> (bits - 1);
    return neg ? -u : u;
}

float halfToFloat(uint16_t h)
{
    const int s = h >> 15, e = (h >> 10) & 31, m = h & 1023;
    float v;
    if (e == 0)
        v = m / 1024.f / 16384.f;
    else if (e == 31)
        v = m ? 0.f : 65504.f;
    else
        v = std::ldexp(1.f + m / 1024.f, e - 15);
    return s ? -v : v;
}

// Decodes one 16-byte block into 16 RGB float triples.
void bc6Block(const uint8_t* src, bool sgn, float* out)
{
    BitReader br(src);
    int code = br.read(2);
    if (code > 1)
        code |= br.read(3) << 2;
    int mode = -1;
    for (int m = 0; m < 14; ++m)
        if (kBc6Modes[m].code == code)
            mode = m;
    if (mode < 0) {
        std::fill(out, out + 48, 0.f);
        return;
    }
    const Bc6Mode& md = kBc6Modes[mode];
    int ep[3][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}};
    int part = 0;
    for (const Bc6Step& st : bc6Steps(mode)) {
        const int bit = br.read(1);
        if (st.ch == 3)
            part |= bit << st.bit;
        else
            ep[st.ch][st.ep] |= bit << st.bit;
    }
    const int nEp = md.regions * 2;
    for (int c = 0; c < 3; ++c) {
        if (sgn)
            ep[c][0] = bc6SignExtend(ep[c][0], md.epBits);
        if (md.transformed || sgn)
            for (int i = 1; i < nEp; ++i)
                ep[c][i] = bc6SignExtend(ep[c][i], md.transformed ? md.delta[c] : md.epBits);
        if (md.transformed)
            for (int i = 1; i < nEp; ++i) {
                ep[c][i] = (ep[c][i] + ep[c][0]) & ((1 << md.epBits) - 1);
                if (sgn)
                    ep[c][i] = bc6SignExtend(ep[c][i], md.epBits);
            }
        for (int i = 0; i < nEp; ++i)
            ep[c][i] = bc6Unquantize(ep[c][i], md.epBits, sgn);
    }
    const int ib = md.regions == 2 ? 3 : 4;
    const int* wt = weights(ib);
    for (int idx = 0; idx < 16; ++idx) {
        int subset = 0, anchorIdx = 0;
        if (md.regions == 2) {
            subset = (kP2[part] >> idx) & 1;
            anchorIdx = subset ? kA2[part] : 0;
        }
        const int n = ib - (idx == anchorIdx ? 1 : 0);
        const int w = wt[br.read(n)];
        for (int c = 0; c < 3; ++c) {
            const int a = ep[c][subset * 2], b = ep[c][subset * 2 + 1];
            int v = (a * (64 - w) + b * w + 32) >> 6;
            uint16_t h;
            if (!sgn) {
                h = uint16_t((v * 31) >> 6);
            } else {
                v = v < 0 ? -(((-v) * 31) >> 5) : (v * 31) >> 5;
                h = uint16_t(v < 0 ? (0x8000 | -v) : v);
            }
            out[idx * 3 + c] = halfToFloat(h);
        }
    }
}

// BC6H texture -> picture. HDR values above 1 are clipped; shown through the sRGB curve.
QImage bc6Decode(const Buf& d, long long off, int w, int h, bool sgn)
{
    const int bw = (w + 3) / 4, bh = (h + 3) / 4;
    d.need(off + (long long)bw * bh * 16, "compressed pixel data");
    std::vector<uint32_t> px(size_t(w) * h);
    const bool linear = qEnvironmentVariableIsSet("PEP_BC6H_LINEAR"); // tests: plain 0..1 -> 0..255
    float blk[48];
    for (int by = 0; by < bh; ++by)
        for (int bx = 0; bx < bw; ++bx) {
            bc6Block(d.d + off + ((long long)by * bw + bx) * 16, sgn, blk);
            for (int y = 0; y < 4; ++y) {
                const int yy = by * 4 + y;
                if (yy >= h)
                    break;
                for (int x = 0; x < 4; ++x) {
                    const int xx = bx * 4 + x;
                    if (xx >= w)
                        continue;
                    int c8[3];
                    for (int c = 0; c < 3; ++c) {
                        const float v = std::clamp(blk[(y * 4 + x) * 3 + c], 0.f, 1.f);
                        c8[c] = linear ? int(v * 255.f)
                                       : int(std::lround((v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f) * 255.f));
                    }
                    px[size_t(yy) * w + xx] = argb(255, c8[0], c8[1], c8[2]);
                }
            }
        }
    return toImage(w, h, px);
}

QImage dds(const QByteArray& data, QString* fmt)
{
    const Buf d(data);
    if (d.n < 128 || !d.starts("DDS "))
        throw Fail("This is not a valid DDS file.");
    const int h = int(d.u32(12)), w = int(d.u32(16));
    checkSize(w, h);
    const uint32_t pfFlags = d.u32(80), bits = d.u32(88);
    const uint32_t rm = d.u32(92), gm = d.u32(96), bm = d.u32(100);
    uint32_t am = d.u32(104);
    long long off = 128;
    if (pfFlags & 4) {
        const QByteArray fcc = data.mid(84, 4);
        int f = 0;
        if (fcc == "DXT1")
            f = BC1;
        else if (fcc == "DXT2" || fcc == "DXT3")
            f = BC2;
        else if (fcc == "DXT4" || fcc == "DXT5")
            f = BC3;
        else if (fcc == "ATI1" || fcc == "BC4U")
            f = BC4;
        else if (fcc == "ATI2" || fcc == "BC5U")
            f = BC5;
        else if (fcc == "DX10") {
            d.need(148, "DX10 header");
            const uint32_t dx = d.u32(128);
            off = 148;
            if (dx >= 70 && dx <= 72)
                f = BC1;
            else if (dx >= 73 && dx <= 75)
                f = BC2;
            else if (dx >= 76 && dx <= 78)
                f = BC3;
            else if (dx >= 79 && dx <= 81)
                f = BC4;
            else if (dx >= 82 && dx <= 84)
                f = BC5;
            else if (dx == 87 || dx == 90 || dx == 91) {
                if (fmt) *fmt = "DDS (B8G8R8A8)";
                return ddsRaw(d, off, w, h, 32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000u, false);
            } else if (dx == 88 || dx == 92 || dx == 93) {
                if (fmt) *fmt = "DDS (B8G8R8X8)";
                return ddsRaw(d, off, w, h, 32, 0xFF0000, 0xFF00, 0xFF, 0, false);
            } else if (dx >= 27 && dx <= 29) {
                if (fmt) *fmt = "DDS (R8G8B8A8)";
                return ddsRaw(d, off, w, h, 32, 0xFF, 0xFF00, 0xFF0000, 0xFF000000u, false);
            } else if (dx >= 94 && dx <= 96) {
                if (fmt) *fmt = dx == 96 ? "DDS (BC6H signed HDR)" : "DDS (BC6H HDR)";
                return bc6Decode(d, off, w, h, dx == 96);
            } else if (dx >= 97 && dx <= 99) {
                if (fmt) *fmt = "DDS (BC7)";
                return toImage(w, h, blockDecode(d, off, w, h, 0, true));
            } else {
                throw Fail("This DDS pixel format (DXGI " + std::to_string(dx) + ") is not supported yet.");
            }
        } else {
            throw Fail("This DDS compression (" + fcc.toStdString() + ") is not supported yet.");
        }
        if (fmt)
            *fmt = QString("DDS (%1)").arg(dxtName(f));
        return toImage(w, h, blockDecode(d, off, w, h, f));
    }
    if (bits == 0 || bits > 32 || bits % 8 != 0)
        throw Fail("This uncompressed DDS bit depth is not supported.");
    const bool lum = (pfFlags & 0x20000) && !(pfFlags & 0x40);
    if (!(pfFlags & 0x1) && !(pfFlags & 0x2))
        am = 0;
    if (fmt)
        *fmt = QString("DDS (uncompressed %1-bit)").arg(bits);
    return ddsRaw(d, off, w, h, int(bits), rm, gm, bm, am, lum);
}

// ------------------------------------------------------------------ minimal baseline JPEG (raw channels, for BLP)

const int kZigZag[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
                         41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
                         30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

struct Huff {
    int maxCode[18] = {}, valPtr[17] = {}, minCode[17] = {};
    std::vector<uint8_t> vals;
    bool valid = false;
    Huff() = default;
    Huff(const uint8_t* counts, std::vector<uint8_t> v) : vals(std::move(v)), valid(true)
    {
        int code = 0, k = 0;
        for (int l = 1; l <= 16; ++l) {
            valPtr[l] = k;
            minCode[l] = code;
            code += counts[l - 1];
            k += counts[l - 1];
            maxCode[l] = counts[l - 1] > 0 ? code - 1 : -1;
            code <<= 1;
        }
        maxCode[17] = 0x7FFFFFFF;
    }
};

struct Comp {
    int id = 0, h = 1, v = 1, tq = 0, td = 0, ta = 0, pred = 0, blocksW = 0, blocksH = 0;
    std::vector<uint8_t> data;
};

struct Bits {
    const Buf& d;
    long long pos;
    int buf = 0, cnt = 0;
    bool marker = false;
    Bits(const Buf& b, long long p) : d(b), pos(p) {}
    int bit()
    {
        if (cnt == 0) {
            int b = 0;
            if (!marker && pos < d.n) {
                b = d.d[pos];
                if (b == 0xFF) {
                    const int nx = pos + 1 < d.n ? d.d[pos + 1] : 0;
                    if (nx == 0)
                        pos += 2;
                    else {
                        marker = true;
                        b = 0;
                    }
                } else {
                    ++pos;
                }
            }
            buf = b;
            cnt = 8;
        }
        --cnt;
        return (buf >> cnt) & 1;
    }
    int get(int n)
    {
        int v = 0;
        for (int i = 0; i < n; ++i)
            v = (v << 1) | bit();
        return v;
    }
    void restart()
    {
        cnt = 0;
        marker = false;
        while (pos + 1 < d.n && !(d.d[pos] == 0xFF && d.d[pos + 1] >= 0xD0 && d.d[pos + 1] <= 0xD7))
            ++pos;
        if (pos + 1 < d.n)
            pos += 2;
    }
};

int huffDecode(Bits& b, const Huff& h)
{
    int code = 0;
    for (int l = 1; l <= 16; ++l) {
        code = (code << 1) | b.bit();
        if (code <= h.maxCode[l]) {
            const size_t i = size_t(h.valPtr[l] + code - h.minCode[l]);
            return i < h.vals.size() ? h.vals[i] : 0;
        }
    }
    return 0;
}

int extend(int v, int t) { return t == 0 ? 0 : v < (1 << (t - 1)) ? v - (1 << t) + 1 : v; }

void idct(const int* coef, uint8_t* dst, int stride)
{
    static const auto cosTab = [] {
        std::array<double, 64> c{};
        for (int u = 0; u < 8; ++u)
            for (int x = 0; x < 8; ++x)
                c[size_t(u * 8 + x)] = (u == 0 ? std::sqrt(0.5) : 1.0) * std::cos((2 * x + 1) * u * 3.14159265358979323846 / 16) / 2;
        return c;
    }();
    double tmp[64];
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
            double s = 0;
            for (int u = 0; u < 8; ++u)
                s += cosTab[size_t(u * 8 + x)] * coef[y * 8 + u];
            tmp[y * 8 + x] = s;
        }
    for (int x = 0; x < 8; ++x)
        for (int y = 0; y < 8; ++y) {
            double s = 0;
            for (int v = 0; v < 8; ++v)
                s += cosTab[size_t(v * 8 + y)] * tmp[v * 8 + x];
            dst[y * stride + x] = uint8_t(std::clamp(int(std::lround(s + 128)), 0, 255));
        }
}

struct JpegState {
    std::array<std::array<int, 64>, 4> qt{};
    std::array<bool, 4> qtSet{};
    Huff dcT[4], acT[4];
};

void decodeBlock(Bits& bits, Comp& c, JpegState& st, int bx, int by)
{
    int coef[64] = {};
    const int* q = st.qt[size_t(c.tq)].data();
    const Huff& dc = st.dcT[c.td];
    const Huff& ac = st.acT[c.ta];
    if (!dc.valid || !ac.valid)
        throw Fail("The embedded JPEG data is missing Huffman tables.");
    const int t = huffDecode(bits, dc);
    c.pred += extend(bits.get(t), t);
    coef[0] = c.pred * q[0];
    for (int k = 1; k < 64;) {
        const int rs = huffDecode(bits, ac);
        const int r = rs >> 4, s = rs & 15;
        if (s == 0) {
            if (r == 15) {
                k += 16;
                continue;
            }
            break;
        }
        k += r;
        if (k > 63)
            break;
        coef[kZigZag[k]] = extend(bits.get(s), s) * q[k];
        ++k;
    }
    if (bx >= c.blocksW || by >= c.blocksH)
        return;
    const int stride = c.blocksW * 8;
    idct(coef, c.data.data() + size_t(by) * 8 * stride + size_t(bx) * 8, stride);
}

std::vector<std::vector<uint8_t>> jpegRaw(const QByteArray& data, int* outW, int* outH)
{
    const Buf d(data);
    if (d.n < 4 || d.d[0] != 0xFF || d.d[1] != 0xD8)
        throw Fail("The embedded JPEG data is damaged.");
    JpegState st;
    std::vector<Comp> comps;
    int w = 0, h = 0, restart = 0, hmax = 1, vmax = 1, mcusX = 0, mcusY = 0;
    long long pos = 2;
    bool done = false;
    while (!done && pos + 4 <= d.n) {
        if (d.d[pos] != 0xFF) {
            ++pos;
            continue;
        }
        const int m = d.d[pos + 1];
        if (m == 0xFF) {
            ++pos;
            continue;
        }
        if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) {
            pos += 2;
            continue;
        }
        if (m == 0xD9)
            break;
        const int len = d.u16be(pos + 2);
        long long seg = pos + 4;
        const long long end = pos + 2 + len;
        d.need(end, "JPEG segment");
        switch (m) {
        case 0xDB:
            while (seg < end) {
                const int pq = d.d[seg] >> 4, tq = d.d[seg] & 3;
                ++seg;
                for (int i = 0; i < 64; ++i) {
                    st.qt[size_t(tq)][size_t(i)] = pq == 0 ? d.d[seg] : d.u16be(seg);
                    seg += pq == 0 ? 1 : 2;
                }
                st.qtSet[size_t(tq)] = true;
            }
            break;
        case 0xC4:
            while (seg < end) {
                const int tc = d.d[seg] >> 4, th = d.d[seg] & 3;
                ++seg;
                uint8_t counts[16];
                memcpy(counts, d.d + seg, 16);
                seg += 16;
                int total = 0;
                for (uint8_t c : counts)
                    total += c;
                d.need(seg + total, "Huffman table");
                std::vector<uint8_t> vals(d.d + seg, d.d + seg + total);
                seg += total;
                (tc == 0 ? st.dcT : st.acT)[th] = Huff(counts, std::move(vals));
            }
            break;
        case 0xDD: restart = d.u16be(seg); break;
        case 0xC0:
        case 0xC1: {
            if (d.d[seg] != 8)
                throw Fail("Only 8-bit JPEG data is supported.");
            h = d.u16be(seg + 1);
            w = d.u16be(seg + 3);
            checkSize(w, h);
            const int nc = d.d[seg + 5];
            for (int i = 0; i < nc; ++i) {
                Comp c;
                c.id = d.d[seg + 6 + i * 3];
                c.h = std::max(1, d.d[seg + 7 + i * 3] >> 4);
                c.v = std::max(1, d.d[seg + 7 + i * 3] & 15);
                c.tq = d.d[seg + 8 + i * 3] & 3;
                hmax = std::max(hmax, c.h);
                vmax = std::max(vmax, c.v);
                comps.push_back(c);
            }
            mcusX = (w + 8 * hmax - 1) / (8 * hmax);
            mcusY = (h + 8 * vmax - 1) / (8 * vmax);
            for (Comp& c : comps) {
                c.blocksW = mcusX * c.h;
                c.blocksH = mcusY * c.v;
                c.data.assign(size_t(c.blocksW) * 8 * c.blocksH * 8, 0);
            }
            break;
        }
        case 0xC2: case 0xC3: case 0xC5: case 0xC6: case 0xC7: case 0xC9: case 0xCA: case 0xCB: case 0xCD: case 0xCE: case 0xCF:
            throw Fail("This kind of JPEG compression isn't supported inside BLP textures.");
        case 0xDA: {
            const int ns = d.d[seg];
            std::vector<Comp*> sc;
            for (int i = 0; i < ns; ++i) {
                const int id = d.d[seg + 1 + i * 2], tt = d.d[seg + 2 + i * 2];
                for (Comp& c : comps)
                    if (c.id == id) {
                        c.td = (tt >> 4) & 3;
                        c.ta = tt & 3;
                        sc.push_back(&c);
                    }
            }
            Bits bits(d, end);
            for (Comp* c : sc)
                c->pred = 0;
            const bool single = sc.size() == 1;
            int total = 0, perRow = 1;
            if (single) {
                const Comp& c = *sc[0];
                const int cw = (w * c.h + hmax - 1) / hmax, ch = (h * c.v + vmax - 1) / vmax;
                perRow = (cw + 7) / 8;
                total = perRow * ((ch + 7) / 8);
            } else {
                total = mcusX * mcusY;
            }
            for (int n = 0; n < total; ++n) {
                if (restart > 0 && n > 0 && n % restart == 0) {
                    bits.restart();
                    for (Comp* c : sc)
                        c->pred = 0;
                }
                if (single) {
                    decodeBlock(bits, *sc[0], st, n % perRow, n / perRow);
                } else {
                    const int mx = n % mcusX, my = n / mcusX;
                    for (Comp* c : sc)
                        for (int v = 0; v < c->v; ++v)
                            for (int hh = 0; hh < c->h; ++hh)
                                decodeBlock(bits, *c, st, mx * c->h + hh, my * c->v + v);
                }
            }
            pos = bits.pos;
            if (comps.size() == sc.size())
                done = true;
            continue;
        }
        default: break;
        }
        pos = end;
    }
    if (comps.empty() || w == 0)
        throw Fail("The embedded JPEG data is damaged.");
    std::vector<std::vector<uint8_t>> planes;
    for (const Comp& c : comps) {
        std::vector<uint8_t> p(size_t(w) * h);
        const int stride = c.blocksW * 8;
        for (int y = 0; y < h; ++y) {
            const int sy = y * c.v / vmax;
            for (int x = 0; x < w; ++x)
                p[size_t(y) * w + x] = c.data[size_t(sy) * stride + size_t(x * c.h / hmax)];
        }
        planes.push_back(std::move(p));
    }
    *outW = w;
    *outH = h;
    return planes;
}

// ------------------------------------------------------------------ BLP

std::vector<uint32_t> blpJpeg(const Buf& hdr, long long at, const Buf& d, long long off, long long len, bool alpha, int w, int h)
{
    hdr.need(at + 4, "JPEG header");
    const long long hs = hdr.u32(at);
    hdr.need(at + 4 + hs, "JPEG header");
    d.need(off + len, "JPEG data");
    QByteArray jpg(reinterpret_cast<const char*>(hdr.d + at + 4), int(hs));
    jpg.append(reinterpret_cast<const char*>(d.d + off), int(len));
    int jw = 0, jh = 0;
    const auto p = jpegRaw(jpg, &jw, &jh);
    std::vector<uint32_t> px(size_t(w) * h, 0xFF000000u);
    for (int y = 0; y < std::min(h, jh); ++y)
        for (int x = 0; x < std::min(w, jw); ++x) {
            const size_t i = size_t(y) * jw + x;
            const int b = p[0][i], g = p.size() >= 3 ? p[1][i] : b, r = p.size() >= 3 ? p[2][i] : b;
            const int a = alpha && p.size() >= 4 ? p[3][i] : 255;
            px[size_t(y) * w + x] = argb(a, r, g, b);
        }
    return px;
}

std::vector<uint32_t> blpPalettized(const Buf& hdr, long long palOff, const Buf& d, long long off, int alphaDepth, int w, int h)
{
    const long long n = (long long)w * h;
    uint32_t pal[256];
    int palAlpha[256];
    for (int i = 0; i < 256; ++i) {
        const long long q = palOff + i * 4;
        pal[i] = argb(0, hdr.d[q + 2], hdr.d[q + 1], hdr.d[q]);
        palAlpha[i] = hdr.d[q + 3];
    }
    d.need(off + n, "pixel data");
    const bool paletteAlpha = alphaDepth > 0 && off + n + (n * alphaDepth + 7) / 8 > d.n;
    std::vector<uint32_t> px(static_cast<size_t>(n));
    const long long ao = off + n;
    for (long long i = 0; i < n; ++i) {
        const int idx = d.d[off + i];
        int a = 255;
        if (paletteAlpha)
            a = palAlpha[idx];
        else
            switch (alphaDepth) {
            case 1: a = ((d.d[ao + i / 8] >> (i % 8)) & 1) ? 255 : 0; break;
            case 4: a = ((d.d[ao + i / 2] >> ((i & 1) * 4)) & 15) * 17; break;
            case 8: a = d.d[ao + i]; break;
            default: break;
            }
        px[size_t(i)] = pal[idx] | (uint32_t(a) << 24);
    }
    return px;
}

QImage blp(const QByteArray& data, const QString& path, QString* fmt)
{
    const Buf d(data);
    if (d.starts("BLP2")) {
        d.need(148, "header");
        const uint32_t type = d.u32(4);
        const int comp = d.d[8], alphaDepth = d.d[9], alphaType = d.d[10];
        const int w = int(d.u32(12)), h = int(d.u32(16));
        checkSize(w, h);
        const long long off = d.u32(20), len = d.u32(84);
        std::vector<uint32_t> px;
        if (type == 0) {
            px = blpJpeg(d, 148, d, off, len, alphaDepth > 0, w, h);
            if (fmt) *fmt = "BLP2 (JPEG)";
        } else if (comp == 1) {
            d.need(148 + 1024, "palette");
            px = blpPalettized(d, 148, d, off, alphaDepth, w, h);
            if (fmt) *fmt = "BLP2 (palettized)";
        } else if (comp == 2) {
            const int f = alphaType == 7 ? BC3 : (alphaType == 1 && alphaDepth > 1 ? BC2 : BC1);
            px = blockDecode(d, off, w, h, f);
            if (alphaDepth == 0)
                for (uint32_t& c : px)
                    c |= 0xFF000000u;
            if (fmt) *fmt = QString("BLP2 (%1)").arg(dxtName(f));
        } else if (comp == 3) {
            d.need(off + (long long)w * h * 4, "pixel data");
            px.resize(size_t(w) * h);
            for (size_t i = 0; i < px.size(); ++i) {
                const long long q = off + (long long)i * 4;
                px[i] = argb(alphaDepth == 0 ? 255 : d.d[q + 3], d.d[q + 2], d.d[q + 1], d.d[q]);
            }
            if (fmt) *fmt = "BLP2 (uncompressed)";
        } else {
            throw Fail("This BLP compression type is not supported.");
        }
        return toImage(w, h, px);
    }
    if (!d.starts("BLP1") && !d.starts("BLP0"))
        throw Fail("This is not a valid BLP file.");
    const bool blp0 = d.starts("BLP0");
    d.need(156, "header");
    const uint32_t comp = d.u32(4);
    const int alphaBits = int(d.u32(8));
    const int w = int(d.u32(12)), h = int(d.u32(16));
    checkSize(w, h);
    QByteArray mipData;
    long long mipOff = 0, mipLen = 0;
    if (blp0) {
        // BLP0 keeps each mipmap in its own file next to it: name.b00, name.b01, ...
        const QFileInfo fi(path);
        QFile mf(fi.absoluteDir().filePath(fi.completeBaseName() + ".b00"));
        if (!mf.open(QIODevice::ReadOnly))
            throw Fail("This BLP0 texture keeps its pixels in a separate .b00 file, which wasn't found next to it.");
        mipData = mf.readAll();
        mipLen = mipData.size();
    } else {
        mipData = data;
        mipOff = d.u32(28);
        mipLen = d.u32(92);
    }
    const Buf mip(mipData);
    std::vector<uint32_t> px;
    if (comp == 0) {
        px = blpJpeg(d, 156, mip, mipOff, mipLen, alphaBits > 0, w, h);
        if (fmt) *fmt = blp0 ? "BLP0 (JPEG)" : "BLP1 (JPEG)";
    } else if (comp == 1) {
        d.need(156 + 1024, "palette");
        px = blpPalettized(d, 156, mip, mipOff, alphaBits, w, h);
        if (fmt) *fmt = blp0 ? "BLP0 (palettized)" : "BLP1 (palettized)";
    } else {
        throw Fail("This BLP compression type is not supported.");
    }
    return toImage(w, h, px);
}

// ------------------------------------------------------------------ camera RAW (embedded preview)

const QStringList kRaw = {"cr2", "cr3", "crw", "nef", "nrw", "arw", "srf", "sr2", "dng", "orf", "rw2", "raf",
                          "pef", "srw", "erf", "kdc", "dcr", "mos", "mrw", "x3f", "3fr", "iiq", "rwl", "mef"};

bool jpegSize(const Buf& d, long long at, int* w, int* h)
{
    if (at + 4 > d.n || d.d[at] != 0xFF || d.d[at + 1] != 0xD8)
        return false;
    long long p = at + 2;
    for (int steps = 0; steps < 64 && p + 9 < d.n; ++steps) {
        if (d.d[p] != 0xFF)
            return false;
        const int m = d.d[p + 1];
        if (m == 0xFF) {
            ++p;
            continue;
        }
        if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
            *h = d.u16be(p + 5);
            *w = d.u16be(p + 7);
            const int nc = d.d[p + 9];
            return *w >= 16 && *h >= 16 && *w <= 30000 && *h <= 30000 && (nc == 1 || nc == 3);
        }
        if ((m >= 0xC3 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) || m == 0xD9 || m == 0xDA || m == 0xD8 || m < 0xC0)
            return false;
        const int len = d.u16be(p + 2);
        if (len < 2)
            return false;
        p += 2 + len;
    }
    return false;
}

int tiffOrientation(const Buf& d)
{
    long long start = -1;
    if (d.n > 8 && ((d.d[0] == 'I' && d.d[1] == 'I') || (d.d[0] == 'M' && d.d[1] == 'M'))) {
        start = 0;
    } else {
        const long long lim = std::min<long long>(d.n - 8, 1 << 20);
        for (long long i = 0; i < lim; ++i)
            if ((d.d[i] == 'I' && d.d[i + 1] == 'I' && d.d[i + 2] == 0x2A && d.d[i + 3] == 0) ||
                (d.d[i] == 'M' && d.d[i + 1] == 'M' && d.d[i + 2] == 0 && d.d[i + 3] == 0x2A)) {
                start = i;
                break;
            }
    }
    if (start < 0)
        return 1;
    const bool le = d.d[start] == 'I';
    auto u16 = [&](long long p) { return le ? d.u16(p) : d.u16be(p); };
    auto u32 = [&](long long p) { return le ? d.u32(p) : d.u32be(p); };
    const long long ifd = u32(start + 4);
    if (ifd <= 0 || start + ifd + 2 > d.n)
        return 1;
    const int count = u16(start + ifd);
    for (int i = 0; i < count && i < 1000; ++i) {
        const long long e = start + ifd + 2 + i * 12;
        if (e + 12 > d.n)
            break;
        if (u16(e) == 0x0112)
            return u16(e + 8);
    }
    return 1;
}

QImage rawPreview(const QByteArray& data, const QString& ext, QString* fmt)
{
    const Buf d(data);
    long long best = -1;
    long long bestArea = 0;
    int bw = 0, bh = 0;
    if (d.starts("FUJIFILMCCD-RAW") && d.n > 92) {
        const long long off = d.u32be(84);
        if (off > 0 && off < d.n && jpegSize(d, off, &bw, &bh))
            best = off;
    }
    if (best < 0)
        for (long long i = 0; i + 4 < d.n; ++i) {
            if (d.d[i] != 0xFF || d.d[i + 1] != 0xD8 || d.d[i + 2] != 0xFF)
                continue;
            int w = 0, h = 0;
            if (!jpegSize(d, i, &w, &h))
                continue;
            if ((long long)w * h > bestArea) {
                bestArea = (long long)w * h;
                best = i;
            }
        }
    if (best < 0)
        return {};
    QByteArray jpg = data.mid(int(best));
    QBuffer b(&jpg);
    b.open(QIODevice::ReadOnly);
    QImageReader r(&b, "jpeg");
    QImage img = r.read();
    if (img.isNull())
        return {};
    QTransform t;
    switch (tiffOrientation(d)) {
    case 2: img = img.mirrored(true, false); break;
    case 3: t.rotate(180); break;
    case 4: img = img.mirrored(false, true); break;
    case 5: img = img.mirrored(true, false); t.rotate(270); break;
    case 6: t.rotate(90); break;
    case 7: img = img.mirrored(true, false); t.rotate(90); break;
    case 8: t.rotate(270); break;
    default: break;
    }
    if (!t.isIdentity())
        img = img.transformed(t);
    if (fmt)
        *fmt = QString("%1 RAW, camera preview").arg(ext.toUpper());
    return img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

// ------------------------------------------------------------------ bundled codecs (Windows)

#ifdef _WIN32
QString codecsDir() { return QDir(QCoreApplication::applicationDirPath()).filePath("codecs"); }

HMODULE loadCodec(const QString& pattern)
{
    const QDir dir(codecsDir());
    const QStringList found = dir.entryList({pattern}, QDir::Files);
    if (found.isEmpty())
        return nullptr;
    const QString full = QDir::toNativeSeparators(dir.filePath(found.first()));
    return LoadLibraryExW(reinterpret_cast<LPCWSTR>(full.utf16()), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
}

struct HeifError {
    int code;
    int subcode;
    const char* message;
};

struct Heif {
    bool tried = false, ok = false;
    void* (*alloc)() = nullptr;
    HeifError (*readMem)(void*, const void*, size_t, const void*) = nullptr;
    HeifError (*primary)(void*, void**) = nullptr;
    int (*hasAlpha)(const void*) = nullptr;
    HeifError (*decode)(const void*, void**, int, int, const void*) = nullptr;
    const uint8_t* (*plane)(const void*, int, int*) = nullptr;
    int (*width)(const void*, int) = nullptr;
    int (*height)(const void*, int) = nullptr;
    void (*imgRelease)(const void*) = nullptr;
    void (*handleRelease)(const void*) = nullptr;
    void (*ctxFree)(void*) = nullptr;
};

template <typename F>
bool resolve(HMODULE lib, F& fn, const char* name)
{
    fn = reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(lib, name)));
    return fn != nullptr;
}

Heif& heif()
{
    static Heif h;
    static std::mutex m;
    std::lock_guard<std::mutex> lock(m);
    if (h.tried)
        return h;
    h.tried = true;
    HMODULE lib = loadCodec("libheif*.dll");
    if (!lib)
        return h;
    HeifError (*init)(void*) = nullptr;
    if (resolve(lib, init, "heif_init"))
        init(nullptr);
    h.ok = resolve(lib, h.alloc, "heif_context_alloc") && resolve(lib, h.readMem, "heif_context_read_from_memory") &&
           resolve(lib, h.primary, "heif_context_get_primary_image_handle") &&
           resolve(lib, h.hasAlpha, "heif_image_handle_has_alpha_channel") && resolve(lib, h.decode, "heif_decode_image") &&
           resolve(lib, h.plane, "heif_image_get_plane_readonly") && resolve(lib, h.width, "heif_image_get_width") &&
           resolve(lib, h.height, "heif_image_get_height") && resolve(lib, h.imgRelease, "heif_image_release") &&
           resolve(lib, h.handleRelease, "heif_image_handle_release") && resolve(lib, h.ctxFree, "heif_context_free");
    return h;
}

QImage decodeHeif(const QByteArray& data, QString* why)
{
    Heif& h = heif();
    if (!h.ok)
        return {};
    void* ctx = h.alloc();
    void* handle = nullptr;
    void* img = nullptr;
    QImage out;
    HeifError e = h.readMem(ctx, data.constData(), size_t(data.size()), nullptr);
    if (e.code == 0)
        e = h.primary(ctx, &handle);
    if (e.code == 0) {
        const bool alpha = h.hasAlpha(handle) != 0;
        e = h.decode(handle, &img, 1, alpha ? 11 : 10, nullptr);
        if (e.code == 0) {
            int stride = 0;
            const uint8_t* p = h.plane(img, 10, &stride);
            const int w = h.width(img, 10), ht = h.height(img, 10);
            if (p && w > 0 && ht > 0) {
                out = QImage(w, ht, QImage::Format_ARGB32);
                const int bpp = alpha ? 4 : 3;
                for (int y = 0; y < ht; ++y) {
                    const uint8_t* row = p + size_t(y) * stride;
                    QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
                    for (int x = 0; x < w; ++x)
                        o[x] = qRgba(row[x * bpp], row[x * bpp + 1], row[x * bpp + 2], alpha ? row[x * bpp + 3] : 255);
                }
            }
        }
    }
    if (e.code != 0 && why && e.message)
        *why = QString::fromUtf8(e.message);
    if (img)
        h.imgRelease(img);
    if (handle)
        h.handleRelease(handle);
    h.ctxFree(ctx);
    return out.isNull() ? out : out.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

struct Vips {
    bool tried = false, ok = false;
    void* (*newFromBuffer)(const void*, size_t, const char*, ...) = nullptr;
    int (*colourspace)(void*, void**, int, ...) = nullptr;
    int (*cast)(void*, void**, int, ...) = nullptr;
    int (*width)(const void*) = nullptr;
    int (*height)(const void*) = nullptr;
    int (*bands)(const void*) = nullptr;
    int (*format)(const void*) = nullptr;
    void* (*writeToMemory)(void*, size_t*) = nullptr;
    void (*gFree)(void*) = nullptr;
    void (*unref)(void*) = nullptr;
    const char* (*errorBuffer)() = nullptr;
    void (*errorClear)() = nullptr;
};

Vips& vips()
{
    static Vips v;
    static std::mutex m;
    std::lock_guard<std::mutex> lock(m);
    if (v.tried)
        return v;
    v.tried = true;
    HMODULE lib = loadCodec("libvips*.dll");
    if (!lib)
        return v;
    int (*init)(const char*) = nullptr;
    v.ok = resolve(lib, init, "vips_init") && resolve(lib, v.newFromBuffer, "vips_image_new_from_buffer") &&
           resolve(lib, v.colourspace, "vips_colourspace") && resolve(lib, v.cast, "vips_cast") &&
           resolve(lib, v.width, "vips_image_get_width") && resolve(lib, v.height, "vips_image_get_height") &&
           resolve(lib, v.bands, "vips_image_get_bands") && resolve(lib, v.format, "vips_image_get_format") &&
           resolve(lib, v.writeToMemory, "vips_image_write_to_memory") && resolve(lib, v.gFree, "g_free") &&
           resolve(lib, v.unref, "g_object_unref") && resolve(lib, v.errorBuffer, "vips_error_buffer") &&
           resolve(lib, v.errorClear, "vips_error_clear");
    if (v.ok && init("PhotoEditorPlus") != 0)
        v.ok = false;
    return v;
}

QImage decodeVips(const QByteArray& data, QString* why)
{
    Vips& v = vips();
    if (!v.ok)
        return {};
    void* img = v.newFromBuffer(data.constData(), size_t(data.size()), "", nullptr);
    void* srgb = nullptr;
    void* u8 = nullptr;
    void* mem = nullptr;
    QImage out;
    auto err = [&] {
        if (why)
            *why = QString::fromUtf8(v.errorBuffer());
        v.errorClear();
    };
    if (!img) {
        err();
        return {};
    }
    if (v.colourspace(img, &srgb, 22 /* sRGB */, nullptr) != 0) {
        err();
    } else {
        void* src = srgb;
        bool good = true;
        if (v.format(srgb) != 0) {
            if (v.cast(srgb, &u8, 0, nullptr) != 0) {
                err();
                good = false;
            }
            src = u8;
        }
        if (good) {
            const int w = v.width(src), h = v.height(src), bands = v.bands(src);
            size_t size = 0;
            mem = v.writeToMemory(src, &size);
            if (mem && bands >= 1 && w > 0 && h > 0 && size >= size_t(w) * h * bands) {
                const uint8_t* raw = static_cast<const uint8_t*>(mem);
                out = QImage(w, h, QImage::Format_ARGB32);
                for (int y = 0; y < h; ++y) {
                    QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
                    for (int x = 0; x < w; ++x) {
                        const uint8_t* q = raw + (size_t(y) * w + x) * bands;
                        const int r = q[0], g = bands >= 3 ? q[1] : r, b = bands >= 3 ? q[2] : r;
                        const int a = bands == 4 ? q[3] : bands == 2 ? q[1] : 255;
                        o[x] = qRgba(r, g, b, a);
                    }
                }
            } else if (!mem) {
                err();
            }
        }
    }
    if (mem)
        v.gFree(mem);
    if (u8)
        v.unref(u8);
    if (srgb)
        v.unref(srgb);
    v.unref(img);
    return out.isNull() ? out : out.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}
#endif

QString brand(const QByteArray& d)
{
    if (d.size() < 12 || d.mid(4, 4) != "ftyp")
        return {};
    return QString::fromLatin1(d.mid(8, 4));
}

QImage svg(const QString& path, QString* why)
{
    QSvgRenderer r(path);
    if (!r.isValid()) {
        if (why)
            *why = "The SVG file could not be read.";
        return {};
    }
    QSize sz = r.defaultSize();
    if (sz.isEmpty())
        sz = QSize(1024, 1024);
    // Tiny icons are scaled up so they are useful to edit.
    if (std::max(sz.width(), sz.height()) < 512)
        sz = sz.scaled(1024, 1024, Qt::KeepAspectRatio);
    QImage img(sz, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    r.render(&p);
    return img;
}

} // namespace

QStringList rawSuffixes() { return kRaw; }
bool isRaw(const QString& suffix) { return kRaw.contains(suffix.toLower()); }

QStringList readableSuffixes()
{
    QStringList s = {"tga", "icb", "vda", "vst", "dds", "blp", "heic", "heif", "avif", "jxl", "jxr", "wdp", "hdp", "svg", "svgz"};
    s << kRaw;
    if (Pdf::available())
        s << "pdf" << "ai";
    s << Jpeg2000::suffixes();
    s << HdrFormats::suffixes(); // OpenEXR, Radiance, PFM (32-bit documents)
    return s;
}

bool handles(const QString& suffix) { return readableSuffixes().contains(suffix.toLower()); }

QImage decodeTga(const QByteArray& d, QString* why, QString* format)
{
    try {
        return tga(d, format);
    } catch (const std::exception& e) {
        if (why) *why = QString::fromStdString(e.what());
        return {};
    }
}

QImage decodeDds(const QByteArray& d, QString* why, QString* format)
{
    try {
        return dds(d, format);
    } catch (const std::exception& e) {
        if (why) *why = QString::fromStdString(e.what());
        return {};
    }
}

QImage decodeBlp(const QByteArray& d, const QString& path, QString* why, QString* format)
{
    try {
        return blp(d, path, format);
    } catch (const std::exception& e) {
        if (why) *why = QString::fromStdString(e.what());
        return {};
    }
}

QImage readWic(const QString& path, QString* why)
{
#ifdef _WIN32
    QImage out;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IWICImagingFactory* factory = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr))
        hr = factory->CreateDecoderFromFilename(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()), nullptr,
                                                GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
    if (SUCCEEDED(hr))
        hr = decoder->GetFrame(0, &frame);
    if (SUCCEEDED(hr))
        hr = factory->CreateFormatConverter(&conv);
    if (SUCCEEDED(hr))
        hr = conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
    UINT w = 0, h = 0;
    if (SUCCEEDED(hr))
        hr = conv->GetSize(&w, &h);
    if (SUCCEEDED(hr) && w > 0 && h > 0 && (long long)w * h < 400000000LL) {
        out = QImage(int(w), int(h), QImage::Format_ARGB32_Premultiplied);
        hr = conv->CopyPixels(nullptr, UINT(out.bytesPerLine()), UINT(out.sizeInBytes()), out.bits());
        if (FAILED(hr))
            out = QImage();
    }
    if (conv) conv->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (factory) factory->Release();
    if (SUCCEEDED(co))
        CoUninitialize();
    if (out.isNull() && why)
        *why = "Windows could not decode this file (a codec extension from the Microsoft Store may be needed).";
    return out;
#else
    Q_UNUSED(path);
    if (why)
        *why = "This format needs Windows' own decoders.";
    return {};
#endif
}

QImage read(const QString& path, QString* why, QString* format)
{
    const QString ext = QFileInfo(path).suffix().toLower();
    if (HdrFormats::handles(ext)) {
        if (format) *format = ext.toUpper();
        return HdrFormats::fromLinearStraight(HdrFormats::read(path, why));
    }
    if (Jpeg2000::handles(ext)) {
        if (format) *format = "JPEG 2000";
        return Jpeg2000::read(path, why);
    }
    if (ext == "svg" || ext == "svgz") {
        if (format) *format = "SVG";
        return svg(path, why);
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (why) *why = f.errorString();
        return {};
    }
    const QByteArray data = f.readAll();
    f.close();
    QString err;
    QImage img;
    if (ext == "pdf" || ext == "ai") {
        // Without asking (batches, placed files): the first page. MainWindow::openFile has a window for it.
        Pdf::Result r = Pdf::Broken;
        if (const auto p = Pdf::open(data, {}, &r))
            img = p->render(0, 300);
        if (img.isNull())
            err = r == Pdf::NeedsPassword ? "The PDF is protected by a password." : "This PDF can't be read.";
        if (format)
            *format = "PDF";
    } else if (ext == "tga" || ext == "icb" || ext == "vda" || ext == "vst")
        img = decodeTga(data, &err, format);
    else if (ext == "dds" || data.startsWith("DDS "))
        img = decodeDds(data, &err, format);
    else if (ext == "blp" || data.startsWith("BLP"))
        img = decodeBlp(data, path, &err, format);
    else if (isRaw(ext)) {
        // Full RAW decode first (LibRaw); the camera's embedded preview is the fallback.
        if (qEnvironmentVariableIsEmpty("PEP_RAW_PREVIEW_ONLY"))
            img = RawDecode::decode(data, &err, format);
        if (img.isNull()) {
            const QString rawWhy = err;
            err.clear();
            try {
                img = rawPreview(data, ext, format);
            } catch (const std::exception& e) {
                err = QString::fromStdString(e.what());
            }
            if (img.isNull() && !rawWhy.isEmpty())
                err = rawWhy;
        }
    }
#ifdef _WIN32
    if (img.isNull()) {
        const QString b = brand(data);
        if (b == "heic" || b == "heix" || b == "hevc" || b == "hevx" || b == "heim" || b == "heis" || b == "mif1" || b == "msf1") {
            img = decodeHeif(data, &err);
            if (!img.isNull() && format) *format = "HEIF (bundled libheif)";
        }
        if (img.isNull() && (b == "avif" || b == "avis" || ext == "avif" || ext == "heic" || ext == "heif" || ext == "webp")) {
            img = decodeVips(data, &err);
            if (!img.isNull() && format) *format = ext.toUpper() + " (bundled decoder)";
        }
    }
#endif
    if (img.isNull() && (ext == "jxl" || ext == "avif")) {
        QString ffWhy;
        img = BoxFormats::decode(data, ext, &ffWhy);
        if (!img.isNull() && format)
            *format = ext == "jxl" ? "JPEG XL" : "AVIF";
        if (img.isNull() && ext == "jxl")
            err = ffWhy.isEmpty() ? QString("This JPEG XL file could not be read.") : ffWhy;
    }
    if (img.isNull()) {
        QString wicWhy;
        img = readWic(path, &wicWhy);
        if (!img.isNull() && format)
            *format = ext.toUpper() + " (Windows decoder)";
        if (img.isNull() && err.isEmpty())
            err = wicWhy;
    }
    if (img.isNull() && isRaw(ext) && err.isEmpty())
        err = "This RAW file has no embedded preview this app can open. Installing \"Raw Image Extension\" from the Microsoft Store lets Windows decode it.";
    if (img.isNull() && why)
        *why = err.isEmpty() ? QString("This file could not be read.") : err;
    return img;
}

QImage thumbnail(const QString& path, QSize box)
{
    const QString ext = QFileInfo(path).suffix().toLower();
    QImage img;
    if (ext == "pdf" || ext == "ai") {
        QFile f(path);
        if (f.open(QIODevice::ReadOnly) && f.size() < (100 << 20))
            if (const auto p = Pdf::open(f.readAll(), {}, nullptr)) {
                const QSizeF s = p->size(0);
                img = p->render(0, 72 * std::min(box.width() / std::max(1.0, s.width()), box.height() / std::max(1.0, s.height())));
            }
    } else if (LayeredFiles::handles(path)) {
        img = LayeredFiles::preview(path);
    } else if (Jpeg2000::handles(ext)) {
        img = Jpeg2000::read(path, nullptr, nullptr, std::max(box.width(), box.height()));
    } else if (isRaw(ext)) {
        QFile f(path);
        if (f.open(QIODevice::ReadOnly))
            img = rawPreview(f.readAll(), ext, nullptr);
    } else {
        QImageReader r(path);
        r.setAutoTransform(true);
        QSize s = r.size();
        if (s.isValid())
            r.setScaledSize(s.scaled(s.width() < s.height() ? box.transposed() : box, Qt::KeepAspectRatio));
        img = r.read();
    }
    return img.isNull() ? img : img.scaled(box, Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

} // namespace ExtraFormats
