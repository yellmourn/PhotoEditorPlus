#include "LayerPixels.h"

#include "../HighBit.h"

void LayerPixels::trim(QImage& img, QPoint& offset)
{
    if (img.isNull())
        return;
    const int w = img.width(), h = img.height(), bytes = img.depth() / 8;
    const auto seen = [&](const uchar* line, int x) {
        const uchar* p = line + size_t(x) * size_t(bytes);
        if (bytes == 4)
            return qAlpha(*reinterpret_cast<const QRgb*>(p)) != 0;
        if (bytes == 8)
            return reinterpret_cast<const QRgba64*>(p)->alpha() != 0;
        return reinterpret_cast<const float*>(p)[3] > 0.f;
    };
    int left = w, right = -1, top = h, bottom = -1;
    for (int y = 0; y < h; ++y) {
        const uchar* line = img.constScanLine(y);
        int a = 0;
        while (a < w && !seen(line, a))
            ++a;
        if (a == w)
            continue;
        int b = w - 1;
        while (!seen(line, b))
            --b;
        left = std::min(left, a);
        right = std::max(right, b);
        top = std::min(top, y);
        bottom = y;
    }
    if (right < 0) {
        img = QImage();
        return;
    }
    if (left > 0 || top > 0 || right < w - 1 || bottom < h - 1) {
        img = img.copy(left, top, right - left + 1, bottom - top + 1);
        offset += QPoint(left, top);
    }
}

void LayerPixels::set(Layer* layer, QImage img, QPoint offset, int bits)
{
    trim(img, offset);
    if (img.isNull()) {
        img = QImage(1, 1, QImage::Format_ARGB32_Premultiplied); // an empty layer
        img.fill(0);
    }
    layer->offset = offset;
    if (bits > 8)
        HighBit::setHi(layer, img, bits);
    else
        layer->image = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

bool LayerPixels::sane(const QRect& r)
{
    return r.width() > 0 && r.height() > 0 && r.width() <= 300000 && r.height() <= 300000 &&
           qint64(r.width()) * r.height() <= (qint64(1) << 29);
}
