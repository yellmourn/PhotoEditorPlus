#include "PsdFormat.h"

#include "PixelArt.h"
#include "HighBit.h"
#include "LiveFilter.h"
#include <QBuffer>
#include "Channels.h"
#include "ColorProfiles.h"
#include "Slices.h"
#include "SmartObject.h"
#include "VectorPath.h"
#include <QHash>
#include <QCryptographicHash>
#include <QFileInfo>
#include <functional>
#include <QSet>
#include <QDir>
#include "Adjustments.h"
#include "LayerStyle.h"
#include "PsdDescriptor.h"
#include "PsdKeep.h"
#include "PsdNative.h"

#include "TextEngine.h"
#include "WarpMesh.h"
#include "model/Model3d.h"
#include "tools/TextTool.h"

#include <QJsonDocument>

#include "Compositor.h"
#include "Document.h"
#include "Layer.h"

#include <QFile>
#include <QSaveFile>
#include <QtEndian>

#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

// Format reference: Adobe Photoshop File Formats Specification.
// Supports PSD and PSB; RGB, Grayscale, CMYK, Indexed, Bitmap and Duotone
// colour modes; 1, 8, 16 and 32 bits per channel; raw, RLE and ZIP data;
// layer groups, masks, clipping, opacity, fill opacity and blend modes.

namespace {

struct ParseError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// ----------------------------------------------------------------- reading helpers
class Reader
{
public:
    Reader(const uchar* data, qint64 size) : m_data(data), m_size(size) {}

    qint64 pos() const { return m_pos; }
    qint64 size() const { return m_size; }
    void seek(qint64 p)
    {
        if (p < 0 || p > m_size)
            throw ParseError("The file is truncated or damaged.");
        m_pos = p;
    }
    void skip(qint64 n) { seek(m_pos + n); }
    bool atEnd() const { return m_pos >= m_size; }
    const uchar* ptr(qint64 n)
    {
        if (n < 0 || m_pos + n > m_size)
            throw ParseError("The file is truncated or damaged.");
        const uchar* p = m_data + m_pos;
        m_pos += n;
        return p;
    }
    quint8 u8() { return *ptr(1); }
    quint16 u16() { return qFromBigEndian<quint16>(ptr(2)); }
    qint16 i16() { return qFromBigEndian<qint16>(ptr(2)); }
    quint32 u32() { return qFromBigEndian<quint32>(ptr(4)); }
    qint32 i32() { return qFromBigEndian<qint32>(ptr(4)); }
    quint64 u64() { return qFromBigEndian<quint64>(ptr(8)); }
    QByteArray bytes(qint64 n) { return QByteArray(reinterpret_cast<const char*>(ptr(n)), int(n)); }
    bool peekSignature() const
    {
        if (m_pos + 4 > m_size)
            return false;
        return std::memcmp(m_data + m_pos, "8BIM", 4) == 0 || std::memcmp(m_data + m_pos, "8B64", 4) == 0;
    }

private:
    const uchar* m_data;
    qint64 m_size;
    qint64 m_pos = 0;
};

struct Header {
    int version = 1;
    int channels = 0;
    int width = 0, height = 0;
    int depth = 8;
    int mode = 3;
};

enum PsdMode { Bitmap = 0, Grayscale = 1, Indexed = 2, RGB = 3, CMYK = 4, Multichannel = 7, Duotone = 8, Lab = 9 };

bool isBigKey(const QByteArray& key)
{
    static const char* keys[] = {"LMsk", "Lr16", "Lr32", "Layr", "Mt16", "Mt32", "Mtrn", "Alph",
                                 "FMsk", "lnk2", "FEid", "FXid", "PxSD", "cinf", "lnk3", "lnkE", "pths", "extd", "extn", "FELS", "artd"};
    for (const char* k : keys)
        if (key == k)
            return true;
    return false;
}

// PackBits decompression of one row.
void unpackBits(const uchar* src, qint64 srcLen, uchar* dst, qint64 dstLen)
{
    qint64 i = 0, o = 0;
    while (i < srcLen && o < dstLen) {
        const int n = qint8(src[i++]);
        if (n >= 0) {
            const qint64 count = std::min<qint64>(n + 1, std::min(dstLen - o, srcLen - i));
            std::memcpy(dst + o, src + i, size_t(count));
            i += n + 1;
            o += count;
        } else if (n != -128) {
            if (i >= srcLen)
                break;
            const qint64 count = std::min<qint64>(1 - n, dstLen - o);
            std::memset(dst + o, src[i++], size_t(count));
            o += count;
        }
    }
}

QByteArray inflate(const uchar* src, qint64 len, qint64 expected)
{
    // qUncompress expects a 4-byte big-endian length before a zlib stream.
    QByteArray in;
    in.resize(int(len + 4));
    qToBigEndian<quint32>(quint32(expected), reinterpret_cast<uchar*>(in.data()));
    std::memcpy(in.data() + 4, src, size_t(len));
    return qUncompress(in);
}

// Decodes one channel plane into 8-bit samples (rows*cols bytes).
// Returns false if the data is unusable.
bool decodePlane(Reader& r, int compression, int cols, int rows, int depth, int version,
                 qint64 dataEnd, std::vector<uchar>& out, const quint32* rowCounts = nullptr,
                 std::vector<float>* outF = nullptr, bool colorData = true)
{
    const qint64 bytesPerRow = depth == 1 ? (cols + 7) / 8 : qint64(cols) * (depth / 8);
    const qint64 rawSize = bytesPerRow * rows;
    std::vector<uchar> raw(size_t(rawSize), 0);

    if (compression == 0) {
        const qint64 n = std::min(rawSize, dataEnd - r.pos());
        if (n > 0)
            std::memcpy(raw.data(), r.ptr(n), size_t(n));
    } else if (compression == 1) {
        std::vector<quint32> counts;
        if (!rowCounts) {
            counts.resize(size_t(rows));
            for (int y = 0; y < rows; ++y)
                counts[size_t(y)] = version == 2 ? r.u32() : r.u16();
            rowCounts = counts.data();
        }
        for (int y = 0; y < rows; ++y) {
            const qint64 n = rowCounts[y];
            const uchar* src = r.ptr(n);
            unpackBits(src, n, raw.data() + y * bytesPerRow, bytesPerRow);
        }
    } else if (compression == 2 || compression == 3) {
        const qint64 n = dataEnd - r.pos();
        if (n <= 0)
            return false;
        QByteArray d = inflate(r.ptr(n), n, rawSize);
        if (d.size() < rawSize)
            return false;
        std::memcpy(raw.data(), d.constData(), size_t(rawSize));
        if (compression == 3) {
            // Undo the delta "prediction" filter.
            for (int y = 0; y < rows; ++y) {
                uchar* row = raw.data() + y * bytesPerRow;
                if (depth == 8) {
                    for (qint64 x = 1; x < bytesPerRow; ++x)
                        row[x] = uchar(row[x] + row[x - 1]);
                } else if (depth == 16) {
                    quint16 prev = 0;
                    for (int x = 0; x < cols; ++x) {
                        quint16 v = qFromBigEndian<quint16>(row + x * 2);
                        v = quint16(v + prev);
                        qToBigEndian<quint16>(v, row + x * 2);
                        prev = v;
                    }
                } else if (depth == 32) {
                    for (qint64 x = 1; x < bytesPerRow; ++x)
                        row[x] = uchar(row[x] + row[x - 1]);
                    // Bytes are stored planar (all byte 0s, then byte 1s, ...).
                    std::vector<uchar> tmp(row, row + bytesPerRow);
                    for (int x = 0; x < cols; ++x)
                        for (int b = 0; b < 4; ++b)
                            row[x * 4 + b] = tmp[size_t(b * cols + x)];
                }
            }
        }
    } else {
        return false;
    }

    // Deep copy (16 and 32-bit files) for deep editing: 16-bit values scaled to 0..1, 32-bit colours
    // turned from linear light into our gamma-encoded floats (may go above 1.0).
    if (outF && (depth == 16 || depth == 32)) {
        outF->assign(size_t(qint64(cols) * rows), 0.f);
        for (int y = 0; y < rows; ++y) {
            const uchar* row = raw.data() + y * bytesPerRow;
            float* o = outF->data() + qint64(y) * cols;
            for (int x = 0; x < cols; ++x) {
                if (depth == 16) {
                    o[x] = qFromBigEndian<quint16>(row + x * 2) / 65535.f;
                } else {
                    const quint32 bits = qFromBigEndian<quint32>(row + x * 4);
                    float f;
                    std::memcpy(&f, &bits, 4);
                    if (!std::isfinite(f))
                        f = 0.f;
                    o[x] = colorData ? HighBit::fromLinear(f) : std::clamp(f, 0.f, 1.f);
                }
            }
        }
    }
    // Convert to 8-bit.
    out.assign(size_t(qint64(cols) * rows), 0);
    for (int y = 0; y < rows; ++y) {
        const uchar* row = raw.data() + y * bytesPerRow;
        uchar* o = out.data() + qint64(y) * cols;
        switch (depth) {
        case 1:
            for (int x = 0; x < cols; ++x)
                o[x] = (row[x / 8] & (0x80 >> (x % 8))) ? 0 : 255; // 1 = black
            break;
        case 8:
            std::memcpy(o, row, size_t(cols));
            break;
        case 16:
            for (int x = 0; x < cols; ++x)
                o[x] = uchar((qFromBigEndian<quint16>(row + x * 2) * 255 + 32767) / 65535);
            break;
        case 32:
            for (int x = 0; x < cols; ++x) {
                const quint32 bits = qFromBigEndian<quint32>(row + x * 4);
                float f;
                std::memcpy(&f, &bits, 4);
                f = std::isfinite(f) ? std::clamp(f, 0.f, 1.f) : 0.f;
                o[x] = uchar(std::lround((colorData ? std::pow(f, 1.f / 2.2f) : f) * 255.f)); // linear to display
            }
            break;
        }
    }
    return true;
}

struct ChannelInfo {
    int id;
    qint64 length;
};

thread_local bool t_savedElsewhere = false; // another program saved the file last
bool s_ignoreOwn = false; // see Psd::setIgnoreOwnData

struct LayerRecord {
    QRect rect;
    std::vector<ChannelInfo> channels;
    std::vector<std::vector<float>> planesF; // 16/32-bit files: the colour and transparency planes, deep (0..1, 32-bit may exceed 1)
    QByteArray blendKey = "norm";
    int opacity = 255;
    bool clipped = false;
    int flags = 0;
    QString name;
    int sectionType = 0;    // 1/2 group start (open/closed), 3 group end marker
    QByteArray sectionBlend;
    int fillOpacity = 255;
    QRect maskRect;
    int maskDefault = 0;
    QByteArray blendRanges; // Blend If: grey then each channel, source and destination ranges
    int maskFlags = 0;
    QStringList unsupported;
    QByteArray typeData;    // Photoshop type layer block (TySh)
    QByteArray ownTypeData; // our own type layer data (pepT, JSON)
    QByteArray adjKey, adjData;   // adjustment layer block
    QByteArray fillKey, fillData; // fill layer block (SoCo / GdFl / PtFl)
    QByteArray lfx2;              // layer effects (lmfx when the file has it)
    bool haveLmfx = false;
    QByteArray ownLayerJson;      // our own block (pepL): adjustment, fill, style
    int colorLabel = 0;           // lclr block
    QByteArray soLd, plLd;        // smart object placement
    QByteArray artboard;          // artb / artd / abdd descriptor
    QByteArray vmsk, vscg, vstk;  // vector mask, shape fill, shape stroke
    std::vector<std::vector<uchar>> planes; // decoded, same order as channels
    bool hasRealMask = false;     // the painted mask is stored apart from the drawn vector mask
    QRect realMaskRect;
    int realMaskDefault = 0, realMaskFlags = 0;
    int maskDensity = 255, vectorDensity = 255;
    double maskFeather = 0, vectorFeather = 0;
    quint32 locks = 0;            // lspf block
    std::vector<PsdKeep::Block> blocks; // every block as it was, for saving it back
    QByteArray shmd;              // metadata items (Photoshop frame animation states: mlst)
};

// Blend If ranges in a PSD: grey, then each colour channel; for each a source (this layer) and a
// destination (underneath) range of 4 bytes: black low, black high, white low, white high.
void readBlendRanges(const QByteArray& b, Layer& layer)
{
    for (int c = 0; c < 4; ++c) {
        const int at = c * 8;
        if (at + 8 > b.size())
            break;
        for (int k = 0; k < 4; ++k) {
            layer.blendThis[size_t(c)][size_t(k)] = uchar(b[at + k]);
            layer.blendUnder[size_t(c)][size_t(k)] = uchar(b[at + 4 + k]);
        }
    }
}

QByteArray writeBlendRanges(const Layer& layer)
{
    QByteArray b;
    for (int c = 0; c < 5; ++c) {
        // The fifth (alpha / extra channel) range is always open.
        const Layer::BlendRange open{{0, 0, 255, 255}};
        const Layer::BlendRange& t = c < 4 ? layer.blendThis[size_t(c)] : open;
        const Layer::BlendRange& u = c < 4 ? layer.blendUnder[size_t(c)] : open;
        for (uchar v : t)
            b.append(char(v));
        for (uchar v : u)
            b.append(char(v));
    }
    return b;
}

struct Context {
    Header h;
    std::vector<QRgb> palette; // indexed mode
    double dpi = 72.0;
    QStringList warnings;
    std::shared_ptr<const ColorProfiles::Cmyk> cmyk; // CMYK files: the file's profile (or the working CMYK)
};

QRgb pixelFromChannels(const Context& ctx, const uchar* c0, const uchar* c1, const uchar* c2,
                       const uchar* c3, size_t i)
{
    switch (ctx.h.mode) {
    case Grayscale:
    case Duotone:
    case Bitmap:
    case Multichannel: {
        const int g = c0 ? c0[i] : 0;
        return qRgb(g, g, g);
    }
    case Indexed: {
        const int idx = c0 ? c0[i] : 0;
        return idx < int(ctx.palette.size()) ? ctx.palette[size_t(idx)] : qRgb(0, 0, 0);
    }
    case CMYK: {
        // Stored inverted: 255 means no ink.
        const int c = c0 ? c0[i] : 255, m = c1 ? c1[i] : 255, y = c2 ? c2[i] : 255, k = c3 ? c3[i] : 255;
        if (ctx.cmyk)
            return ctx.cmyk->toRgb(255 - c, 255 - m, 255 - y, 255 - k);
        return Channels::cmykToRgb(255 - c, 255 - m, 255 - y, 255 - k);
    }
    case Lab: {
        const double L = (c0 ? c0[i] : 0) * 100.0 / 255.0;
        const double A = (c1 ? c1[i] : 128) - 128.0, B = (c2 ? c2[i] : 128) - 128.0;
        return Channels::labToRgb(L, A, B);
    }
    default:
        return qRgb(c0 ? c0[i] : 0, c1 ? c1[i] : 0, c2 ? c2[i] : 0);
    }
}

int colorChannelCount(int mode)
{
    switch (mode) {
    case RGB: case Lab: return 3;
    case CMYK: return 4;
    default: return 1;
    }
}

void parseLayerInfo(Reader& r, Context& ctx, qint64 end, std::vector<LayerRecord>& layers, bool& mergedAlpha)
{
    const bool psb = ctx.h.version == 2;
    int count = r.i16();
    mergedAlpha = count < 0;
    count = std::abs(count);
    layers.resize(size_t(count));

    for (auto& L : layers) {
        const int top = r.i32(), left = r.i32(), bottom = r.i32(), right = r.i32();
        L.rect = QRect(QPoint(left, top), QPoint(right - 1, bottom - 1));
        if (right <= left || bottom <= top)
            L.rect = QRect();
        const int nch = r.u16();
        for (int c = 0; c < nch; ++c) {
            ChannelInfo ci;
            ci.id = r.i16();
            ci.length = psb ? qint64(r.u64()) : qint64(r.u32());
            L.channels.push_back(ci);
        }
        r.skip(4); // "8BIM"
        L.blendKey = r.bytes(4);
        L.opacity = r.u8();
        L.clipped = r.u8() != 0;
        L.flags = r.u8();
        r.skip(1);
        const qint64 extraLen = r.u32();
        const qint64 extraEnd = r.pos() + extraLen;

        // Layer mask
        const qint64 maskLen = r.u32();
        const qint64 maskEnd = r.pos() + maskLen;
        if (maskLen >= 18) {
            const int mt = r.i32(), ml = r.i32(), mb = r.i32(), mr = r.i32();
            L.maskRect = (mr > ml && mb > mt) ? QRect(QPoint(ml, mt), QPoint(mr - 1, mb - 1)) : QRect();
            L.maskDefault = r.u8();
            L.maskFlags = r.u8();
            // Density and feather of the painted and the vector mask.
            auto params = [&](qint64 stop) {
                if (r.pos() >= stop)
                    return;
                const int bits = r.u8();
                auto f64 = [&r] {
                    const quint64 u = r.u64();
                    double v;
                    std::memcpy(&v, &u, 8);
                    return std::isfinite(v) ? std::clamp(v, 0.0, 1000.0) : 0.0;
                };
                if ((bits & 1) && r.pos() + 1 <= stop)
                    L.maskDensity = r.u8();
                if ((bits & 2) && r.pos() + 8 <= stop)
                    L.maskFeather = f64();
                if ((bits & 4) && r.pos() + 1 <= stop)
                    L.vectorDensity = r.u8();
                if ((bits & 8) && r.pos() + 8 <= stop)
                    L.vectorFeather = f64();
            };
            bool wantsReal = false;
            for (const ChannelInfo& ci : L.channels)
                wantsReal |= ci.id == -3;
            if (wantsReal && maskEnd - r.pos() >= 18) {
                // The first rectangle is the vector mask as drawn; the painted mask follows. The
                // parameters sit before or after it, depending on the version that wrote the file.
                const qint64 left = maskEnd - r.pos();
                const uchar* at = r.ptr(0);
                auto plausible = [](const uchar* b) {
                    const qint32 t = qFromBigEndian<qint32>(b), l = qFromBigEndian<qint32>(b + 4),
                                 bt = qFromBigEndian<qint32>(b + 8), rt = qFromBigEndian<qint32>(b + 12);
                    return b[-1] % 255 == 0 && b[-2] < 32 && bt >= t && rt >= l && std::abs(qint64(t)) < 400000 && std::abs(qint64(l)) < 400000
                           && std::abs(qint64(bt)) < 400000 && std::abs(qint64(rt)) < 400000;
                };
                if ((L.maskFlags & 0x10) && !plausible(at + 2)) {
                    const int bits = at[0];
                    const int len = 1 + ((bits & 1) ? 1 : 0) + ((bits & 2) ? 8 : 0) + ((bits & 4) ? 1 : 0) + ((bits & 8) ? 8 : 0);
                    if (left >= len + 18)
                        params(maskEnd);
                }
                if (maskEnd - r.pos() >= 18) {
                    L.realMaskFlags = r.u8();
                    L.realMaskDefault = r.u8();
                    const int rt = r.i32(), rl = r.i32(), rb = r.i32(), rr = r.i32();
                    L.realMaskRect = (rr > rl && rb > rt) ? QRect(QPoint(rl, rt), QPoint(rr - 1, rb - 1)) : QRect();
                    L.hasRealMask = true;
                }
                if ((L.maskFlags & 0x10) && L.maskDensity == 255 && L.maskFeather == 0 && L.vectorDensity == 255 && L.vectorFeather == 0)
                    params(maskEnd);
            } else if (L.maskFlags & 0x10) {
                params(maskEnd);
            }
        }
        r.seek(maskEnd);
        // Blending ranges
        const qint64 rangesLen = r.u32();
        L.blendRanges = r.bytes(int(std::min<qint64>(rangesLen, 1 << 16)));
        if (rangesLen > (1 << 16))
            r.skip(rangesLen - (1 << 16));
        // Name (Pascal string padded to 4)
        const int nameLen = r.u8();
        L.name = QString::fromLatin1(r.bytes(nameLen));
        const int padded = ((nameLen + 1 + 3) / 4) * 4;
        r.skip(padded - nameLen - 1);

        // Additional layer information
        while (r.pos() + 12 <= extraEnd) {
            if (!r.peekSignature()) {
                r.skip(1); // tolerate odd padding
                continue;
            }
            r.skip(4);
            const QByteArray key = r.bytes(4);
            const qint64 len = (psb && isBigKey(key)) ? qint64(r.u64()) : qint64(r.u32());
            const qint64 blockEnd = r.pos() + len;
            if (blockEnd > extraEnd)
                break;
            if (len < (512 << 20)) {
                L.blocks.push_back({key, r.bytes(len)});
                r.seek(blockEnd - len);
            }
            if (key == "luni" && len >= 4) {
                const quint32 n = r.u32();
                QString s;
                for (quint32 i = 0; i < n && r.pos() + 2 <= blockEnd; ++i)
                    s.append(QChar(r.u16()));
                if (!s.isEmpty() && s.back() == QChar(0))
                    s.chop(1);
                L.name = s;
            } else if ((key == "lsct" || key == "lsdk") && len >= 4) {
                L.sectionType = int(r.u32());
                if (len >= 12) {
                    r.skip(4);
                    L.sectionBlend = r.bytes(4);
                }
            } else if (key == "iOpa" && len >= 1) {
                L.fillOpacity = r.u8();
            } else if (key == "TySh") {
                L.unsupported << "text";
                L.typeData = r.bytes(int(len));
            } else if (s_ignoreOwn && (key == "pepT" || key == "pepL")) {
                // as if another program had written the file
            } else if (key == "pepT") {
                L.ownTypeData = r.bytes(int(len));
            } else if (key == "tySh") {
                L.unsupported << "text";
            } else if (key == "SoLd" || key == "PlLd" || key == "SoLE") {
                L.unsupported << "smart object";
                if (key == "PlLd")
                    L.plLd = r.bytes(int(len));
                else
                    L.soLd = r.bytes(int(len));
            } else if (key == "artb" || key == "artd" || key == "abdd") {
                L.artboard = r.bytes(int(len));
            } else if (key == "pepL") {
                L.ownLayerJson = r.bytes(int(len));
            } else if (key == "shmd" && len >= 4 && len < (64 << 20)) {
                L.shmd = r.bytes(int(len));
            } else if (key == "lspf" && len >= 4) {
                L.locks = r.u32();
            } else if (key == "lclr" && len >= 2) {
                L.colorLabel = r.u16();
            } else if (key == "lfx2") {
                if (!L.haveLmfx)
                    L.lfx2 = r.bytes(int(len));
                L.unsupported << "layer effects";
            } else if (key == "lmfx") {
                L.lfx2 = r.bytes(int(len)); // newer, more complete version of lfx2 (effects used several times)
                L.haveLmfx = true;
                if (!L.unsupported.contains("layer effects"))
                    L.unsupported << "layer effects";
            } else if (key == "lrFX") {
                if (L.lfx2.isEmpty())
                    L.unsupported << "layer effects";
            } else if (key == "levl" || key == "curv" || key == "brit" || key == "hue2" || key == "hue "
                       || key == "blnc" || key == "selc" || key == "mixr" || key == "grdm" || key == "phfl"
                       || key == "expA" || key == "vibA" || key == "thrs" || key == "nvrt" || key == "post"
                       || key == "clrL" || key == "blwh" || key == "CgEd") {
                // CgEd (newer brightness/contrast) wins over the older brit block. Other adjustments use it
                // to remember a preset: not of interest here.
                const bool preset = key == "CgEd" && !QByteArray::fromRawData(reinterpret_cast<const char*>(r.ptr(len)), int(len)).contains("Brgh");
                r.seek(blockEnd - len);
                if (!preset && (L.adjKey.isEmpty() || L.adjKey == "brit")) {
                    L.adjKey = key;
                    L.adjData = r.bytes(int(len));
                }
                L.unsupported << "adjustment";
            } else if (key == "SoCo" || key == "GdFl" || key == "PtFl") {
                L.fillKey = key;
                L.fillData = r.bytes(int(len));
                L.unsupported << "fill";
            } else if (key == "vmsk" || key == "vsms" || key == "vscg" || key == "vstk") {
                L.unsupported << "vector";
                if (key == "vscg")
                    L.vscg = r.bytes(int(len));
                else if (key == "vstk")
                    L.vstk = r.bytes(int(len));
                else
                    L.vmsk = r.bytes(int(len));
            }
            r.seek(blockEnd);
        }
        r.seek(extraEnd);
    }

    // Channel image data
    for (auto& L : layers) {
        for (const ChannelInfo& ci : L.channels) {
            const qint64 start = r.pos();
            const qint64 chanEnd = start + ci.length;
            if (chanEnd > end)
                throw ParseError("Layer data is truncated.");
            std::vector<uchar> plane;
            std::vector<float> planeF;
            QRect area = L.rect;
            if (ci.id == -2)
                area = L.maskRect;
            else if (ci.id == -3)
                area = L.realMaskRect;
            if (ci.length >= 2 && area.isValid() && ci.id >= -3) {
                const int compression = r.u16();
                const bool want16 = ci.id >= -1 && (ctx.h.mode == RGB || ctx.h.mode == Grayscale || ctx.h.mode == Duotone);
                if (!decodePlane(r, compression, area.width(), area.height(), ctx.h.depth, ctx.h.version,
                                 chanEnd, plane, nullptr, want16 ? &planeF : nullptr, ci.id >= 0))
                    ctx.warnings << QString("Some pixel data in layer \"%1\" could not be read.").arg(L.name);
            }
            L.planes.push_back(std::move(plane));
            L.planesF.push_back(std::move(planeF));
            r.seek(chanEnd);
        }
    }
}

// Straight (not premultiplied) deep planes -> premultiplied float image.
QImage deepFromPlanes(int w, int h, const float* r, const float* g, const float* b, const float* a)
{
    QImage img(w, h, QImage::Format_RGBA32FPx4_Premultiplied);
    if (img.isNull())
        return img;
    for (int y = 0; y < h; ++y) {
        float* o = reinterpret_cast<float*>(img.scanLine(y));
        for (int x = 0; x < w; ++x, o += 4) {
            const size_t i = size_t(y) * w + x;
            const float al = a ? std::clamp(a[i], 0.f, 1.f) : 1.f;
            o[0] = r[i] * al;
            o[1] = g[i] * al;
            o[2] = b[i] * al;
            o[3] = al;
        }
    }
    return img;
}

const std::vector<uchar>* findPlane(const LayerRecord& L, int id)
{
    for (size_t i = 0; i < L.channels.size(); ++i)
        if (L.channels[i].id == id && !L.planes[i].empty())
            return &L.planes[i];
    return nullptr;
}

// The painted layer mask. When a layer has both masks, the vector mask's drawn pixels are stored as
// "the mask" and the painted one separately.
void readMask(const LayerRecord& L, Layer& layer)
{
    const bool real = L.hasRealMask;
    if (!real && (L.maskFlags & 0x08))
        return; // only the vector mask, drawn
    const QRect r = real ? L.realMaskRect : L.maskRect;
    const auto* pm = findPlane(L, real ? -3 : -2);
    layer.mask.density = uchar(L.maskDensity);
    layer.mask.feather = L.maskFeather;
    const uchar def = uchar(real ? L.realMaskDefault : L.maskDefault);
    const bool on = !((real ? L.realMaskFlags : L.maskFlags) & 0x02);
    if (pm && r.isValid()) {
        QImage m(r.width(), r.height(), QImage::Format_Grayscale8);
        for (int y = 0; y < m.height(); ++y)
            std::memcpy(m.scanLine(y), pm->data() + size_t(y) * m.width(), size_t(m.width()));
        layer.mask.image = m;
        layer.mask.offset = r.topLeft();
        layer.mask.defaultColor = def;
        layer.mask.enabled = on;
    } else if (real || (L.channels.end() != std::find_if(L.channels.begin(), L.channels.end(), [](const ChannelInfo& c) { return c.id == -2; }))) {
        // A mask of one plain value ("Hide All" on an empty rectangle).
        layer.mask.image = QImage(1, 1, QImage::Format_Grayscale8);
        layer.mask.image.fill(def);
        layer.mask.defaultColor = def;
        layer.mask.enabled = on;
    }
}

// The live mask and the painted mask under it (the file's own mask shows both together).
void readLiveMask(const LayerRecord& L, Layer& layer)
{
    const QJsonObject own = QJsonDocument::fromJson(L.ownLayerJson).object();
    if (!own.contains("liveMask") || t_savedElsewhere)
        return;
    layer.liveMask = std::make_shared<LiveMask>(LiveMask::fromJson(own.value("liveMask").toObject()));
    const QJsonObject p = own.value("liveMaskPaint").toObject();
    layer.mask = LayerMask();
    QImage m;
    if (!p.isEmpty() && m.loadFromData(QByteArray::fromBase64(p.value("png").toString().toLatin1()), "PNG")) {
        layer.mask.image = m.convertToFormat(QImage::Format_Grayscale8);
        layer.mask.offset = QPoint(p.value("x").toInt(), p.value("y").toInt());
        layer.mask.defaultColor = uchar(p.value("def").toInt(255));
        layer.mask.enabled = p.value("on").toBool(true);
        layer.mask.density = uchar(p.value("density").toInt(255));
        layer.mask.feather = p.value("feather").toDouble();
    }
}

// Embedded smart object files of the file being read (global lnk2/lnkD/lnk3 blocks), by unique id.
struct LinkedFile {
    QByteArray data;
    QString name;
    PsdKeep::Block raw; // the entry as stored, with the key of its block
};
thread_local QHash<QString, LinkedFile> t_linked;
thread_local QString t_psdFolder; // linked (not embedded) files are looked for next to the PSD

void parseLinkedBlock(const QByteArray& blockKey, const QByteArray& block)
{
    PsdDescReader r{block, 0};
    while (r.pos + 8 <= block.size()) {
        const quint64 hi = r.u32(), lo = r.u32();
        const qint64 len = qint64((hi << 32) | lo);
        const int start = r.pos;
        if (len <= 0 || start + len > block.size())
            break;
        const QByteArray kind = r.bytes(4);
        const quint32 version = r.u32();
        const int idLen = [&r] { const QByteArray b1 = r.bytes(1); return b1.isEmpty() ? 0 : int(uchar(b1[0])); }();
        const QString uid = QString::fromLatin1(r.bytes(idLen));
        const QString name = r.unicode();
        r.bytes(8); // file type, creator
        const quint64 sh = r.u32(), sl = r.u32();
        const qint64 size = qint64((sh << 32) | sl);
        const QByteArray hasDesc = r.bytes(1);
        if (!hasDesc.isEmpty() && hasDesc[0]) {
            r.u32();
            r.descriptor();
        }
        QByteArray data;
        if (kind == "liFD") {
            data = r.bytes(int(std::min<qint64>(size, block.size() - r.pos)));
        } else if (kind == "liFE" && r.ok) {
            r.u32();
            r.descriptor();
            if (version > 3)
                r.bytes(4 + 4 + 8);
            r.bytes(8);
            if (version > 2)
                data = r.bytes(int(std::min<qint64>(size, block.size() - r.pos)));
        }
        if (!uid.isEmpty() && (!data.isEmpty() || kind == "liFE"))
            t_linked.insert(uid, {data, name, {blockKey, block.mid(start, int(len))}});
        r.ok = true;
        r.pos = int(start + len);
        while (r.pos % 4)
            ++r.pos;
    }
}

constexpr int kOwnResourceId = 4097; // PhotoEditorPlus document data (JSON)
// Our own settings of every layer, by layer number: records of number, kind ('L' or 'T'), length, JSON. (They used to
// be blocks inside the layers, "pepL" and "pepT"; Photoshop asks about blocks it doesn't know each time it opens a file.)
constexpr int kOwnLayersId = 4098;
// The other pages of a document with several (see Pages.h): a list of them (JSON), then each as a PSD of its own.
constexpr int kOwnPagesId = 4099;
// The 3D model a document is the paint of (Model3d::save()).
constexpr int kOwnModelId = 4100;
thread_local QHash<qint64, Layer*> t_pidMap; // saved layer id -> loaded layer
thread_local std::vector<Layer*> t_canvasPatterns; // effects with patterns counted from the canvas' corner so far
thread_local QSize t_docSize;                  // for Photoshop path coordinates (fractions of the canvas)
thread_local QHash<QString, QImage> t_patterns; // patterns of the file being read, by id and by name
thread_local int t_lightAngle = 120, t_lightAltitude = 30; // the light shared by all layer effects of the file
thread_local std::shared_ptr<PsdKeep> t_fileKeep; // what belongs to the whole file being read
thread_local QHash<QString, QByteArray> t_patternRaw; // their entries as stored, by id

// Global pattern blocks (Patt / Pat2 / Pat3): pattern fills and pattern overlays use them.
// Every readable entry goes to `found` with its bytes as stored.
void eachPattern(const QByteArray& block, bool lengths, const std::function<void(const Psd::PatternTile&, const QByteArray&)>& found)
{
    PsdDescReader r{block, 0};
    while (r.pos + 4 <= block.size()) {
        const int len = lengths ? int(r.u32()) : 0;
        const int start = r.pos;
        if (lengths && (len <= 0 || start + len > block.size()))
            break;
        const int version = int(r.u32());
        const int mode = int(r.u32());
        const int h = qint16(r.u16()), w = qint16(r.u16());
        const QString name = r.unicode();
        const int idLen = [&r] { const QByteArray b1 = r.bytes(1); return b1.isEmpty() ? 0 : int(uchar(b1[0])); }();
        const QString id = QString::fromLatin1(r.bytes(idLen));
        std::vector<QRgb> palette;
        if (mode == 2) {
            for (int i = 0; i < 256; ++i) {
                const QByteArray c = r.bytes(3);
                palette.push_back(c.size() == 3 ? qRgb(uchar(c[0]), uchar(c[1]), uchar(c[2])) : 0);
            }
            r.bytes(4);
        }
        Q_UNUSED(version);
        // Virtual memory array list.
        r.u32(); // version 3
        const int vlen = int(r.u32());
        const int vend = r.pos + vlen;
        if (!r.ok || vlen < 0 || vend > block.size())
            break;
        r.bytes(16); // rectangle
        const int nch = int(r.u32());
        std::vector<std::vector<uchar>> planes;
        for (int c = 0; c < nch + 2 && r.ok && r.pos < vend; ++c) {
            const quint32 written = r.u32();
            if (!written) {
                planes.emplace_back();
                continue;
            }
            const int clen = int(r.u32());
            if (clen == 0) {
                planes.emplace_back();
                continue;
            }
            const int cend = r.pos + clen;
            r.u32(); // depth
            const int top = int(r.u32()), left = int(r.u32()), bottom = int(r.u32()), right = int(r.u32());
            const int depth = r.u16();
            const int comp = [&r] { const QByteArray b1 = r.bytes(1); return b1.isEmpty() ? 0 : int(uchar(b1[0])); }();
            const int cw = right - left, chh = bottom - top;
            std::vector<uchar> plane;
            if ((depth == 8 || depth == 16) && cw > 0 && chh > 0 && cw * qint64(chh) < 64 * 1024 * 1024) {
                const int bytes = depth / 8;
                plane.assign(size_t(cw) * chh * size_t(bytes), 0);
                if (comp == 0) {
                    const QByteArray raw = r.bytes(int(std::min<qint64>(qint64(plane.size()), cend - r.pos)));
                    std::memcpy(plane.data(), raw.constData(), size_t(raw.size()));
                } else {
                    std::vector<int> counts;
                    for (int y = 0; y < chh; ++y)
                        counts.push_back(r.u16());
                    for (int y = 0; y < chh && r.ok; ++y) {
                        const QByteArray row = r.bytes(counts[size_t(y)]);
                        unpackBits(reinterpret_cast<const uchar*>(row.constData()), row.size(), plane.data() + size_t(y) * cw * bytes, qint64(cw) * bytes);
                    }
                }
            }
            if (depth == 16) { // the high bytes are enough for a pattern
                for (size_t i = 0; i < plane.size() / 2; ++i)
                    plane[i] = plane[i * 2];
                plane.resize(plane.size() / 2);
            }
            planes.push_back(std::move(plane));
            r.pos = cend;
        }
        const size_t n = size_t(std::max(0, w)) * std::max(0, h);
        QImage img;
        if (w > 0 && h > 0 && !planes.empty() && planes[0].size() == n) {
            img = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
            for (int y = 0; y < h; ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                for (int x = 0; x < w; ++x) {
                    const size_t i = size_t(y) * w + x;
                    QRgb c;
                    if (mode == 3 && planes.size() >= 3 && planes[1].size() == n && planes[2].size() == n)
                        c = qRgb(planes[0][i], planes[1][i], planes[2][i]);
                    else if (mode == 2 && !palette.empty())
                        c = palette[planes[0][i]];
                    else
                        c = qRgb(planes[0][i], planes[0][i], planes[0][i]);
                    // A user mask (alpha) channel follows the colour channels when there is one.
                    const size_t alphaIndex = mode == 3 ? 3 : 1;
                    int a = 255;
                    if (planes.size() > alphaIndex && planes[alphaIndex].size() == n && nch > int(alphaIndex))
                        a = planes[alphaIndex][i];
                    o[x] = qPremultiply(qRgba(qRed(c), qGreen(c), qBlue(c), a));
                }
            }
        }
        found({id, name, img}, lengths ? block.mid(start, len) : QByteArray());
        r.ok = true;
        r.pos = lengths ? start + len : vend;
        if (!lengths)
            continue;
        while (r.pos % 4)
            ++r.pos;
    }
}

void parsePatterns(const QByteArray& block)
{
    eachPattern(block, true, [](const Psd::PatternTile& t, const QByteArray& raw) {
        t_patternRaw.insert(t.id, raw);
        if (!t.image.isNull()) {
            t_patterns.insert("id:" + t.id, t.image);
            t_patterns.insert("name:" + t.name, t.image);
        }
    });
}

QImage findPattern(const QString& id, const QString& name)
{
    if (!id.isEmpty() && t_patterns.contains("id:" + id))
        return t_patterns.value("id:" + id);
    return t_patterns.value("name:" + name);
}

// Tiles that aren't in the pattern library come from the file.
void findPattern(FillData& f)
{
    if (f.type != FillData::Pattern)
        return;
    const QImage tile = findPattern(f.patternId, f.patternName);
    if (!tile.isNull())
        f.pattern = tile;
}

void findPatterns(LayerStyle& st)
{
    findPattern(st.patternOverlay.fill);
    findPattern(st.stroke.fill);
    for (StrokeFx& s : st.moreStrokes)
        findPattern(s.fill);
    if (!st.bevel.textureName.isEmpty() || !st.bevel.textureId.isEmpty()) {
        const QImage tile = findPattern(st.bevel.textureId, st.bevel.textureName);
        if (!tile.isNull())
            st.bevel.texture = tile;
    }
}

QColor descColor(const QVariantMap& c)
{
    const QColor q = PsdNative::color(c);
    return q.isValid() ? q : QColor(Qt::black);
}

// Photoshop shape layer: vector mask + fill content (+ stroke) into editable shape data.
bool shapeFromPsd(const LayerRecord& L, Layer* layer)
{
    if (L.vmsk.size() < 8 + 26 || (L.vscg.size() < 12 && !layer->fill))
        return false;
    ShapeData sd;
    sd.path = VectorPath::fromPsdRecords(L.vmsk, 8, t_docSize);
    if (sd.path.isEmpty())
        return false;
    if (L.vscg.size() < 12) {
        // An older-style fill layer shaped by a vector mask.
        sd.fill = *layer->fill;
    } else {
        PsdDescReader dr{L.vscg, 0};
        const QByteArray key = dr.bytes(4);
        dr.u32();
        const QVariantMap m = dr.descriptor();
        if (key == "SoCo") {
            sd.fill.type = FillData::Solid;
            sd.fill.color = descColor(m.value("Clr ").toMap());
        } else if (key == "GdFl") {
            LayerStyles::gradientFromPsd(m, sd.fill);
        } else {
            const QVariantMap pt = m.value("Ptrn").toMap();
            sd.fill.type = FillData::Pattern;
            sd.fill.patternName = pt.value("Nm  ").toString();
            sd.fill.patternId = pt.value("Idnt").toString();
            sd.fill.pattern = findPattern(sd.fill.patternId, sd.fill.patternName);
            sd.fill.scale = m.value("Scl ", 100).toDouble();
            if (sd.fill.pattern.isNull()) {
                sd.fill.type = FillData::Solid;
                sd.fill.color = Qt::gray;
            }
        }
    }
    if (L.vstk.size() > 8) {
        PsdDescReader dr{L.vstk, 4};
        const QVariantMap m = dr.descriptor();
        sd.stroke.enabled = m.value("strokeEnabled").toBool();
        sd.fillEnabled = m.value("fillEnabled", true).toBool();
        sd.stroke.width = m.value("strokeStyleLineWidth", 1.0).toDouble();
        const QString align = m.value("strokeStyleLineAlignment").toString();
        sd.stroke.align = align.contains("Inside") ? 0 : align.contains("Outside") ? 2 : 1;
        const QString cap = m.value("strokeStyleLineCapType").toString();
        sd.stroke.cap = cap.contains("Round") ? 1 : cap.contains("Square") ? 2 : 0;
        const QString join = m.value("strokeStyleLineJoinType").toString();
        sd.stroke.join = join.contains("Round") ? 1 : join.contains("Bevel") ? 2 : 0;
        for (const QVariant& v : m.value("strokeStyleLineDashSet").toList())
            sd.stroke.dash << v.toDouble();
        const QVariantMap content = m.value("strokeStyleContent").toMap();
        if (content.contains("Clr "))
            sd.stroke.color = descColor(content.value("Clr ").toMap());
        sd.stroke.color.setAlphaF(float(std::clamp(m.value("strokeStyleOpacity", 100.0).toDouble() / 100.0, 0.0, 1.0)));
    }
    sd.rasterOffset = layer->offset;
    layer->shape = std::make_shared<ShapeData>(sd);
    if (layer->image.isNull() || layer->image.width() <= 1)
        Shapes::render(layer, sd, t_docSize); // fill layers shaped by a vector mask have no pixels of their own
    return true;
}

// Photoshop path resource (saved paths 2000-2997, work path 1025) from our paths.
QByteArray pathRecords(const VectorPath& vp, const QSize& docSize)
{
    QByteArray out;
    auto u16 = [&](int v) { char b[2]; qToBigEndian<quint16>(quint16(v), b); out.append(b, 2); };
    auto i32 = [&](qint32 v) { char b[4]; qToBigEndian<qint32>(v, b); out.append(b, 4); };
    auto fix = [&](double v, int size) { return qint32(std::lround(v / std::max(1, size) * double(1 << 24))); };
    u16(6);
    out.append(QByteArray(24, '\0'));
    u16(8); // initial fill: starts out empty
    out.append(QByteArray(24, '\0'));
    int index = 0;
    for (const SubPath& sp : vp.subs) {
        u16(sp.closed ? 0 : 3);
        u16(int(sp.pts.size()));
        u16(sp.op == 1 ? 2 : sp.op == 2 ? 3 : sp.op == 3 ? 0 : 1);
        u16(1);
        i32(0);
        i32(index++);
        out.append(QByteArray(10, '\0'));
        for (const PathPoint& p : sp.pts) {
            u16(sp.closed ? (p.smooth ? 1 : 2) : (p.smooth ? 4 : 5));
            for (const QPointF& q : {p.in, p.p, p.out}) {
                i32(fix(q.y(), docSize.height()));
                i32(fix(q.x(), docSize.width()));
            }
        }
    }
    return out;
}

// Which part of a layer a PSD block belongs to.
enum class BlockGroup { Ours, Text, Adjustment, Fill, Origin, Smart, Style, Artboard, States, Id, Misc };

BlockGroup blockGroup(const QByteArray& key)
{
    static const QHash<QByteArray, BlockGroup> known = [] {
        QHash<QByteArray, BlockGroup> h;
        // Written from the layer itself every time (or only repeats what other blocks say).
        for (const char* k : {"luni", "lsct", "lsdk", "iOpa", "lclr", "lspf", "pepT", "pepL", "vmsk", "vsms", "lrFX"})
            h.insert(k, BlockGroup::Ours);
        h.insert("TySh", BlockGroup::Text);
        for (const char* k : {"levl", "curv", "brit", "hue2", "hue ", "blnc", "selc", "mixr", "grdm", "phfl", "expA", "vibA",
                              "thrs", "nvrt", "post", "clrL", "blwh", "CgEd"})
            h.insert(k, BlockGroup::Adjustment);
        for (const char* k : {"SoCo", "GdFl", "PtFl", "vscg", "vstk"})
            h.insert(k, BlockGroup::Fill);
        h.insert("vogk", BlockGroup::Origin);
        for (const char* k : {"SoLd", "SoLE", "PlLd"})
            h.insert(k, BlockGroup::Smart);
        for (const char* k : {"lfx2", "lmfx", "lfxs"})
            h.insert(k, BlockGroup::Style);
        for (const char* k : {"artb", "artd", "abdd"})
            h.insert(k, BlockGroup::Artboard);
        h.insert("shmd", BlockGroup::States);
        h.insert("lyid", BlockGroup::Id);
        return h;
    }();
    return known.value(key, BlockGroup::Misc);
}

// Checksum of the standard blocks that belong to one part of our own layer data.
QString sectionSum(const std::vector<PsdKeep::Block>& blocks, const QString& part)
{
    QCryptographicHash h(QCryptographicHash::Md5);
    bool any = false;
    for (const PsdKeep::Block& b : blocks) {
        const BlockGroup g = blockGroup(b.key);
        const bool mine = part == "text" ? g == BlockGroup::Text
                        : part == "adjustment" ? g == BlockGroup::Adjustment
                        : part == "fill" ? g == BlockGroup::Fill
                        : part == "shape" ? (g == BlockGroup::Fill || b.key == "vmsk" || b.key == "vsms")
                        : part == "smart" ? g == BlockGroup::Smart
                        : part == "style" ? g == BlockGroup::Style
                        : part == "artboard" ? g == BlockGroup::Artboard
                        : false;
        if (!mine)
            continue;
        any = true;
        QByteArray d = b.data;
        while (d.size() % 4)
            d.append('\0');
        h.addData(b.key);
        h.addData(d);
    }
    return any ? QString::fromLatin1(h.result().toHex()) : QString();
}

// Replaces keys named "layers" objects' keys (layer ids) using `remap`.
QJsonObject remapLayerIds(const QJsonObject& o, const QHash<QString, QString>& remap)
{
    QJsonObject out;
    for (auto it = o.begin(); it != o.end(); ++it) {
        if ((it.key() == "layers" || it.key() == "clips") && it->isObject()) {
            QJsonObject m, src = it->toObject();
            for (auto j = src.begin(); j != src.end(); ++j)
                if (remap.contains(j.key()))
                    m.insert(remap.value(j.key()), *j);
            out.insert(it.key(), m);
        } else if (it.key() == "link" && it->isString()) {
            out.insert(it.key(), remap.value(it->toString(), QString())); // audio clip of a video layer
        } else if (it->isObject()) {
            out.insert(it.key(), remapLayerIds(it->toObject(), remap));
        } else if (it->isArray()) {
            QJsonArray a;
            for (const QJsonValue& v : it->toArray())
                a.append(v.isObject() ? QJsonValue(remapLayerIds(v.toObject(), remap)) : v);
            out.insert(it.key(), a);
        } else {
            out.insert(it.key(), *it);
        }
    }
    return out;
}

// The file a placed layer shows and where its corners go, from Photoshop's SoLd / PlLd blocks.
std::pair<QString, QVariantList> placedInfo(const LayerRecord& L, QVariantMap* warp = nullptr)
{
    QString uid;
    QVariantList trnf;
    if (!L.soLd.isEmpty()) {
        PsdDescReader r{L.soLd, 0};
        r.bytes(4);
        r.u32();
        r.u32();
        const QVariantMap m = r.descriptor();
        uid = m.value("Idnt").toString();
        trnf = m.value("Trnf").toList();
        if (warp)
            *warp = m.value("warp").toMap();
    }
    if ((uid.isEmpty() || trnf.size() != 8) && !L.plLd.isEmpty()) {
        PsdDescReader r{L.plLd, 0};
        r.bytes(4);
        r.u32();
        const int n = [&r] { const QByteArray b1 = r.bytes(1); return b1.isEmpty() ? 0 : int(uchar(b1[0])); }();
        uid = QString::fromLatin1(r.bytes(n));
        r.bytes(16);
        trnf.clear();
        for (int i = 0; i < 8; ++i)
            trnf << r.f64();
    }
    return {uid, trnf};
}

// The warp of a placed layer as 16 control points in the pixels of its contents. Empty when not warped.
QPolygonF warpPoints(const QVariantMap& w, const QSize& source)
{
    const QString style = w.value("warpStyle").toString();
    if (style.isEmpty() || style == "warpNone" || source.isEmpty())
        return {};
    const QVariantMap b = w.value("bounds").toMap();
    const QRectF area(QPointF(b.value("Left").toDouble(), b.value("Top ").toDouble()),
                      QPointF(b.value("Rght").toDouble(), b.value("Btom").toDouble()));
    if (area.width() <= 0 || area.height() <= 0)
        return {};
    const double kx = source.width() / area.width(), ky = source.height() / area.height();
    QPolygonF out;
    if (style == "warpCustom") {
        const QVariantMap mesh = w.value("customEnvelopeWarp").toMap().value("meshPoints").toMap();
        const QVariantList xs = mesh.value("Hrzn").toList(), ys = mesh.value("Vrtc").toList();
        if (xs.size() != 16 || ys.size() != 16)
            return {}; // a split warp has more points than our grid
        bool bent = false;
        for (int i = 0; i < 16; ++i) {
            const QPointF p((xs[i].toDouble() - area.left()) * kx, (ys[i].toDouble() - area.top()) * ky);
            out << p;
            const QPointF flat(source.width() * (i % 4) / 3.0, source.height() * (i / 4) / 3.0);
            bent |= std::hypot(p.x() - flat.x(), p.y() - flat.y()) > 0.05;
        }
        return bent ? out : QPolygonF();
    }
    const int preset = TextEngine::warpStyleFromPsd(style);
    if (preset <= 0)
        return {};
    TextWarp tw;
    tw.style = WarpStyle(preset);
    tw.bend = int(std::lround(w.value("warpValue").toDouble()));
    tw.hDistort = int(std::lround(w.value("warpPerspective").toDouble()));
    tw.vDistort = int(std::lround(w.value("warpPerspectiveOther").toDouble()));
    tw.vertical = w.value("warpRotate").toString() == "Vrtc";
    const WarpMesh::Grid g = WarpMesh::fromPreset(tw, QPolygonF({QPointF(0, 0), QPointF(source.width(), 0),
                                                                 QPointF(source.width(), source.height()), QPointF(0, source.height())}));
    for (const QPointF& p : g)
        out << p;
    return out;
}

bool smartFromPsd(const LayerRecord& L, Layer* layer)
{
    QVariantMap warp;
    const auto [uid, trnf] = placedInfo(L, &warp);
    if (uid.isEmpty() || trnf.size() != 8 || !t_linked.contains(uid))
        return false;
    LinkedFile f = t_linked[uid];
    if (f.data.isEmpty()) {
        // A linked file: use it if it sits next to the PSD. Its contents get embedded.
        QFile lf(QDir(t_psdFolder).filePath(f.name));
        if (!lf.open(QIODevice::ReadOnly))
            return false;
        f.data = lf.readAll();
    }
    auto d = std::make_shared<SmartObjectData>();
    d->uid = uid;
    d->fileName = f.name;
    d->contents = f.data;
    d->source = SmartObjects::decode(f.data, f.name);
    if (d->source.isNull())
        return false;
    for (int i = 0; i < 4; ++i)
        d->quad << QPointF(trnf[i * 2].toDouble(), trnf[i * 2 + 1].toDouble());
    d->mesh = warpPoints(warp, d->source.size());
    d->renderedOffset = layer->offset;
    layer->smart = d;
    return true;
}

// Adjustment, fill and effects blocks: our own JSON first, then Photoshop's own blocks.
// Returns notes for what couldn't be read.
QStringList applySpecialBlocks(Layer* layer, const LayerRecord& L)
{
    QStringList left = L.unsupported;
    QJsonObject own = QJsonDocument::fromJson(L.ownLayerJson).object();
    {
        // Our own data remembers a checksum of the standard blocks saved next to it. When those were
        // changed since (the file was edited in another program), they are the newer version.
        const QJsonObject sums = own.value("h").toObject();
        for (auto it = sums.begin(); it != sums.end(); ++it)
            if (it.value().toString() != sectionSum(L.blocks, it.key()))
                own.remove(it.key());
    }
    if (t_savedElsewhere) {
        // Things with nothing to compare against: what the other program shows is what counts.
        own.remove("label");
        if (own.value("adjustment").toObject().value("kind").toInt() == int(AdjKind::LiveFilter))
            own.remove("adjustment"); // (it is the filtered picture there)
        own.remove("cloneOf"); // (a clone would lose what was painted there)
    }
    layer->locks = int(L.locks & 7) | ((L.locks & 0x80000000u) ? int(Layer::LockAll) : 0);
    if (L.colorLabel > 0 && L.colorLabel < 8)
        layer->colorLabel = L.colorLabel;
    if (own.contains("label"))
        layer->colorLabel = std::clamp(own.value("label").toInt(), 0, 7);
    if (own.contains("link"))
        layer->linkId = own.value("link").toString().toULongLong();
    layer->masterOf = quint64(own.value("masterOf").toDouble());
    if (own.value("linear").toBool())
        layer->linearBlend = true;
    if (own.contains("cloneOf")) {
        // Saved layer id for now; changed to the loaded layer's id once every layer is read.
        layer->cloneOf = own.value("cloneOf").toString().toULongLong();
        const QJsonArray d = own.value("cloneDelta").toArray();
        layer->cloneDelta = QPoint(d.at(0).toInt(), d.at(1).toInt());
    }
    if (own.value("recipe").isObject() && !t_savedElsewhere)
        layer->recipe = std::make_shared<const QJsonObject>(own.value("recipe").toObject());
    if (own.contains("frame")) {
        const QJsonArray f = own.value("frame").toArray();
        layer->frameShape = f.at(0).toInt();
        layer->frameRect = QRect(f.at(1).toInt(), f.at(2).toInt(), f.at(3).toInt(), f.at(4).toInt());
    }
    if (own.contains("adjustment")) {
        layer->adjustment = std::make_shared<AdjustmentData>(Adjustments::fromJson(own.value("adjustment").toObject()));
    } else if (!L.adjKey.isEmpty()) {
        AdjustmentData a;
        if (Adjustments::fromPsd(L.adjKey, L.adjData, a))
            layer->adjustment = std::make_shared<AdjustmentData>(a);
    }
    if (layer->adjustment) {
        left.removeAll("adjustment");
        layer->image = QImage();
    }
    FillData fill;
    bool haveFill = false;
    if (own.contains("shape")) {
        // the shape below has its own fill
    } else if (own.contains("fill")) {
        const QJsonObject fo = own.value("fill").toObject();
        LayerStyle tmp;
        QJsonObject wrap{{"colorOverlay", QJsonObject{{"fill", fo}}}};
        fill = LayerStyle::fromJson(wrap).colorOverlay.fill;
        findPattern(fill);
        haveFill = true;
    } else if (L.fillKey == "PtFl") {
        PsdDescReader dr{L.fillData, 4};
        const QVariantMap m = dr.descriptor();
        const QVariantMap pt = m.value("Ptrn").toMap();
        fill.type = FillData::Pattern;
        fill.patternId = pt.value("Idnt").toString();
        fill.patternName = pt.value("Nm  ").toString();
        fill.pattern = findPattern(pt.value("Idnt").toString(), fill.patternName);
        fill.scale = m.value("Scl ", 100).toDouble();
        haveFill = !fill.pattern.isNull();
    } else if (L.fillKey == "SoCo" || L.fillKey == "GdFl") {
        PsdDescReader dr{L.fillData, 4};
        const QVariantMap m = dr.descriptor();
        if (L.fillKey == "SoCo") {
            const QColor c = PsdNative::color(m.value("Clr ").toMap());
            if (c.isValid()) {
                fill.type = FillData::Solid;
                fill.color = c;
                haveFill = true;
            }
        } else {
            haveFill = LayerStyles::gradientFromPsd(m, fill);
        }
    }
    if (haveFill) {
        layer->fill = std::make_shared<FillData>(fill);
        layer->image = QImage();
        left.removeAll("fill");
        left.removeAll("vector"); // the vector mask shape stays in the pixel mask we read
    }
    if (own.contains("artboard")) {
        const QJsonArray a = own.value("artboard").toArray();
        if (a.size() == 4 && layer->isGroup)
            layer->artboard = QRect(a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt());
        layer->artboardColor = QColor::fromString(own.value("artboardColor").toString("#ffffffff"));
    } else if (!L.artboard.isEmpty() && layer->isGroup) {
        PsdDescReader dr{L.artboard, 4};
        const QVariantMap m = dr.descriptor();
        const QVariantMap rect = m.value("artboardRect").toMap();
        if (!rect.isEmpty()) {
            const int l = int(std::lround(rect.value("Left").toDouble())), t = int(std::lround(rect.value("Top ").toDouble()));
            const int r = int(std::lround(rect.value("Rght").toDouble())), b = int(std::lround(rect.value("Btom").toDouble()));
            if (r > l && b > t)
                layer->artboard = QRect(l, t, r - l, b - t);
            const int type = m.value("artboardBackgroundType", 1).toInt();
            const QVariantMap c = m.value("Clr ").toMap();
            layer->artboardColor = type == 2 ? QColor(Qt::black) : type == 3 ? QColor(0, 0, 0, 0)
                                 : type == 4 && c.contains("Rd  ") ? QColor(int(c.value("Rd  ").toDouble()), int(c.value("Grn ").toDouble()), int(c.value("Bl  ").toDouble()))
                                 : QColor(Qt::white);
        }
    }
    auto readVectorMask = [&] {
        quint32 flags = 0;
        if (L.vmsk.size() >= 8)
            flags = qFromBigEndian<quint32>(reinterpret_cast<const uchar*>(L.vmsk.constData() + 4));
        const VectorPath vp = VectorPath::fromPsdRecords(L.vmsk, 8, t_docSize);
        // Initial fill rule record (selector 8) = 1: the mask starts out showing everything.
        bool startsFull = false;
        for (int at = 8; at + 26 <= L.vmsk.size(); at += 26)
            if (qFromBigEndian<quint16>(reinterpret_cast<const uchar*>(L.vmsk.constData() + at)) == 8)
                startsFull = qFromBigEndian<quint16>(reinterpret_cast<const uchar*>(L.vmsk.constData() + at + 2)) == 1;
        layer->vmask = VectorMask::make(vp, bool(flags & 1) != (startsFull && vp.isEmpty()), !(flags & 4), uchar(L.vectorDensity),
                                        L.vectorFeather);
        left.removeAll("vector");
    };
    if (own.value("vmask").toBool() && L.vmsk.size() >= 8) {
        readVectorMask();
    } else if (own.contains("shape")) {
        ShapeData sd = ShapeData::fromJson(own.value("shape").toObject());
        sd.rasterOffset = layer->offset;
        findPattern(sd.fill);
        layer->shape = std::make_shared<ShapeData>(sd);
        left.removeAll("vector");
        left.removeAll("fill");
    } else if ((!L.vscg.isEmpty() || (layer->fill && !L.vmsk.isEmpty())) && shapeFromPsd(L, layer)) {
        left.removeAll("vector");
        left.removeAll("fill");
        layer->fill.reset();
    } else if (L.vmsk.size() >= 8 && !layer->fill && !layer->text && !layer->smart) {
        readVectorMask();
    }
    if (own.contains("pid"))
        t_pidMap.insert(own.value("pid").toString().toLongLong(), layer);
    if (own.contains("smart")) {
        QJsonObject so = own.value("smart").toObject();
        if (!so.contains("data")) // the contents are in the file's own list of embedded files
            so["data"] = QString::fromLatin1(t_linked.value(so.value("lnk").toString()).data.toBase64());
        if (auto sd = SmartObjects::fromJson(so)) {
            sd->renderedOffset = layer->offset;
            layer->smart = sd;
            left.removeAll("smart object");
        }
    } else if ((!L.soLd.isEmpty() || !L.plLd.isEmpty()) && smartFromPsd(L, layer)) {
        left.removeAll("smart object");
    }
    if (own.contains("style")) {
        LayerStyle st = LayerStyle::fromJson(own.value("style").toObject());
        findPatterns(st);
        layer->style = std::make_shared<LayerStyle>(st);
        left.removeAll("layer effects");
    } else if (!L.lfx2.isEmpty()) {
        LayerStyle st;
        if (LayerStyles::fromPsd(L.lfx2, st)) {
            st.globalAngle = t_lightAngle;
            st.globalAltitude = t_lightAltitude;
            findPatterns(st);
            layer->style = std::make_shared<LayerStyle>(st);
            left.removeAll("layer effects");
            const LayerStyle& now = *layer->style;
            if (now.patternOverlay.on || now.stroke.fill.type == FillData::Pattern)
                t_canvasPatterns.push_back(layer);
        }
    }
    return left;
}

// Remembers the layer's PSD record, so saving can put back what we don't handle and whatever hasn't changed.
void keepBlocks(Layer* layer, const LayerRecord& L, double dpi)
{
    auto k = std::make_shared<PsdKeep>();
    for (const PsdKeep::Block& b : L.blocks) {
        switch (blockGroup(b.key)) {
        case BlockGroup::Text: k->text.push_back(b); break;
        case BlockGroup::Adjustment: k->adjustment.push_back(b); break;
        case BlockGroup::Fill: k->fill.push_back(b); break;
        case BlockGroup::Origin: k->origin.push_back(b); break;
        case BlockGroup::Smart: k->smart.push_back(b); break;
        case BlockGroup::Style: k->style.push_back(b); break;
        case BlockGroup::Artboard: k->artboard.push_back(b); break;
        case BlockGroup::States: k->states.push_back(b); break;
        case BlockGroup::Id:
            if (b.data.size() >= 4)
                k->psdId = int(qFromBigEndian<quint32>(reinterpret_cast<const uchar*>(b.data.constData())));
            break;
        case BlockGroup::Misc: k->misc.push_back(b); break;
        case BlockGroup::Ours: break;
        }
    }
    k->textAs = layer->text;
    k->adjustmentAs = layer->adjustment;
    k->fillAs = layer->fill;
    k->shapeAs = layer->shape;
    k->vmaskAs = layer->vmask;
    k->smartAs = layer->smart;
    k->styleAs = layer->style;
    k->artboardAs = layer->artboard;
    k->offset = layer->offset;
    k->artboardColorAs = layer->artboardColor;
    k->docSize = t_docSize;
    k->dpi = dpi;
    k->file = t_fileKeep;
    if (!k->smart.empty())
        k->smartUid = placedInfo(L).first;
    const bool unread = (!k->text.empty() && !layer->text) || (!k->smart.empty() && !layer->smart) ||
                        (!k->fill.empty() && !layer->fill && !layer->shape) || (!k->adjustment.empty() && !layer->adjustment);
    if (unread)
        k->pixels = PsdKeep::checksum(layer->image);
    layer->psdKeep = k;
}

LayerPtr buildPixelLayer(const Context& ctx, const LayerRecord& L)
{
    auto layer = std::make_shared<Layer>();
    layer->name = L.name;
    layer->opacity = L.opacity;
    layer->fillOpacity = L.fillOpacity;
    layer->clipped = L.clipped;
    layer->visible = !(L.flags & 0x02);
    bool known = true;
    layer->blend = blendModeFromPsdKey(L.blendKey, &known);

    if (L.rect.isValid()) {
        const int w = L.rect.width(), h = L.rect.height();
        QImage img(w, h, QImage::Format_ARGB32);
        if (!img.isNull()) {
            const auto* p0 = findPlane(L, 0);
            const auto* p1 = findPlane(L, 1);
            const auto* p2 = findPlane(L, 2);
            const auto* p3 = findPlane(L, 3);
            const auto* pa = findPlane(L, -1);
            for (int y = 0; y < h; ++y) {
                QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
                for (int x = 0; x < w; ++x) {
                    const size_t i = size_t(y) * w + x;
                    const QRgb c = pixelFromChannels(ctx, p0 ? p0->data() : nullptr, p1 ? p1->data() : nullptr,
                                                     p2 ? p2->data() : nullptr, p3 ? p3->data() : nullptr, i);
                    line[x] = qRgba(qRed(c), qGreen(c), qBlue(c), pa ? (*pa)[i] : 255);
                }
            }
            layer->image = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            layer->offset = L.rect.topLeft();
            // Deep pixels too, for 16/32-bit editing.
            auto planeF = [&L](int id) -> const std::vector<float>* {
                for (size_t i = 0; i < L.channels.size() && i < L.planesF.size(); ++i)
                    if (L.channels[i].id == id && !L.planesF[i].empty())
                        return &L.planesF[i];
                return nullptr;
            };
            const bool gray = ctx.h.mode != RGB;
            const auto* q0 = planeF(0);
            const auto* q1 = gray ? q0 : planeF(1);
            const auto* q2 = gray ? q0 : planeF(2);
            const auto* qa = planeF(-1);
            if (q0 && q1 && q2)
                HighBit::setHi(layer.get(), deepFromPlanes(w, h, q0->data(), q1->data(), q2->data(), qa ? qa->data() : nullptr),
                               ctx.h.depth == 32 ? 32 : 16);
        }
    }

    readBlendRanges(L.blendRanges, *layer);

    readMask(L, *layer);

    // Describe what we can't do with this layer yet, in plain words.
    const QStringList left = applySpecialBlocks(layer.get(), L);
    readLiveMask(L, *layer);
    const bool hasPixels = !layer->image.isNull();
    QStringList notes;
    if (left.contains("adjustment"))
        notes << "adjustment layer (not shown yet)";
    else if (left.contains("fill") && !hasPixels)
        notes << "fill layer (not shown yet)";
    if (left.contains("layer effects"))
        notes << "layer effects (not shown yet)";
    // Type layers: our own saved text, or Photoshop's text read into an editable type layer.
    const QString textSum = QJsonDocument::fromJson(L.ownLayerJson).object().value("h").toObject().value("text").toString();
    const bool ownText = !L.ownTypeData.isEmpty() && (textSum.isEmpty() || textSum == sectionSum(L.blocks, "text"));
    if (ownText) {
        const QJsonObject o = QJsonDocument::fromJson(L.ownTypeData).object();
        if (!o.isEmpty()) {
            TextData d = TextData::fromJson(o);
            d.rasterOffset = layer->offset;
            layer->text = std::make_shared<TextData>(d);
        }
    } else if (!L.typeData.isEmpty()) {
        TextData d;
        if (TextEngine::parsePsdText(L.typeData, d, ctx.dpi)) {
            d.rasterOffset = layer->offset;
            layer->text = std::make_shared<TextData>(d);
        }
    }
    if (L.unsupported.contains("text") && !layer->text)
        notes << "text (kept as pixels)";
    if (left.contains("smart object"))
        notes << "smart object (kept as pixels)";
    if ((left.contains("vector") || left.contains("fill")) && hasPixels
        && !L.unsupported.contains("text") && !layer->text)
        notes << "shape or fill (kept as pixels)";
    if (!known) {
        notes << "unknown blend mode";
        t_fileKeep->lost << QString("Layer \"%1\": its blend mode, which isn't known here").arg(L.name);
    }
    layer->unsupportedNote = notes.join(", ");
    keepBlocks(layer.get(), L, ctx.dpi);
    return layer;
}

// All planes of the flattened image data (colour, transparency, alpha channels), 8 bits each.
std::vector<std::vector<uchar>> readMergedPlanes(Reader& r, Context& ctx, int count,
                                                 std::vector<std::vector<float>>* deep = nullptr, int nColorDeep = 0)
{
    const Header& h = ctx.h;
    const int compression = r.u16();
    count = std::min(count, int(h.channels));
    std::vector<std::vector<uchar>> planes(static_cast<size_t>(count));
    std::vector<quint32> counts;
    if (compression == 1) {
        counts.resize(size_t(h.channels) * h.height);
        for (auto& c : counts)
            c = h.version == 2 ? r.u32() : r.u16();
    }
    for (int c = 0; c < count; ++c) {
        std::vector<float>* outF = nullptr;
        if (deep && c <= nColorDeep) {
            deep->resize(size_t(nColorDeep + 1));
            outF = &(*deep)[size_t(c)];
        }
        if (!decodePlane(r, compression, h.width, h.height, h.depth, h.version, r.size(), planes[size_t(c)],
                         compression == 1 ? counts.data() + size_t(c) * h.height : nullptr, outF, c < nColorDeep))
            throw ParseError("The flattened image data could not be read.");
        if (compression >= 2)
            break; // ZIP merged data isn't used by Photoshop; stop here
    }
    return planes;
}

QImage readMerged(Reader& r, Context& ctx, int nAlpha, std::vector<std::vector<uchar>>* alphaPlanes, QImage* deepOut = nullptr)
{
    const Header& h = ctx.h;
    const int nColor = colorChannelCount(h.mode);
    const bool transparency = h.channels - nAlpha > nColor;
    std::vector<std::vector<float>> deep;
    const bool wantDeep = deepOut && h.depth >= 16 && (h.mode == RGB || h.mode == Grayscale || h.mode == Duotone);
    std::vector<std::vector<uchar>> planes = readMergedPlanes(r, ctx, h.channels, wantDeep ? &deep : nullptr, nColor);
    if (wantDeep && int(deep.size()) > nColor - 1 && !deep[0].empty()) {
        const bool deepAlpha = transparency && int(deep.size()) > nColor && !deep[size_t(nColor)].empty();
        const float* d0 = deep[0].data();
        const float* d1 = nColor >= 3 && !deep[1].empty() ? deep[1].data() : d0;
        const float* d2 = nColor >= 3 && !deep[2].empty() ? deep[2].data() : d0;
        if (deepAlpha) {
            // Merged colours are matted against white; undo that.
            std::vector<float>& a = deep[size_t(nColor)];
            for (int c = 0; c < std::min(nColor, 3); ++c) {
                std::vector<float>& v = deep[size_t(c)];
                for (size_t i = 0; i < v.size() && i < a.size(); ++i)
                    if (a[i] > 0.f && a[i] < 1.f)
                        v[i] = std::max(0.f, (v[i] - (1.f - a[i])) / a[i]);
            }
        }
        *deepOut = deepFromPlanes(h.width, h.height, d0, d1, d2, deepAlpha ? deep[size_t(nColor)].data() : nullptr);
    }
    const int nUsed = int(planes.size());

    QImage img(h.width, h.height, QImage::Format_ARGB32);
    if (img.isNull())
        throw ParseError("There isn't enough memory to open an image this large.");
    const bool hasAlpha = transparency && nUsed > nColor && !planes[size_t(nColor)].empty();
    auto plane = [&](int i) -> const uchar* {
        return i < nUsed && i < nColor && !planes[size_t(i)].empty() ? planes[size_t(i)].data() : nullptr;
    };
    for (int y = 0; y < h.height; ++y) {
        QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < h.width; ++x) {
            const size_t i = size_t(y) * h.width + x;
            QRgb c = pixelFromChannels(ctx, plane(0), plane(1), plane(2), plane(3), i);
            int a = hasAlpha ? planes[size_t(nColor)][i] : 255;
            if (hasAlpha && a > 0 && a < 255) {
                // Merged colours are matted against white; undo that.
                auto unmatte = [a](int v) { return std::clamp((v - (255 - a)) * 255 / a, 0, 255); };
                c = qRgb(unmatte(qRed(c)), unmatte(qGreen(c)), unmatte(qBlue(c)));
            }
            line[x] = qRgba(qRed(c), qGreen(c), qBlue(c), a);
        }
    }
    if (alphaPlanes) {
        for (int c = nColor + (transparency ? 1 : 0); c < nUsed; ++c)
            alphaPlanes->push_back(std::move(planes[size_t(c)]));
    }
    return img;
}

// ----------------------------------------------------------------- writing helpers
class Writer
{
public:
    QByteArray data;
    void u8(int v) { data.append(char(v)); }
    void u16(int v) { uchar b[2]; qToBigEndian<quint16>(quint16(v), b); data.append(reinterpret_cast<char*>(b), 2); }
    void i16(int v) { u16(quint16(qint16(v))); }
    void u32(quint32 v) { uchar b[4]; qToBigEndian<quint32>(v, b); data.append(reinterpret_cast<char*>(b), 4); }
    void i32(qint32 v) { u32(quint32(v)); }
    void raw(const char* s, int n) { data.append(s, n); }
    void raw(const QByteArray& b) { data.append(b); }
    void zeros(int n) { data.append(QByteArray(n, '\0')); }
    int pos() const { return int(data.size()); }
    void patch32(int at, quint32 v) { qToBigEndian<quint32>(v, reinterpret_cast<uchar*>(data.data() + at)); }
    void patch64(int at, quint64 v) { qToBigEndian<quint64>(v, reinterpret_cast<uchar*>(data.data() + at)); }
    void u64(quint64 v) { u32(quint32(v >> 32)); u32(quint32(v & 0xffffffffu)); }
    void padTo(int multiple, int from = 0)
    {
        while ((pos() - from) % multiple)
            u8(0);
    }
};

void packBits(const uchar* src, int len, QByteArray& out)
{
    int i = 0;
    while (i < len) {
        // Look for a run of identical bytes.
        int run = 1;
        while (i + run < len && run < 128 && src[i + run] == src[i])
            ++run;
        if (run >= 3) {
            out.append(char(1 - run));
            out.append(char(src[i]));
            i += run;
            continue;
        }
        // Literal sequence until the next run of 3+.
        int start = i, n = 0;
        while (i < len && n < 128) {
            if (i + 2 < len && src[i] == src[i + 1] && src[i] == src[i + 2])
                break;
            ++i;
            ++n;
        }
        out.append(char(n - 1));
        out.append(reinterpret_cast<const char*>(src + start), n);
    }
}

thread_local bool t_writePsb = false; // writing the large document format (.psb)

// Encodes a w*h plane with RLE. rowCounts receives the byte count of each row.
QByteArray rlePlane(const std::vector<uchar>& plane, int w, int h, std::vector<quint32>& rowCounts)
{
    QByteArray out;
    rowCounts.resize(size_t(h));
    for (int y = 0; y < h; ++y) {
        const int before = int(out.size());
        packBits(plane.data() + size_t(y) * w, w, out);
        rowCounts[size_t(y)] = quint32(out.size() - before);
    }
    return out;
}

thread_local bool t_write16 = false; // writing a 16- or 32-bit file
thread_local int t_writeBits = 8;     // 8, 16 or 32

// 16-bit samples as big-endian bytes (2 per sample), ready for rlePlane with rows of w*2 bytes.
std::vector<uchar> bytes16(const std::vector<quint16>& plane)
{
    std::vector<uchar> out(plane.size() * 2);
    for (size_t i = 0; i < plane.size(); ++i)
        qToBigEndian<quint16>(plane[i], out.data() + i * 2);
    return out;
}

std::vector<quint16> widen(const std::vector<uchar>& plane)
{
    std::vector<quint16> out(plane.size());
    for (size_t i = 0; i < plane.size(); ++i)
        out[i] = quint16(plane[i] * 257);
    return out;
}

QByteArray encodeLayerChannel16(const std::vector<quint16>& plane, int w, int h)
{
    Writer cw;
    cw.u16(1); // RLE
    if (w > 0 && h > 0) {
        std::vector<quint32> counts;
        const QByteArray body = rlePlane(bytes16(plane), w * 2, h, counts);
        for (quint32 c : counts)
            t_writePsb ? cw.u32(c) : cw.u16(int(c));
        cw.raw(body);
    }
    return cw.data;
}

// Big-endian 32-bit floats.
std::vector<uchar> bytes32(const std::vector<float>& plane)
{
    std::vector<uchar> out(plane.size() * 4);
    for (size_t i = 0; i < plane.size(); ++i) {
        quint32 b;
        std::memcpy(&b, &plane[i], 4);
        qToBigEndian<quint32>(b, out.data() + i * 4);
    }
    return out;
}

// 32-bit layer channel: ZIP with prediction (bytes of each row split into planes, then deltas).
QByteArray encodeLayerChannel32(const std::vector<float>& plane, int w, int h)
{
    Writer cw;
    if (w <= 0 || h <= 0) {
        cw.u16(0);
        return cw.data;
    }
    cw.u16(3);
    const std::vector<uchar> be = bytes32(plane);
    const qint64 rowBytes = qint64(w) * 4;
    QByteArray pred(int(rowBytes * h), Qt::Uninitialized);
    uchar* out = reinterpret_cast<uchar*>(pred.data());
    for (int y = 0; y < h; ++y) {
        const uchar* row = be.data() + y * rowBytes;
        uchar* o = out + y * rowBytes;
        for (int x = 0; x < w; ++x)
            for (int b = 0; b < 4; ++b)
                o[b * w + x] = row[x * 4 + b];
        for (qint64 x = rowBytes - 1; x > 0; --x)
            o[x] = uchar(o[x] - o[x - 1]);
    }
    const QByteArray z = qCompress(pred, 6);
    cw.raw(z.mid(4)); // drop Qt's length prefix: a plain zlib stream remains
    return cw.data;
}

std::vector<float> floats8(const std::vector<uchar>& plane)
{
    std::vector<float> out(plane.size());
    for (size_t i = 0; i < plane.size(); ++i)
        out[i] = plane[i] / 255.f;
    return out;
}

QByteArray encodeLayerChannel(const std::vector<uchar>& plane, int w, int h)
{
    if (t_writeBits == 32)
        return encodeLayerChannel32(floats8(plane), w, h); // masks / transparency: no gamma
    if (t_write16)
        return encodeLayerChannel16(widen(plane), w, h);
    Writer cw;
    cw.u16(1); // RLE
    if (w > 0 && h > 0) {
        std::vector<quint32> counts;
        const QByteArray body = rlePlane(plane, w, h, counts);
        for (quint32 c : counts)
            t_writePsb ? cw.u32(c) : cw.u16(int(c));
        cw.raw(body);
    }
    return cw.data;
}

QRect opaqueBounds(const QImage& img)
{
    int minX = img.width(), minY = img.height(), maxX = -1, maxY = -1;
    for (int y = 0; y < img.height(); ++y) {
        const QRgb* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            if (qAlpha(line[x])) {
                minX = std::min(minX, x);
                maxX = std::max(maxX, x);
                minY = std::min(minY, y);
                maxY = std::max(maxY, y);
            }
        }
    }
    if (maxX < 0)
        return QRect();
    return QRect(QPoint(minX, minY), QPoint(maxX, maxY));
}

thread_local int t_writeMode = 3; // PsdMode of the file being written
thread_local const ColorProfiles::Cmyk* t_writeCmyk = nullptr; // CMYK files: the document's CMYK profile

// Channel values of one (unpremultiplied) pixel in the file's colour mode.
thread_local const ColorProfiles::GrayLut* t_grayLut = nullptr; // writing a grayscale file with a gray profile

int pixelToPlanes(int mode, QRgb u, uchar* out)
{
    switch (mode) {
    case Grayscale:
        out[0] = uchar(Channels::luminance(u));
        if (t_grayLut)
            out[0] = t_grayLut->toDevice[out[0]];
        return 1;
    case CMYK: {
        int c, m, y, k;
        if (t_writeCmyk)
            t_writeCmyk->toCmyk(qRed(u), qGreen(u), qBlue(u), c, m, y, k);
        else
            Channels::rgbToCmyk(qRed(u), qGreen(u), qBlue(u), c, m, y, k);
        out[0] = uchar(255 - c); out[1] = uchar(255 - m); out[2] = uchar(255 - y); out[3] = uchar(255 - k);
        return 4;
    }
    case Lab: {
        double L, A, B;
        Channels::rgbToLab(qRed(u), qGreen(u), qBlue(u), L, A, B);
        out[0] = uchar(std::clamp(int(std::lround(L * 2.55)), 0, 255));
        out[1] = uchar(std::clamp(int(std::lround(A + 128)), 0, 255));
        out[2] = uchar(std::clamp(int(std::lround(B + 128)), 0, 255));
        return 3;
    }
    default:
        out[0] = uchar(qRed(u)); out[1] = uchar(qGreen(u)); out[2] = uchar(qBlue(u));
        return 3;
    }
}

struct OutLayer {
    QRect rect;
    std::vector<std::pair<int, QByteArray>> channels; // id, encoded data
    QByteArray blendKey;
    int opacity = 255;
    int fillOpacity = 255;
    bool clipped = false;
    bool hidden = false;
    QString name;
    int sectionType = 0;
    QByteArray sectionBlend;
    bool isBackground = false;
    QRect maskRect;
    int maskDefault = 255;
    bool maskDisabled = false;
    QByteArray blendRanges;
    bool noPixels = false; // shape, fill and adjustment layers
    int maskFlags = 0;   // 0x08: the "mask" is the vector mask, drawn
    QByteArray maskParams; // density and feather
    QByteArray typeJson; // pepT block for type layers
    std::vector<PsdKeep::Block> blocks; // text, shape, fill, adjustment, effects... in Photoshop's own form
    QByteArray ownJson;  // pepL block
    int colorLabel = 0;  // lclr block
    int locks = 0;
    const Layer* src = nullptr; // the layer this record saves (not group end markers)
    QByteArray shmd;     // frame animation states for Photoshop (mlst)
    int psdId = 0;       // lyid
};

// What the layers of the file being written need at the end of it: embedded files and patterns.
struct SharedData {
    std::vector<PsdKeep::Block> linked;  // key = which block the entry belongs in
    QHash<QString, bool> linkedIds;      // id -> the entry holds the contents
    std::vector<QByteArray> patterns;
    QSet<QString> patternIds;
    std::vector<const PsdKeep*> files;   // the files the layers came from
    double dpi = 72;
    TextEngine::DynamicContext text;
};
thread_local SharedData* t_shared = nullptr;

QJsonObject fillJson(const FillData& f)
{
    LayerStyle tmp;
    tmp.colorOverlay.fill = f;
    return tmp.toJson().value("colorOverlay").toObject().value("fill").toObject();
}

bool sameFill(const FillData& a, const FillData& b)
{
    return fillJson(a) == fillJson(b) && (a.type != FillData::Pattern || a.pattern == b.pattern);
}

void usePattern(const QImage& tile, const QString& name)
{
    if (tile.isNull() || !t_shared)
        return;
    const QString id = PsdNative::patternId(tile);
    if (t_shared->patternIds.contains(id))
        return;
    t_shared->patternIds.insert(id);
    t_shared->patterns.push_back(PsdNative::patternEntry(tile, name, id));
}

void useFill(const FillData& f)
{
    if (f.type == FillData::Pattern)
        usePattern(f.pattern, f.patternName);
}

// Puts an embedded file into the file being written, as it was stored in the original when there.
void useLinked(const PsdKeep* k, const QString& id)
{
    if (t_shared->linkedIds.contains(id) || !k || !k->file)
        return;
    const auto it = k->file->linked.constFind(id);
    if (it == k->file->linked.constEnd())
        return;
    t_shared->linked.push_back(it.value());
    t_shared->linkedIds.insert(id, it->data.startsWith("liFD"));
}

// The parts of a layer in Photoshop's own form: what the file it came from held where nothing
// changed, otherwise written from the layer as it is now. Anything drawn differently there still has
// our own data next to it (`own`).
void nativeBlocks(const Layer& l, OutLayer& o, QJsonObject& own)
{
    const PsdKeep* k = l.psdKeep.get();
    auto add = [&o](const QByteArray& key, const QByteArray& data) {
        if (!key.isEmpty())
            o.blocks.push_back({key, data});
    };
    auto addAll = [&o](const std::vector<PsdKeep::Block>& b) { o.blocks.insert(o.blocks.end(), b.begin(), b.end()); };
    int samePixels = -1;
    // Blocks we couldn't read describe the layer's pixels: they only go back while those are the same.
    auto untouched = [&](bool alsoPlace) {
        if (!k || k->pixels.isEmpty())
            return false;
        if (samePixels < 0)
            samePixels = PsdKeep::checksum(l.image) == k->pixels;
        return samePixels > 0 && (!alsoPlace || (l.offset == k->offset && t_docSize == k->docSize));
    };

    // ---- type
    if (l.text) {
        const TextData cur = TextTool::currentData(&l);
        QByteArray raw;
        if (k && k->textAs && k->text.size() == 1 && k->dpi == t_shared->dpi) {
            TextData was = *k->textAs;
            const QTransform a = was.transform, b = cur.transform;
            auto near = [](double x, double y) { return std::abs(x - y) < 1e-9; };
            if (near(a.m11(), b.m11()) && near(a.m12(), b.m12()) && near(a.m21(), b.m21()) && near(a.m22(), b.m22())) {
                was.transform = cur.transform;
                was.rasterOffset = cur.rasterOffset;
                if (was.toJson() == cur.toJson())
                    raw = PsdNative::moveTextBlock(k->text[0].data, b.dx() - a.dx(), b.dy() - a.dy());
            }
        }
        if (raw.isEmpty())
            raw = PsdNative::textBlock(TextEngine::expandDynamic(cur, t_shared->text), t_shared->dpi);
        if (!raw.isEmpty())
            add("TySh", raw);
    } else if (k && !k->text.empty() && !k->textAs && untouched(false)) {
        for (const PsdKeep::Block& b : k->text)
            add(b.key, PsdNative::moveTextBlock(b.data, l.offset.x() - k->offset.x(), l.offset.y() - k->offset.y()));
    }

    // ---- adjustments
    if (l.adjustment) {
        const QJsonObject now = Adjustments::toJson(*l.adjustment);
        own["adjustment"] = now;
        if (k && k->adjustmentAs && !k->adjustment.empty() && Adjustments::toJson(*k->adjustmentAs) == now) {
            addAll(k->adjustment);
        } else {
            QByteArray key;
            const QByteArray data = Adjustments::toPsd(*l.adjustment, &key);
            if (key == "CgEd") {
                // The old form comes first; the newer block replaces its values.
                PsdDescWriter w;
                const QJsonObject& p = l.adjustment->params;
                w.u16(int(p.value("brightness").toDouble()) & 0xffff);
                w.u16(int(p.value("contrast").toDouble()) & 0xffff);
                w.u16(127);
                w.u16(0);
                add("brit", w.d);
            }
            add(key, data);
        }
    } else if (k && !k->adjustment.empty() && !k->adjustmentAs && untouched(false)) {
        addAll(k->adjustment);
    }

    // ---- fill layers and shapes
    auto addFill = [&](const FillData& f, bool stroked) {
        const auto [key, desc] = PsdNative::fillContent(f);
        useFill(f);
        add(stroked ? QByteArray("vscg") : key, stroked ? key + desc.versioned() : desc.versioned());
    };
    if (l.fill) {
        own["fill"] = fillJson(*l.fill);
        if (k && k->fillAs && !k->fill.empty() && sameFill(*k->fillAs, *l.fill))
            addAll(k->fill);
        else
            addFill(*l.fill, false);
    } else if (!l.shape && k && !k->fill.empty() && !k->fillAs && !k->shapeAs && untouched(true)) {
        addAll(k->fill);
    }
    QByteArray outline;
    if (l.shape) {
        const ShapeData sd = Shapes::current(l);
        own["shape"] = sd.toJson();
        bool stroked = sd.stroke.enabled || !sd.fillEnabled, sameLook = false, sameAll = false;
        if (k && k->shapeAs) {
            ShapeData was = *k->shapeAs;
            was.rasterOffset = sd.rasterOffset;
            const QJsonObject a = was.toJson(), b = sd.toJson();
            sameAll = a == b && k->docSize == t_docSize;
            sameLook = sameFill(was.fill, sd.fill) && a.value("stroke") == b.value("stroke") && was.fillEnabled == sd.fillEnabled
                       && !k->fill.empty() && k->dpi == t_shared->dpi;
        }
        if (sameLook) {
            addAll(k->fill);
            stroked = std::any_of(k->fill.begin(), k->fill.end(), [](const PsdKeep::Block& b) { return b.key == "vscg"; });
        } else {
            addFill(sd.fill, stroked);
            if (stroked)
                add("vstk", PsdNative::strokeBlock(sd, t_shared->dpi));
        }
        if (sameAll) {
            addAll(k->origin);
        } else {
            const QByteArray origin = PsdNative::originBlock(sd, t_shared->dpi);
            if (!origin.isEmpty())
                add("vogk", origin);
        }
        PsdDescWriter v;
        v.u32(3);
        v.u32(0);
        add(stroked ? "vsms" : "vmsk", v.d + pathRecords(sd.path, t_docSize));
    } else if (l.vmask) {
        own["vmask"] = true;
        PsdDescWriter v;
        v.u32(3);
        v.u32((l.vmask->invert ? 1u : 0u) | (l.vmask->enabled ? 0u : 4u));
        add("vmsk", v.d + pathRecords(l.vmask->path, t_docSize));
        if (k && k->vmaskAs == l.vmask && k->docSize == t_docSize)
            addAll(k->origin);
    }

    // ---- smart objects
    if (l.smart) {
        // Saved in document coordinates: the pixels may be trimmed on save, moving the layer offset.
        SmartObjectData sd = *l.smart;
        sd.quad = sd.currentQuad(l);
        QString id;
        const SmartObjectData* was = k ? k->smartAs.get() : nullptr;
        if (was && !k->smart.empty() && was->contents == sd.contents && was->mesh == sd.mesh && was->filters == sd.filters
            && was->filtersEnabled == sd.filtersEnabled && was->filterMask == sd.filterMask && was->linkedPath == sd.linkedPath
            && k->file && k->file->linked.contains(k->smartUid)) {
            id = k->smartUid;
            useLinked(k, id);
            for (const PsdKeep::Block& b : k->smart)
                add(b.key, PsdNative::movePlaced(b.key, b.data, sd.quad));
        } else if (!sd.contents.isEmpty()) {
            id = PsdNative::smartId(sd.uid, sd.contents);
            if (!t_shared->linkedIds.contains(id)) {
                t_shared->linked.push_back({"lnk2", PsdNative::embeddedFile(sd, id)});
                t_shared->linkedIds.insert(id, true);
            }
            add("PlLd", PsdNative::placedBlockOld(sd, sd.quad, id));
            add("SoLd", PsdNative::placedBlock(sd, sd.quad, id, t_shared->dpi));
        }
        const bool stored = t_shared->linkedIds.value(id);
        QJsonObject so = SmartObjects::toJson(sd, !stored); // the contents are in the file only once
        if (stored)
            so["lnk"] = id;
        own["smart"] = so;
    } else if (k && !k->smart.empty() && !k->smartAs && untouched(true)) {
        useLinked(k, k->smartUid);
        addAll(k->smart);
    }

    // ---- layer effects
    if (l.style) {
        const QJsonObject now = l.style->toJson();
        own["style"] = now;
        if (k && k->styleAs && !k->style.empty() && k->styleAs->toJson() == now
            && (k->styleAt == LayerStyles::shapeOrigin(l) || !(l.style->patternOverlay.on || l.style->stroke.fill.type == FillData::Pattern))) {
            addAll(k->style);
        } else {
            const LayerStyle st = LayerStyles::withPatternsAt(*l.style, LayerStyles::shapeOrigin(l));
            useFill(st.patternOverlay.fill);
            useFill(st.stroke.fill);
            for (const StrokeFx& s : st.moreStrokes)
                useFill(s.fill);
            if (st.bevel.textureOn)
                usePattern(st.bevel.texture, st.bevel.textureName);
            if (!st.moreDropShadows.empty() || !st.moreInnerShadows.empty() || !st.moreColorOverlays.empty()
                || !st.moreGradientOverlays.empty() || !st.moreStrokes.empty())
                add("lmfx", LayerStyles::toPsd(st, true)); // (with both blocks there, Photoshop only looks at the older one)
            else
                add("lfx2", LayerStyles::toPsd(st));
        }
    } else if (k && !k->style.empty() && !k->styleAs) {
        addAll(k->style);
    }

    // ---- artboards
    if (l.isArtboard()) {
        own["artboard"] = QJsonArray{l.artboard.x(), l.artboard.y(), l.artboard.width(), l.artboard.height()};
        own["artboardColor"] = l.artboardColor.name(QColor::HexArgb);
        if (k && !k->artboard.empty() && k->artboardAs == l.artboard && k->artboardColorAs == l.artboardColor)
            addAll(k->artboard);
        else
            add("artb", PsdNative::artboardBlock(l.artboard, l.artboardColor));
    }

    if (k)
        addAll(k->misc);

    // Our own data names the pattern entries written into this file.
    auto nameTile = [](QJsonObject holder, const QString& key, const QImage& tile) {
        const QString id = tile.isNull() ? QString() : PsdNative::patternId(tile);
        if (!id.isEmpty() && t_shared->patternIds.contains(id))
            holder[key] = id;
        return holder;
    };
    if (l.fill && l.fill->type == FillData::Pattern)
        own["fill"] = nameTile(own["fill"].toObject(), "patternId", l.fill->pattern);
    if (l.shape && l.shape->fill.type == FillData::Pattern) {
        QJsonObject so = own["shape"].toObject(), fo = so["fill"].toObject();
        so["fill"] = nameTile(fo, "patternId", l.shape->fill.pattern);
        own["shape"] = so;
    }
    if (l.style) {
        QJsonObject so = own["style"].toObject();
        for (const auto& [name, fill] : {std::pair<const char*, const FillData*>{"patternOverlay", &l.style->patternOverlay.fill},
                                         {"stroke", &l.style->stroke.fill}}) {
            if (fill->type != FillData::Pattern || !so.contains(name))
                continue;
            QJsonObject fx = so[name].toObject();
            fx["fill"] = nameTile(fx["fill"].toObject(), "patternId", fill->pattern);
            so[name] = fx;
        }
        if (l.style->bevel.textureOn && so.contains("bevel"))
            so["bevel"] = nameTile(so["bevel"].toObject(), "textureId", l.style->bevel.texture);
        own["style"] = so;
    }
    o.noPixels = std::any_of(o.blocks.begin(), o.blocks.end(), [](const PsdKeep::Block& b) {
        const BlockGroup g = blockGroup(b.key);
        return g == BlockGroup::Fill || g == BlockGroup::Adjustment;
    });

    // Checksums of these blocks, so that a change made in another program is noticed on reading.
    QJsonObject sums;
    for (const char* part : {"text", "adjustment", "fill", "shape", "smart", "style", "artboard"}) {
        if (qstrcmp(part, "text") == 0 ? !l.text : !own.contains(part))
            continue;
        const QString sum = sectionSum(o.blocks, part);
        if (!sum.isEmpty())
            sums[part] = sum;
    }
    if (!sums.isEmpty())
        own["h"] = sums;
}

// Layer mask settings: density and feather of the painted mask and of the vector mask.
QByteArray maskParams(const Layer& l)
{
    int bits = 0;
    PsdDescWriter w;
    auto feather = [&w](double v) {
        quint64 u;
        std::memcpy(&u, &v, 8);
        w.u32(quint32(u >> 32));
        w.u32(quint32(u));
    };
    if (l.mask.density != 255) {
        bits |= 1;
        w.d.append(char(l.mask.density));
    }
    if (l.mask.feather > 0) {
        bits |= 2;
        feather(l.mask.feather);
    }
    if (l.vmask && l.vmask->density != 255) {
        bits |= 4;
        w.d.append(char(l.vmask->density));
    }
    if (l.vmask && l.vmask->feather > 0) {
        bits |= 8;
        feather(l.vmask->feather);
    }
    return bits ? QByteArray(1, char(bits)) + w.d : QByteArray();
}

void collectLayers(const Layer& group, std::vector<OutLayer>& out)
{
    for (const auto& child : group.children) {
        // Live filters and live masks are written the way they look now (our own data brings them back).
        LayerPtr stand;
        const bool liveFilter = child->adjustment && child->adjustment->kind == AdjKind::LiveFilter && !child->live.isNull();
        if (liveFilter) {
            stand = std::make_shared<Layer>(*child);
            stand->children.clear();
            stand->image = child->live.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            stand->offset = QPoint();
            if (HighBit::isFloatImage(child->live))
                HighBit::setHi(stand.get(), child->live, t_writeBits == 32 ? 32 : 16);
        }
        if (child->liveMask && child->liveMask->enabled && !child->liveMaskImage.isNull()) {
            if (!stand) {
                stand = std::make_shared<Layer>(*child);
                stand->children = child->children;
            }
            stand->mask = LiveMasks::baked(*child, child->liveMaskImage.size());
        }
        const Layer& l = stand ? *stand : *child;
        if (l.isGroup) {
            OutLayer end;
            end.name = "</Layer group>";
            end.sectionType = 3;
            end.blendKey = "norm";
            for (int id : {-1, 0, 1, 2})
                end.channels.push_back({id, encodeLayerChannel({}, 0, 0)});
            out.push_back(end);
            collectLayers(l, out);
        }

        OutLayer o;
        o.src = child.get();
        o.name = l.name;
        o.opacity = l.opacity;
        o.fillOpacity = l.fillOpacity;
        o.clipped = l.clipped;
        o.hidden = !l.visible;
        o.isBackground = l.isBackground;
        o.blendKey = QByteArray(blendModeInfo(l.isGroup ? BlendMode::Normal : l.blend).psdKey, 4);
        o.colorLabel = l.colorLabel;
        o.locks = l.locks;
        if (l.psdKeep && l.psdKeep->file
            && std::find(t_shared->files.begin(), t_shared->files.end(), l.psdKeep->file.get()) == t_shared->files.end())
            t_shared->files.push_back(l.psdKeep->file.get());
        {
            QJsonObject own;
            nativeBlocks(l, o, own);
            own["pid"] = QString::number(l.id()); // lets layer comps find the layer again
            if (l.colorLabel)
                own["label"] = l.colorLabel;
            if (l.masterOf)
                own["masterOf"] = double(l.masterOf);
            if (l.linkId)
                own["link"] = QString::number(l.linkId);
            if (l.linearBlend)
                own["linear"] = true;
            if (l.liveMask) {
                // Other programs get the mask as it looks now; the painted one is kept for here.
                own["liveMask"] = l.liveMask->toJson();
                if (const LayerMask& m = child->mask; !m.image.isNull()) {
                    QByteArray png;
                    QBuffer buf(&png);
                    buf.open(QIODevice::WriteOnly);
                    m.image.save(&buf, "PNG");
                    own["liveMaskPaint"] = QJsonObject{{"x", m.offset.x()}, {"y", m.offset.y()}, {"def", m.defaultColor},
                                                       {"on", m.enabled}, {"density", m.density}, {"feather", m.feather},
                                                       {"png", QString::fromLatin1(png.toBase64())}};
                }
            }
            if (l.cloneOf) {
                own["cloneOf"] = QString::number(l.cloneOf);
                own["cloneDelta"] = QJsonArray{l.cloneDelta.x(), l.cloneDelta.y()};
            }
            if (l.recipe)
                own["recipe"] = *l.recipe;
            if (l.frameShape)
                own["frame"] = QJsonArray{l.frameShape, l.frameRect.x(), l.frameRect.y(), l.frameRect.width(), l.frameRect.height()};
            if (!own.isEmpty())
                o.ownJson = QJsonDocument(own).toJson(QJsonDocument::Compact);
        }
        const bool special = l.isSpecial() && !liveFilter;
        if (l.isGroup || special) {
            if (!l.isGroup) {
                o.rect = QRect();
                for (int id = -1; id < colorChannelCount(t_writeMode); ++id)
                    o.channels.push_back({id, encodeLayerChannel({}, 0, 0)});
            }
        }
        if (special) {
            // adjustment / fill layers have no pixels of their own
        } else if (l.isGroup) {
            o.sectionType = l.expanded ? 1 : 2;
            o.sectionBlend = QByteArray(blendModeInfo(l.blend).psdKey, 4);
            if (l.blend == BlendMode::PassThrough)
                o.blendKey = "pass";
            else
                o.blendKey = o.sectionBlend;
            for (int id = -1; id < colorChannelCount(t_writeMode); ++id)
                o.channels.push_back({id, encodeLayerChannel({}, 0, 0)});
        } else {
            const QImage img = l.image.convertToFormat(QImage::Format_ARGB32);
            QRect local = opaqueBounds(img);
            if (l.isBackground)
                local = img.rect();
            o.rect = local.isValid() ? local.translated(l.offset) : QRect();
            const int w = local.width(), h = local.height();
            const int nColor = colorChannelCount(t_writeMode);
            std::vector<uchar> pa;
            std::vector<std::vector<uchar>> pc(static_cast<size_t>(nColor));
            if (local.isValid()) {
                const size_t n = size_t(w) * h;
                pa.resize(n);
                for (auto& v : pc)
                    v.resize(n);
                uchar vals[4];
                for (int y = 0; y < h; ++y) {
                    const QRgb* line = reinterpret_cast<const QRgb*>(img.constScanLine(local.top() + y)) + local.left();
                    for (int x = 0; x < w; ++x) {
                        const size_t i = size_t(y) * w + x;
                        pa[i] = uchar(qAlpha(line[x]));
                        pixelToPlanes(t_writeMode, line[x], vals);
                        for (int c = 0; c < nColor; ++c)
                            pc[size_t(c)][i] = vals[c];
                    }
                }
            }
            if (t_writeBits == 32 && local.isValid()) {
                // 32-bit file: the layer's float values in linear light.
                const QImage deep = HighBit::mergedFloat(l, l.image);
                const size_t n = size_t(w) * h;
                std::vector<float> qa(n);
                std::vector<std::vector<float>> qc(static_cast<size_t>(nColor), std::vector<float>(n));
                for (int y = 0; y < h; ++y) {
                    const float* line = reinterpret_cast<const float*>(deep.constScanLine(local.top() + y)) + size_t(local.left()) * 4;
                    for (int x = 0; x < w; ++x, line += 4) {
                        const size_t i = size_t(y) * w + x;
                        const float a = line[3];
                        qa[i] = a;
                        const float inv = a > 0.f ? 1.f / a : 0.f;
                        const float r = HighBit::toLinear(line[0] * inv), g = HighBit::toLinear(line[1] * inv),
                                    b = HighBit::toLinear(line[2] * inv);
                        if (nColor == 1) {
                            qc[0][i] = 0.299f * r + 0.587f * g + 0.114f * b;
                        } else {
                            qc[0][i] = r;
                            qc[1][i] = g;
                            qc[2][i] = b;
                        }
                    }
                }
                if (!l.isBackground)
                    o.channels.push_back({-1, encodeLayerChannel32(qa, w, h)});
                for (int c = 0; c < nColor; ++c)
                    o.channels.push_back({c, encodeLayerChannel32(qc[size_t(c)], w, h)});
            } else if (t_write16 && local.isValid()) {
                // 16-bit file: the layer's 16-bit values (8-bit ones widened where a tool changed them).
                const QImage deep = HighBit::merged16(l).convertToFormat(QImage::Format_RGBA64);
                const size_t n = size_t(w) * h;
                std::vector<quint16> qa(n);
                std::vector<std::vector<quint16>> qc(static_cast<size_t>(nColor), std::vector<quint16>(n));
                for (int y = 0; y < h; ++y) {
                    const QRgba64* line = reinterpret_cast<const QRgba64*>(deep.constScanLine(local.top() + y)) + local.left();
                    for (int x = 0; x < w; ++x) {
                        const size_t i = size_t(y) * w + x;
                        const QRgba64 v = line[x];
                        qa[i] = v.alpha();
                        if (nColor == 1) {
                            qc[0][i] = quint16(std::clamp((v.red() * 299LL + v.green() * 587LL + v.blue() * 114LL + 500) / 1000, 0LL, 65535LL));
                            if (t_grayLut)
                                qc[0][i] = t_grayLut->toDevice16[qc[0][i]];
                        } else {
                            qc[0][i] = v.red();
                            qc[1][i] = v.green();
                            qc[2][i] = v.blue();
                        }
                    }
                }
                if (!l.isBackground)
                    o.channels.push_back({-1, encodeLayerChannel16(qa, w, h)});
                for (int c = 0; c < nColor; ++c)
                    o.channels.push_back({c, encodeLayerChannel16(qc[size_t(c)], w, h)});
            } else {
                if (!l.isBackground)
                    o.channels.push_back({-1, encodeLayerChannel(pa, w, h)});
                for (int c = 0; c < nColor; ++c)
                    o.channels.push_back({c, encodeLayerChannel(pc[size_t(c)], w, h)});
            }
            if (l.text) {
                // Keep the text editable when the file is opened here again.
                TextData d = TextTool::currentData(&l);
                d.rasterOffset = o.rect.isValid() ? o.rect.topLeft() : l.offset;
                o.typeJson = QJsonDocument(d.toJson()).toJson(QJsonDocument::Compact);
            }
        }

        o.blendRanges = writeBlendRanges(l);
        o.maskParams = maskParams(l);
        const VectorMask* drawn = l.mask.image.isNull() && !o.maskParams.isEmpty() ? l.vmask.get() : nullptr;
        if (drawn && !drawn->raster.isNull()) {
            // A soft vector mask: its settings live with the (drawn) mask.
            o.maskRect = drawn->rect;
            o.maskDefault = 0;
            o.maskFlags = 0x08;
            std::vector<uchar> pm(size_t(o.maskRect.width()) * o.maskRect.height());
            for (int y = 0; y < o.maskRect.height(); ++y)
                std::memcpy(pm.data() + size_t(y) * o.maskRect.width(), drawn->raster.constScanLine(y), size_t(o.maskRect.width()));
            o.channels.push_back({-2, encodeLayerChannel(pm, o.maskRect.width(), o.maskRect.height())});
        }
        if (!l.mask.image.isNull()) {
            o.maskRect = l.mask.bounds();
            o.maskDefault = l.mask.defaultColor;
            o.maskDisabled = !l.mask.enabled;
            std::vector<uchar> pm(size_t(l.mask.image.width()) * l.mask.image.height());
            for (int y = 0; y < l.mask.image.height(); ++y)
                std::memcpy(pm.data() + size_t(y) * l.mask.image.width(), l.mask.image.constScanLine(y),
                            size_t(l.mask.image.width()));
            o.channels.push_back({-2, encodeLayerChannel(pm, l.mask.image.width(), l.mask.image.height())});
        }
        out.push_back(std::move(o));
    }
}

// Frame ids we give our animation frames in Photoshop's data.
constexpr int kPsdFrameIdBase = 1000;

// Photoshop's own frame animation data for our Anim frames: the plug-in resource ("mani").
QByteArray psdAnimResource(const QJsonObject& anim)
{
    const QJsonArray frames = anim.value("frames").toArray();
    PsdDescWriter dw;
    dw.u32(16);
    dw.begin("null", 3);
    dw.lng("AFSt", 0);
    dw.list("FrIn", int(frames.size()));
    for (int i = 0; i < frames.size(); ++i) {
        dw.d.append("Objc");
        dw.begin("null", 3);
        dw.lng("FrID", kPsdFrameIdBase + i);
        dw.lng("FrDl", int(std::lround(frames[i].toObject().value("d").toDouble() * 100)));
        dw.enumv("FrDs", "FrmD", "Auto");
    }
    dw.list("FSts", 1);
    dw.d.append("Objc");
    dw.begin("null", 4);
    dw.lng("FsID", 1);
    dw.lng("AFrm", std::clamp(anim.value("cur").toInt(), 0, std::max(0, int(frames.size()) - 1)));
    dw.list("FsFr", int(frames.size()));
    for (int i = 0; i < frames.size(); ++i) {
        dw.d.append("long");
        dw.u32(quint32(kPsdFrameIdBase + i));
    }
    dw.lng("LCnt", std::max(0, anim.value("loops").toInt()));
    QByteArray ands = dw.d;
    while (ands.size() % 2)
        ands.append('\0');

    Writer w;
    w.raw("mani", 4);
    w.raw("IRFR", 4);
    Writer body;
    body.raw("8BIM", 4);
    body.raw("AnDs", 4);
    body.u32(quint32(ands.size()));
    body.raw(ands);
    body.raw("8BIM", 4);
    body.raw("Roll", 4);
    body.u32(8);
    body.zeros(8);
    w.u32(quint32(body.data.size()));
    w.raw(body.data);
    return w.data;
}

// A layer's states in each frame (Photoshop "shmd" block holding one "mlst" item). The saved
// pixels are where the layer is now, so offsets are measured from there.
QByteArray psdLayerStatesBlock(const QJsonObject& anim, const Layer& l, int psdId, const QByteArray& before)
{
    const QJsonArray frames = anim.value("frames").toArray();
    const int cur = anim.value("cur").toInt();
    const QString key = QString::number(l.id());
    PsdDescWriter dw;
    dw.u32(16);
    dw.begin("null", 2);
    dw.lng("LaID", psdId);
    dw.list("LaSt", int(frames.size()));
    for (int i = 0; i < frames.size(); ++i) {
        const QJsonObject st = frames[i].toObject().value("layers").toObject().value(key).toObject();
        const bool live = i == cur || st.isEmpty();
        const bool vis = live ? l.visible : st.value("v").toBool(true);
        const int op = live ? l.opacity : st.value("op").toInt(255);
        QPoint d;
        if (!live && !l.isGroup && st.contains("x"))
            d = QPoint(st.value("x").toInt(), st.value("y").toInt()) - l.offset;
        dw.d.append("Objc");
        dw.begin("null", l.isGroup ? 3 : 4);
        dw.boolean("enab", vis);
        dw.list("FrLs", 1);
        dw.d.append("long");
        dw.u32(quint32(kPsdFrameIdBase + i));
        if (!l.isGroup) {
            dw.object("Ofst", "null", 2);
            dw.lng("Hrzn", d.x());
            dw.lng("Vrtc", d.y());
        }
        dw.object("blendOptions", "null", 1);
        dw.unitF("Opct", "#Prc", op / 255.0 * 100.0);
    }
    QByteArray mlst = dw.d;
    while (mlst.size() % 2)
        mlst.append('\0');
    // Other items of the original block (layer comps...) stay.
    Writer others;
    int count = 1;
    PsdDescReader r{before, 0};
    for (int n = before.size() >= 4 ? int(r.u32()) : 0; n > 0 && r.ok; --n) {
        const int start = r.pos;
        r.bytes(4);
        const QByteArray key = r.bytes(4);
        r.bytes(4);
        const int len = int(r.u32());
        if (len < 0 || r.pos + len > before.size())
            break;
        r.pos += len;
        if (key != "mlst") {
            others.raw(before.mid(start, r.pos - start));
            ++count;
        }
    }
    Writer w;
    w.u32(quint32(count));
    w.raw("8BIM", 4);
    w.raw("mlst", 4);
    w.zeros(4); // copy flag + padding
    w.u32(quint32(mlst.size()));
    w.raw(mlst);
    w.raw(others.data);
    return w.data;
}

void writeTaggedBlock(Writer& w, const char* key, const QByteArray& payload)
{
    w.raw("8BIM", 4);
    w.raw(key, 4);
    QByteArray p = payload;
    while (p.size() % 4)
        p.append('\0');
    if (t_writePsb && isBigKey(QByteArray(key, 4)))
        w.u64(quint64(p.size()));
    else
        w.u32(quint32(p.size()));
    w.raw(p);
}

// Blocks after the layers: embedded files, patterns, and what the original file had there.
void writeGlobalBlocks(Writer& w, const PsdKeep* kept, SharedData& shared)
{
    auto entry = [](QByteArray& out, const QByteArray& data) {
        while (out.size() % 4)
            out.append('\0');
        out.append(data);
    };
    std::vector<PsdKeep::Block> lists; // embedded files, by the block they belong in
    for (const PsdKeep::Block& e : shared.linked) {
        auto it = std::find_if(lists.begin(), lists.end(), [&](const PsdKeep::Block& b) { return b.key == e.key; });
        if (it == lists.end())
            it = lists.insert(lists.end(), {e.key, {}});
        PsdDescWriter len;
        len.u32(0);
        len.u32(quint32(e.data.size()));
        entry(it->data, len.d + e.data);
    }
    for (const PsdKeep::Block& b : lists)
        writeTaggedBlock(w, b.key.constData(), b.data);
    QByteArray patterns;
    auto pattern = [&](const QByteArray& data) {
        PsdDescWriter len;
        len.u32(quint32(data.size()));
        entry(patterns, len.d + data);
    };
    if (kept && std::find(shared.files.begin(), shared.files.end(), kept) == shared.files.end())
        shared.files.push_back(kept);
    for (const PsdKeep* f : shared.files)
        for (auto it = f->patterns.begin(); it != f->patterns.end(); ++it)
            if (!shared.patternIds.contains(it.key())) {
                shared.patternIds.insert(it.key());
                pattern(it.value());
            }
    for (const QByteArray& p : shared.patterns)
        pattern(p);
    if (!patterns.isEmpty())
        writeTaggedBlock(w, "Patt", patterns);
    if (kept)
        for (const PsdKeep::Block& b : kept->global)
            writeTaggedBlock(w, b.key.constData(), b.data);
}

// Photoshop frame animations: the frame list lives in a plug-in image resource ("mani" > "AnDs"),
// and each layer says how it looks in which frames in its metadata block ("shmd" > "mlst").
// Builds our Anim data (frames with per-layer visibility, position and opacity).
struct BigReader {
    const QByteArray& d;
    int pos = 0;
    bool need(int n) const { return pos >= 0 && pos + n <= d.size(); }
    quint32 u32()
    {
        if (!need(4)) { pos = d.size() + 1; return 0; }
        const quint32 v = qFromBigEndian<quint32>(reinterpret_cast<const uchar*>(d.constData() + pos));
        pos += 4;
        return v;
    }
    QByteArray bytes(int n)
    {
        if (n < 0 || !need(n)) { pos = d.size() + 1; return {}; }
        const QByteArray b = d.mid(pos, n);
        pos += n;
        return b;
    }
};

QVariantMap psdAnimDescriptor(const QByteArray& plugin)
{
    BigReader r{plugin};
    if (r.bytes(4) != "mani" || r.bytes(4) != "IRFR")
        return {};
    const quint32 len = r.u32();
    const int end = std::min(int(plugin.size()), r.pos + int(std::min<quint32>(len, 1u << 30)));
    while (r.pos + 12 <= end) {
        if (r.bytes(4) != "8BIM")
            break;
        const QByteArray key = r.bytes(4);
        const quint32 n = r.u32();
        const int next = r.pos + int(std::min<quint32>(n, 1u << 30));
        if (key == "AnDs" && n > 4) {
            const QByteArray body = plugin.mid(r.pos, int(n));
            PsdDescReader dr{body};
            dr.pos = 4; // version
            QVariantMap m = dr.descriptor();
            if (!m.isEmpty())
                return m;
        }
        r.pos = next;
    }
    return {};
}

QVariantList psdLayerStates(const QByteArray& shmd)
{
    BigReader r{shmd};
    const quint32 count = r.u32();
    for (quint32 i = 0; i < count && i < 1000 && r.need(16); ++i) {
        r.bytes(4); // 8BIM / 8ELE
        const QByteArray key = r.bytes(4);
        r.bytes(4); // copy flag + padding
        const quint32 n = r.u32();
        if (!r.need(int(std::min<quint32>(n, 1u << 30))))
            break;
        if (key == "mlst" && n > 4) {
            const QByteArray body = shmd.mid(r.pos, int(n));
            PsdDescReader dr{body};
            dr.pos = 4;
            return dr.descriptor().value("LaSt").toList();
        }
        r.pos += int(n);
    }
    return {};
}

void importPsdFrames(Document* doc, const QList<QByteArray>& plugins,
                     const std::vector<std::pair<const LayerRecord*, Layer*>>& links)
{
    QVariantMap anim;
    for (const QByteArray& p : plugins) {
        anim = psdAnimDescriptor(p);
        if (!anim.isEmpty())
            break;
    }
    const QVariantList info = anim.value("FrIn").toList();
    if (info.isEmpty())
        return;
    QHash<qint64, double> delays;
    QList<qint64> order;
    for (const QVariant& v : info) {
        const QVariantMap f = v.toMap();
        const qint64 id = f.value("FrID").toLongLong();
        delays.insert(id, f.value("FrDl").toDouble() / 100.0);
        order << id;
    }
    // The first frame set (Photoshop has one) gives the order, loops and the frame shown now.
    int loops = 0, active = 0;
    const QVariantList sets = anim.value("FSts").toList();
    if (!sets.isEmpty()) {
        const QVariantMap fs = sets.first().toMap();
        QList<qint64> o;
        for (const QVariant& id : fs.value("FsFr").toList())
            if (delays.contains(id.toLongLong()))
                o << id.toLongLong();
        if (!o.isEmpty())
            order = o;
        loops = std::max(0, fs.value("LCnt").toInt());
        active = std::clamp(fs.value("AFrm").toInt(), 0, int(order.size()) - 1);
    }
    const qint64 activeId = order.value(active);

    struct State { bool set = false; bool v = true; double op = -1; double x = 0, y = 0; bool hasOfs = false; };
    // Per layer: the state for each frame id.
    std::vector<QHash<qint64, State>> perLayer(links.size());
    for (size_t i = 0; i < links.size(); ++i) {
        if (!links[i].first || links[i].first->shmd.isEmpty())
            continue;
        for (const QVariant& v : psdLayerStates(links[i].first->shmd)) {
            const QVariantMap m = v.toMap();
            State s;
            s.set = true;
            s.v = m.contains("enab") ? m.value("enab").toBool() : true;
            if (m.contains("Ofst")) {
                const QVariantMap o = m.value("Ofst").toMap();
                s.x = o.value("Hrzn").toDouble();
                s.y = o.value("Vrtc").toDouble();
                s.hasOfs = true;
            }
            const QVariantMap bo = m.value("blendOptions").toMap();
            if (bo.contains("Opct"))
                s.op = std::clamp(bo.value("Opct").toDouble(), 0.0, 100.0) / 100.0;
            for (const QVariant& id : m.value("FrLs").toList())
                perLayer[i].insert(id.toLongLong(), s);
        }
    }
    QJsonArray frames;
    for (qint64 fid : order) {
        QJsonObject layers;
        for (size_t i = 0; i < links.size(); ++i) {
            Layer* l = links[i].second;
            if (!l)
                continue;
            const State s = perLayer[i].value(fid);
            const State base = perLayer[i].value(activeId);
            QJsonObject o;
            o["v"] = s.set ? s.v : l->visible;
            o["op"] = s.set && s.op >= 0 ? int(std::lround(s.op * 255)) : l->opacity;
            if (!l->isGroup) {
                // The layer's pixels sit where the active frame puts them.
                QPoint d;
                if (s.set && s.hasOfs)
                    d = QPoint(int(std::lround(s.x - (base.hasOfs ? base.x : 0))), int(std::lround(s.y - (base.hasOfs ? base.y : 0))));
                o["x"] = l->offset.x() + d.x();
                o["y"] = l->offset.y() + d.y();
                o["mx"] = l->mask.offset.x() + d.x();
                o["my"] = l->mask.offset.y() + d.y();
            }
            layers.insert(QString::number(l->id()), o);
        }
        QJsonObject f;
        f["d"] = delays.value(fid);
        f["layers"] = layers;
        frames.append(f);
    }
    // Show the active frame (the saved visibility may not match it).
    const QJsonObject shown = frames.at(active).toObject().value("layers").toObject();
    for (const auto& link : links) {
        if (Layer* l = link.second) {
            const QJsonObject st = shown.value(QString::number(l->id())).toObject();
            l->visible = st.value("v").toBool(l->visible);
            l->opacity = st.value("op").toInt(l->opacity);
        }
    }
    QJsonObject o;
    o["frames"] = frames;
    o["cur"] = active;
    o["loops"] = loops;
    doc->root()->anim = std::make_shared<const QJsonObject>(o);
}

// Image resources to put back as they were. The others are written from the document, or describe
// parts of the original file that are rebuilt on saving.
bool keepResource(int id)
{
    static const QSet<int> ours{1005, 1006, 1007, 1024, 1025, 1026, 1032, 1033, 1036, 1039, 1045, 1046, 1047, 1053, 1057,
                                1069, 1072, 1077, 1092, 3000, kOwnResourceId, kOwnLayersId, kOwnPagesId, kOwnModelId};
    return !ours.contains(id) && !(id >= 2000 && id <= 2998);
}

} // namespace

namespace Psd {

void setIgnoreOwnData(bool on)
{
    s_ignoreOwn = on;
}

QStringList lostOnSave(const Document& doc)
{
    const PsdKeep* file = doc.root()->psdKeep.get();
    if (!file)
        return {};
    QStringList out = file->lost;
    std::function<void(const Layer&)> walk = [&](const Layer& g) {
        for (const auto& c : g.children) {
            const Layer& l = *c;
            const PsdKeep* k = l.psdKeep.get();
            if (k) {
                const QString what = QString("Layer \"%1\": ").arg(l.name);
                const bool painted = !k->pixels.isEmpty() && PsdKeep::checksum(l.image) != k->pixels;
                const bool moved = l.offset != k->offset || doc.size() != k->docSize;
                if (!l.text && !k->textAs && !k->text.empty() && painted)
                    out << what + "its text settings, because its pixels were changed here";
                if (!l.smart && !k->smartAs && !k->smart.empty() && (painted || moved))
                    out << what + "its smart object contents, because it was changed here";
                if (!l.fill && !l.shape && !k->fillAs && !k->shapeAs && !k->fill.empty() && (painted || moved))
                    out << what + "its fill or shape settings, because it was changed here";
                if (!l.adjustment && !k->adjustmentAs && !k->adjustment.empty() && painted)
                    out << what + "its adjustment settings, because its pixels were changed here";
                if (l.smart && k->smartAs && l.smart != k->smartAs) {
                    const SmartObjectData &a = *k->smartAs, &b = *l.smart;
                    const bool redrawn = a.contents != b.contents || a.mesh != b.mesh || a.filters != b.filters
                                         || a.filtersEnabled != b.filtersEnabled || a.linkedPath != b.linkedPath;
                    const bool filters = std::any_of(k->smart.begin(), k->smart.end(),
                                                     [](const PsdKeep::Block& s) { return s.data.contains("filterFX"); });
                    if (redrawn && filters)
                        out << what + "the smart filters it had in the original file";
                }
            }
            walk(l);
        }
    };
    walk(*doc.root());
    out.removeAll(QString());
    return out;
}

static Document* readData(const uchar* mapped, qint64 fileSize, const QString& folder, QString* errorMessage, QObject* parent);
static void readPages(Document* doc, const QByteArray& block);

Document* read(const QString& path, QString* errorMessage, QObject* parent)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (errorMessage)
            *errorMessage = file.errorString();
        return nullptr;
    }
    const qint64 fileSize = file.size();
    const uchar* mapped = file.map(0, fileSize);
    QByteArray buffer;
    if (!mapped) {
        buffer = file.readAll();
        mapped = reinterpret_cast<const uchar*>(buffer.constData());
    }
    return readData(mapped, fileSize, QFileInfo(path).absolutePath(), errorMessage, parent);
}

Document* fromBytes(const QByteArray& psd, QString* errorMessage, QObject* parent)
{
    return readData(reinterpret_cast<const uchar*>(psd.constData()), psd.size(), QString(), errorMessage, parent);
}

static Document* readData(const uchar* mapped, qint64 fileSize, const QString& folder, QString* errorMessage, QObject* parent)
{
    // Smart object contents can be PSD files themselves: keep the outer file's table.
    struct LinkedScope {
        QHash<QString, LinkedFile> saved;
        QString savedFolder;
        QHash<qint64, Layer*> savedPids;
        QHash<QString, QImage> savedPatterns;
        QHash<QString, QByteArray> savedPatternRaw;
        std::shared_ptr<PsdKeep> savedKeep;
        QSize savedSize;
        std::vector<Layer*> savedCanvasPatterns = t_canvasPatterns;
        bool savedElsewhere = t_savedElsewhere;
        LinkedScope(const QString& folder)
            : saved(t_linked), savedFolder(t_psdFolder), savedPids(t_pidMap), savedPatterns(t_patterns),
              savedPatternRaw(t_patternRaw), savedKeep(t_fileKeep), savedSize(t_docSize)
        {
            t_patternRaw.clear();
            t_fileKeep = std::make_shared<PsdKeep>();
            t_linked.clear();
            t_patterns.clear();
            t_psdFolder = folder;
        }
        ~LinkedScope()
        {
            t_linked = saved;
            t_psdFolder = savedFolder;
            t_pidMap = savedPids;
            t_patterns = savedPatterns;
            t_patternRaw = savedPatternRaw;
            t_fileKeep = savedKeep;
            t_docSize = savedSize;
            t_canvasPatterns = savedCanvasPatterns;
            t_savedElsewhere = savedElsewhere;
        }
    } linkedScope(folder);

    try {
        Reader r(mapped, fileSize);
        Context ctx;
        Header& h = ctx.h;
        if (r.bytes(4) != "8BPS")
            throw ParseError("This is not a Photoshop file.");
        h.version = r.u16();
        if (h.version != 1 && h.version != 2)
            throw ParseError("Unknown Photoshop file version.");
        r.skip(6);
        h.channels = r.u16();
        h.height = int(r.u32());
        h.width = int(r.u32());
        h.depth = r.u16();
        h.mode = r.u16();
        if (h.width <= 0 || h.height <= 0 || h.width > 300000 || h.height > 300000)
            throw ParseError("The image size in this file is invalid.");
        if (h.depth != 1 && h.depth != 8 && h.depth != 16 && h.depth != 32)
            throw ParseError(QString("%1-bit images are not supported.").arg(h.depth).toStdString());
        if (h.depth == 32 && h.mode != RGB && h.mode != Grayscale)
            ctx.warnings << "This file is 32 bits per channel. In this color mode it was converted to 8 bits for editing.";
        else if (h.depth == 16 && h.mode != RGB && h.mode != Grayscale && h.mode != Duotone)
            ctx.warnings << "This file is 16 bits per channel. In this color mode it was converted to 8 bits for editing.";
        if (h.mode == Duotone)
            ctx.warnings << "This duotone image opens as Grayscale (its ink settings aren't kept).";
        if (h.mode == Duotone)
            t_fileKeep->lost << "The duotone ink settings: it would be saved as a Grayscale image";
        if (h.mode == Multichannel)
            ctx.warnings << "This multichannel image opens as Grayscale.";
        if (h.mode == Multichannel)
            t_fileKeep->lost << "The separate color channels of this multichannel image: it would be saved as Grayscale";
        if (h.depth > 8 && h.mode != RGB && h.mode != Grayscale && h.mode != Duotone)
            t_fileKeep->lost << QString("The %1-bit color depth: in this color mode it would be saved with 8 bits per channel").arg(h.depth);

        // Colour mode data (palette for indexed images)
        const quint32 cmLen = r.u32();
        const qint64 cmEnd = r.pos() + cmLen;
        if (h.mode == Indexed && cmLen >= 768) {
            const uchar* p = r.ptr(768);
            for (int i = 0; i < 256; ++i)
                ctx.palette.push_back(qRgb(p[i], p[256 + i], p[512 + i]));
        }
        r.seek(cmEnd);

        // Image resources (the resolution, and our own document data)
        double dpi = 72.0;
        QJsonObject ownMeta;
        QHash<std::pair<int, int>, QByteArray> ownLayers; // layer number and kind -> JSON
        t_savedElsewhere = false;
        std::vector<Guide> guides;
        QByteArray otherPages, ownModel;
        t_lightAngle = 120;
        t_lightAltitude = 30;
        QByteArray iccProfile;
        QStringList alphaNames, unicodeAlphaNames;
        std::vector<AlphaChannel> alphaInfo;
        std::vector<std::pair<int, std::pair<QString, QByteArray>>> psdPaths;
        QList<QByteArray> pluginRes;
        std::vector<std::pair<const LayerRecord*, Layer*>> animLinks;
        const quint32 resLen = r.u32();
        const qint64 resEnd = r.pos() + resLen;
        while (r.pos() + 12 <= resEnd) {
            if (r.bytes(4) != "8BIM")
                break;
            const int id = r.u16();
            const int nameLen = r.u8();
            const QString resName = QString::fromLatin1(r.bytes(nameLen));
            if ((nameLen + 1) % 2)
                r.skip(1);
            const quint32 size = r.u32();
            const qint64 dataEnd = r.pos() + size;
            if (keepResource(id) && dataEnd <= resEnd) {
                t_fileKeep->resources.push_back({id, resName.toLatin1(), r.bytes(size)});
                r.seek(dataEnd - size);
            }
            if (id == 1032 && size >= 16) {
                r.skip(12);
                for (quint32 n = r.u32(); n > 0 && r.pos() + 5 <= dataEnd; --n) {
                    const double pos = r.i32() / 32.0;
                    guides.push_back({r.u8() == 0, pos});
                }
            } else if (id == 1037 && size >= 4) {
                t_lightAngle = r.i32();
            } else if (id == 1049 && size >= 4) {
                t_lightAltitude = r.i32();
            } else if (id == 0x03ED && size >= 16) {
                const quint32 hRes = r.u32();
                dpi = hRes / 65536.0;
                if (dpi < 1)
                    dpi = 72.0;
            } else if ((id == 1025 || (id >= 2000 && id <= 2997)) && size >= 26) {
                psdPaths.push_back({id, {resName, r.bytes(size)}});
            } else if (id == kOwnResourceId && size > 4 && !s_ignoreOwn) {
                ownMeta = QJsonDocument::fromJson(r.bytes(size)).object();
            } else if (id == kOwnLayersId && !s_ignoreOwn) {
                const qint64 end = r.pos() + size;
                while (r.pos() + 12 <= end) {
                    const int layerId = int(r.u32());
                    const quint32 kind = r.u32();
                    const qint64 n = r.u32();
                    if (r.pos() + n > end)
                        break;
                    ownLayers.insert({layerId, int(kind)}, r.bytes(int(n)));
                }
            } else if (id == kOwnPagesId && !s_ignoreOwn) {
                otherPages = r.bytes(size);
            } else if (id == kOwnModelId && !s_ignoreOwn) {
                ownModel = r.bytes(size);
            } else if (id == 1057 && size >= 9) {
                // The program that saved the file last.
                r.skip(5);
                const quint32 n = std::min<quint32>(r.u32(), quint32(size - 9) / 2);
                QString writer;
                for (quint32 k = 0; k < n; ++k)
                    writer += QChar(ushort(r.u16()));
                t_savedElsewhere = !writer.startsWith("PhotoEditorPlus");
            } else if (id >= 4000 && id < 5000 && size > 8 && size < (64u << 20)) {
                pluginRes << r.bytes(int(size));
            } else if (id == 1039 && size > 0) {
                iccProfile = r.bytes(size);
            } else if (id == 1006 && size > 0) {
                const qint64 end = r.pos() + size;
                while (r.pos() < end) {
                    const int n = r.u8();
                    if (r.pos() + n > end)
                        break;
                    alphaNames << QString::fromLatin1(r.bytes(n));
                }
            } else if (id == 1045 && size >= 4) {
                const qint64 end = r.pos() + size;
                QStringList names;
                while (r.pos() + 4 <= end) {
                    const quint32 n = r.u32();
                    if (r.pos() + qint64(n) * 2 > end)
                        break;
                    QString name;
                    for (quint32 k = 0; k < n; ++k)
                        name += QChar(ushort(r.u16()));
                    while (name.endsWith(QChar(0)))
                        name.chop(1);
                    names << name;
                }
                unicodeAlphaNames = names;
            } else if (id == 1077 && size >= 4) {
                const qint64 end = r.pos() + size;
                r.u32(); // version
                while (r.pos() + 13 <= end) {
                    AlphaChannel c;
                    const int space = r.u16();
                    const int c1 = r.u16(), c2 = r.u16(), c3 = r.u16();
                    const int c4 = r.u16();
                    if (const QColor ink = Channels::photoshopColor(space, c1, c2, c3, c4); ink.isValid())
                        c.color = ink;
                    c.opacity = std::clamp(int(r.u16()), 0, 100);
                    const int kind = r.u8();
                    c.colorMasked = kind == 1;
                    c.spot = kind == 2;
                    alphaInfo.push_back(c);
                }
            } else if (id == 1007 && size >= 14 && alphaInfo.empty()) {
                const qint64 end = r.pos() + size;
                while (r.pos() + 14 <= end) {
                    AlphaChannel c;
                    const int space = r.u16();
                    const int c1 = r.u16(), c2 = r.u16(), c3 = r.u16();
                    const int c4 = r.u16();
                    if (const QColor ink = Channels::photoshopColor(space, c1, c2, c3, c4); ink.isValid())
                        c.color = ink;
                    c.opacity = std::clamp(int(r.u16()), 0, 100);
                    const int kind = r.u8();
                    r.u8();
                    c.colorMasked = kind == 1;
                    c.spot = kind == 2;
                    alphaInfo.push_back(c);
                }
            }
            r.seek(dataEnd + (size % 2));
        }
        r.seek(resEnd);
        if (h.mode == CMYK) {
            const bool fileProfile = ColorProfiles::spaceOf(iccProfile) == ColorProfiles::Space::Cmyk
                                     && ColorProfiles::settings().cmykPolicy != 0;
            ctx.cmyk = ColorProfiles::cmyk(fileProfile ? iccProfile : QByteArray());
        }
        ctx.dpi = dpi;

        // Layer and mask information
        const qint64 lmLen = h.version == 2 ? qint64(r.u64()) : qint64(r.u32());
        const qint64 lmEnd = r.pos() + lmLen;
        std::vector<LayerRecord> records;
        bool mergedAlpha = false;
        if (lmLen > 0) {
            const qint64 liLen = h.version == 2 ? qint64(r.u64()) : qint64(r.u32());
            const qint64 liEnd = r.pos() + liLen;
            if (liLen > 0)
                parseLayerInfo(r, ctx, liEnd, records, mergedAlpha);
            r.seek(liEnd);
            if (r.pos() + 4 <= lmEnd) {
                const quint32 gmLen = r.u32(); // global mask info
                r.skip(gmLen);
            }
            // 16/32-bit documents keep their layers in a tagged block here.
            while (r.pos() + 12 <= lmEnd) {
                if (!r.peekSignature()) {
                    r.skip(1);
                    continue;
                }
                r.skip(4);
                const QByteArray key = r.bytes(4);
                const qint64 len = (h.version == 2 && isBigKey(key)) ? qint64(r.u64()) : qint64(r.u32());
                const qint64 blockEnd = r.pos() + len;
                if (blockEnd > lmEnd)
                    break;
                if ((key == "Lr16" || key == "Lr32" || key == "Layr") && records.empty())
                    parseLayerInfo(r, ctx, blockEnd, records, mergedAlpha);
                else if (key == "lnk2" || key == "lnkD" || key == "lnk3" || key == "lnkE")
                    parseLinkedBlock(key, r.bytes(int(len)));
                else if (key == "Patt" || key == "Pat2" || key == "Pat3")
                    parsePatterns(r.bytes(int(len)));
                else if (key != "Lr16" && key != "Lr32" && key != "Layr" && key != "Mt16" && key != "Mt32" && key != "Mtrn"
                         && key != "Txt2") // (its text settings are rebuilt from the type layers)
                    t_fileKeep->global.push_back({key, r.bytes(int(len))});
                r.seek(blockEnd);
            }
        }
        r.seek(lmEnd);
        if (!ownLayers.isEmpty())
            for (LayerRecord& L : records)
                for (const PsdKeep::Block& b : L.blocks)
                    if (b.key == "lyid" && b.data.size() >= 4) {
                        const int layerId = int(qFromBigEndian<quint32>(b.data.constData()));
                        if (ownLayers.contains({layerId, 'L'}))
                            L.ownLayerJson = ownLayers.value({layerId, 'L'});
                        if (ownLayers.contains({layerId, 'T'}))
                            L.ownTypeData = ownLayers.value({layerId, 'T'});
                    }

        auto* doc = new Document(QSize(h.width, h.height), parent);
        doc->setDpi(dpi);
        t_pidMap.clear();
        t_canvasPatterns.clear();
        t_docSize = QSize(h.width, h.height);
        doc->setGuides(guides);
        for (auto it = t_linked.cbegin(); it != t_linked.cend(); ++it)
            t_fileKeep->linked.insert(it.key(), it->raw);
        t_fileKeep->patterns = t_patternRaw;
        t_fileKeep->docSize = t_docSize;
        t_fileKeep->dpi = dpi;

        const QStringList& chNames = unicodeAlphaNames.size() >= alphaNames.size() ? unicodeAlphaNames : alphaNames;
        const int nAlpha = std::min(int(chNames.size()), std::max(0, int(h.channels) - colorChannelCount(h.mode)));
        std::vector<std::vector<uchar>> alphaPlanes;
        if (records.empty()) {
            // No layers: use the flattened image.
            QImage deepMerged;
            QImage merged = readMerged(r, ctx, nAlpha, &alphaPlanes, &deepMerged);
            auto bg = Layer::createPixelLayer("Background", merged);
            if (!deepMerged.isNull())
                HighBit::setHi(bg.get(), deepMerged, h.depth == 32 ? 32 : 16);
            bg->isBackground = !merged.hasAlphaChannel() || h.channels - nAlpha <= colorChannelCount(h.mode);
            doc->root()->addChild(bg);
            doc->setActiveLayer(bg.get());
        } else {
            // Build the tree. Records go bottom to top; groups start with an
            // end-marker record and finish with the group's own record.
            Layer* current = doc->root();
            QStringList unsupported;
            for (size_t i = 0; i < records.size(); ++i) {
                const LayerRecord& L = records[i];
                if (L.sectionType == 3) {
                    auto group = Layer::createGroup("Group");
                    current->addChild(group);
                    current = group.get();
                } else if (L.sectionType == 1 || L.sectionType == 2) {
                    Layer* g = current;
                    if (g == doc->root()) {
                        // Unbalanced file: make a group anyway.
                        auto group = Layer::createGroup(L.name);
                        current->addChild(group);
                        g = group.get();
                    }
                    g->name = L.name;
                    g->expanded = L.sectionType == 1;
                    g->visible = !(L.flags & 0x02);
                    g->opacity = L.opacity;
                    g->fillOpacity = L.fillOpacity;
                    g->clipped = L.clipped;
                    g->blend = blendModeFromPsdKey(L.sectionBlend.isEmpty() ? L.blendKey : L.sectionBlend);
                    if (L.blendKey == "pass")
                        g->blend = BlendMode::PassThrough;
                    readMask(L, *g);
                    applySpecialBlocks(g, L);
                    readLiveMask(L, *g);
                    readBlendRanges(L.blendRanges, *g);
                    keepBlocks(g, L, dpi);
                    animLinks.push_back({&L, g});
                    current = g->parent ? g->parent : doc->root();
                } else {
                    LayerPtr layer = buildPixelLayer(ctx, L);
                    if (!layer->unsupportedNote.isEmpty())
                        unsupported << layer->unsupportedNote;
                    current->addChild(layer);
                    animLinks.push_back({&L, layer.get()});
                }
            }
            // A bottom layer without its own transparency is the Background.
            if (!doc->root()->children.empty()) {
                Layer* bottom = doc->root()->children.front().get();
                const LayerRecord* rec = nullptr;
                for (const auto& L : records)
                    if (L.sectionType == 0) { rec = &L; break; }
                if (!bottom->isGroup && rec && !findPlane(*rec, -1) && bottom->name == "Background")
                    bottom->isBackground = true;
                doc->setActiveLayer(doc->root()->children.back().get());
            }
            if (Layer* bottom = doc->root()->children.empty() ? nullptr : doc->root()->children.front().get(); bottom && bottom->isBackground)
                bottom->locks &= Layer::LockAll; // (its other locks mean nothing here)
            unsupported.removeDuplicates();
            const bool hidden = unsupported.join(" ").contains("not shown");
            const bool flattened = unsupported.join(" ").contains("kept as pixels");
            if (hidden)
                ctx.warnings << "Some layers use settings that can't be shown here, so the image may look different from "
                                "the original. They are marked in orange in the Layers panel.";
            if (flattened)
                ctx.warnings << "Some layers (such as smart objects whose linked file couldn't be found) open as ordinary pixel "
                                "layers. They look right, but can't be edited in their original form here.";
            if (hidden || flattened)
                ctx.warnings << "Those layers are saved back unchanged as long as you don't paint on them.";
        }

        if (nAlpha > 0 && alphaPlanes.empty() && !records.empty()) {
            // Alpha channels follow the colour (and transparency) planes of the flattened image.
            try {
                std::vector<std::vector<uchar>> planes = readMergedPlanes(r, ctx, h.channels);
                for (int c = int(h.channels) - nAlpha; c < int(planes.size()); ++c)
                    alphaPlanes.push_back(std::move(planes[size_t(c)]));
            } catch (const std::exception&) {
                ctx.warnings << "The saved selections (alpha channels) in this file could not be read.";
            }
        }
        if (!alphaPlanes.empty()) {
            ChannelList cl;
            for (int c = 0; c < int(alphaPlanes.size()) && c < nAlpha; ++c) {
                const auto& pl = alphaPlanes[size_t(c)];
                if (pl.size() != size_t(h.width) * h.height)
                    continue;
                AlphaChannel ac = c < int(alphaInfo.size()) ? alphaInfo[size_t(c)] : AlphaChannel();
                ac.name = chNames.value(c, QString("Alpha %1").arg(c + 1));
                ac.image = QImage(h.width, h.height, QImage::Format_Grayscale8);
                for (int y = 0; y < h.height; ++y)
                    std::memcpy(ac.image.scanLine(y), pl.data() + size_t(y) * h.width, size_t(h.width));
                if (!ac.colorMasked)
                    ac.image.invertPixels(); // stored as ink (black = selected / full ink)
                cl.list.push_back(ac);
            }
            if (!cl.list.empty())
                doc->root()->channels = std::make_shared<const ChannelList>(cl);
        }
        {
            ColorSetup cs;
            cs.depth = h.depth >= 16 && (h.mode == RGB || h.mode == Grayscale || h.mode == Duotone) ? h.depth : 8;
            switch (h.mode) {
            case Bitmap: cs.mode = ColorMode::Bitmap; break;
            case Grayscale: case Duotone: case Multichannel: cs.mode = ColorMode::Grayscale; break;
            case Indexed: cs.mode = ColorMode::Indexed; cs.palette = ctx.palette; break;
            case CMYK: cs.mode = ColorMode::CMYK; break;
            case Lab: cs.mode = ColorMode::Lab; break;
            default: cs.mode = ColorMode::RGB; break;
            }
            if (cs.mode != ColorMode::RGB || cs.depth != 8)
                doc->root()->colorSetup = std::make_shared<const ColorSetup>(cs);
            if (cs.mode == ColorMode::Grayscale && h.depth < 32)
                Channels::applyGrayOpen(doc, iccProfile); // keeps a gray profile and shows its greys
            if (cs.mode == ColorMode::RGB)
                Channels::applyOpenPolicy(doc, iccProfile);
            else if (cs.mode == ColorMode::CMYK)
                Channels::applyOpenPolicyCmyk(doc, iccProfile);
        }
        for (Layer* l : t_canvasPatterns) { // from the canvas' corner to the layer's (groups are complete now)
            LayerStyles::movePatterns(*l, false);
            if (l->psdKeep) {
                auto k = std::make_shared<PsdKeep>(*l->psdKeep);
                k->styleAs = l->style;
                k->styleAt = LayerStyles::shapeOrigin(*l);
                l->psdKeep = k;
            }
        }
        {
            // Clone layers: saved source ids -> loaded layers.
            std::function<void(Layer*)> fixClones = [&](Layer* g) {
                for (const auto& c : g->children) {
                    if (c->cloneOf) {
                        Layer* src = t_pidMap.value(qint64(c->cloneOf), nullptr);
                        c->cloneOf = src ? src->id() : 0;
                        if (src)
                            c->cloneSeen = src->offset;
                    }
                    if (c->isGroup)
                        fixClones(c.get());
                }
            };
            fixClones(doc->root());
        }
        doc->refresh();
        doc->loadWarnings() << ctx.warnings;
        if (!ownModel.isEmpty()) {
            if (const auto model = Model3d::load(ownModel))
                doc->setModel(model);
            else
                doc->loadWarnings() << "The 3D model in this file is damaged. The textures are all there.";
        }
        if (!ownMeta.isEmpty()) {
            // Layer references in our data use the ids layers had when saved.
            QHash<QString, QString> remap;
            for (auto it = t_pidMap.begin(); it != t_pidMap.end(); ++it)
                remap.insert(QString::number(it.key()), QString::number(it.value()->id()));
            doc->meta() = remapLayerIds(ownMeta, remap);
            if (doc->meta().contains("paths")) {
                doc->root()->paths = std::make_shared<PathList>(PathList::fromJson(doc->meta().value("paths").toObject()));
                doc->meta().remove("paths");
            }
            if (doc->meta().contains("duotone")) {
                ColorSetup cs = Channels::setup(doc);
                cs.mode = ColorMode::Duotone;
                Channels::duotoneFromJson(cs, doc->meta().value("duotone").toObject());
                doc->root()->colorSetup = std::make_shared<const ColorSetup>(cs);
                doc->meta().remove("duotone");
            }
            if (doc->meta().contains("anim")) {
                doc->root()->anim = std::make_shared<const QJsonObject>(doc->meta().value("anim").toObject());
                doc->meta().remove("anim");
            }
            if (doc->meta().contains("pixelArt")) {
                PixelArt::set(doc, PixelArt::Data::fromJson(doc->meta().value("pixelArt").toObject()));
                doc->meta().remove("pixelArt");
            }
            if (doc->meta().contains("slices")) {
                doc->root()->slices = std::make_shared<const SliceList>(SliceList::fromJson(doc->meta().value("slices").toObject()));
                doc->meta().remove("slices");
            }
        }
        if (!doc->root()->slices && t_fileKeep)
            for (const PsdKeep::Resource& k : t_fileKeep->resources) {
                SliceList sl;
                if (k.id == 1050 && Slices::fromPsd(k.data, doc->size(), &sl) && !sl.items.empty())
                    doc->root()->slices = std::make_shared<const SliceList>(sl);
            }
        if (!doc->root()->anim && !pluginRes.isEmpty() && !animLinks.empty())
        {
            importPsdFrames(doc, pluginRes, animLinks); // Photoshop frame animation
            doc->refresh();
        }
        if (!doc->root()->paths && !psdPaths.empty()) {
            PathList pl;
            for (const auto& [id, np] : psdPaths) {
                VectorPath vp = VectorPath::fromPsdRecords(np.second, 0, QSize(h.width, h.height));
                if (vp.isEmpty())
                    continue;
                pl.paths.push_back({np.first.isEmpty() ? QString("Path %1").arg(pl.paths.size() + 1) : np.first, vp});
                if (id == 1025)
                    pl.work = int(pl.paths.size()) - 1;
            }
            if (!pl.paths.empty())
                doc->root()->paths = std::make_shared<PathList>(pl);
        }
        t_fileKeep->animAs = doc->root()->anim;
        doc->root()->psdKeep = t_fileKeep;
        if (!otherPages.isEmpty())
            readPages(doc, otherPages);
        return doc;
    } catch (const std::exception& e) {
        if (errorMessage)
            *errorMessage = QString::fromUtf8(e.what());
        return nullptr;
    }
}

static void readPages(Document* doc, const QByteArray& block)
{
    if (block.size() < 4)
        return;
    const qint64 jsonSize = qFromBigEndian<quint32>(block.constData());
    if (4 + jsonSize > block.size())
        return;
    const QJsonObject o = QJsonDocument::fromJson(block.mid(4, jsonSize)).object();
    auto set = std::make_shared<PageSet>();
    set->facing = o.value("facing").toBool();
    set->cover = o.value("cover").toBool(true);
    qint64 at = 4 + jsonSize;
    quint64 live = 0;
    bool missing = false;
    for (const char* key : {"pages", "masters"})
        for (const QJsonValue& v : o.value(QLatin1String(key)).toArray()) {
            const QJsonObject p = v.toObject();
            auto page = std::make_shared<DocPage>();
            page->id = quint64(p.value("id").toDouble());
            page->master = qstrcmp(key, "masters") == 0;
            page->name = p.value("name").toString();
            page->usesMaster = quint64(p.value("uses").toDouble());
            page->rev = p.value("rev").toString();
            page->size = QSize(p.value("w").toInt(), p.value("h").toInt());
            page->dpi = p.value("dpi").toDouble(72);
            page->codes = p.value("codes").toBool();
            page->numbersDone = p.value("numbers").toString();
            page->masterDone = p.value("done").toString();
            for (const QJsonValue& i : p.value("active").toArray())
                page->activePath.push_back(i.toInt());
            const qint64 n = qint64(p.value("bytes").toDouble());
            const qint64 t = qint64(p.value("thumb").toDouble());
            if (page->id == 0 || set->find(page->id) || n < 0 || t < 0 || at + n + t > block.size() || page->size.isEmpty()) {
                missing = true;
                at += std::max<qint64>(0, n) + std::max<qint64>(0, t);
                continue;
            }
            if (n > 0)
                page->setFile(block.mid(at, n));
            if (t > 0)
                page->setThumb(QImage::fromData(block.mid(at + n, t)));
            at += n + t;
            if (n == 0) { // the page this file shows
                live = page->id;
                page->size = doc->size(); // (another program may have changed it)
                page->setTree(doc->root()->shallowClone());
            }
            (page->master ? set->masters : set->pages).push_back(page);
        }
    if (!live)
        return;
    if (missing)
        doc->loadWarnings() << "A page of this document is damaged and could not be opened.";
    if (const DocPagePtr p = set->find(live); p && !p->activePath.empty())
        if (Layer* l = Pages::layerAt(doc->root(), p->activePath))
            doc->setActiveLayer(l);
    doc->adoptPages(set, live);
}

QImage readThumbnail(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const qint64 fileSize = file.size();
    const uchar* mapped = file.map(0, fileSize);
    QByteArray buffer;
    if (!mapped) {
        buffer = file.readAll();
        mapped = reinterpret_cast<const uchar*>(buffer.constData());
    }
    try {
        Reader r(mapped, fileSize);
        Context ctx;
        Header& h = ctx.h;
        if (r.bytes(4) != "8BPS")
            return {};
        h.version = r.u16();
        r.skip(6);
        h.channels = r.u16();
        h.height = int(r.u32());
        h.width = int(r.u32());
        h.depth = r.u16();
        h.mode = r.u16();
        if (h.width <= 0 || h.height <= 0 || h.width > 300000 || h.height > 300000)
            return {};
        const quint32 cmLen = r.u32();
        const qint64 cmEnd = r.pos() + cmLen;
        if (h.mode == Indexed && cmLen >= 768) {
            const uchar* p = r.ptr(768);
            for (int i = 0; i < 256; ++i)
                ctx.palette.push_back(qRgb(p[i], p[256 + i], p[512 + i]));
        }
        r.seek(cmEnd);
        const quint32 resLen = r.u32();
        const qint64 resEnd = r.pos() + resLen;
        while (r.pos() + 12 <= resEnd) {
            if (r.bytes(4) != "8BIM")
                break;
            const int id = r.u16();
            const int nameLen = r.u8();
            r.skip(nameLen + ((nameLen + 1) % 2));
            const quint32 size = r.u32();
            const qint64 dataEnd = r.pos() + size;
            if ((id == 1036 || id == 1033) && size > 28) {
                r.skip(28);
                const uchar* jpeg = r.ptr(size - 28);
                QImage img = QImage::fromData(jpeg, int(size - 28), "JPG");
                if (!img.isNull())
                    return id == 1033 ? img.rgbSwapped() : img;
            }
            r.seek(dataEnd + (size % 2));
        }
        r.seek(resEnd);
        const qint64 lmLen = h.version == 2 ? qint64(r.u64()) : qint64(r.u32());
        r.seek(r.pos() + lmLen);
        return readMerged(r, ctx, 0, nullptr);
    } catch (...) {
        return {};
    }
}

static bool writePages(const Document& doc, const PageSet& set, QByteArray* block, QString* errorMessage);
static QByteArray toBytes(const Document& doc, bool psb, bool inside, const QByteArray& pages, QString* errorMessage);

bool write(const Document& doc, const QString& path, QString* errorMessage)
{
    const bool psb = path.endsWith(".psb", Qt::CaseInsensitive) || path.endsWith(".psb.tmp"); // (.tmp = auto-save)
    QByteArray pages;
    std::unique_ptr<Document> first;
    if (const PageSetPtr set = doc.preparedPages()) {
        if (!writePages(doc, *set, &pages, errorMessage))
            return false;
        // The file itself is the first page, so that other programs and Windows show the cover.
        if (set->pages.front()->id != doc.livePage()) {
            first = doc.pageDocument(*set, set->pages.front());
            if (!first) {
                if (errorMessage)
                    *errorMessage = "The first page could not be read.";
                return false;
            }
            first->refresh();
        }
    }
    const QByteArray data = toBytes(first ? *first : doc, psb, false, pages, errorMessage);
    if (data.isEmpty())
        return false;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        if (errorMessage)
            *errorMessage = file.errorString();
        return false;
    }
    return true;
}

static bool writePages(const Document& doc, const PageSet& set, QByteArray* block, QString* errorMessage)
{
    QJsonObject o{{"v", 1}, {"facing", set.facing}, {"cover", set.cover}};
    std::vector<QByteArray> parts;
    qint64 total = 0;
    for (const auto* list : {&set.pages, &set.masters}) {
        QJsonArray rows;
        for (const DocPagePtr& p : *list) {
            QJsonObject row{{"id", double(p->id)}, {"w", p->size.width()}, {"h", p->size.height()}, {"dpi", p->dpi}};
            if (!p->name.isEmpty())
                row["name"] = p->name;
            if (p->usesMaster)
                row["uses"] = double(p->usesMaster);
            if (!p->rev.isEmpty())
                row["rev"] = p->rev;
            if (p->codes)
                row["codes"] = true;
            if (!p->numbersDone.isEmpty())
                row["numbers"] = p->numbersDone;
            if (!p->masterDone.isEmpty())
                row["done"] = p->masterDone;
            QJsonArray active;
            for (int i : p->activePath)
                active.append(i);
            row["active"] = active;
            QByteArray data, thumb;
            if (p != set.pages.front()) {
                // What was saved or read before is used again while neither the layers nor the guides and notes changed.
                data = p->file();
                if (!data.isEmpty()) {
                    const DocPage::Extras now = doc.extrasOf(p->id), then = p->extras();
                    const bool same = now.meta == then.meta && now.guides.size() == then.guides.size()
                                      && std::equal(now.guides.begin(), now.guides.end(), then.guides.begin(),
                                                    [](const Guide& a, const Guide& b) { return a.vertical == b.vertical && a.pos == b.pos; });
                    if (!same)
                        data.clear();
                }
                if (data.isEmpty()) {
                    const std::unique_ptr<Document> one = doc.pageDocument(set, p);
                    data = one ? toBytes(*one, std::max(p->size.width(), p->size.height()) > 30000, true, {}, errorMessage) : QByteArray();
                    if (data.isEmpty()) {
                        if (errorMessage && errorMessage->isEmpty())
                            *errorMessage = "One of the pages could not be read.";
                        return false;
                    }
                }
                if (const QImage t = p->thumb(); !t.isNull()) {
                    QBuffer buf(&thumb);
                    buf.open(QIODevice::WriteOnly);
                    t.save(&buf, "PNG");
                }
            }
            row["bytes"] = double(data.size());
            row["thumb"] = double(thumb.size());
            total += data.size() + thumb.size();
            if (total > (1700ll << 20)) {
                if (errorMessage)
                    *errorMessage = "All pages together are larger than the 2 GB a Photoshop file can hold. Merge layers you no longer "
                                    "need apart, or split the document in two (Pages panel).";
                return false;
            }
            rows.append(row);
            parts.push_back(data);
            parts.push_back(thumb);
        }
        o[list == &set.pages ? "pages" : "masters"] = rows;
    }
    const QByteArray json = QJsonDocument(o).toJson(QJsonDocument::Compact);
    block->reserve(qsizetype(4 + json.size() + total));
    char n[4];
    qToBigEndian(quint32(json.size()), n);
    block->append(n, 4);
    block->append(json);
    for (const QByteArray& p : parts)
        block->append(p);
    return true;
}

// `inside` = a page kept inside another file: nobody looks at its flattened picture, so that stays white.
static QByteArray toBytes(const Document& doc, bool psb, bool inside, const QByteArray& pages, QString* errorMessage)
{
    if (!psb && (doc.width() > 30000 || doc.height() > 30000)) {
        if (errorMessage)
            *errorMessage = "Images larger than 30,000 pixels on a side can't be saved as .psd. Save as Large Document Format (.psb) instead.";
        return {};
    }
    t_writePsb = psb;
    const QSize savedDocSize = t_docSize;
    t_docSize = doc.size();

    QImage composite = doc.image().convertToFormat(QImage::Format_ARGB32);
    const ColorSetup& cs = Channels::setup(&doc);
    int mode = RGB;
    switch (cs.mode) {
    case ColorMode::Grayscale: case ColorMode::Duotone: case ColorMode::Multichannel: mode = Grayscale; break;
    case ColorMode::CMYK: mode = CMYK; break;
    case ColorMode::Lab: mode = Lab; break;
    case ColorMode::Indexed: mode = Indexed; break;
    case ColorMode::Bitmap: mode = Bitmap; break;
    default: mode = RGB; break;
    }
    t_writeMode = mode;
    const std::shared_ptr<const ColorProfiles::Cmyk> writeCmyk = mode == CMYK ? ColorProfiles::cmyk(cs.cmykIcc) : nullptr;
    t_writeCmyk = writeCmyk.get();
    struct CmykReset { ~CmykReset() { t_writeCmyk = nullptr; } } cmykReset;
    const bool layered = mode != Indexed && mode != Bitmap; // those modes keep a single flat image
    const bool blank = inside && layered && !doc.root()->children.empty();
    if (blank)
        composite.fill(Qt::white);
    else if (inside)
        composite = Compositor::render(*doc.root(), doc.size()).convertToFormat(QImage::Format_ARGB32);
    t_write16 = cs.depth >= 16 && (mode == RGB || mode == Grayscale);
    t_writeBits = t_write16 ? cs.depth : 8;
    const std::shared_ptr<const ColorProfiles::GrayLut> grayLut =
        mode == Grayscale && t_writeBits < 32 ? ColorProfiles::grayLut(cs.grayIcc) : nullptr;
    t_grayLut = grayLut.get();
    struct GrayReset { ~GrayReset() { t_grayLut = nullptr; } } grayReset;
    const int nColor = colorChannelCount(mode);
    const bool alpha = layered && doc.hasAlpha();
    const auto& alphaChannels = Channels::list(&doc).list;
    const int nChannels = nColor + (alpha ? 1 : 0) + int(alphaChannels.size());
    std::vector<QRgb> palette = cs.palette;
    if (mode == Indexed && palette.empty())
        palette = Channels::buildPalette(composite, 2, 256);

    Writer w;
    // Header
    w.raw("8BPS", 4);
    w.u16(psb ? 2 : 1);
    w.zeros(6);
    w.u16(nChannels);
    w.u32(quint32(doc.height()));
    w.u32(quint32(doc.width()));
    w.u16(mode == Bitmap ? 1 : t_writeBits);
    w.u16(mode);

    // Colour mode data (the colour table of indexed images)
    if (mode == Indexed) {
        w.u32(768);
        for (int c = 0; c < 3; ++c)
            for (int i = 0; i < 256; ++i) {
                const QRgb p = i < int(palette.size()) ? palette[size_t(i)] : qRgb(0, 0, 0);
                w.u8(c == 0 ? qRed(p) : c == 1 ? qGreen(p) : qBlue(p));
            }
    } else {
        w.u32(0);
    }

    // The file this document came from: what we don't handle ourselves goes back as it was.
    const PsdKeep* kept = doc.root()->psdKeep.get();
    const auto& anim = doc.root()->anim;
    const bool ownFrames = anim && !anim->value("frames").toArray().isEmpty() && !anim->contains("video");
    const bool sameAnim = kept && anim && kept->animAs && *kept->animAs == *anim;

    // Image resources: resolution
    int resourcesAt = 0;
    {
        Writer res;
        res.raw("8BIM", 4);
        res.u16(0x03ED);
        res.u16(0); // empty name, padded
        res.u32(16);
        const quint32 fixedDpi = quint32(std::lround(doc.dpi() * 65536.0));
        res.u32(fixedDpi); res.u16(1); res.u16(1);
        res.u32(fixedDpi); res.u16(1); res.u16(1);
        auto resource = [&res](int id, const QByteArray& data) {
            res.raw("8BIM", 4);
            res.u16(id);
            res.u16(0);
            res.u32(quint32(data.size()));
            res.raw(data);
            if (data.size() % 2)
                res.raw(QByteArray(1, '\0'));
        };
        QSet<int> written{0x03ED};
        if (ownFrames && !sameAnim)
            resource(4000, psdAnimResource(*doc.root()->anim)); // so Photoshop sees the frame animation
        if (mode == RGB && !cs.icc.isEmpty())
            resource(1039, cs.icc);
        // Always with a profile: without one Photoshop reads the numbers with its own.
        if (mode == Grayscale && t_writeBits < 32)
            resource(1039, t_grayLut ? cs.grayIcc : ColorProfiles::builtinGray(0));
        else if (mode == CMYK)
            resource(1039, cs.cmykIcc.isEmpty() ? ColorProfiles::workingCmyk() : cs.cmykIcc);
        if (!alphaChannels.empty()) {
            Writer names, uni, info;
            info.u32(1);
            for (const AlphaChannel& c : alphaChannels) {
                const QByteArray latin = c.name.toLatin1().left(255);
                names.u8(int(latin.size()));
                names.raw(latin);
                uni.u32(quint32(c.name.size() + 1));
                for (QChar ch : c.name)
                    uni.u16(ch.unicode());
                uni.u16(0);
                info.u16(0); // RGB colour space
                info.u16(c.color.red() * 257);
                info.u16(c.color.green() * 257);
                info.u16(c.color.blue() * 257);
                info.u16(0);
                info.u16(c.opacity);
                info.u8(c.spot ? 2 : c.colorMasked ? 1 : 0);
            }
            resource(1006, names.data);
            resource(1045, uni.data);
            resource(1077, info.data);
        }
        QJsonObject meta = doc.meta();
        if (cs.mode == ColorMode::Duotone)
            meta["duotone"] = Channels::duotoneToJson(cs); // saved as Grayscale; our inks come back on open
        if (doc.root()->anim)
            meta["anim"] = *doc.root()->anim;
        if (doc.root()->pixelArt)
            meta["pixelArt"] = doc.root()->pixelArt->toJson();
        if (doc.root()->slices) {
            SliceList sl = Slices::list(&doc);
            for (Slice& s : sl.items)
                if (s.layer)
                    s.rect = Slices::rect(&doc, s);
            meta["slices"] = sl.toJson();
            resource(1050, Slices::toPsd(doc));
            written << 1050;
        }
        if (doc.root()->paths && !doc.root()->paths->paths.empty()) {
            const PathList& pl = *doc.root()->paths;
            meta["paths"] = pl.toJson();
            // Photoshop's own path resources too, so the paths show up there.
            int next = 2000;
            for (int i = 0; i < int(pl.paths.size()) && next <= 2997; ++i) {
                const QByteArray data = pathRecords(pl.paths[size_t(i)].path, doc.size());
                const QByteArray name = i == pl.work ? QByteArray() : pl.paths[size_t(i)].name.toLatin1().left(255);
                res.raw("8BIM", 4);
                res.u16(i == pl.work ? 1025 : next++);
                const int nl = name.size();
                res.raw(QByteArray(1, char(nl)));
                res.raw(name);
                if ((nl + 1) % 2)
                    res.raw(QByteArray(1, '\0'));
                res.u32(quint32(data.size()));
                res.raw(data);
            }
        }
        if (!meta.isEmpty()) {
            const QByteArray json = QJsonDocument(meta).toJson(QJsonDocument::Compact);
            res.raw("8BIM", 4);
            res.u16(kOwnResourceId);
            res.u16(0);
            res.u32(quint32(json.size()));
            res.raw(json);
            if (json.size() % 2)
                res.raw("\0", 1);
        }
        if (!pages.isEmpty())
            resource(kOwnPagesId, pages);
        if (doc.model() && !inside)
            resource(kOwnModelId, doc.model()->save());
        if (!doc.guides().empty()) {
            Writer g;
            g.u32(1);
            g.u32(576);
            g.u32(576);
            g.u32(quint32(doc.guides().size()));
            for (const Guide& gd : doc.guides()) {
                g.i32(qint32(std::lround(gd.pos * 32)));
                g.u8(gd.vertical ? 0 : 1);
            }
            resource(1032, g.data);
        }
        {
            // Says that the flattened image at the end of the file is a real one.
            Writer v;
            v.u32(1);
            v.u8(1);
            for (int i = 0; i < 2; ++i) {
                const QString name = "PhotoEditorPlus";
                v.u32(quint32(name.size()));
                for (QChar ch : name)
                    v.u16(ch.unicode());
            }
            v.u32(1);
            resource(1057, v.data);
        }
        // The light direction shared by the layer effects.
        std::function<const LayerStyle*(const Layer&)> lit = [&](const Layer& g) -> const LayerStyle* {
            for (const auto& c : g.children) {
                if (c->style && (c->style->dropShadow.globalLight || c->style->innerShadow.globalLight || c->style->bevel.globalLight))
                    return c->style.get();
                if (const LayerStyle* st = lit(*c))
                    return st;
            }
            return nullptr;
        };
        if (const LayerStyle* st = lit(*doc.root())) {
            Writer a, b;
            a.i32(int(std::lround(st->globalAngle)));
            b.i32(int(std::lround(st->globalAltitude)));
            resource(1037, a.data);
            resource(1049, b.data);
            written << 1037 << 1049;
        }
        if (kept) {
            for (const PsdKeep::Resource& k : kept->resources) {
                if (written.contains(k.id) || (k.id == 1050 && kept->docSize != doc.size()))
                    continue; // (slices belong to the size they were made for)
                if (k.id >= 4000 && k.id < 5000 && ownFrames && !sameAnim && k.data.left(8).contains("mani"))
                    continue;
                res.raw("8BIM", 4);
                res.u16(k.id);
                res.u8(int(k.name.size()));
                res.raw(k.name);
                if ((k.name.size() + 1) % 2)
                    res.u8(0);
                res.u32(quint32(k.data.size()));
                res.raw(k.data);
                if (k.data.size() % 2)
                    res.u8(0);
            }
        }
        resourcesAt = w.pos();
        w.u32(quint32(res.data.size()));
        w.raw(res.data);
    }

    // Layer and mask information
    std::vector<OutLayer> layers;
    SharedData shared;
    shared.dpi = doc.dpi();
    shared.text.fileName = QFileInfo(doc.filePath()).fileName();
    if (shared.text.fileName.isEmpty())
        shared.text.fileName = doc.displayName();
    shared.text.width = doc.width();
    shared.text.height = doc.height();
    shared.text.dpi = doc.dpi();
    shared.text.page = doc.pageNumber();
    shared.text.pages = doc.pageTotal();
    t_shared = &shared;
    struct SharedReset { ~SharedReset() { t_shared = nullptr; } } sharedReset;
    if (layered)
        collectLayers(*doc.root(), layers);
    {
        // Layer numbers: layers keep the ones their file gave them (layer comps and frames refer to them).
        QSet<int> used;
        int next = 1;
        for (OutLayer& o : layers) {
            const int id = o.src && o.src->psdKeep ? o.src->psdKeep->psdId : 0;
            if (id > 0 && !used.contains(id)) {
                o.psdId = id;
                used.insert(id);
                next = std::max(next, id + 1);
            }
        }
        for (OutLayer& o : layers) {
            if (!o.src)
                continue;
            if (!o.psdId)
                o.psdId = next++;
            const PsdKeep* k = o.src->psdKeep.get();
            if (k && !k->states.empty() && (sameAnim || !ownFrames))
                o.shmd = k->states.front().data;
            else if (ownFrames)
                o.shmd = psdLayerStatesBlock(*doc.root()->anim, *o.src, o.psdId, k && !k->states.empty() ? k->states.front().data : QByteArray());
        }
    }

    {
        // Our own settings of the layers: one more image resource, now that every layer has its number.
        Writer mine;
        for (const OutLayer& o : layers)
            for (const auto& [kind, json] : {std::pair<int, const QByteArray*>{'L', &o.ownJson}, {'T', &o.typeJson}})
                if (o.psdId > 0 && !json->isEmpty()) {
                    mine.u32(quint32(o.psdId));
                    mine.u32(quint32(kind));
                    mine.u32(quint32(json->size()));
                    mine.raw(*json);
                }
        if (!mine.data.isEmpty()) {
            w.raw("8BIM", 4);
            w.u16(kOwnLayersId);
            w.u16(0);
            w.u32(quint32(mine.data.size()));
            w.raw(mine.data);
            if (mine.data.size() % 2)
                w.u8(0);
            w.patch32(resourcesAt, quint32(w.pos() - resourcesAt - 4));
        }
    }

    const int lmLenAt = w.pos();
    psb ? w.u64(0) : w.u32(0);
    const int liLenAt = w.pos();
    psb ? w.u64(0) : w.u32(0);
    const int liStart = w.pos();
    w.i16(alpha ? -int(layers.size()) : int(layers.size()));

    for (const OutLayer& L : layers) {
        const QRect r = L.rect;
        w.i32(r.isValid() ? r.top() : 0);
        w.i32(r.isValid() ? r.left() : 0);
        w.i32(r.isValid() ? r.bottom() + 1 : 0);
        w.i32(r.isValid() ? r.right() + 1 : 0);
        w.u16(int(L.channels.size()));
        for (const auto& [id, data] : L.channels) {
            w.i16(id);
            psb ? w.u64(quint64(data.size())) : w.u32(quint32(data.size()));
        }
        w.raw("8BIM", 4);
        w.raw(L.blendKey.leftJustified(4, ' ', true));
        w.u8(L.opacity);
        w.u8(L.clipped ? 1 : 0);
        int flags = (L.hidden ? 0x02 : 0) | ((L.locks & Layer::LockTransparency) ? 0x01 : 0);
        flags |= 0x08; // the next bit means something
        if (L.sectionType != 0 || L.noPixels)
            flags |= 0x10; // drawn from its settings, not from its pixels
        w.u8(flags);
        w.u8(0);

        Writer extra;
        if (L.maskRect.isValid()) {
            const int paramSize = int(L.maskParams.size());
            const int maskSize = paramSize ? (18 + paramSize + 3) / 4 * 4 : 20;
            extra.u32(quint32(maskSize));
            extra.i32(L.maskRect.top());
            extra.i32(L.maskRect.left());
            extra.i32(L.maskRect.bottom() + 1);
            extra.i32(L.maskRect.right() + 1);
            extra.u8(L.maskDefault);
            extra.u8((L.maskDisabled ? 0x02 : 0) | L.maskFlags | (paramSize ? 0x10 : 0));
            extra.raw(L.maskParams);
            extra.zeros(maskSize - 18 - paramSize);
        } else {
            extra.u32(0);
        }
        // Blending ranges: "blend if" fully open for grey + 4 channels.
        if (L.blendRanges.size() == 40) {
            extra.u32(40);
            extra.raw(L.blendRanges);
        } else {
            extra.u32(40);
            for (int i = 0; i < 5; ++i) {
                extra.u32(0x0000FFFF);
                extra.u32(0x0000FFFF);
            }
        }
        QByteArray latin = L.name.toLatin1().left(255);
        const int nameStart = extra.pos();
        extra.u8(int(latin.size()));
        extra.raw(latin);
        extra.padTo(4, nameStart);

        // Unicode name
        {
            Writer u;
            u.u32(quint32(L.name.size()));
            for (QChar c : L.name)
                u.u16(c.unicode());
            writeTaggedBlock(extra, "luni", u.data);
        }
        if (L.sectionType != 0) {
            Writer s;
            s.u32(quint32(L.sectionType));
            if (L.sectionType != 3) {
                s.raw("8BIM", 4);
                s.raw(L.sectionBlend.isEmpty() ? QByteArray("pass") : L.sectionBlend);
            }
            writeTaggedBlock(extra, "lsct", s.data);
        }
        if (L.psdId > 0) {
            Writer f;
            f.u32(quint32(L.psdId));
            writeTaggedBlock(extra, "lyid", f.data);
        }
        if (!L.shmd.isEmpty())
            writeTaggedBlock(extra, "shmd", L.shmd);
        if (L.fillOpacity != 255) {
            Writer f;
            f.u8(L.fillOpacity);
            writeTaggedBlock(extra, "iOpa", f.data);
        }
        for (const PsdKeep::Block& b : L.blocks)
            writeTaggedBlock(extra, b.key.constData(), b.data);
        if (L.locks) {
            Writer f;
            f.u32(quint32(L.locks & 7) | ((L.locks & Layer::LockAll) ? 0x80000000u : 0u));
            writeTaggedBlock(extra, "lspf", f.data);
        }
        if (L.colorLabel) {
            Writer f;
            f.u16(quint16(L.colorLabel));
            f.u16(0);
            f.u16(0);
            f.u16(0);
            writeTaggedBlock(extra, "lclr", f.data);
        }
        w.u32(quint32(extra.data.size()));
        w.raw(extra.data);
    }
    for (const OutLayer& L : layers)
        for (const auto& ch : L.channels)
            w.raw(ch.second);
    w.padTo(4, liStart);
    if (t_write16) {
        // 16-bit files keep the layers in an "Lr16" block after the global mask info.
        const QByteArray info = w.data.mid(liStart);
        w.data.truncate(liStart);
        w.u32(0); // global mask info
        writeTaggedBlock(w, t_writeBits == 32 ? "Lr32" : "Lr16", info);
        writeGlobalBlocks(w, kept, shared);
        if (psb) {
            w.patch64(liLenAt, 0);
            w.patch64(lmLenAt, quint64(w.pos() - lmLenAt - 8));
        } else {
            w.patch32(liLenAt, 0);
            w.patch32(lmLenAt, quint32(w.pos() - lmLenAt - 4));
        }
    } else {
    const int liEnd = w.pos();
    w.u32(0); // global mask info
    writeGlobalBlocks(w, kept, shared);
    if (psb) {
        w.patch64(liLenAt, quint64(liEnd - liStart));
        w.patch64(lmLenAt, quint64(w.pos() - lmLenAt - 8));
    } else {
        w.patch32(liLenAt, quint32(liEnd - liStart));
        w.patch32(lmLenAt, quint32(w.pos() - lmLenAt - 4));
    }
    }
    if (!layered) {
        // Indexed and bitmap files have no layer section.
        w.data.truncate(lmLenAt);
        psb ? w.u64(0) : w.u32(0);
    }

    // Flattened image (colours matted against white where transparent), then the alpha channels.
    {
        const int width = composite.width(), height = composite.height();
        const int rowBytes = mode == Bitmap ? (width + 7) / 8 : width;
        std::vector<std::vector<uchar>> planes(size_t(nChannels), std::vector<uchar>(size_t(rowBytes) * height, 0));
        QHash<QRgb, int> indexOf;
        for (int i = 0; i < int(palette.size()); ++i)
            indexOf.insert(palette[size_t(i)] | 0xff000000u, i);
        uchar vals[4];
        for (int y = 0; y < height; ++y) {
            const QRgb* line = reinterpret_cast<const QRgb*>(composite.constScanLine(y));
            for (int x = 0; x < width; ++x) {
                const QRgb p = line[x];
                const int a = qAlpha(p);
                auto matte = [a](int v) { return (v * a + 255 * (255 - a) + 127) / 255; };
                const QRgb flat = qRgb(matte(qRed(p)), matte(qGreen(p)), matte(qBlue(p)));
                if (mode == Bitmap) {
                    if (Channels::luminance(flat) < 128) // 1 = black
                        planes[0][size_t(y) * rowBytes + x / 8] |= uchar(0x80 >> (x % 8));
                    continue;
                }
                const size_t i = size_t(y) * width + x;
                if (mode == Indexed) {
                    auto it = indexOf.find(flat | 0xff000000u);
                    int idx = 0;
                    if (it != indexOf.end()) {
                        idx = it.value();
                    } else {
                        int best = INT32_MAX;
                        for (int k = 0; k < int(palette.size()); ++k) {
                            const QRgb q = palette[size_t(k)];
                            const int d = std::abs(qRed(q) - qRed(flat)) + std::abs(qGreen(q) - qGreen(flat)) + std::abs(qBlue(q) - qBlue(flat));
                            if (d < best) {
                                best = d;
                                idx = k;
                            }
                        }
                        indexOf.insert(flat | 0xff000000u, idx);
                    }
                    planes[0][i] = uchar(idx);
                } else {
                    pixelToPlanes(mode, flat, vals);
                    for (int c = 0; c < nColor; ++c)
                        planes[size_t(c)][i] = vals[c];
                    if (alpha)
                        planes[size_t(nColor)][i] = uchar(a);
                }
            }
        }
        // Alpha channels (stored as ink when the colour shows selected areas or a spot colour).
        const int firstAlpha = nColor + (alpha ? 1 : 0);
        for (int k = 0; k < int(alphaChannels.size()); ++k) {
            const AlphaChannel& c = alphaChannels[size_t(k)];
            auto& pl = planes[size_t(firstAlpha + k)];
            pl.assign(size_t(rowBytes) * height, 0);
            for (int y = 0; y < height && y < c.image.height(); ++y) {
                const uchar* src = c.image.constScanLine(y);
                for (int x = 0; x < width && x < c.image.width(); ++x) {
                    const uchar v = c.colorMasked ? src[x] : uchar(255 - src[x]);
                    if (mode == Bitmap) {
                        if (v < 128)
                            pl[size_t(y) * rowBytes + x / 8] |= uchar(0x80 >> (x % 8));
                    } else {
                        pl[size_t(y) * width + x] = v;
                    }
                }
            }
        }
        if (t_writeBits == 32) {
            // Colour and transparency planes as linear floats (matted against white like 8/16-bit files);
            // stored uncompressed, which every reader understands.
            const QImage deep = blank ? composite.convertToFormat(QImage::Format_RGBA32FPx4_Premultiplied) : Compositor::render32(*doc.root(), doc.size());
            std::vector<std::vector<float>> q(static_cast<size_t>(nColor + (alpha ? 1 : 0)),
                                              std::vector<float>(size_t(width) * height));
            for (int y = 0; y < height; ++y) {
                const float* line = reinterpret_cast<const float*>(deep.constScanLine(y));
                for (int x = 0; x < width; ++x, line += 4) {
                    const float a = line[3];
                    const float inv = a > 0.f ? 1.f / a : 0.f;
                    auto lin = [&](float c) { return HighBit::toLinear(c * inv) * a + (1.f - a); };
                    const float r = lin(line[0]), g = lin(line[1]), b = lin(line[2]);
                    const size_t i = size_t(y) * width + x;
                    if (nColor == 1) {
                        q[0][i] = 0.299f * r + 0.587f * g + 0.114f * b;
                    } else {
                        q[0][i] = r;
                        q[1][i] = g;
                        q[2][i] = b;
                    }
                    if (alpha)
                        q[size_t(nColor)][i] = a;
                }
            }
            w.u16(0); // raw
            for (int c = 0; c < nChannels; ++c) {
                const std::vector<uchar> b = bytes32(c < int(q.size()) ? q[size_t(c)] : floats8(planes[size_t(c)]));
                w.raw(reinterpret_cast<const char*>(b.data()), int(b.size()));
            }
        } else {
        if (t_write16) {
            // Colour (and transparency) planes again at 16 bits from a 16-bit composite.
            const QImage deep = (blank ? composite : Compositor::render16(*doc.root(), doc.size())).convertToFormat(QImage::Format_RGBA64);
            std::vector<std::vector<quint16>> q(static_cast<size_t>(nColor + (alpha ? 1 : 0)),
                                                std::vector<quint16>(size_t(width) * height));
            for (int y = 0; y < height; ++y) {
                const QRgba64* line = reinterpret_cast<const QRgba64*>(deep.constScanLine(y));
                for (int x = 0; x < width; ++x) {
                    const QRgba64 v = line[x];
                    const qint64 a = v.alpha();
                    auto matte = [a](qint64 c) { return (c * a + 65535 * (65535 - a) + 32767) / 65535; };
                    const qint64 r = matte(v.red()), g = matte(v.green()), b = matte(v.blue());
                    const size_t i = size_t(y) * width + x;
                    if (nColor == 1) {
                        q[0][i] = quint16(std::clamp((r * 299 + g * 587 + b * 114 + 500) / 1000, 0LL, 65535LL));
                        if (t_grayLut)
                            q[0][i] = t_grayLut->toDevice16[q[0][i]];
                    } else {
                        q[0][i] = quint16(r);
                        q[1][i] = quint16(g);
                        q[2][i] = quint16(b);
                    }
                    if (alpha)
                        q[size_t(nColor)][i] = quint16(a);
                }
            }
            for (int c = 0; c < nChannels; ++c)
                planes[size_t(c)] = c < int(q.size()) ? bytes16(q[size_t(c)]) : bytes16(widen(planes[size_t(c)]));
        }
        const int planeRowBytes = t_write16 ? width * 2 : rowBytes;
        w.u16(1); // RLE
        std::vector<QByteArray> bodies;
        std::vector<std::vector<quint32>> counts(static_cast<size_t>(nChannels));
        for (int c = 0; c < nChannels; ++c)
            bodies.push_back(rlePlane(planes[size_t(c)], planeRowBytes, height, counts[size_t(c)]));
        for (int c = 0; c < nChannels; ++c)
            for (quint32 n : counts[size_t(c)])
                psb ? w.u32(n) : w.u16(int(n));
        for (const QByteArray& b : bodies)
            w.raw(b);
        }
    }

    t_docSize = savedDocSize;
    t_write16 = false;
    t_writeBits = 8;
    return w.data;
}

std::vector<PatternTile> readPatternTiles(const QByteArray& block, bool lengths)
{
    std::vector<PatternTile> v;
    eachPattern(block, lengths, [&v](const PatternTile& t, const QByteArray&) {
        if (!t.image.isNull())
            v.push_back(t);
    });
    return v;
}

} // namespace Psd
