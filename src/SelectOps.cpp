#include "SelectOps.h"

#include "Document.h"
#include "Layer.h"
#include "tools/Tool.h"

#include <QPainter>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace SelectOps {

namespace {

inline int colorDistance(QRgb a, QRgb b)
{
    return std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)), std::abs(qBlue(a) - qBlue(b)),
                     std::abs(qAlpha(a) - qAlpha(b))});
}

// 1-D squared distance transform (Felzenszwalb & Huttenlocher).
void edt1d(const float* f, float* d, int n, std::vector<int>& v, std::vector<float>& z)
{
    const float inf = std::numeric_limits<float>::infinity();
    int k = 0;
    v[0] = 0;
    z[0] = -inf;
    z[1] = inf;
    for (int q = 1; q < n; ++q) {
        if (f[q] == inf)
            continue;
        if (f[v[k]] == inf) {
            v[k] = q;
            continue;
        }
        float s;
        while (true) {
            s = ((f[q] + float(q) * q) - (f[v[k]] + float(v[k]) * v[k])) / (2.f * q - 2.f * v[k]);
            if (s <= z[k] && k > 0) {
                --k;
                continue;
            }
            break;
        }
        ++k;
        v[k] = q;
        z[k] = s;
        z[k + 1] = inf;
    }
    if (f[v[0]] == inf && k == 0) {
        for (int q = 0; q < n; ++q)
            d[q] = inf;
        return;
    }
    k = 0;
    for (int q = 0; q < n; ++q) {
        while (z[k + 1] < q)
            ++k;
        const float dq = float(q - v[k]);
        d[q] = dq * dq + f[v[k]];
    }
}

// Euclidean distance from each pixel to the nearest pixel where `inside` is true.
std::vector<float> distanceTo(const QImage& mask, bool toSelected)
{
    const int w = mask.width(), h = mask.height();
    const float inf = std::numeric_limits<float>::infinity();
    std::vector<float> g(size_t(w) * h);
    for (int y = 0; y < h; ++y) {
        const uchar* m = mask.constScanLine(y);
        for (int x = 0; x < w; ++x) {
            const bool sel = m[x] >= 128;
            g[size_t(y) * w + x] = (sel == toSelected) ? 0.f : inf;
        }
    }
    const int n = std::max(w, h);
    std::vector<float> f(n), d(n), z(n + 1);
    std::vector<int> v(n);
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < h; ++y)
            f[y] = g[size_t(y) * w + x];
        edt1d(f.data(), d.data(), h, v, z);
        for (int y = 0; y < h; ++y)
            g[size_t(y) * w + x] = d[y];
    }
    for (int y = 0; y < h; ++y) {
        float* row = &g[size_t(y) * w];
        std::copy(row, row + w, f.begin());
        edt1d(f.data(), d.data(), w, v, z);
        for (int x = 0; x < w; ++x)
            row[x] = std::sqrt(d[x]);
    }
    return g;
}

QImage blankMask(const QSize& s)
{
    QImage m(s, QImage::Format_Grayscale8);
    m.fill(0);
    return m;
}

} // namespace

QImage floodMask(const QImage& src, const QPoint& p, int tol, bool contiguous, bool antiAlias)
{
    const int w = src.width(), h = src.height();
    QImage mask = blankMask(src.size());
    if (!QRect(0, 0, w, h).contains(p))
        return mask;
    const QRgb seed = src.pixel(p);
    auto similar = [&](QRgb c) { return colorDistance(c, seed) <= tol; };
    if (contiguous) {
        std::vector<QPoint> stack{p};
        while (!stack.empty()) {
            QPoint q = stack.back();
            stack.pop_back();
            const QRgb* line = reinterpret_cast<const QRgb*>(src.constScanLine(q.y()));
            uchar* m = mask.scanLine(q.y());
            if (m[q.x()] || !similar(line[q.x()]))
                continue;
            int l = q.x(), r = q.x();
            while (l > 0 && !m[l - 1] && similar(line[l - 1])) --l;
            while (r < w - 1 && !m[r + 1] && similar(line[r + 1])) ++r;
            std::fill(m + l, m + r + 1, uchar(255));
            for (int ny : {q.y() - 1, q.y() + 1}) {
                if (ny < 0 || ny >= h)
                    continue;
                const QRgb* nl = reinterpret_cast<const QRgb*>(src.constScanLine(ny));
                const uchar* nm = mask.constScanLine(ny);
                bool inRun = false;
                for (int x = l; x <= r; ++x) {
                    const bool ok = !nm[x] && similar(nl[x]);
                    if (ok && !inRun)
                        stack.push_back(QPoint(x, ny));
                    inRun = ok;
                }
            }
        }
    } else {
        for (int y = 0; y < h; ++y) {
            const QRgb* line = reinterpret_cast<const QRgb*>(src.constScanLine(y));
            uchar* m = mask.scanLine(y);
            for (int x = 0; x < w; ++x)
                if (similar(line[x]))
                    m[x] = 255;
        }
    }
    if (antiAlias) {
        // Soften the stair-steps a little, keeping the inside solid.
        QImage soft = ToolUtil::featherMask(mask, 1);
        for (int y = 0; y < h; ++y) {
            uchar* m = mask.scanLine(y);
            const uchar* s = soft.constScanLine(y);
            for (int x = 0; x < w; ++x)
                m[x] = std::max(m[x], s[x]);
        }
    }
    return mask;
}

QImage colorRangeMask(const QImage& src, const QColor& color, int fuzziness)
{
    QImage mask = blankMask(src.size());
    const QRgb c = color.rgb();
    const double fz = std::max(1, fuzziness);
    for (int y = 0; y < src.height(); ++y) {
        const QRgb* line = reinterpret_cast<const QRgb*>(src.constScanLine(y));
        uchar* m = mask.scanLine(y);
        for (int x = 0; x < src.width(); ++x) {
            const QRgb p = line[x];
            const int a = qAlpha(p);
            int r = qRed(p), g = qGreen(p), b = qBlue(p);
            if (a > 0 && a < 255) {
                r = r * 255 / a;
                g = g * 255 / a;
                b = b * 255 / a;
            }
            const double d = std::sqrt(double((r - qRed(c)) * (r - qRed(c)) + (g - qGreen(c)) * (g - qGreen(c))
                                              + (b - qBlue(c)) * (b - qBlue(c)))) / std::sqrt(3.0);
            // Fully selected near the colour, fading out to `fuzziness`.
            const double t = 1.0 - d / fz;
            m[x] = uchar(std::clamp(t * 2.0, 0.0, 1.0) * 255 + 0.5);
        }
    }
    return mask;
}

QImage expand(const QImage& mask, int radius)
{
    if (radius <= 0 || mask.isNull())
        return mask;
    const std::vector<float> d = distanceTo(mask, true);
    QImage out(mask.size(), QImage::Format_Grayscale8);
    const int w = mask.width();
    for (int y = 0; y < mask.height(); ++y) {
        uchar* o = out.scanLine(y);
        const uchar* m = mask.constScanLine(y);
        for (int x = 0; x < w; ++x) {
            const float v = std::clamp(radius + 0.5f - d[size_t(y) * w + x], 0.f, 1.f);
            o[x] = std::max(m[x], uchar(v * 255));
        }
    }
    return out;
}

QImage contract(const QImage& mask, int radius)
{
    if (radius <= 0 || mask.isNull())
        return mask;
    // Treat the canvas edge as unselected so selections shrink from it too.
    QImage padded(mask.width() + 2, mask.height() + 2, QImage::Format_Grayscale8);
    padded.fill(0);
    {
        QPainter p(&padded);
        p.drawImage(1, 1, mask);
    }
    const std::vector<float> d = distanceTo(padded, false);
    QImage out(mask.size(), QImage::Format_Grayscale8);
    const int pw = padded.width();
    for (int y = 0; y < mask.height(); ++y) {
        uchar* o = out.scanLine(y);
        const uchar* m = mask.constScanLine(y);
        for (int x = 0; x < mask.width(); ++x) {
            const float v = std::clamp(d[size_t(y + 1) * pw + x + 1] - radius - 0.5f + 1.f, 0.f, 1.f);
            o[x] = std::min(m[x], uchar(v * 255));
        }
    }
    return out;
}

QImage border(const QImage& mask, int width)
{
    if (width <= 0 || mask.isNull())
        return mask;
    const int outer = (width + 1) / 2, inner = width / 2;
    QImage big = expand(threshold(mask), outer);
    QImage small = contract(threshold(mask), inner);
    QImage out(mask.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < mask.height(); ++y) {
        uchar* o = out.scanLine(y);
        const uchar* b = big.constScanLine(y);
        const uchar* s = small.constScanLine(y);
        for (int x = 0; x < mask.width(); ++x)
            o[x] = uchar(b[x] * (255 - s[x]) / 255);
    }
    // The border selection has soft edges, like the familiar editor.
    return ToolUtil::featherMask(out, std::max(1, width / 4));
}

QImage smooth(const QImage& mask, int radius)
{
    if (radius <= 0 || mask.isNull())
        return mask;
    return threshold(ToolUtil::featherMask(mask, radius));
}

QImage threshold(const QImage& mask, int level)
{
    QImage out(mask.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < mask.height(); ++y) {
        uchar* o = out.scanLine(y);
        const uchar* m = mask.constScanLine(y);
        for (int x = 0; x < mask.width(); ++x)
            o[x] = m[x] >= level ? 255 : 0;
    }
    return out;
}

QImage feather(const QImage& mask, double radius)
{
    if (radius < 0.5 || mask.isNull())
        return mask;
    return ToolUtil::featherMask(mask, int(std::round(radius)));
}

QImage growSimilar(const QImage& src, const QImage& mask, int tol, bool contiguous)
{
    if (mask.isNull())
        return mask;
    const int w = src.width(), h = src.height();
    // Collect the selected colours (quantised so the lookup stays small).
    std::vector<bool> seen(32 * 32 * 32 * 2, false);
    std::vector<QRgb> colors;
    for (int y = 0; y < h; ++y) {
        const QRgb* line = reinterpret_cast<const QRgb*>(src.constScanLine(y));
        const uchar* m = mask.constScanLine(y);
        for (int x = 0; x < w; ++x) {
            if (m[x] < 128)
                continue;
            const QRgb c = line[x];
            const int key = ((qRed(c) >> 3) << 11) | ((qGreen(c) >> 3) << 6) | ((qBlue(c) >> 3) << 1) | (qAlpha(c) > 127);
            if (!seen[key]) {
                seen[key] = true;
                colors.push_back(c);
            }
        }
    }
    if (colors.empty())
        return mask;
    // A colour lookup table answering "close to any selected colour?" per 8-level bucket.
    std::vector<uchar> near(32 * 32 * 32 * 2, 0);
    const int tb = tol / 8 + 1;
    for (QRgb c : colors) {
        const int r0 = qRed(c) >> 3, g0 = qGreen(c) >> 3, b0 = qBlue(c) >> 3, a0 = qAlpha(c) > 127;
        for (int r = std::max(0, r0 - tb); r <= std::min(31, r0 + tb); ++r)
            for (int g = std::max(0, g0 - tb); g <= std::min(31, g0 + tb); ++g)
                for (int b = std::max(0, b0 - tb); b <= std::min(31, b0 + tb); ++b)
                    near[(r << 11) | (g << 6) | (b << 1) | a0] = 1;
    }
    auto ok = [&](QRgb c) {
        return near[((qRed(c) >> 3) << 11) | ((qGreen(c) >> 3) << 6) | ((qBlue(c) >> 3) << 1) | (qAlpha(c) > 127)];
    };
    QImage out = threshold(mask);
    if (!contiguous) {
        for (int y = 0; y < h; ++y) {
            const QRgb* line = reinterpret_cast<const QRgb*>(src.constScanLine(y));
            uchar* o = out.scanLine(y);
            for (int x = 0; x < w; ++x)
                if (ok(line[x]))
                    o[x] = 255;
        }
        return out;
    }
    std::vector<QPoint> stack;
    for (int y = 0; y < h; ++y) {
        const uchar* o = out.constScanLine(y);
        for (int x = 0; x < w; ++x)
            if (o[x])
                stack.push_back(QPoint(x, y));
    }
    while (!stack.empty()) {
        const QPoint q = stack.back();
        stack.pop_back();
        const QPoint nb[4] = {{q.x() - 1, q.y()}, {q.x() + 1, q.y()}, {q.x(), q.y() - 1}, {q.x(), q.y() + 1}};
        for (const QPoint& n : nb) {
            if (n.x() < 0 || n.y() < 0 || n.x() >= w || n.y() >= h)
                continue;
            uchar& o = out.scanLine(n.y())[n.x()];
            if (o)
                continue;
            if (ok(reinterpret_cast<const QRgb*>(src.constScanLine(n.y()))[n.x()])) {
                o = 255;
                stack.push_back(n);
            }
        }
    }
    return out;
}

QImage refine(const QImage& mask, int smoothRadius, double featherRadius, int contrast, int shiftEdge)
{
    if (mask.isNull())
        return mask;
    QImage m = mask;
    if (smoothRadius > 0)
        m = smooth(m, smoothRadius);
    if (featherRadius >= 0.5)
        m = feather(m, featherRadius);
    if (contrast > 0 || shiftEdge != 0) {
        // Shift edge makes soft pixels stronger or weaker, contrast steepens them. Solid and empty
        // pixels stay what they are.
        uchar lut[256];
        const double k = 1.0 + contrast / 10.0, power = std::pow(2.0, -shiftEdge / 100.0 * 3.0);
        for (int i = 0; i < 256; ++i)
            lut[i] = uchar(std::clamp((std::pow(i / 255.0, power) - 0.5) * k + 0.5, 0.0, 1.0) * 255 + 0.5);
        QImage out(m.size(), QImage::Format_Grayscale8);
        for (int y = 0; y < m.height(); ++y) {
            uchar* o = out.scanLine(y);
            const uchar* s = m.constScanLine(y);
            for (int x = 0; x < m.width(); ++x)
                o[x] = lut[s[x]];
        }
        m = out;
    }
    return m;
}

QImage edgeMap(const QImage& src)
{
    const int w = src.width(), h = src.height();
    QImage gray(w, h, QImage::Format_Grayscale8);
    for (int y = 0; y < h; ++y) {
        const QRgb* line = reinterpret_cast<const QRgb*>(src.constScanLine(y));
        uchar* g = gray.scanLine(y);
        for (int x = 0; x < w; ++x)
            g[x] = uchar(qGray(line[x]) * qAlpha(line[x]) / 255);
    }
    QImage out = blankMask(src.size());
    for (int y = 1; y < h - 1; ++y) {
        const uchar* a = gray.constScanLine(y - 1);
        const uchar* b = gray.constScanLine(y);
        const uchar* c = gray.constScanLine(y + 1);
        uchar* o = out.scanLine(y);
        for (int x = 1; x < w - 1; ++x) {
            const int gx = (a[x + 1] + 2 * b[x + 1] + c[x + 1]) - (a[x - 1] + 2 * b[x - 1] + c[x - 1]);
            const int gy = (c[x - 1] + 2 * c[x] + c[x + 1]) - (a[x - 1] + 2 * a[x] + a[x + 1]);
            o[x] = uchar(std::min(255.0, std::sqrt(double(gx * gx + gy * gy)) / 4.0));
        }
    }
    return out;
}

void quickGrow(const QImage& source, const QImage& edges, QImage& stroke, const QPointF& center, int size)
{
    const int w = source.width(), h = source.height();
    const double r = std::max(1, size) / 2.0;
    const QPoint c(int(std::floor(center.x())), int(std::floor(center.y())));
    // Learn the colours under the brush.
    double sum[3] = {0, 0, 0}, sq[3] = {0, 0, 0};
    int n = 0;
    std::vector<QPoint> seeds;
    for (int y = int(c.y() - r); y <= int(c.y() + r); ++y) {
        if (y < 0 || y >= h)
            continue;
        const QRgb* line = reinterpret_cast<const QRgb*>(source.constScanLine(y));
        for (int x = int(c.x() - r); x <= int(c.x() + r); ++x) {
            if (x < 0 || x >= w || (x - c.x()) * (x - c.x()) + (y - c.y()) * (y - c.y()) > r * r)
                continue;
            const int v[3] = {qRed(line[x]), qGreen(line[x]), qBlue(line[x])};
            for (int k = 0; k < 3; ++k) {
                sum[k] += v[k];
                sq[k] += double(v[k]) * v[k];
            }
            ++n;
            seeds.push_back(QPoint(x, y));
        }
    }
    if (!n)
        return;
    double mean[3], spread = 0;
    for (int k = 0; k < 3; ++k) {
        mean[k] = sum[k] / n;
        spread += std::sqrt(std::max(0.0, sq[k] / n - mean[k] * mean[k]));
    }
    const double tol = std::clamp(spread * 1.5 + 18.0, 18.0, 90.0);
    // Grow from the brush across similar colours, stopping at strong edges and
    // staying within a window around the brush so it doesn't flood the image.
    const int reach = int(r * 4 + 20);
    const QRect window = QRect(c.x() - reach, c.y() - reach, 2 * reach + 1, 2 * reach + 1) & QRect(0, 0, w, h);
    std::vector<uchar> visited(size_t(window.width()) * window.height(), 0);
    auto vis = [&](int x, int y) -> uchar& {
        return visited[size_t(y - window.top()) * window.width() + (x - window.left())];
    };
    std::vector<QPoint> stack;
    for (const QPoint& s : seeds) {
        vis(s.x(), s.y()) = 1;
        stroke.scanLine(s.y())[s.x()] = 255;
        stack.push_back(s);
    }
    while (!stack.empty()) {
        const QPoint q = stack.back();
        stack.pop_back();
        const QPoint nb[4] = {{q.x() - 1, q.y()}, {q.x() + 1, q.y()}, {q.x(), q.y() - 1}, {q.x(), q.y() + 1}};
        for (const QPoint& p : nb) {
            if (!window.contains(p) || vis(p.x(), p.y()))
                continue;
            vis(p.x(), p.y()) = 1;
            const QRgb px = reinterpret_cast<const QRgb*>(source.constScanLine(p.y()))[p.x()];
            const double d = std::sqrt((qRed(px) - mean[0]) * (qRed(px) - mean[0])
                                       + (qGreen(px) - mean[1]) * (qGreen(px) - mean[1])
                                       + (qBlue(px) - mean[2]) * (qBlue(px) - mean[2]));
            if (d > tol || edges.constScanLine(p.y())[p.x()] > 90)
                continue;
            stroke.scanLine(p.y())[p.x()] = 255;
            stack.push_back(p);
        }
    }
}

QImage samplingImage(Document* doc, bool allLayers)
{
    Layer* l = doc->activeLayer();
    if (allLayers || !l || l->isGroup || l->image.isNull())
        return doc->image();
    QImage out(doc->size(), QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.drawImage(l->offset, l->image);
    return out;
}

} // namespace SelectOps
