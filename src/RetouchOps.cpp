#include "RetouchOps.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace RetouchOps {

namespace {
void blurLine(const float* in, float* out, int n, int stride, int channels, int r, std::vector<float>& acc)
{
    // Running-sum box blur along one line; edges repeat the last pixel.
    const float inv = 1.f / float(2 * r + 1);
    for (int c = 0; c < channels; ++c) {
        float sum = 0;
        for (int i = -r; i <= r; ++i)
            sum += in[size_t(std::clamp(i, 0, n - 1)) * stride + c];
        for (int i = 0; i < n; ++i) {
            acc[size_t(i)] = sum * inv;
            const int add = std::min(n - 1, i + r + 1), sub = std::max(0, i - r);
            sum += in[size_t(add) * stride + c] - in[size_t(sub) * stride + c];
        }
        for (int i = 0; i < n; ++i)
            out[size_t(i) * stride + c] = acc[size_t(i)];
    }
}
} // namespace

void blurPlanes(std::vector<float>& data, int w, int h, int channels, int radius)
{
    if (radius <= 0 || w <= 0 || h <= 0)
        return;
    const int r = std::max(1, int(std::round(radius / 1.7)));
    std::vector<float> acc(size_t(std::max(w, h)));
    std::vector<float> line(size_t(std::max(w, h)) * channels);
    for (int pass = 0; pass < 3; ++pass) {
        for (int y = 0; y < h; ++y) {
            float* row = &data[size_t(y) * w * channels];
            std::copy(row, row + size_t(w) * channels, line.begin());
            blurLine(line.data(), row, w, channels, channels, r, acc);
        }
        for (int x = 0; x < w; ++x) {
            for (int y = 0; y < h; ++y)
                for (int c = 0; c < channels; ++c)
                    line[size_t(y) * channels + c] = data[(size_t(y) * w + x) * channels + c];
            std::vector<float> col(size_t(h) * channels);
            blurLine(line.data(), col.data(), h, channels, channels, r, acc);
            for (int y = 0; y < h; ++y)
                for (int c = 0; c < channels; ++c)
                    data[(size_t(y) * w + x) * channels + c] = col[size_t(y) * channels + c];
        }
    }
}

void heal(QImage& out, const QImage& base, const QImage& src, const std::vector<float>& mask, const QRect& region)
{
    const int bw = base.width();
    // Size of the healed area decides how far to look for surrounding colour.
    const int extent = std::max(region.width(), region.height());
    const int pad = std::max(6, extent / 2);
    const QRect R = region.adjusted(-pad, -pad, pad, pad) & base.rect();
    if (R.isEmpty())
        return;
    const int w = R.width(), h = R.height();
    std::vector<float> diff(size_t(w) * h * 4, 0.f), known(size_t(w) * h, 0.f);
    for (int y = 0; y < h; ++y) {
        const QRgb* d = reinterpret_cast<const QRgb*>(base.constScanLine(R.top() + y));
        const QRgb* s = reinterpret_cast<const QRgb*>(src.constScanLine(R.top() + y));
        for (int x = 0; x < w; ++x) {
            const int lx = R.left() + x;
            const float m = mask[size_t(R.top() + y) * bw + lx];
            if (m > 0.02f)
                continue;
            const QRgb a = d[lx], b = s[lx];
            float* df = &diff[(size_t(y) * w + x) * 4];
            df[0] = float(qRed(a) - qRed(b));
            df[1] = float(qGreen(a) - qGreen(b));
            df[2] = float(qBlue(a) - qBlue(b));
            df[3] = float(qAlpha(a) - qAlpha(b));
            known[size_t(y) * w + x] = 1.f;
        }
    }
    // Normalised convolution at two scales fills the colour difference into the hole smoothly.
    std::vector<float> fineD = diff, fineK = known, coarseD = diff, coarseK = known;
    blurPlanes(fineD, w, h, 4, 3);
    blurPlanes(fineK, w, h, 1, 3);
    const int big = std::max(4, extent / 2 + 4);
    blurPlanes(coarseD, w, h, 4, big);
    blurPlanes(coarseK, w, h, 1, big);

    for (int y = 0; y < h; ++y) {
        const QRgb* d = reinterpret_cast<const QRgb*>(base.constScanLine(R.top() + y));
        const QRgb* s = reinterpret_cast<const QRgb*>(src.constScanLine(R.top() + y));
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(R.top() + y));
        for (int x = 0; x < w; ++x) {
            const int lx = R.left() + x;
            const float m = std::clamp(mask[size_t(R.top() + y) * bw + lx], 0.f, 1.f);
            if (m <= 0.f) {
                o[lx] = d[lx];
                continue;
            }
            const size_t i = size_t(y) * w + x;
            const float kf = fineK[i], kc = std::max(1e-4f, coarseK[i]);
            const float wf = std::clamp(kf / 0.5f, 0.f, 1.f);
            float c[4];
            for (int k = 0; k < 4; ++k) {
                const float nf = kf > 1e-4f ? fineD[i * 4 + k] / kf : 0.f;
                const float nc = coarseD[i * 4 + k] / kc;
                c[k] = wf * nf + (1 - wf) * nc;
            }
            const QRgb sp = s[lx], dp = d[lx];
            const float alpha = std::clamp(qAlpha(sp) + c[3], 0.f, 255.f);
            const float r = std::clamp(qRed(sp) + c[0], 0.f, alpha);
            const float g = std::clamp(qGreen(sp) + c[1], 0.f, alpha);
            const float b = std::clamp(qBlue(sp) + c[2], 0.f, alpha);
            o[lx] = qRgba(int(qRed(dp) + (r - qRed(dp)) * m + 0.5f), int(qGreen(dp) + (g - qGreen(dp)) * m + 0.5f),
                          int(qBlue(dp) + (b - qBlue(dp)) * m + 0.5f), int(qAlpha(dp) + (alpha - qAlpha(dp)) * m + 0.5f));
        }
    }
}

void healDeep(QImage& out, const QImage& base, const QImage& src, const std::vector<float>& mask, const QRect& region)
{
    const bool fl = base.format() == QImage::Format_RGBA32FPx4_Premultiplied;
    auto get = [fl](const QImage& img, int x, int y, float* v) {
        if (fl) {
            const float* p = reinterpret_cast<const float*>(img.constScanLine(y)) + size_t(x) * 4;
            std::copy(p, p + 4, v);
        } else {
            const QRgba64 p = reinterpret_cast<const QRgba64*>(img.constScanLine(y))[x];
            v[0] = p.red() / 65535.f;
            v[1] = p.green() / 65535.f;
            v[2] = p.blue() / 65535.f;
            v[3] = p.alpha() / 65535.f;
        }
    };
    const int bw = base.width();
    const int extent = std::max(region.width(), region.height());
    const int pad = std::max(6, extent / 2);
    const QRect R = region.adjusted(-pad, -pad, pad, pad) & base.rect();
    if (R.isEmpty())
        return;
    const int w = R.width(), h = R.height();
    std::vector<float> diff(size_t(w) * h * 4, 0.f), known(size_t(w) * h, 0.f);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int lx = R.left() + x;
            if (mask[size_t(R.top() + y) * bw + lx] > 0.02f)
                continue;
            float a[4], b[4];
            get(base, lx, R.top() + y, a);
            get(src, lx, R.top() + y, b);
            float* df = &diff[(size_t(y) * w + x) * 4];
            for (int k = 0; k < 4; ++k)
                df[k] = a[k] - b[k];
            known[size_t(y) * w + x] = 1.f;
        }
    std::vector<float> fineD = diff, fineK = known, coarseD = diff, coarseK = known;
    blurPlanes(fineD, w, h, 4, 3);
    blurPlanes(fineK, w, h, 1, 3);
    const int big = std::max(4, extent / 2 + 4);
    blurPlanes(coarseD, w, h, 4, big);
    blurPlanes(coarseK, w, h, 1, big);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int lx = R.left() + x, ly = R.top() + y;
            const float m = std::clamp(mask[size_t(ly) * bw + lx], 0.f, 1.f);
            float dp[4];
            get(base, lx, ly, dp);
            float res[4] = {dp[0], dp[1], dp[2], dp[3]};
            if (m > 0.f) {
                const size_t i = size_t(y) * w + x;
                const float kf = fineK[i], kc = std::max(1e-4f, coarseK[i]);
                const float wf = std::clamp(kf / 0.5f, 0.f, 1.f);
                float c[4], sp[4];
                for (int k = 0; k < 4; ++k) {
                    const float nf = kf > 1e-4f ? fineD[i * 4 + k] / kf : 0.f;
                    const float nc = coarseD[i * 4 + k] / kc;
                    c[k] = wf * nf + (1 - wf) * nc;
                }
                get(src, lx, ly, sp);
                const float alpha = std::clamp(sp[3] + c[3], 0.f, 1.f);
                for (int k = 0; k < 3; ++k) {
                    float v = std::max(0.f, sp[k] + c[k]);
                    if (!fl)
                        v = std::min(v, alpha);
                    res[k] = dp[k] + (v - dp[k]) * m;
                }
                res[3] = dp[3] + (alpha - dp[3]) * m;
            }
            if (fl) {
                std::copy(res, res + 4, reinterpret_cast<float*>(out.scanLine(ly)) + size_t(lx) * 4);
            } else {
                auto q = [](float v) { return quint16(std::clamp(int(v * 65535.f + 0.5f), 0, 65535)); };
                const quint16 a = q(res[3]);
                reinterpret_cast<QRgba64*>(out.scanLine(ly))[lx] =
                    qRgba64(std::min(q(res[0]), a), std::min(q(res[1]), a), std::min(q(res[2]), a), a);
            }
        }
}

QPoint findSourceOffset(const QImage& base, const std::vector<float>& mask, const QRect& bounds, bool thorough)
{
    const int bw = base.width();
    const int extent = std::max(bounds.width(), bounds.height());
    const int ring = std::max(3, extent / 4);
    const QRect outer = bounds.adjusted(-ring, -ring, ring, ring) & base.rect();
    // Sample points around (not inside) the masked area.
    std::vector<QPoint> samples;
    const int step = std::max(1, extent / 40);
    for (int y = outer.top(); y <= outer.bottom(); y += step)
        for (int x = outer.left(); x <= outer.right(); x += step)
            if (mask[size_t(y) * bw + x] < 0.02f)
                samples.push_back(QPoint(x, y));
    if (samples.empty())
        return QPoint(extent + 4, 0);

    const int dirs = thorough ? 24 : 8;
    const double dists[] = {1.15, 1.6, 2.3, 3.2};
    double best = std::numeric_limits<double>::max();
    QPoint bestOff(extent + 4, 0);
    for (double df : dists) {
        const double dist = std::max(4.0, extent * df);
        for (int i = 0; i < dirs; ++i) {
            const double ang = 2 * 3.14159265358979 * i / dirs;
            const QPoint off(int(std::round(std::cos(ang) * dist)), int(std::round(std::sin(ang) * dist)));
            const QRect moved = outer.translated(off);
            if (!base.rect().contains(moved))
                continue;
            // The source must not overlap the area being repaired.
            if (bounds.translated(off).intersects(bounds))
                continue;
            double cost = 0;
            for (const QPoint& p : samples) {
                const QRgb a = base.pixel(p), b = base.pixel(p + off);
                const int dr = qRed(a) - qRed(b), dg = qGreen(a) - qGreen(b), db = qBlue(a) - qBlue(b);
                cost += dr * dr + dg * dg + db * db;
            }
            // Also prefer sources whose texture inside looks like the surroundings (not too busy).
            cost *= 1.0 + 0.05 * df;
            if (cost < best) {
                best = cost;
                bestOff = off;
            }
        }
    }
    return bestOff;
}

} // namespace RetouchOps
