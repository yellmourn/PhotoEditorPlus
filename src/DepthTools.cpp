#include "DepthTools.h"

#include "FilterUtil.h"

#include <algorithm>
#include <cmath>

namespace DepthTools {
using Filters::util::parallelRows;

QImage flatGround(const QSize& size, double horizon)
{
    const QSize s = size.scaled(size.boundedTo(QSize(800, 800)), Qt::KeepAspectRatio).expandedTo(QSize(1, 1));
    QImage out(s, QImage::Format_Grayscale8);
    const double h = std::clamp(horizon, 0.0, 0.98);
    for (int y = 0; y < s.height(); ++y) {
        const double v = ((y + 0.5) / s.height() - h) / (1 - h);
        std::fill_n(out.scanLine(y), s.width(), uchar(std::clamp(v, 0.0, 1.0) * 255));
    }
    return out;
}

QImage range(const QImage& depth, double lo, double hi, double smooth)
{
    // Near is bright in the map, but 0 for the person who sets the range.
    const double soft = std::max(0.5, smooth);
    uchar t[256];
    for (int i = 0; i < 256; ++i) {
        const double far = 100 - i / 2.55, off = far < lo ? lo - far : far > hi ? far - hi : 0;
        const double k = std::clamp(1 - off / soft, 0.0, 1.0);
        t[i] = uchar(std::lround(255 * k * k * (3 - 2 * k)));
    }
    QImage out = depth.convertToFormat(QImage::Format_Grayscale8);
    for (int y = 0; y < out.height(); ++y) {
        uchar* l = out.scanLine(y);
        for (int x = 0; x < out.width(); ++x)
            l[x] = t[l[x]];
    }
    return out;
}

QImage fog(const QImage& picture, const QImage& depthIn, const QJsonObject& p)
{
    const int w = picture.width(), h = picture.height();
    if (w < 1 || h < 1 || depthIn.isNull())
        return {};
    const QImage depth = depthIn.convertToFormat(QImage::Format_Grayscale8);
    const double density = p.value("density").toDouble(50) / 100, start = p.value("start").toDouble(10) / 100, low = p.value("low").toDouble() / 100,
                 horizon = p.value("horizon").toDouble(45) / 100, patches = p.value("patches").toDouble(30) / 100, glow = p.value("glow").toDouble(30) / 100,
                 size = std::max(0.02, p.value("size").toDouble(40) / 100);
    const QColor c(p.value("color").toString("#dfe5ea"));
    const Filters::util::Noise noise(quint32(p.value("seed").toInt(1)));
    // The light in the fog: the picture, very soft, bright parts counting most.
    const QImage lightPic = picture.convertToFormat(QImage::Format_RGB32).scaled(48, std::max(2, 48 * h / w), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    Filters::util::FImg light = Filters::util::toF(lightPic.convertToFormat(QImage::Format_ARGB32_Premultiplied));
    for (size_t i = 0; i + 3 < light.d.size(); i += 4)
        for (size_t k = 0; k < 3; ++k)
            light.d[i + k] = std::pow(light.d[i + k], 1.8f);
    Filters::util::blurF(light, 2.5);
    QImage out(w, h, QImage::Format_ARGB32_Premultiplied);
    const double most = 3.4 * density * density + 1.6 * density;
    parallelRows(h, [&](int y) {
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        const double dy = std::clamp((y + 0.5) / h * depth.height() - 0.5, 0.0, depth.height() - 1.0);
        const int y0 = int(dy), y1 = std::min(y0 + 1, depth.height() - 1);
        const double ty = dy - y0;
        const uchar *a = depth.constScanLine(y0), *b = depth.constScanLine(y1);
        Filters::util::Rng rng(11, y);
        for (int x = 0; x < w; ++x) {
            const double dx = std::clamp((x + 0.5) / w * depth.width() - 0.5, 0.0, depth.width() - 1.0);
            const int x0 = int(dx), x1 = std::min(x0 + 1, depth.width() - 1);
            const double tx = dx - x0, v = ((a[x0] * (1 - tx) + a[x1] * tx) * (1 - ty) + (b[x0] * (1 - tx) + b[x1] * tx) * ty) / 255;
            // Depth maps hold nearness (1 / distance): the far half of the scene sits in their darkest part.
            const double away = std::pow(1 - v, 1.7);
            double thick = std::max(0.0, away - start * 0.9) / std::max(0.05, 1 - start * 0.9);
            if (low > 0) {
                // It lies on the ground: measured from the horizon, where far things stand.
                const double above = std::max(0.0, horizon - (y + 0.5) / h) / std::max(0.05, horizon);
                thick *= std::exp(-above * low * 6.5);
            }
            if (patches > 0) {
                // Banks look smaller and flatter the farther away they are.
                const double base = std::max(w, h) * size * (0.35 + 0.65 * v);
                const double n = noise.fractal(x + 900.0, y * 2.6 + 500.0, 5, base);
                thick *= std::max(0.0, 1 + patches * 3.6 * (n - 0.5));
            }
            double alpha = 1 - std::exp(-most * thick);
            float s[4];
            Filters::util::sampleF(light, (x + 0.5) * light.w / w - 0.5, (y + 0.5) * light.h / h - 0.5, s, 1);
            auto mix = [&](double base, double lit) { return std::clamp(base + (std::sqrt(std::max(0.0, lit)) * 1.05 - base) * glow * 0.75, 0.0, 1.0); };
            const double grain = (rng.uni() - 0.5) / 255; // no steps in soft fog
            alpha = std::clamp(alpha + grain * 1.5, 0.0, 1.0);
            const int A = int(std::lround(alpha * 255));
            o[x] = qRgba(std::min(A, int(std::lround(mix(c.redF(), s[0]) * A))), std::min(A, int(std::lround(mix(c.greenF(), s[1]) * A))),
                         std::min(A, int(std::lround(mix(c.blueF(), s[2]) * A))), A);
        }
    });
    return out;
}

} // namespace DepthTools
