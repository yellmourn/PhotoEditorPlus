#include "XcfFormat.h"

#include "Document.h"
#include "HighBit.h"
#include "Channels.h"
#include "Layer.h"

#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QtEndian>
#include <QtMath>
#include <QFloat16>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <vector>

namespace Xcf {

namespace {

enum Prop : quint32 {
    PropEnd = 0,
    PropColormap = 1,
    PropOpacity = 6,
    PropMode = 7,
    PropVisible = 8,
    PropApplyMask = 11,
    PropOffsets = 15,
    PropCompression = 17,
    PropGroupItem = 29,
    PropItemPath = 30,
    PropFloatOpacity = 33,
};

enum class Comp { U8, U16, U32, Half, Float, Double };

struct Precision {
    Comp comp = Comp::U8;
    bool linear = false;
    int bytes() const
    {
        switch (comp) {
        case Comp::U8: return 1;
        case Comp::U16: case Comp::Half: return 2;
        case Comp::U32: case Comp::Float: return 4;
        case Comp::Double: return 8;
        }
        return 1;
    }
    bool deep() const { return comp != Comp::U8; }
};

class Reader {
public:
    explicit Reader(const QByteArray& d) : m_d(d) {}
    bool ok() const { return m_ok; }
    qint64 pos() const { return m_p; }
    qint64 size() const { return m_d.size(); }
    void seek(qint64 p)
    {
        if (p < 0 || p > m_d.size())
            m_ok = false;
        else
            m_p = p;
    }
    const uchar* at(qint64 p) const { return reinterpret_cast<const uchar*>(m_d.constData()) + p; }
    bool need(qint64 n)
    {
        if (!m_ok || n < 0 || m_p + n > m_d.size()) {
            m_ok = false;
            return false;
        }
        return true;
    }
    quint8 u8()
    {
        if (!need(1))
            return 0;
        return quint8(m_d[m_p++]);
    }
    quint32 u32()
    {
        if (!need(4))
            return 0;
        const quint32 v = qFromBigEndian<quint32>(at(m_p));
        m_p += 4;
        return v;
    }
    qint32 i32() { return qint32(u32()); }
    float f32()
    {
        const quint32 v = u32();
        float f;
        std::memcpy(&f, &v, 4);
        return f;
    }
    quint64 ptr(bool wide)
    {
        if (!wide)
            return u32();
        if (!need(8))
            return 0;
        const quint64 v = qFromBigEndian<quint64>(at(m_p));
        m_p += 8;
        return v;
    }
    QString str()
    {
        const quint32 n = u32();
        if (n == 0 || !need(n))
            return QString();
        QString s = QString::fromUtf8(m_d.constData() + m_p, int(n) - 1);
        m_p += n;
        return s;
    }
    void skip(qint64 n)
    {
        if (need(n))
            m_p += n;
    }

private:
    const QByteArray& m_d;
    qint64 m_p = 0;
    bool m_ok = true;
};

double toLinearGamma(double v, bool linear)
{
    // Linear values are shown as sRGB-encoded (the app works in sRGB).
    if (!linear)
        return v;
    v = std::clamp(v, 0.0, 1.0);
    return v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055;
}

// One component (big-endian in the file) as 0..1.
double component(const uchar* p, const Precision& pr)
{
    switch (pr.comp) {
    case Comp::U8: return p[0] / 255.0;
    case Comp::U16: return qFromBigEndian<quint16>(p) / 65535.0;
    case Comp::U32: return qFromBigEndian<quint32>(p) / 4294967295.0;
    case Comp::Half: {
        const quint16 bits = qFromBigEndian<quint16>(p);
        qfloat16 h;
        std::memcpy(&h, &bits, 2);
        return double(float(h));
    }
    case Comp::Float: {
        const quint32 bits = qFromBigEndian<quint32>(p);
        float f;
        std::memcpy(&f, &bits, 4);
        return double(f);
    }
    case Comp::Double: {
        const quint64 bits = qFromBigEndian<quint64>(p);
        double d;
        std::memcpy(&d, &bits, 8);
        return d;
    }
    }
    return 0;
}

struct Ctx {
    QByteArray data;
    bool wide = false;      // 64-bit pointers (version 11+)
    int compression = 1;    // 0 none, 1 RLE, 2 zlib
    Precision prec;
    std::vector<QRgb> colormap;
};

// Reads a hierarchy into raw interleaved pixels (w*h*bpp bytes, file byte order).
bool readHierarchy(Ctx& c, quint64 offset, int w, int h, int bpp, QByteArray* out)
{
    Reader r(c.data);
    r.seek(qint64(offset));
    const int hw = int(r.u32()), hh = int(r.u32()), hbpp = int(r.u32());
    if (!r.ok() || hw != w || hh != h || hbpp != bpp || w <= 0 || h <= 0 || bpp <= 0 || bpp > 32)
        return false;
    const quint64 level = r.ptr(c.wide);
    r.seek(qint64(level));
    const int lw = int(r.u32()), lh = int(r.u32());
    if (!r.ok() || lw != w || lh != h)
        return false;
    const int tx = (w + 63) / 64, ty = (h + 63) / 64;
    std::vector<quint64> tiles;
    quint64 after = 0; // where the data after the last tile starts, when known
    for (int i = 0; i < tx * ty; ++i) {
        const quint64 t = r.ptr(c.wide);
        if (!r.ok())
            return false;
        if (t == 0)
            break; // fewer tiles than expected: the rest stays empty (as GIMP does)
        tiles.push_back(t);
    }
    if (int(tiles.size()) == tx * ty)
        after = r.ptr(c.wide);
    out->fill(0, qsizetype(w) * h * bpp);
    uchar* dst = reinterpret_cast<uchar*>(out->data());
    std::vector<uchar> tile(size_t(64 * 64 * bpp));
    for (int i = 0; i < int(tiles.size()); ++i) {
        const int x0 = (i % tx) * 64, y0 = (i / tx) * 64;
        const int tw = std::min(64, w - x0), th = std::min(64, h - y0);
        const int n = tw * th;
        const qint64 start = qint64(tiles[size_t(i)]);
        if (start <= 0 || start >= c.data.size())
            return false;
        const uchar* src = reinterpret_cast<const uchar*>(c.data.constData()) + start;
        const qint64 avail = c.data.size() - start;
        if (c.compression == 0) {
            if (avail < qint64(n) * bpp)
                return false;
            std::memcpy(tile.data(), src, size_t(n) * size_t(bpp));
        } else if (c.compression == 1) {
            // RLE: one stream per byte of the pixel.
            qint64 p = 0;
            for (int k = 0; k < bpp; ++k) {
                int o = 0;
                while (o < n) {
                    if (p >= avail)
                        return false;
                    int v = src[p++];
                    if (v >= 128) {
                        int count = 256 - v;
                        if (v == 128) {
                            if (p + 2 > avail)
                                return false;
                            count = (src[p] << 8) | src[p + 1];
                            p += 2;
                        }
                        if (p + count > avail || o + count > n)
                            return false;
                        for (int j = 0; j < count; ++j)
                            tile[size_t(o + j) * size_t(bpp) + size_t(k)] = src[p + j];
                        p += count;
                        o += count;
                    } else {
                        int count = v + 1;
                        if (v == 127) {
                            if (p + 2 > avail)
                                return false;
                            count = (src[p] << 8) | src[p + 1];
                            p += 2;
                        }
                        if (p + 1 > avail || o + count > n)
                            return false;
                        const uchar val = src[p++];
                        for (int j = 0; j < count; ++j)
                            tile[size_t(o + j) * size_t(bpp) + size_t(k)] = val;
                        o += count;
                    }
                }
            }
        } else if (c.compression == 2) {
            qint64 len = avail;
            const quint64 next = i + 1 < int(tiles.size()) ? tiles[size_t(i + 1)] : after;
            if (next > quint64(start))
                len = std::min<qint64>(avail, qint64(next) - start);
            QByteArray in;
            in.resize(int(len + 4));
            qToBigEndian<quint32>(quint32(n * bpp), reinterpret_cast<uchar*>(in.data()));
            std::memcpy(in.data() + 4, src, size_t(len));
            const QByteArray raw = qUncompress(in);
            if (raw.size() < n * bpp)
                return false;
            std::memcpy(tile.data(), raw.constData(), size_t(n) * size_t(bpp));
        } else {
            return false;
        }
        for (int y = 0; y < th; ++y)
            std::memcpy(dst + (qint64(y0 + y) * w + x0) * bpp, tile.data() + size_t(y) * size_t(tw) * size_t(bpp),
                        size_t(tw) * size_t(bpp));
    }
    return true;
}

BlendMode blendFromGimp(quint32 m)
{
    switch (m) {
    case 1: return BlendMode::Dissolve;
    case 3: case 30: return BlendMode::Multiply;
    case 4: case 31: return BlendMode::Screen;
    case 5: case 23: return BlendMode::Overlay;
    case 6: case 32: return BlendMode::Difference;
    case 7: case 33: return BlendMode::LinearDodge;
    case 8: case 34: case 20: case 46: return BlendMode::Subtract;
    case 9: case 35: return BlendMode::Darken;
    case 10: case 36: return BlendMode::Lighten;
    case 11: case 24: case 37: return BlendMode::Hue;
    case 12: case 25: case 38: return BlendMode::Saturation;
    case 13: case 26: case 39: return BlendMode::Color;
    case 14: case 27: case 40: case 56: return BlendMode::Luminosity;
    case 15: case 41: return BlendMode::Divide;
    case 16: case 42: return BlendMode::ColorDodge;
    case 17: case 43: return BlendMode::ColorBurn;
    case 18: case 44: return BlendMode::HardLight;
    case 19: case 45: return BlendMode::SoftLight;
    case 21: case 47: return BlendMode::LinearLight;
    case 48: return BlendMode::VividLight;
    case 49: return BlendMode::PinLight;
    case 50: return BlendMode::LinearLight;
    case 51: return BlendMode::HardMix;
    case 52: return BlendMode::Exclusion;
    case 53: return BlendMode::LinearBurn;
    case 54: return BlendMode::DarkerColor;
    case 55: return BlendMode::LighterColor;
    case 61: return BlendMode::PassThrough;
    default: return BlendMode::Normal;
    }
}

struct LayerProps {
    int opacity = 255;
    bool visible = true;
    bool applyMask = true;
    bool group = false;
    bool hasMode = false;
    quint32 mode = 0;
    QPoint offset;
    std::vector<quint32> path;
};

bool readProps(Reader& r, LayerProps* lp, Ctx* image)
{
    for (int guard = 0; guard < 10000; ++guard) {
        const quint32 type = r.u32();
        const quint32 len = r.u32();
        if (!r.ok())
            return false;
        if (type == PropEnd)
            return true;
        const qint64 start = r.pos();
        if (image && type == PropCompression) {
            image->compression = r.u8();
        } else if (image && type == PropColormap) {
            const quint32 n = r.u32();
            for (quint32 i = 0; i < n && i < 256 && r.ok(); ++i) {
                const int cr = r.u8(), cg = r.u8(), cb = r.u8();
                image->colormap.push_back(qRgb(cr, cg, cb));
            }
        } else if (lp) {
            switch (type) {
            case PropOpacity: lp->opacity = int(std::min<quint32>(255, r.u32())); break;
            case PropFloatOpacity: lp->opacity = qBound(0, qRound(r.f32() * 255.0f), 255); break;
            case PropMode: lp->mode = r.u32(); lp->hasMode = true; break;
            case PropVisible: lp->visible = r.u32() != 0; break;
            case PropApplyMask: lp->applyMask = r.u32() != 0; break;
            case PropOffsets: {
                const int x = r.i32(), y = r.i32();
                lp->offset = QPoint(x, y);
                break;
            }
            case PropGroupItem: lp->group = true; break;
            case PropItemPath:
                for (quint32 i = 0; i < len / 4; ++i)
                    lp->path.push_back(r.u32());
                break;
            default: break;
            }
        }
        r.seek(start + len);
        if (!r.ok())
            return false;
    }
    return false;
}

// Raw pixels -> image (8-bit ARGB32 premultiplied, or RGBA64 premultiplied when deep).
QImage toImage(const QByteArray& raw, int w, int h, int type, const Ctx& c, bool deep)
{
    const int comps = (type == 0 || type == 1) ? (type == 0 ? 3 : 4) : (type == 2 || type == 4 ? 1 : 2);
    const bool indexed = type == 4 || type == 5;
    const Precision pr = indexed ? Precision{} : c.prec;
    const int cb = pr.bytes(), bpp = comps * cb;
    QImage img(w, h, deep ? QImage::Format_RGBA64 : QImage::Format_ARGB32);
    const uchar* s = reinterpret_cast<const uchar*>(raw.constData());
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const uchar* p = s + (qint64(y) * w + x) * bpp;
            double rr, gg, bb, aa = 1.0;
            if (indexed) {
                const int i = p[0];
                const QRgb col = i < int(c.colormap.size()) ? c.colormap[size_t(i)] : qRgb(i, i, i);
                rr = qRed(col) / 255.0;
                gg = qGreen(col) / 255.0;
                bb = qBlue(col) / 255.0;
                if (comps == 2)
                    aa = p[1] / 255.0;
            } else if (comps >= 3) {
                rr = toLinearGamma(component(p, pr), pr.linear);
                gg = toLinearGamma(component(p + cb, pr), pr.linear);
                bb = toLinearGamma(component(p + 2 * cb, pr), pr.linear);
                if (comps == 4)
                    aa = component(p + 3 * cb, pr);
            } else {
                rr = gg = bb = toLinearGamma(component(p, pr), pr.linear);
                if (comps == 2)
                    aa = component(p + cb, pr);
            }
            rr = std::clamp(rr, 0.0, 1.0);
            gg = std::clamp(gg, 0.0, 1.0);
            bb = std::clamp(bb, 0.0, 1.0);
            aa = std::clamp(aa, 0.0, 1.0);
            if (deep)
                reinterpret_cast<QRgba64*>(img.scanLine(y))[x] =
                    QRgba64::fromRgba64(quint16(qRound(rr * 65535)), quint16(qRound(gg * 65535)),
                                        quint16(qRound(bb * 65535)), quint16(qRound(aa * 65535)));
            else
                reinterpret_cast<QRgb*>(img.scanLine(y))[x] =
                    qRgba(qRound(rr * 255), qRound(gg * 255), qRound(bb * 255), qRound(aa * 255));
        }
    }
    return img.convertToFormat(deep ? QImage::Format_RGBA64_Premultiplied : QImage::Format_ARGB32_Premultiplied);
}

} // namespace

bool isXcf(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) && f.read(9) == "gimp xcf ";
}

Document* read(const QString& path, QString* errorMessage, QObject* parent)
{
    auto fail = [errorMessage](const QString& why) -> Document* {
        if (errorMessage)
            *errorMessage = why;
        return nullptr;
    };
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return fail(f.errorString());
    Ctx c;
    c.data = f.readAll();
    Reader r(c.data);
    if (c.data.size() < 14 || !c.data.startsWith("gimp xcf "))
        return fail("This is not a GIMP image (.xcf) file.");
    const QByteArray ver = c.data.mid(9, 4);
    int version = 0;
    if (ver != "file") {
        if (ver[0] != 'v')
            return fail("Unknown .xcf version.");
        version = ver.mid(1).toInt();
    }
    r.seek(14);
    const int w = int(r.u32()), h = int(r.u32());
    const quint32 baseType = r.u32();
    Q_UNUSED(baseType);
    if (version >= 4) {
        const quint32 p = r.u32();
        if (version == 4) {
            static const Precision v4[] = {{Comp::U8, false}, {Comp::U16, false}, {Comp::U32, true},
                                           {Comp::Half, true}, {Comp::Float, true}};
            c.prec = p < 5 ? v4[p] : Precision{};
        } else {
            switch (p / 100) {
            case 1: c.prec.comp = Comp::U8; break;
            case 2: c.prec.comp = Comp::U16; break;
            case 3: c.prec.comp = Comp::U32; break;
            case 5: c.prec.comp = Comp::Half; break;
            case 6: c.prec.comp = Comp::Float; break;
            case 7: c.prec.comp = Comp::Double; break;
            default: return fail("This .xcf file uses an unknown bit depth.");
            }
            c.prec.linear = p % 100 == 0;
        }
    }
    c.wide = version >= 11;
    if (!r.ok() || w <= 0 || h <= 0 || w > 300000 || h > 300000)
        return fail("The .xcf file is damaged (bad image size).");
    if (!readProps(r, nullptr, &c))
        return fail("The .xcf file is damaged (image properties).");
    std::vector<quint64> layerPtrs;
    for (;;) {
        const quint64 p = r.ptr(c.wide);
        if (!r.ok())
            return fail("The .xcf file is damaged (layer list).");
        if (p == 0)
            break;
        layerPtrs.push_back(p);
    }

    const bool deep = c.prec.deep();
    auto* doc = new Document(QSize(w, h), parent);
    // Layers are listed top first, depth first; an item path places each one in its group.
    struct Node {
        LayerPtr layer;
        std::vector<Node*> kids;
    };
    std::vector<std::unique_ptr<Node>> nodes;
    std::map<std::vector<quint32>, Node*> byPath;
    std::vector<Node*> top;
    int skipped = 0;
    for (quint64 lpPtr : layerPtrs) {
        Reader lr(c.data);
        lr.seek(qint64(lpPtr));
        const int lw = int(lr.u32()), lh = int(lr.u32());
        const int type = int(lr.u32());
        const QString name = lr.str();
        LayerProps lp;
        if (!lr.ok() || !readProps(lr, &lp, nullptr)) {
            ++skipped;
            continue;
        }
        const quint64 hier = lr.ptr(c.wide);
        const quint64 maskPtr = lr.ptr(c.wide);
        LayerPtr layer;
        if (lp.group) {
            layer = Layer::createGroup(name);
        } else {
            const bool indexed = type == 4 || type == 5;
            const int comps = (type == 0 || type == 1) ? (type == 0 ? 3 : 4) : (type == 2 || type == 4 ? 1 : 2);
            const int bpp = comps * (indexed ? 1 : c.prec.bytes());
            QByteArray raw;
            if (lw <= 0 || lh <= 0 || type < 0 || type > 5 || !readHierarchy(c, hier, lw, lh, bpp, &raw)) {
                ++skipped;
                continue;
            }
            const QImage img = toImage(raw, lw, lh, type, c, deep);
            layer = Layer::createPixelLayer(name, QImage(), lp.offset);
            layer->offset = lp.offset;
            if (deep)
                HighBit::set16(layer.get(), img);
            else
                layer->image = img;
        }
        layer->offset = lp.offset;
        layer->opacity = lp.opacity;
        layer->visible = lp.visible;
        layer->blend = lp.hasMode ? blendFromGimp(lp.mode) : (lp.group ? BlendMode::PassThrough : BlendMode::Normal);
        if (maskPtr && !lp.group) {
            Reader mr(c.data);
            mr.seek(qint64(maskPtr));
            const int mw = int(mr.u32()), mh = int(mr.u32());
            mr.str();
            if (mr.ok() && readProps(mr, nullptr, nullptr)) {
                const quint64 mh2 = mr.ptr(c.wide);
                QByteArray raw;
                if (mr.ok() && readHierarchy(c, mh2, mw, mh, c.prec.bytes(), &raw)) {
                    QImage m(mw, mh, QImage::Format_Grayscale8);
                    const uchar* s = reinterpret_cast<const uchar*>(raw.constData());
                    const int cb = c.prec.bytes();
                    for (int y = 0; y < mh; ++y)
                        for (int x = 0; x < mw; ++x)
                            m.scanLine(y)[x] = uchar(qRound(std::clamp(
                                toLinearGamma(component(s + (qint64(y) * mw + x) * cb, c.prec), false), 0.0, 1.0) * 255));
                    layer->mask.image = m;
                    layer->mask.offset = lp.offset;
                    layer->mask.defaultColor = 255;
                    layer->mask.enabled = lp.applyMask;
                }
            }
        }
        nodes.push_back(std::make_unique<Node>());
        Node* node = nodes.back().get();
        node->layer = layer;
        if (lp.path.empty()) // GIMP only writes paths for layers inside groups
            lp.path.push_back(quint32(top.size()));
        Node* parentNode = nullptr;
        if (lp.path.size() > 1) {
            std::vector<quint32> pp(lp.path.begin(), lp.path.end() - 1);
            auto it = byPath.find(pp);
            if (it != byPath.end())
                parentNode = it->second;
        }
        byPath[lp.path] = node;
        if (parentNode)
            parentNode->kids.push_back(node);
        else
            top.push_back(node);
    }
    std::function<void(Layer*, const std::vector<Node*>&)> build = [&](Layer* parentLayer, const std::vector<Node*>& list) {
        for (auto it = list.rbegin(); it != list.rend(); ++it) { // bottom first
            parentLayer->addChild((*it)->layer);
            build((*it)->layer.get(), (*it)->kids);
        }
    };
    build(doc->root(), top);
    if (doc->root()->children.empty()) {
        delete doc;
        return fail("No layers could be read from this .xcf file.");
    }
    if (deep) {
        ColorSetup cs = Channels::setup(doc);
        cs.depth = 16;
        doc->root()->colorSetup = std::make_shared<const ColorSetup>(cs);
    }
    doc->setActiveLayer(top.front()->layer.get());
    doc->refresh();
    if (skipped && errorMessage)
        *errorMessage = QString("%1 layer(s) could not be read.").arg(skipped);
    return doc;
}

} // namespace Xcf
