#include "Scopes.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace Scopes {
namespace {
// Calls f(x, y, r, g, b, weight 0..255) for up to about a million pixels.
template <typename F>
void each(const QImage& in, const QImage& mask, F f)
{
    const QImage img = in.format() == QImage::Format_ARGB32_Premultiplied ? in : in.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const bool masked = mask.size() == img.size() && mask.format() == QImage::Format_Grayscale8;
    const int step = std::max(1, int(std::sqrt(double(img.width()) * img.height() / 1.0e6)));
    for (int y = step / 2; y < img.height(); y += step) {
        const QRgb* l = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        const uchar* m = masked ? mask.constScanLine(y) : nullptr;
        for (int x = step / 2; x < img.width(); x += step) {
            const int a = qAlpha(l[x]), w = m ? a * m[x] / 255 : a;
            if (w < 8)
                continue;
            const QRgb p = a == 255 ? l[x] : qUnpremultiply(l[x]);
            f(x, y, qRed(p), qGreen(p), qBlue(p), w);
        }
    }
}
int lum(int r, int g, int b) { return (r * 77 + g * 151 + b * 28) >> 8; }
} // namespace

Histogram histogram(const QImage& picture, const QImage& mask)
{
    Histogram h;
    each(picture, mask, [&](int, int, int r, int g, int b, int w) {
        const quint32 k = w >= 128 ? 1 : 0;
        h.r[size_t(r)] += k;
        h.g[size_t(g)] += k;
        h.b[size_t(b)] += k;
        h.l[size_t(lum(r, g, b))] += k;
        h.count += k;
    });
    return h;
}

Histogram::Numbers Histogram::numbers(const std::array<quint32, 256>& c) const
{
    Numbers n;
    double sum = 0, sq = 0, all = 0;
    for (size_t i = 0; i < 256; ++i) {
        all += c[i];
        sum += double(c[i]) * double(i);
        sq += double(c[i]) * double(i * i);
    }
    if (all <= 0)
        return n;
    n.mean = sum / all;
    n.deviation = std::sqrt(std::max(0.0, sq / all - n.mean * n.mean));
    double run = 0;
    for (size_t i = 0; i < 256; ++i) {
        run += c[i];
        if (run * 2 >= all) {
            n.median = int(i);
            break;
        }
    }
    n.black = c[0] / all;
    n.white = c[255] / all;
    return n;
}

QImage draw(Scope s, const QImage& picture, const QImage& mask, const QSize& size)
{
    const int w = std::max(16, size.width()), h = std::max(16, size.height());
    std::vector<float> d(size_t(w) * h * 3, 0.f);
    auto add = [&](int x, int y, int c, float v) {
        if (x >= 0 && y >= 0 && x < w && y < h)
            d[(size_t(y) * w + x) * 3 + size_t(c)] += v;
    };
    double n = 0;
    each(picture, mask, [&](int x, int, int r, int g, int b, int) {
        ++n;
        const double u = double(x) / picture.width();
        if (s == Waveform) {
            const int y = h - 1 - lum(r, g, b) * (h - 1) / 255, at = int(u * w);
            for (int c = 0; c < 3; ++c)
                add(at, y, c, 1);
        } else if (s == Parade) {
            const int v[3] = {r, g, b};
            for (int c = 0; c < 3; ++c)
                add(int((u + c) * w / 3), h - 1 - v[c] * (h - 1) / 255, c, 1);
        } else {
            // How strong a color is and which one: distance and direction from the middle.
            const double y = 0.299 * r + 0.587 * g + 0.114 * b, cb = (b - y) * 0.564 / 128, cr = (r - y) * 0.713 / 128;
            const double k = std::min(w, h) / 2.0 - 2;
            const int px = int(w / 2.0 + cb * k), py = int(h / 2.0 - cr * k);
            add(px, py, 0, (r + 40) / 255.f);
            add(px, py, 1, (g + 40) / 255.f);
            add(px, py, 2, (b + 40) / 255.f);
        }
    });
    QImage out(w, h, QImage::Format_RGB32);
    const double k = n > 0 ? (s == Parade ? 0.10 : s == Waveform ? 0.25 : 1.0) * w * h / n : 0;
    for (int y = 0; y < h; ++y) {
        QRgb* l = reinterpret_cast<QRgb*>(out.scanLine(y));
        const bool line = s != Vectorscope && (y == h / 4 || y == h / 2 || y == h * 3 / 4);
        for (int x = 0; x < w; ++x) {
            int c[3];
            for (int i = 0; i < 3; ++i)
                c[i] = int(255 * (1 - std::exp(-std::pow(d[(size_t(y) * w + x) * 3 + size_t(i)] * k, 0.7) * 0.8)));
            if (s == Parade) // a little of the others, so that blue can be seen on black
                for (int i = 0; i < 3; ++i)
                    c[i] = std::max(c[i], std::max({c[0], c[1], c[2]}) / 3);
            const int base = line ? 58 : 28;
            l[x] = qRgb(std::max(base, c[0]), std::max(base, c[1]), std::max(base, c[2]));
        }
    }
    return out;
}

} // namespace Scopes
