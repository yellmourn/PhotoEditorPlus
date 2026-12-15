#include "GifWriter.h"

#include "Channels.h"

#include <QFile>
#include <QHash>
#include <QPainter>

#include <algorithm>

namespace Gif {
namespace {

// Variable-width LZW as GIF wants it, packed into 255-byte sub-blocks.
class LzwWriter
{
public:
    LzwWriter(QByteArray& out, int minCodeSize)
        : m_out(out), m_min(minCodeSize)
    {
        m_out.append(char(m_min));
    }

    void encode(const std::vector<uchar>& px)
    {
        const int clear = 1 << m_min, eoi = clear + 1;
        QHash<quint32, int> dict;
        auto reset = [&] {
            dict.clear();
            m_codeSize = m_min + 1;
            m_next = eoi + 1;
        };
        reset();
        put(clear);
        if (px.empty()) {
            put(eoi);
            finish();
            return;
        }
        int prefix = px[0];
        for (size_t i = 1; i < px.size(); ++i) {
            const int c = px[i];
            const quint32 key = (quint32(prefix) << 8) | quint32(c);
            auto it = dict.constFind(key);
            if (it != dict.constEnd()) {
                prefix = it.value();
                continue;
            }
            put(prefix);
            if (m_next < 4096) {
                dict.insert(key, m_next);
                if (m_next == (1 << m_codeSize) && m_codeSize < 12)
                    ++m_codeSize;
                ++m_next;
            } else {
                put(clear);
                reset();
            }
            prefix = c;
        }
        put(prefix);
        // The decoder grows its code size one code later than we do; this keeps both in step.
        if (m_next == (1 << m_codeSize) && m_codeSize < 12)
            ++m_codeSize;
        put(eoi);
        finish();
    }

private:
    void put(int code)
    {
        m_acc |= quint32(code) << m_bits;
        m_bits += m_codeSize;
        while (m_bits >= 8) {
            byte(uchar(m_acc & 0xff));
            m_acc >>= 8;
            m_bits -= 8;
        }
    }
    void byte(uchar b)
    {
        m_block.append(char(b));
        if (m_block.size() == 255)
            flushBlock();
    }
    void flushBlock()
    {
        if (m_block.isEmpty())
            return;
        m_out.append(char(m_block.size()));
        m_out.append(m_block);
        m_block.clear();
    }
    void finish()
    {
        if (m_bits > 0)
            byte(uchar(m_acc & 0xff));
        m_acc = 0;
        m_bits = 0;
        flushBlock();
        m_out.append(char(0));
    }

    QByteArray& m_out;
    QByteArray m_block;
    int m_min;
    int m_codeSize = 0;
    int m_next = 0;
    quint32 m_acc = 0;
    int m_bits = 0;
};

void u16(QByteArray& o, int v)
{
    o.append(char(v & 0xff));
    o.append(char((v >> 8) & 0xff));
}

bool hasTransparency(const QImage& img)
{
    for (int y = 0; y < img.height(); ++y) {
        const QRgb* l = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < img.width(); ++x)
            if (qAlpha(l[x]) < 128)
                return true;
    }
    return false;
}

std::vector<QRgb> paletteFor(const std::vector<QImage>& frames, const Options& opt, int colors)
{
    // One shared table built from a sample of every frame (keeps colours steady between frames).
    const int n = int(frames.size());
    const int cell = n > 1 ? std::max(32, 512 / int(std::ceil(std::sqrt(double(n))))) : 512;
    const int cols = int(std::ceil(std::sqrt(double(n))));
    QImage sheet(cell * cols, cell * ((n + cols - 1) / cols), QImage::Format_ARGB32);
    sheet.fill(Qt::transparent);
    QPainter p(&sheet);
    for (int i = 0; i < n; ++i) {
        QImage f = frames[size_t(i)].convertToFormat(QImage::Format_ARGB32);
        // Only opaque pixels count.
        for (int y = 0; y < f.height(); ++y) {
            QRgb* l = reinterpret_cast<QRgb*>(f.scanLine(y));
            for (int x = 0; x < f.width(); ++x)
                if (qAlpha(l[x]) < 128)
                    l[x] = 0;
                else
                    l[x] |= 0xff000000u;
        }
        const QImage small = f.width() * f.height() > cell * cell ? f.scaled(cell, cell, Qt::KeepAspectRatio, Qt::FastTransformation) : f;
        p.drawImage((i % cols) * cell, (i / cols) * cell, small);
    }
    p.end();
    // Pixels that are fully transparent in the sheet are skipped by giving them an existing colour.
    QImage opaque = sheet;
    QRgb fillColor = 0;
    for (int y = 0; y < opaque.height() && !fillColor; ++y) {
        const QRgb* l = reinterpret_cast<const QRgb*>(opaque.constScanLine(y));
        for (int x = 0; x < opaque.width(); ++x)
            if (qAlpha(l[x])) {
                fillColor = l[x];
                break;
            }
    }
    for (int y = 0; y < opaque.height(); ++y) {
        QRgb* l = reinterpret_cast<QRgb*>(opaque.scanLine(y));
        for (int x = 0; x < opaque.width(); ++x)
            if (!qAlpha(l[x]))
                l[x] = fillColor | 0xff000000u;
    }
    int kind = opt.palette;
    if (kind == 0) {
        std::vector<QRgb> exact = Channels::buildPalette(opaque, 0, colors);
        if (int(exact.size()) <= colors && !exact.empty())
            return exact;
        kind = 2;
    }
    std::vector<QRgb> pal = Channels::buildPalette(opaque, kind, colors);
    if (int(pal.size()) > colors)
        pal.resize(size_t(colors));
    if (pal.empty())
        pal.push_back(qRgb(0, 0, 0));
    return pal;
}

struct Indexed {
    std::vector<uchar> px;
};

Indexed toIndexed(const QImage& frame, const std::vector<QRgb>& pal, bool dither, int transparentIndex)
{
    const QImage mapped = Channels::mapToPalette(frame.convertToFormat(QImage::Format_ARGB32), pal, dither);
    QHash<QRgb, int> lookup;
    for (size_t i = 0; i < pal.size(); ++i)
        lookup.insert(pal[i] | 0xff000000u, int(i));
    Indexed out;
    out.px.resize(size_t(mapped.width()) * mapped.height());
    const QImage src = frame.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < mapped.height(); ++y) {
        const QRgb* m = reinterpret_cast<const QRgb*>(mapped.constScanLine(y));
        const QRgb* s = reinterpret_cast<const QRgb*>(src.constScanLine(y));
        for (int x = 0; x < mapped.width(); ++x) {
            int idx;
            if (transparentIndex >= 0 && qAlpha(s[x]) < 128)
                idx = transparentIndex;
            else
                idx = lookup.value(m[x] | 0xff000000u, 0);
            out.px[size_t(y) * mapped.width() + x] = uchar(idx);
        }
    }
    return out;
}

} // namespace

QByteArray encode(const std::vector<QImage>& frames, const std::vector<double>& delays, const Options& opt)
{
    QByteArray o;
    if (frames.empty())
        return o;
    const int w = frames[0].width(), h = frames[0].height();
    bool transparent = false;
    if (opt.transparency)
        for (const QImage& f : frames)
            if (hasTransparency(f)) {
                transparent = true;
                break;
            }
    const int colors = std::clamp(opt.colors, 2, 256) - (transparent ? 1 : 0);
    std::vector<QRgb> pal = paletteFor(frames, opt, std::max(colors, 1));
    const int transparentIndex = transparent ? int(pal.size()) : -1;
    int tableBits = 1;
    while ((1 << tableBits) < int(pal.size()) + (transparent ? 1 : 0))
        ++tableBits;

    o.append("GIF89a");
    u16(o, w);
    u16(o, h);
    o.append(char(0x80 | ((tableBits - 1) << 4) | (tableBits - 1))); // global table
    o.append(char(transparent ? transparentIndex : 0));
    o.append(char(0));
    for (int i = 0; i < (1 << tableBits); ++i) {
        const QRgb c = i < int(pal.size()) ? pal[size_t(i)] : 0;
        o.append(char(qRed(c)));
        o.append(char(qGreen(c)));
        o.append(char(qBlue(c)));
    }
    if (frames.size() > 1) {
        o.append("\x21\xFF\x0BNETSCAPE2.0\x03\x01", 16);
        u16(o, std::clamp(opt.loops, 0, 65535));
        o.append(char(0));
    }

    std::vector<uchar> previous;
    for (size_t i = 0; i < frames.size(); ++i) {
        QImage f = frames[i];
        if (f.size() != QSize(w, h))
            f = f.scaled(w, h);
        Indexed ind = toIndexed(f, pal, opt.dither, transparentIndex);
        // Only the changed area is stored when nothing is see-through (smaller files).
        QRect r(0, 0, w, h);
        if (!transparent && !previous.empty()) {
            int x0 = w, y0 = h, x1 = -1, y1 = -1;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x)
                    if (ind.px[size_t(y) * w + x] != previous[size_t(y) * w + x]) {
                        x0 = std::min(x0, x);
                        x1 = std::max(x1, x);
                        y0 = std::min(y0, y);
                        y1 = std::max(y1, y);
                    }
            r = x1 < 0 ? QRect(0, 0, 1, 1) : QRect(QPoint(x0, y0), QPoint(x1, y1));
        }
        const double delay = i < delays.size() ? delays[i] : 0.1;
        o.append("\x21\xF9\x04", 3);
        const int dispose = transparent ? 2 : 1;
        o.append(char((dispose << 2) | (transparent ? 1 : 0)));
        u16(o, std::clamp(int(std::lround(delay * 100)), 0, 65535));
        o.append(char(transparent ? transparentIndex : 0));
        o.append(char(0));

        o.append(char(0x2C));
        u16(o, r.x());
        u16(o, r.y());
        u16(o, r.width());
        u16(o, r.height());
        o.append(char(0));
        std::vector<uchar> sub;
        sub.reserve(size_t(r.width()) * r.height());
        for (int y = r.top(); y <= r.bottom(); ++y)
            for (int x = r.left(); x <= r.right(); ++x)
                sub.push_back(ind.px[size_t(y) * w + x]);
        LzwWriter lzw(o, std::max(2, tableBits));
        lzw.encode(sub);
        previous = std::move(ind.px);
    }
    o.append(char(0x3B));
    return o;
}

bool write(const QString& path, const std::vector<QImage>& frames, const std::vector<double>& delays,
           const Options& opt, QString* error)
{
    const QByteArray data = encode(frames, delays, opt);
    QFile f(path);
    if (data.isEmpty() || !f.open(QIODevice::WriteOnly) || f.write(data) != data.size()) {
        if (error)
            *error = data.isEmpty() ? QString("Nothing to save.") : f.errorString();
        return false;
    }
    return true;
}

QImage preview(const QImage& frame, const Options& opt)
{
    const bool transparent = opt.transparency && hasTransparency(frame);
    const int colors = std::clamp(opt.colors, 2, 256) - (transparent ? 1 : 0);
    const std::vector<QRgb> pal = paletteFor({frame}, opt, std::max(colors, 1));
    QImage out = Channels::mapToPalette(frame.convertToFormat(QImage::Format_ARGB32), pal, opt.dither);
    for (int y = 0; y < out.height(); ++y) {
        QRgb* l = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < out.width(); ++x)
            l[x] = transparent && qAlpha(l[x]) < 128 ? 0 : (l[x] | 0xff000000u);
    }
    return out;
}

} // namespace Gif
