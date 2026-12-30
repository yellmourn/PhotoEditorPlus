#include "PhotoMerge.h"

#include <QPainter>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <functional>
#include <thread>

namespace PhotoMerge {

namespace {

// Grey copy, scaled so its longer side is `side` pixels. Transparent pixels are NaN (ignored).
struct Gray {
    int w = 0, h = 0;
    double scale = 1;
    std::vector<float> v;
    float at(int x, int y) const { return v[size_t(y) * w + x]; }
};

// side: longest side after scaling; forcedScale > 0 uses that scale instead (so two images match).
Gray grayOf(const QImage& img, int side, double forcedScale = 0)
{
    Gray g;
    g.scale = forcedScale > 0 ? forcedScale : std::min(1.0, double(side) / std::max(img.width(), img.height()));
    const QImage s = img.scaled(std::max(1, int(img.width() * g.scale)), std::max(1, int(img.height() * g.scale)),
                                Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                         .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    g.w = s.width();
    g.h = s.height();
    g.v.resize(size_t(g.w) * g.h);
    for (int y = 0; y < g.h; ++y) {
        const QRgb* r = reinterpret_cast<const QRgb*>(s.constScanLine(y));
        for (int x = 0; x < g.w; ++x) {
            const int a = qAlpha(r[x]);
            g.v[size_t(y) * g.w + x] = a < 200 ? NAN : float(qRed(r[x]) * 0.3 + qGreen(r[x]) * 0.59 + qBlue(r[x]) * 0.11) * 255.f / a / 255.f;
        }
    }
    // Normalise brightness so different exposures still line up (compare shapes, not levels).
    double sum = 0, sq = 0;
    long n = 0;
    for (float f : g.v)
        if (!std::isnan(f)) {
            sum += f;
            sq += f * f;
            ++n;
        }
    if (n > 1) {
        const double mean = sum / n, sd = std::sqrt(std::max(1e-6, sq / n - mean * mean));
        for (float& f : g.v)
            if (!std::isnan(f))
                f = float((f - mean) / sd);
    }
    return g;
}

// For photos of different brightness: every pixel becomes its place among all of them from dark to bright, which stays the
// same whatever the exposure was. Black and white areas hold no detail and are left out.
void byRank(Gray& g, const QImage& img)
{
    const QImage s = img.scaled(g.w, g.h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    std::vector<double> below(257, 0);
    for (int y = 0; y < g.h; ++y)
        for (int x = 0; x < g.w; ++x)
            ++below[size_t(qGray(s.pixel(x, y))) + 1];
    for (size_t i = 1; i < below.size(); ++i)
        below[i] += below[i - 1];
    for (int y = 0; y < g.h; ++y)
        for (int x = 0; x < g.w; ++x) {
            const int v = qGray(s.pixel(x, y));
            float& f = g.v[size_t(y) * g.w + x];
            f = v < 6 || v > 249 || std::isnan(f) ? NAN : float((below[size_t(v)] + below[size_t(v) + 1]) / below.back());
        }
}

// Mean absolute difference of b shifted by (dx, dy) against a, over their overlap (sampling every `step`).
double diff(const Gray& a, const Gray& b, double dx, double dy, double angle, int step, long* count)
{
    const double ca = std::cos(angle), sa = std::sin(angle);
    const double cx = b.w / 2.0, cy = b.h / 2.0;
    double total = 0;
    long n = 0;
    for (int y = 0; y < a.h; y += step)
        for (int x = 0; x < a.w; x += step) {
            const float va = a.at(x, y);
            if (std::isnan(va))
                continue;
            // Position in b: undo the shift and rotation.
            const double px = x - dx - cx, py = y - dy - cy;
            const int bx = int(std::lround(px * ca + py * sa + cx)), by = int(std::lround(-px * sa + py * ca + cy));
            if (bx < 0 || by < 0 || bx >= b.w || by >= b.h)
                continue;
            const float vb = b.at(bx, by);
            if (std::isnan(vb))
                continue;
            total += std::fabs(va - vb);
            ++n;
        }
    if (count)
        *count = n;
    return n ? total / n : 1e9;
}

void parallelFor(int n, const std::function<void(int)>& fn)
{
    const int threads = std::clamp(int(std::thread::hardware_concurrency()), 1, 16);
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t)
        pool.emplace_back([&, t] {
            for (int i = t; i < n; i += threads)
                fn(i);
        });
    for (auto& th : pool)
        th.join();
}

// ---- float image pyramids for exposure fusion
struct Plane {
    int w = 0, h = 0;
    std::vector<float> d; // channels interleaved
    int c = 1;
    float* px(int x, int y) { return d.data() + (size_t(y) * w + x) * c; }
    const float* px(int x, int y) const { return d.data() + (size_t(y) * w + x) * c; }
};

Plane down(const Plane& p)
{
    Plane o;
    o.w = std::max(1, (p.w + 1) / 2);
    o.h = std::max(1, (p.h + 1) / 2);
    o.c = p.c;
    o.d.assign(size_t(o.w) * o.h * o.c, 0.f);
    static const float k[5] = {1 / 16.f, 4 / 16.f, 6 / 16.f, 4 / 16.f, 1 / 16.f};
    for (int y = 0; y < o.h; ++y)
        for (int x = 0; x < o.w; ++x)
            for (int ch = 0; ch < p.c; ++ch) {
                float s = 0;
                for (int j = -2; j <= 2; ++j)
                    for (int i = -2; i <= 2; ++i) {
                        const int sx = std::clamp(x * 2 + i, 0, p.w - 1), sy = std::clamp(y * 2 + j, 0, p.h - 1);
                        s += p.px(sx, sy)[ch] * k[i + 2] * k[j + 2];
                    }
                o.px(x, y)[ch] = s;
            }
    return o;
}

Plane up(const Plane& p, int w, int h)
{
    Plane o;
    o.w = w;
    o.h = h;
    o.c = p.c;
    o.d.resize(size_t(w) * h * p.c);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const double fx = std::clamp((x + 0.5) / 2.0 - 0.5, 0.0, p.w - 1.0), fy = std::clamp((y + 0.5) / 2.0 - 0.5, 0.0, p.h - 1.0);
            const int x0 = int(fx), y0 = int(fy), x1 = std::min(x0 + 1, p.w - 1), y1 = std::min(y0 + 1, p.h - 1);
            const float tx = float(fx - x0), ty = float(fy - y0);
            for (int ch = 0; ch < p.c; ++ch)
                o.px(x, y)[ch] = (p.px(x0, y0)[ch] * (1 - tx) + p.px(x1, y0)[ch] * tx) * (1 - ty) +
                                 (p.px(x0, y1)[ch] * (1 - tx) + p.px(x1, y1)[ch] * tx) * ty;
        }
    return o;
}

Plane planeOf(const QImage& img)
{
    Plane p;
    p.w = img.width();
    p.h = img.height();
    p.c = 3;
    p.d.resize(size_t(p.w) * p.h * 3);
    for (int y = 0; y < p.h; ++y) {
        const QRgb* r = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < p.w; ++x) {
            const QRgb c = qUnpremultiply(r[x]);
            float* o = p.px(x, y);
            o[0] = qRed(c) / 255.f;
            o[1] = qGreen(c) / 255.f;
            o[2] = qBlue(c) / 255.f;
        }
    }
    return p;
}

std::vector<float> blurGray(const std::vector<float>& v, int w, int h, int radius)
{
    // Box blur three times (close to Gaussian), separable.
    std::vector<float> a = v, b(v.size());
    for (int pass = 0; pass < 3; ++pass) {
        for (int y = 0; y < h; ++y) {
            double s = 0;
            int n = 0;
            for (int x = -radius; x <= radius; ++x)
                if (x >= 0 && x < w) s += a[size_t(y) * w + x], ++n;
            for (int x = 0; x < w; ++x) {
                b[size_t(y) * w + x] = float(s / std::max(1, n));
                const int add = x + radius + 1, rem = x - radius;
                if (add < w) s += a[size_t(y) * w + add], ++n;
                if (rem >= 0) s -= a[size_t(y) * w + rem], --n;
            }
        }
        for (int x = 0; x < w; ++x) {
            double s = 0;
            int n = 0;
            for (int y = -radius; y <= radius; ++y)
                if (y >= 0 && y < h) s += b[size_t(y) * w + x], ++n;
            for (int y = 0; y < h; ++y) {
                a[size_t(y) * w + x] = float(s / std::max(1, n));
                const int add = y + radius + 1, rem = y - radius;
                if (add < h) s += b[size_t(add) * w + x], ++n;
                if (rem >= 0) s -= b[size_t(rem) * w + x], --n;
            }
        }
    }
    return a;
}

} // namespace

Alignment alignStack(const QImage& reference, const QImage& image, bool allowRotation, bool exposures)
{
    Alignment best;
    // Coarse: small images, wide search; then finer levels refine around the best.
    double bx = 0, by = 0, ba = 0, found = 0, still = 0;
    for (int side : {96, 256, 640, 1400}) {
        Gray a = grayOf(reference, side), b = grayOf(image, side);
        if (exposures) {
            byRank(a, reference);
            byRank(b, image);
        }
        const double k = a.scale;
        const bool first = side == 96;
        const int range = first ? std::max(4, a.w / 6) : 3;
        const double cx = bx * k, cy = by * k;
        std::vector<double> angles{ba};
        if (allowRotation)
            for (double d = first ? -4 : -0.5; d <= (first ? 4 : 0.5) + 1e-9; d += first ? 0.5 : 0.125)
                angles.push_back(ba + d);
        double bestScore = 1e18;
        double nbx = bx, nby = by, nba = ba;
        const int step = std::max(1, a.w / 160);
        for (double ang : angles)
            for (int dy = -range; dy <= range; ++dy)
                for (int dx = -range; dx <= range; ++dx) {
                    long n = 0;
                    const double s = diff(a, b, cx + dx, cy + dy, ang * 3.14159265 / 180, step, &n);
                    if (n < long(a.w) * a.h / (step * step) / (exposures ? 12 : 4))
                        continue;
                    if (s < bestScore) {
                        bestScore = s;
                        nbx = (cx + dx) / k;
                        nby = (cy + dy) / k;
                        nba = ang;
                    }
                }
        bx = nbx;
        by = nby;
        ba = nba;
        found = bestScore;
        still = diff(a, b, 0, 0, 0, step, nullptr);
        if (std::max(reference.width(), reference.height()) <= side)
            break;
    }
    if (exposures && found > still * 0.8)
        return best;
    best.shift = QPointF(bx, by);
    best.angle = ba;
    return best;
}

bool findOverlap(const QImage& reference, const QImage& image, QPoint* offset, double* difference)
{
    auto scaleFor = [&](int side) {
        return std::min(1.0, double(side) / std::max({reference.width(), reference.height(), image.width(), image.height()}));
    };
    const double k = scaleFor(160);
    const Gray a = grayOf(reference, 0, k), b = grayOf(image, 0, k);
    double bestScore = 1e18;
    int bdx = 0, bdy = 0;
    std::vector<std::pair<int, int>> candidates;
    for (int dy = -b.h + b.h / 6; dy <= a.h - b.h / 6; ++dy)
        for (int dx = -b.w + b.w / 6; dx <= a.w - b.w / 6; ++dx)
            candidates.push_back({dx, dy});
    std::vector<double> scores(candidates.size(), 1e18);
    parallelFor(int(candidates.size()), [&](int i) {
        long n = 0;
        const double s = diff(a, b, candidates[size_t(i)].first, candidates[size_t(i)].second, 0, 2, &n);
        // Overlap must be a decent part of the smaller image; small overlaps are penalised a little.
        const long area = long(std::min(a.w * a.h, b.w * b.h)) / 4;
        if (n * 1.0 >= area * 0.12)
            scores[size_t(i)] = s * (1 + 0.25 * (1 - std::min(1.0, double(n) / area)));
    });
    for (size_t i = 0; i < candidates.size(); ++i)
        if (scores[i] < bestScore) {
            bestScore = scores[i];
            bdx = candidates[i].first;
            bdy = candidates[i].second;
        }
    if (bestScore > 0.9)
        return false;
    // Refine at full scale around the coarse answer.
    double fx = bdx / k, fy = bdy / k, fits = bestScore;
    for (int side : {640, 1600}) {
        const double kk = scaleFor(side);
        const Gray A = grayOf(reference, 0, kk), B = grayOf(image, 0, kk);
        double best2 = 1e18, nx = fx, ny = fy;
        const int r = int(std::ceil(1.0 / k * kk)) + 2;
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx) {
                long n = 0;
                const double s = diff(A, B, fx * kk + dx, fy * kk + dy, 0, std::max(1, A.w / 300), &n);
                if (n > 50 && s < best2) {
                    best2 = s;
                    nx = (fx * kk + dx) / kk;
                    ny = (fy * kk + dy) / kk;
                }
            }
        fx = nx;
        fy = ny;
        fits = best2;
        if (kk >= 1.0)
            break;
    }
    *offset = QPoint(int(std::lround(fx)), int(std::lround(fy)));
    if (difference)
        *difference = fits;
    return true;
}

QImage fuseExposures(const std::vector<QImage>& images)
{
    if (images.empty())
        return {};
    const int w = images[0].width(), h = images[0].height();
    const size_t n = images.size();
    // Weights: contrast (Laplacian), saturation, well-exposedness.
    std::vector<Plane> imgs(n), weights(n);
    for (size_t i = 0; i < n; ++i) {
        imgs[i] = planeOf(images[i].scaled(w, h));
        Plane wt;
        wt.w = w;
        wt.h = h;
        wt.c = 1;
        wt.d.resize(size_t(w) * h);
        const Plane& p = imgs[i];
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const float* c = p.px(x, y);
                const float l = 0.3f * c[0] + 0.59f * c[1] + 0.11f * c[2];
                auto L = [&](int xx, int yy) {
                    const float* q = p.px(std::clamp(xx, 0, w - 1), std::clamp(yy, 0, h - 1));
                    return 0.3f * q[0] + 0.59f * q[1] + 0.11f * q[2];
                };
                const float lap = std::fabs(4 * l - L(x - 1, y) - L(x + 1, y) - L(x, y - 1) - L(x, y + 1));
                const float mean = (c[0] + c[1] + c[2]) / 3;
                const float sat = std::sqrt(((c[0] - mean) * (c[0] - mean) + (c[1] - mean) * (c[1] - mean) + (c[2] - mean) * (c[2] - mean)) / 3);
                float well = 1;
                for (int ch = 0; ch < 3; ++ch)
                    well *= std::exp(-(c[ch] - 0.5f) * (c[ch] - 0.5f) / (2 * 0.2f * 0.2f));
                wt.d[size_t(y) * w + x] = (lap + 1e-3f) * (sat + 1e-3f) * (well + 1e-3f);
            }
        weights[i] = wt;
    }
    for (size_t k = 0; k < size_t(w) * h; ++k) {
        float s = 0;
        for (size_t i = 0; i < n; ++i)
            s += weights[i].d[k];
        for (size_t i = 0; i < n; ++i)
            weights[i].d[k] /= std::max(1e-12f, s);
    }
    // Laplacian pyramid blend.
    const int levels = std::max(1, int(std::log2(std::min(w, h))) - 1); // down to a few pixels: fewer levels leave bright rims around things
    std::vector<Plane> result;
    for (size_t i = 0; i < n; ++i) {
        std::vector<Plane> gi{imgs[i]}, gw{weights[i]};
        for (int l = 1; l < levels; ++l) {
            gi.push_back(down(gi.back()));
            gw.push_back(down(gw.back()));
        }
        // Laplacian of the image.
        std::vector<Plane> lap(levels);
        for (int l = 0; l < levels - 1; ++l) {
            lap[size_t(l)] = gi[size_t(l)];
            const Plane u = up(gi[size_t(l + 1)], gi[size_t(l)].w, gi[size_t(l)].h);
            for (size_t k = 0; k < lap[size_t(l)].d.size(); ++k)
                lap[size_t(l)].d[k] -= u.d[k];
        }
        lap[size_t(levels - 1)] = gi[size_t(levels - 1)];
        if (result.empty()) {
            result = lap;
            for (auto& r : result)
                std::fill(r.d.begin(), r.d.end(), 0.f);
        }
        for (int l = 0; l < levels; ++l) {
            Plane& r = result[size_t(l)];
            const Plane& L = lap[size_t(l)];
            const Plane& W = gw[size_t(l)];
            for (int y = 0; y < r.h; ++y)
                for (int x = 0; x < r.w; ++x) {
                    const float wv = W.px(x, y)[0];
                    for (int ch = 0; ch < 3; ++ch)
                        r.px(x, y)[ch] += L.px(x, y)[ch] * wv;
                }
        }
    }
    // Collapse.
    Plane out = result[size_t(levels - 1)];
    for (int l = levels - 2; l >= 0; --l) {
        Plane u = up(out, result[size_t(l)].w, result[size_t(l)].h);
        for (size_t k = 0; k < u.d.size(); ++k)
            u.d[k] += result[size_t(l)].d[k];
        out = u;
    }
    QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < h; ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const float* c = out.px(x, y);
            auto to8 = [](float v) { return std::clamp(int(v * 255 + 0.5f), 0, 255); };
            o[x] = qRgb(to8(c[0]), to8(c[1]), to8(c[2]));
        }
    }
    return img;
}

std::vector<QImage> focusMasks(const std::vector<QImage>& images)
{
    const size_t n = images.size();
    if (n == 0)
        return {};
    const int w = images[0].width(), h = images[0].height();
    std::vector<std::vector<float>> sharp(n);
    for (size_t i = 0; i < n; ++i) {
        std::vector<float> e(size_t(w) * h, 0.f);
        const QImage& img = images[i];
        auto L = [&](int x, int y) {
            const QRgb c = img.pixel(std::clamp(x, 0, w - 1), std::clamp(y, 0, h - 1));
            return 0.3f * qRed(c) + 0.59f * qGreen(c) + 0.11f * qBlue(c);
        };
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const float lap = 4 * L(x, y) - L(x - 1, y) - L(x + 1, y) - L(x, y - 1) - L(x, y + 1);
                e[size_t(y) * w + x] = lap * lap * (qAlpha(img.pixel(x, y)) > 128 ? 1.f : 0.f);
            }
        sharp[i] = blurGray(e, w, h, std::max(2, std::min(w, h) / 200));
    }
    // Pick the sharpest, then soften the choice so seams don't show.
    std::vector<std::vector<float>> pick(n, std::vector<float>(size_t(w) * h, 0.f));
    for (size_t k = 0; k < size_t(w) * h; ++k) {
        size_t best = 0;
        for (size_t i = 1; i < n; ++i)
            if (sharp[i][k] > sharp[best][k])
                best = i;
        pick[best][k] = 1.f;
    }
    for (auto& p : pick)
        p = blurGray(p, w, h, std::max(2, std::min(w, h) / 150));
    // Layer masks for normal stacking (bottom = index 0): top-down shares.
    std::vector<QImage> masks(n);
    std::vector<float> below(size_t(w) * h, 0.f);
    for (size_t i = 0; i < n; ++i) {
        QImage m(w, h, QImage::Format_Grayscale8);
        for (int y = 0; y < h; ++y) {
            uchar* o = m.scanLine(y);
            for (int x = 0; x < w; ++x) {
                const size_t k = size_t(y) * w + x;
                below[k] += pick[i][k];
                o[x] = uchar(std::clamp(int(pick[i][k] / std::max(1e-6f, below[k]) * 255 + 0.5f), 0, 255));
            }
        }
        if (i == 0)
            m.fill(255);
        masks[i] = m;
    }
    return masks;
}

std::vector<QImage> panoramaMasks(const std::vector<QImage>& images)
{
    const size_t n = images.size();
    if (n == 0)
        return {};
    const int w = images[0].width(), h = images[0].height();
    // Weight: distance to the image's own edge (pixels near the middle of a photo are the best ones).
    std::vector<std::vector<float>> wt(n, std::vector<float>(size_t(w) * h, 0.f));
    for (size_t i = 0; i < n; ++i) {
        const QImage& img = images[i];
        // Bounding box of the opaque area.
        int x0 = w, y0 = h, x1 = -1, y1 = -1;
        for (int y = 0; y < h; ++y) {
            const QRgb* r = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < w; ++x)
                if (qAlpha(r[x]) > 128) {
                    x0 = std::min(x0, x); x1 = std::max(x1, x);
                    y0 = std::min(y0, y); y1 = std::max(y1, y);
                }
        }
        if (x1 < 0)
            continue;
        for (int y = y0; y <= y1; ++y) {
            const QRgb* r = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = x0; x <= x1; ++x)
                if (qAlpha(r[x]) > 128)
                    wt[i][size_t(y) * w + x] = float(std::min({x - x0, x1 - x, y - y0, y1 - y}) + 1);
        }
    }
    // Winner takes each pixel, then a soft seam.
    std::vector<std::vector<float>> pick(n, std::vector<float>(size_t(w) * h, 0.f));
    for (size_t k = 0; k < size_t(w) * h; ++k) {
        int best = -1;
        float bw = 0;
        for (size_t i = 0; i < n; ++i)
            if (wt[i][k] > bw) {
                bw = wt[i][k];
                best = int(i);
            }
        if (best >= 0)
            pick[size_t(best)][k] = 1.f;
    }
    const int feather = std::max(3, std::min(w, h) / 80);
    for (size_t i = 0; i < n; ++i) {
        pick[i] = blurGray(pick[i], w, h, feather);
        for (size_t k = 0; k < pick[i].size(); ++k)
            if (wt[i][k] <= 0)
                pick[i][k] = 0; // never outside the photo
    }
    std::vector<QImage> masks(n);
    std::vector<float> below(size_t(w) * h, 0.f);
    for (size_t i = 0; i < n; ++i) {
        QImage m(w, h, QImage::Format_Grayscale8);
        for (int y = 0; y < h; ++y) {
            uchar* o = m.scanLine(y);
            for (int x = 0; x < w; ++x) {
                const size_t k = size_t(y) * w + x;
                below[k] += pick[i][k];
                o[x] = below[k] > 1e-6f ? uchar(std::clamp(int(pick[i][k] / below[k] * 255 + 0.5f), 0, 255)) : (wt[i][k] > 0 ? 255 : 0);
            }
        }
        masks[i] = m;
    }
    return masks;
}

void matchExposure(std::vector<QImage>& images)
{
    if (images.size() < 2)
        return;
    const int w = images[0].width(), h = images[0].height();
    // Running reference: the union of the images handled so far.
    QImage ref = images[0].copy();
    for (size_t i = 1; i < images.size(); ++i) {
        double sr[3] = {0, 0, 0}, si[3] = {0, 0, 0};
        long n = 0;
        for (int y = 0; y < h; y += 2) {
            const QRgb* a = reinterpret_cast<const QRgb*>(ref.constScanLine(y));
            const QRgb* b = reinterpret_cast<const QRgb*>(images[i].constScanLine(y));
            for (int x = 0; x < w; x += 2)
                if (qAlpha(a[x]) == 255 && qAlpha(b[x]) == 255) {
                    sr[0] += qRed(a[x]); sr[1] += qGreen(a[x]); sr[2] += qBlue(a[x]);
                    si[0] += qRed(b[x]); si[1] += qGreen(b[x]); si[2] += qBlue(b[x]);
                    ++n;
                }
        }
        if (n > 100) {
            double g[3];
            for (int c = 0; c < 3; ++c)
                g[c] = std::clamp(sr[c] / std::max(1.0, si[c]), 0.6, 1.6);
            QImage& img = images[i];
            for (int y = 0; y < h; ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
                for (int x = 0; x < w; ++x) {
                    const int a = qAlpha(o[x]);
                    o[x] = qRgba(std::min(a, int(qRed(o[x]) * g[0] + 0.5)), std::min(a, int(qGreen(o[x]) * g[1] + 0.5)),
                                 std::min(a, int(qBlue(o[x]) * g[2] + 0.5)), a);
                }
            }
        }
        QPainter p(&ref);
        p.setCompositionMode(QPainter::CompositionMode_DestinationOver);
        p.drawImage(0, 0, images[i]);
    }
}

QImage stack(const std::vector<QImage>& images, StackMode mode)
{
    if (images.empty())
        return {};
    const int w = images[0].width(), h = images[0].height();
    const size_t n = images.size();
    QImage out(w, h, QImage::Format_ARGB32_Premultiplied);
    parallelFor(h, [&](int y) {
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        std::vector<double> v(n);
        for (int x = 0; x < w; ++x) {
            int alpha = 0;
            double ch[3];
            for (int c = 0; c < 3; ++c) {
                size_t k = 0;
                for (size_t i = 0; i < n; ++i) {
                    const QRgb p = qUnpremultiply(reinterpret_cast<const QRgb*>(images[i].constScanLine(y))[x]);
                    if (qAlpha(p) < 128)
                        continue;
                    v[k++] = (c == 0 ? qRed(p) : c == 1 ? qGreen(p) : qBlue(p)) / 255.0;
                }
                if (k == 0) {
                    ch[c] = 0;
                    continue;
                }
                alpha = 255;
                double mean = 0;
                for (size_t i = 0; i < k; ++i)
                    mean += v[i];
                mean /= double(k);
                double var = 0, m3 = 0, m4 = 0;
                for (size_t i = 0; i < k; ++i) {
                    const double d = v[i] - mean;
                    var += d * d;
                    m3 += d * d * d;
                    m4 += d * d * d * d;
                }
                var /= double(k);
                const auto [mn, mx] = std::minmax_element(v.begin(), v.begin() + long(k));
                double r = mean;
                switch (mode) {
                case StackMode::Mean: r = mean; break;
                case StackMode::Median: {
                    std::nth_element(v.begin(), v.begin() + long(k / 2), v.begin() + long(k));
                    r = v[k / 2];
                    break;
                }
                case StackMode::Minimum: r = *mn; break;
                case StackMode::Maximum: r = *mx; break;
                case StackMode::Range: r = *mx - *mn; break;
                case StackMode::Summation: r = mean * double(k); break;
                case StackMode::Variance: r = var * 4; break;
                case StackMode::StdDev: r = std::sqrt(var) * 2; break;
                case StackMode::Midrange: r = (*mx + *mn) / 2; break;
                case StackMode::Entropy: {
                    // Spread of values in 16 bins.
                    int bins[16] = {0};
                    for (size_t i = 0; i < k; ++i)
                        bins[std::clamp(int(v[i] * 16), 0, 15)]++;
                    double e = 0;
                    for (int b : bins)
                        if (b) {
                            const double pr = double(b) / double(k);
                            e -= pr * std::log2(pr);
                        }
                    r = e / 4;
                    break;
                }
                case StackMode::Skewness: r = var > 1e-9 ? 0.5 + m3 / double(k) / std::pow(var, 1.5) / 4 : 0.5; break;
                case StackMode::Kurtosis: r = var > 1e-9 ? m4 / double(k) / (var * var) / 6 : 0; break;
                }
                ch[c] = std::clamp(r, 0.0, 1.0);
            }
            o[x] = alpha ? qRgb(int(ch[0] * 255 + 0.5), int(ch[1] * 255 + 0.5), int(ch[2] * 255 + 0.5)) : 0;
        }
    });
    return out;
}

} // namespace PhotoMerge
