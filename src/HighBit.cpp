#include "HighBit.h"

#include "Channels.h"
#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"

namespace HighBit {
namespace {
thread_local qint64 t_lastKey = 0;
thread_local QImage t_last16;
} // namespace

bool isDeep(const Document* doc)
{
    return doc && Channels::setup(doc).depth == 16;
}

bool has(const Layer& l)
{
    return !l.hi.isNull() && !l.image.isNull();
}

QImage merged16(const Layer& l, const QImage& image8In)
{
    const QImage image8 = image8In.format() == QImage::Format_ARGB32_Premultiplied
                              ? image8In
                              : image8In.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage out = image8.convertToFormat(QImage::Format_RGBA64_Premultiplied);
    if (!has(l) || out.isNull())
        return out;
    for (int y = 0; y < image8.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(image8.constScanLine(y));
        QRgba64* o = reinterpret_cast<QRgba64*>(out.scanLine(y));
        for (int x = 0; x < image8.width(); ++x) {
            QRgba64 v;
            if (pixel(l, l.hi, l.hiOffset, l.offset, image8.size(), x, y, s[x], &v))
                o[x] = v;
        }
    }
    return out;
}

QImage merged16(const Layer& l)
{
    return merged16(l, l.image);
}

void set16(Layer* l, const QImage& img16In)
{
    const QImage img16 = img16In.convertToFormat(QImage::Format_RGBA64_Premultiplied);
    QImage img8(img16.size(), QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < img16.height(); ++y) {
        const QRgba64* s = reinterpret_cast<const QRgba64*>(img16.constScanLine(y));
        QRgb* o = reinterpret_cast<QRgb*>(img8.scanLine(y));
        for (int x = 0; x < img16.width(); ++x)
            o[x] = to8(s[x]);
    }
    l->image = img8;
    l->hi = img16;
    l->hiOffset = l->offset;
}

void convert(Document* doc, int bits)
{
    ImageOps::forEachLayer(doc->root(), [bits](Layer* l) {
        if (bits == 16 && !l->image.isNull() && !l->isGroup) {
            l->hi = merged16(*l);
            l->hiOffset = l->offset;
        } else {
            l->hi = QImage();
        }
    });
    ColorSetup cs = Channels::setup(doc);
    cs.depth = bits;
    doc->root()->colorSetup = std::make_shared<const ColorSetup>(cs);
    doc->refresh();
}

void remember(const QImage& out8, const QImage& out16)
{
    t_lastKey = out8.cacheKey();
    t_last16 = out16;
}

void adopt(Layer* l)
{
    if (!l || t_last16.isNull())
        return;
    if (l->image.cacheKey() == t_lastKey && t_last16.size() == l->image.size()) {
        l->hi = t_last16;
        l->hiOffset = l->offset;
    }
    t_last16 = QImage();
    t_lastKey = 0;
}

} // namespace HighBit
