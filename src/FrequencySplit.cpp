#include "FrequencySplit.h"

#include "FilterUtil.h"
#include "Filters.h"
#include "HighBit.h"

namespace FrequencySplit {

Result split(const QImage& pictureIn, const QImage& deep, double radius, int method)
{
    Result r;
    const QImage picture = pictureIn.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int w = picture.width(), h = picture.height();
    const Filters::Context ctx{picture.size(), QPoint(), Qt::black, Qt::white};
    QImage low = picture.copy();
    QImage lowDeep;
    {
        HighBit::FilterScope scope(low, deep);
        if (method == 1)
            Filters::run("median", low, {{"radius", std::max(1, int(radius + 0.5))}}, ctx);
        else if (method == 2)
            Filters::run("surfaceBlur", low, {{"radius", std::max(1, int(radius + 0.5))}, {"threshold", 40}}, ctx);
        else
            Filters::run("gaussianBlur", low, {{"radius", radius}}, ctx);
        if (!deep.isNull())
            lowDeep = scope.result(low, 32);
    }
    low = low.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    r.tones = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
    r.texture = r.tones;
    const bool fl = !deep.isNull() && !lowDeep.isNull();
    if (fl) {
        r.tonesDeep = QImage(w, h, QImage::Format_RGBA32FPx4_Premultiplied);
        r.textureDeep = r.tonesDeep.copy();
        r.tonesDeep.bits();
    }
    r.tones.bits();
    r.texture.bits();
    // The tone layer keeps the shape of the original; the texture is what is missing from it.
    Filters::util::parallelRows(h, [&](int y) {
        const QRgb* o = reinterpret_cast<const QRgb*>(picture.constScanLine(y));
        const QRgb* b = reinterpret_cast<const QRgb*>(low.constScanLine(y));
        QRgb* t = reinterpret_cast<QRgb*>(r.tones.bits() + qsizetype(y) * r.tones.bytesPerLine());
        QRgb* x8 = reinterpret_cast<QRgb*>(r.texture.bits() + qsizetype(y) * r.texture.bytesPerLine());
        for (int x = 0; x < w; ++x) {
            const int a = qAlpha(o[x]);
            if (!a) {
                t[x] = x8[x] = 0;
                continue;
            }
            const QRgb cu = qUnpremultiply(o[x]);
            const QRgb lu = qAlpha(b[x]) ? qUnpremultiply(b[x]) : cu;
            // Middle grey isn't a whole number: the tone takes up the odd half step, so that both layers
            // together give the original back exactly.
            int tone[3], fine[3];
            const int cs[3] = {qRed(cu), qGreen(cu), qBlue(cu)}, ls[3] = {qRed(lu), qGreen(lu), qBlue(lu)};
            for (int c = 0; c < 3; ++c) {
                fine[c] = std::clamp((cs[c] - ls[c] + 256) / 2, 0, 255);
                tone[c] = std::clamp(cs[c] - 2 * fine[c] + 255, 0, 255);
            }
            t[x] = qPremultiply(qRgba(tone[0], tone[1], tone[2], a));
            x8[x] = qRgb(fine[0], fine[1], fine[2]);
        }
        if (!fl)
            return;
        const float* of = reinterpret_cast<const float*>(deep.constScanLine(y));
        const float* bf = reinterpret_cast<const float*>(lowDeep.constScanLine(y));
        float* tf = reinterpret_cast<float*>(r.tonesDeep.bits() + qsizetype(y) * r.tonesDeep.bytesPerLine());
        float* xf = reinterpret_cast<float*>(r.textureDeep.bits() + qsizetype(y) * r.textureDeep.bytesPerLine());
        for (int x = 0; x < w; ++x, of += 4, bf += 4, tf += 4, xf += 4) {
            const float a = of[3];
            for (int c = 0; c < 3; ++c) {
                const float v = a > 0 ? of[c] / a : 0, l = bf[3] > 0 ? bf[c] / bf[3] : v;
                tf[c] = l * a;
                xf[c] = a > 0 ? (v - l) / 2 + 0.5f : 0;
            }
            tf[3] = a;
            xf[3] = a > 0 ? 1.f : 0.f;
        }
    });
    if (fl) {
        r.tones = HighBit::to8Image(r.tonesDeep);
        r.texture = HighBit::to8Image(r.textureDeep);
    }
    return r;
}

} // namespace FrequencySplit
