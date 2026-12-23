#include "Matting.h"

#include "FilterUtil.h"
#include "SelectOps.h"
#include "tools/Tool.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace Matting {

namespace {

using Filters::util::parallelRows;

QImage rgb32(const QImage& img)
{
    return img.format() == QImage::Format_RGB32 ? img : img.convertToFormat(QImage::Format_RGB32);
}

QRect boundsOf(const QImage& m)
{
    int l = m.width(), t = m.height(), r = -1, b = -1;
    for (int y = 0; y < m.height(); ++y) {
        const uchar* s = m.constScanLine(y);
        int first = -1, last = -1;
        for (int x = 0; x < m.width(); ++x)
            if (s[x]) {
                if (first < 0)
                    first = x;
                last = x;
            }
        if (first >= 0) {
            l = std::min(l, first);
            r = std::max(r, last);
            t = std::min(t, y);
            b = y;
        }
    }
    return r < 0 ? QRect() : QRect(QPoint(l, t), QPoint(r, b));
}

// Mean over a (2r+1)² window that shrinks at the border; the time doesn't depend on r.
void boxMean(std::vector<float>& v, int w, int h, int r)
{
    if (r < 1)
        return;
    std::vector<float> tmp(v.size());
    parallelRows(h, [&](int y) {
        const float* s = v.data() + size_t(y) * w;
        float* d = tmp.data() + size_t(y) * w;
        double acc = 0;
        for (int x = 0; x <= std::min(r, w - 1); ++x)
            acc += s[x];
        for (int x = 0; x < w; ++x) {
            const int a = std::max(0, x - r), b = std::min(w - 1, x + r);
            d[x] = float(acc / (b - a + 1));
            if (x + r + 1 < w)
                acc += s[x + r + 1];
            if (x - r >= 0)
                acc -= s[x - r];
        }
    });
    // Columns in blocks of 64, to stay inside the processor's cache.
    parallelRows((w + 63) / 64, [&](int block) {
        const int x0 = block * 64, x1 = std::min(w, x0 + 64);
        std::array<double, 64> acc{};
        for (int y = 0; y <= std::min(r, h - 1); ++y)
            for (int x = x0; x < x1; ++x)
                acc[size_t(x - x0)] += tmp[size_t(y) * w + x];
        for (int y = 0; y < h; ++y) {
            const int a = std::max(0, y - r), b = std::min(h - 1, y + r);
            for (int x = x0; x < x1; ++x) {
                double& c = acc[size_t(x - x0)];
                v[size_t(y) * w + x] = float(c / (b - a + 1));
                if (y + r + 1 < h)
                    c += tmp[size_t(y + r + 1) * w + x];
                if (y - r >= 0)
                    c -= tmp[size_t(y - r) * w + x];
            }
        }
    });
}

// Shrinks a mask; unlike SelectOps::contract the canvas edge doesn't count as an outline.
QImage shrink(const QImage& mask, int r)
{
    QImage inv = SelectOps::threshold(mask);
    inv.invertPixels();
    QImage out = SelectOps::expand(inv, r);
    out.invertPixels();
    return out;
}

struct Pair {
    float f[3] = {0, 0, 0}, b[3] = {0, 0, 0};
    float cost = 1e9f;
    float alpha = 0;
};

// How well a foreground / background pair explains colour c; sets alpha.
float explain(const float* c, const float* f, const float* b, float* alpha)
{
    float fb = 0, dot = 0;
    for (int k = 0; k < 3; ++k) {
        fb += (f[k] - b[k]) * (f[k] - b[k]);
        dot += (c[k] - b[k]) * (f[k] - b[k]);
    }
    const float a = fb > 1.f ? std::clamp(dot / fb, 0.f, 1.f) : 0.5f;
    float err = 0;
    for (int k = 0; k < 3; ++k) {
        const float d = c[k] - (a * f[k] + (1 - a) * b[k]);
        err += d * d;
    }
    *alpha = a;
    // Pairs whose colours hardly differ say little about alpha.
    return std::sqrt(err) + 40.f / (8.f + std::sqrt(fb));
}

} // namespace

QImage edgeBand(const QImage& mask, double radius)
{
    const int r = std::max(1, int(std::lround(radius)));
    const QImage grown = SelectOps::expand(SelectOps::threshold(mask), r);
    const QImage in = shrink(mask, r);
    QImage band(mask.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < mask.height(); ++y) {
        const uchar* a = grown.constScanLine(y);
        const uchar* b = in.constScanLine(y);
        uchar* d = band.scanLine(y);
        for (int x = 0; x < mask.width(); ++x)
            d[x] = a[x] > 127 && b[x] < 128 ? 255 : 0;
    }
    return band;
}

QImage solve(const QImage& pictureIn, const QImage& mask, const QImage& band, const QRect& areaIn)
{
    QImage out = mask.copy();
    QRect work = boundsOf(band);
    if (!areaIn.isEmpty())
        work &= areaIn;
    if (work.isEmpty() || pictureIn.size() != mask.size() || band.size() != mask.size())
        return out;
    const QImage pic = rgb32(pictureIn);
    const int W = pic.width(), H = pic.height();
    const int w = work.width(), h = work.height();
    const int reach = std::clamp(std::max(w, h), 24, 400);
    auto known = [&](int x, int y) { return band.constScanLine(y)[x] == 0; };
    auto colour = [&](int x, int y, float* c) {
        // A small average, so one noisy pixel doesn't decide.
        int n = 0;
        c[0] = c[1] = c[2] = 0;
        const bool sel = mask.constScanLine(y)[x] >= 128;
        for (int j = std::max(0, y - 1); j <= std::min(H - 1, y + 1); ++j) {
            const QRgb* s = reinterpret_cast<const QRgb*>(pic.constScanLine(j));
            const uchar* m = mask.constScanLine(j);
            const uchar* u = band.constScanLine(j);
            for (int i = std::max(0, x - 1); i <= std::min(W - 1, x + 1); ++i) {
                if (u[i] || (m[i] >= 128) != sel)
                    continue;
                c[0] += qRed(s[i]);
                c[1] += qGreen(s[i]);
                c[2] += qBlue(s[i]);
                ++n;
            }
        }
        for (int k = 0; k < 3; ++k)
            c[k] /= float(std::max(1, n));
    };
    auto pixel = [&](int x, int y, float* c) {
        const QRgb p = reinterpret_cast<const QRgb*>(pic.constScanLine(y))[x];
        c[0] = float(qRed(p));
        c[1] = float(qGreen(p));
        c[2] = float(qBlue(p));
    };

    // Step 1: look outwards in several directions for the nearest sure colours, keep the best pair.
    std::vector<Pair> pairs(size_t(w) * h);
    constexpr int kRays = 12;
    parallelRows(h, [&](int yy) {
        const int y = work.top() + yy;
        const uchar* u = band.constScanLine(y);
        for (int xx = 0; xx < w; ++xx) {
            const int x = work.left() + xx;
            if (!u[x])
                continue;
            struct Found { float c[3]; float dist; };
            std::array<Found, 2 * kRays> fs, bs;
            int nf = 0, nb = 0;
            // The directions turn from pixel to pixel, so neighbours see different colours.
            const double turn = ((x * 7 + y * 13) % 16) / 16.0 * (2 * Filters::util::kPi / kRays);
            for (int k = 0; k < kRays; ++k) {
                const double a = turn + k * 2 * Filters::util::kPi / kRays, dx = std::cos(a), dy = std::sin(a);
                bool gotF = false, gotB = false;
                for (double t = 1; t < reach; t += t < 24 ? 1.0 : t < 80 ? 2.0 : 4.0) {
                    const int sx = int(std::lround(x + dx * t)), sy = int(std::lround(y + dy * t));
                    if (sx < 0 || sy < 0 || sx >= W || sy >= H)
                        break;
                    if (!known(sx, sy))
                        continue;
                    const bool sel = mask.constScanLine(sy)[sx] >= 128;
                    if (sel ? gotF : gotB)
                        continue;
                    Found& f = sel ? fs[size_t(nf++)] : bs[size_t(nb++)];
                    colour(sx, sy, f.c);
                    f.dist = float(t);
                    (sel ? gotF : gotB) = true;
                    if (gotF && gotB)
                        break;
                }
            }
            Pair& best = pairs[size_t(yy) * w + xx];
            float c[3];
            pixel(x, y, c);
            if (!nf || !nb) {
                best.alpha = nf ? 1.f : nb ? 0.f : mask.constScanLine(y)[x] / 255.f;
                best.cost = 50.f;
                if (nf || nb)
                    for (int k = 0; k < 3; ++k)
                        best.f[k] = best.b[k] = nf ? fs[0].c[k] : bs[0].c[k];
                continue;
            }
            float minF = 1e9f, minB = 1e9f;
            for (int i = 0; i < nf; ++i)
                minF = std::min(minF, fs[size_t(i)].dist);
            for (int j = 0; j < nb; ++j)
                minB = std::min(minB, bs[size_t(j)].dist);
            for (int i = 0; i < nf; ++i)
                for (int j = 0; j < nb; ++j) {
                    float a;
                    const Found& F = fs[size_t(i)];
                    const Found& B = bs[size_t(j)];
                    const float cost = explain(c, F.c, B.c, &a) + 1.5f * (F.dist / minF - 1) + 1.5f * (B.dist / minB - 1);
                    if (cost < best.cost) {
                        best.cost = cost;
                        best.alpha = a;
                        std::copy(F.c, F.c + 3, best.f);
                        std::copy(B.c, B.c + 3, best.b);
                    }
                }
        }
    });

    // Step 2: neighbours share what they found; the average of the best few is steadier.
    std::vector<float> alpha(size_t(w) * h, 0.f), sure(size_t(w) * h, 0.f);
    parallelRows(h, [&](int yy) {
        const int y = work.top() + yy;
        const uchar* u = band.constScanLine(y);
        const uchar* m = mask.constScanLine(y);
        for (int xx = 0; xx < w; ++xx) {
            const int x = work.left() + xx;
            const size_t at = size_t(yy) * w + xx;
            if (!u[x]) {
                alpha[at] = m[x] >= 128 ? 1.f : 0.f;
                sure[at] = 1.f;
                continue;
            }
            float c[3];
            pixel(x, y, c);
            std::array<std::pair<float, const Pair*>, 3> top{{{1e9f, nullptr}, {1e9f, nullptr}, {1e9f, nullptr}}};
            for (int j = std::max(0, yy - 4); j <= std::min(h - 1, yy + 4); j += 2)
                for (int i = std::max(0, xx - 4); i <= std::min(w - 1, xx + 4); i += 2) {
                    const Pair& q = pairs[size_t(j) * w + i];
                    if (q.cost > 1e8f)
                        continue;
                    float a;
                    const float e = explain(c, q.f, q.b, &a) + 0.15f * q.cost;
                    for (size_t k = 0; k < top.size(); ++k)
                        if (e < top[k].first) {
                            for (size_t n = top.size() - 1; n > k; --n)
                                top[n] = top[n - 1];
                            top[k] = {e, &q};
                            break;
                        }
                }
            const Pair& own = pairs[at];
            if (!top[0].second || own.cost >= 50.f) {
                alpha[at] = own.alpha;
                sure[at] = 0.2f;
                continue;
            }
            float f[3] = {0, 0, 0}, b[3] = {0, 0, 0}, n = 0;
            for (const auto& t : top)
                if (t.second) {
                    for (int k = 0; k < 3; ++k) {
                        f[k] += t.second->f[k];
                        b[k] += t.second->b[k];
                    }
                    n += 1;
                }
            for (int k = 0; k < 3; ++k) {
                f[k] /= n;
                b[k] /= n;
            }
            float a;
            const float e = explain(c, f, b, &a);
            float fb = 0;
            for (int k = 0; k < 3; ++k)
                fb += (f[k] - b[k]) * (f[k] - b[k]);
            alpha[at] = a;
            // Trust it when the colours fit well and the two sides really differ.
            sure[at] = std::exp(-e / 12.f) * std::min(1.f, std::sqrt(fb) / 60.f) + 0.01f;
        }
    });

    // Step 3: smooth between pixels of similar colour, weighted by trust.
    std::vector<float> done = alpha;
    parallelRows(h, [&](int yy) {
        const int y = work.top() + yy;
        const uchar* u = band.constScanLine(y);
        for (int xx = 0; xx < w; ++xx) {
            const int x = work.left() + xx;
            if (!u[x])
                continue;
            float c[3];
            pixel(x, y, c);
            float sum = 0, wsum = 0;
            for (int j = std::max(0, yy - 3); j <= std::min(h - 1, yy + 3); ++j)
                for (int i = std::max(0, xx - 3); i <= std::min(w - 1, xx + 3); ++i) {
                    float q[3];
                    pixel(work.left() + i, work.top() + j, q);
                    const float dc = (q[0] - c[0]) * (q[0] - c[0]) + (q[1] - c[1]) * (q[1] - c[1]) + (q[2] - c[2]) * (q[2] - c[2]);
                    const float ds = float((i - xx) * (i - xx) + (j - yy) * (j - yy));
                    const size_t at = size_t(j) * w + i;
                    const float k = std::exp(-dc / 300.f - ds / 8.f) * sure[at];
                    sum += alpha[at] * k;
                    wsum += k;
                }
            if (wsum > 1e-6f)
                done[size_t(yy) * w + xx] = sum / wsum;
        }
    });
    for (int yy = 0; yy < h; ++yy) {
        const uchar* u = band.constScanLine(work.top() + yy);
        uchar* o = out.scanLine(work.top() + yy);
        for (int xx = 0; xx < w; ++xx)
            if (u[work.left() + xx]) {
                // Nearly nothing is nothing, nearly all is all: no haze around the subject.
                const float a = std::clamp((done[size_t(yy) * w + xx] - 0.04f) / 0.92f, 0.f, 1.f);
                o[work.left() + xx] = uchar(a * 255.f + 0.5f);
            }
    }
    return out;
}

QImage detectEdges(const QImage& picture, const QImage& mask, double radius, bool smart, const QImage& painted, const QRect& area)
{
    if (radius < 0.5 && painted.isNull())
        return mask;
    QImage band;
    if (radius >= 0.5) {
        band = edgeBand(mask, radius);
    } else {
        band = QImage(mask.size(), QImage::Format_Grayscale8);
        band.fill(0);
    }
    if (smart && radius >= 2) {
        // Where the answer turns out crisp, a thin band keeps the outline steady.
        const QImage first = solve(picture, mask, band, area);
        const int w = mask.width(), h = mask.height();
        std::vector<float> fuzz(size_t(w) * h, 0.f);
        parallelRows(h, [&](int y) {
            const uchar* a = first.constScanLine(y);
            const uchar* u = band.constScanLine(y);
            for (int x = 0; x < w; ++x)
                if (u[x])
                    fuzz[size_t(y) * w + x] = 4.f * a[x] * (255 - a[x]) / 65025.f;
        });
        boxMean(fuzz, w, h, std::max(2, int(radius)));
        const QImage thin = edgeBand(mask, std::min(2.0, radius));
        // A crisp outline is about one soft pixel across the window.
        const float limit = 1.8f / float(2 * std::max(2, int(radius)) + 1);
        band.detach(); // (its own copy before several threads write into it)
        parallelRows(h, [&](int y) {
            uchar* u = band.scanLine(y);
            const uchar* t = thin.constScanLine(y);
            for (int x = 0; x < w; ++x)
                if (u[x] && !t[x] && fuzz[size_t(y) * w + x] < limit)
                    u[x] = 0;
        });
    }
    if (!painted.isNull() && painted.size() == mask.size())
        for (int y = 0; y < band.height(); ++y) {
            uchar* u = band.scanLine(y);
            const uchar* p = painted.constScanLine(y);
            for (int x = 0; x < band.width(); ++x)
                u[x] = std::max(u[x], uchar(p[x] > 127 ? 255 : 0));
        }
    return solve(picture, mask, band, area);
}

QImage decontaminate(const QImage& picture, const QImage& mask, double amount)
{
    QImage out = picture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (amount <= 0 || mask.size() != picture.size())
        return out;
    // "Pull and push": solid colours are averaged into smaller and smaller copies, then spread back out
    // into the places that have none.
    struct Level {
        int w = 0, h = 0;
        std::vector<float> d; // r, g, b, weight (colour times weight)
    };
    std::vector<Level> lv(1);
    lv[0].w = out.width();
    lv[0].h = out.height();
    lv[0].d.assign(size_t(lv[0].w) * lv[0].h * 4, 0.f);
    parallelRows(lv[0].h, [&](int y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(out.constScanLine(y));
        const uchar* m = mask.constScanLine(y);
        float* d = lv[0].d.data() + size_t(y) * lv[0].w * 4;
        for (int x = 0; x < lv[0].w; ++x) {
            const float a = m[x] / 255.f * qAlpha(s[x]) / 255.f;
            const float k = a >= 0.97f ? 1.f : 0.f;
            if (k > 0) {
                const QRgb c = qUnpremultiply(s[x]);
                d[x * 4] = qRed(c) * k;
                d[x * 4 + 1] = qGreen(c) * k;
                d[x * 4 + 2] = qBlue(c) * k;
                d[x * 4 + 3] = k;
            }
        }
    });
    while (lv.back().w > 1 || lv.back().h > 1) {
        const Level& a = lv.back();
        Level b;
        b.w = (a.w + 1) / 2;
        b.h = (a.h + 1) / 2;
        b.d.assign(size_t(b.w) * b.h * 4, 0.f);
        parallelRows(b.h, [&](int y) {
            for (int x = 0; x < b.w; ++x) {
                float* o = b.d.data() + (size_t(y) * b.w + x) * 4;
                for (int j = 0; j < 2; ++j)
                    for (int i = 0; i < 2; ++i) {
                        const int sx = x * 2 + i, sy = y * 2 + j;
                        if (sx < a.w && sy < a.h)
                            for (int k = 0; k < 4; ++k)
                                o[k] += a.d[(size_t(sy) * a.w + sx) * 4 + size_t(k)];
                    }
                if (o[3] > 1.f) {
                    const float n = 1.f / o[3];
                    for (int k = 0; k < 4; ++k)
                        o[k] *= n;
                }
            }
        });
        lv.push_back(std::move(b));
    }
    for (size_t i = lv.size() - 1; i-- > 0;) {
        Level& a = lv[i];
        const Level& b = lv[i + 1];
        parallelRows(a.h, [&](int y) {
            for (int x = 0; x < a.w; ++x) {
                float* o = a.d.data() + (size_t(y) * a.w + x) * 4;
                if (o[3] >= 1.f)
                    continue;
                const double bx = std::clamp((x + 0.5) / 2 - 0.5, 0.0, b.w - 1.0), by = std::clamp((y + 0.5) / 2 - 0.5, 0.0, b.h - 1.0);
                const int x0 = int(bx), y0 = int(by), x1 = std::min(x0 + 1, b.w - 1), y1 = std::min(y0 + 1, b.h - 1);
                const float tx = float(bx - x0), ty = float(by - y0);
                float c[4];
                for (int k = 0; k < 4; ++k) {
                    auto v = [&](int X, int Y) { return b.d[(size_t(Y) * b.w + X) * 4 + size_t(k)]; };
                    c[k] = (v(x0, y0) * (1 - tx) + v(x1, y0) * tx) * (1 - ty) + (v(x0, y1) * (1 - tx) + v(x1, y1) * tx) * ty;
                }
                if (c[3] <= 0)
                    continue;
                const float need = (1 - o[3]) / c[3];
                for (int k = 0; k < 4; ++k)
                    o[k] += c[k] * need;
            }
        });
    }
    out.detach(); // (its own copy before several threads write into it)
    parallelRows(out.height(), [&](int y) {
        QRgb* s = reinterpret_cast<QRgb*>(out.scanLine(y));
        const uchar* m = mask.constScanLine(y);
        const float* d = lv[0].d.data() + size_t(y) * out.width() * 4;
        for (int x = 0; x < out.width(); ++x) {
            const int pa = qAlpha(s[x]);
            if (!pa || m[x] >= 250 || d[x * 4 + 3] <= 0)
                continue;
            const float t = float(amount) * std::min(1.f, (250 - m[x]) / 40.f);
            const QRgb c = qUnpremultiply(s[x]);
            auto mix = [&](int v, int k) { return std::clamp(int(v + (d[x * 4 + k] / d[x * 4 + 3] - v) * t + 0.5f), 0, 255); };
            s[x] = qPremultiply(qRgba(mix(qRed(c), 0), mix(qGreen(c), 1), mix(qBlue(c), 2), pa));
        }
    });
    return out;
}

QImage guided(const QImage& picture, const QImage& mask, int radius, double eps)
{
    if (mask.isNull() || mask.size() != picture.size())
        return mask;
    // Guided filter with a brightness guide plus the blue-yellow difference (skies, foliage).
    const QImage pic = rgb32(picture);
    const int w = pic.width(), h = pic.height();
    const size_t n = size_t(w) * h;
    std::vector<float> I(n), p(n);
    parallelRows(h, [&](int y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(pic.constScanLine(y));
        const uchar* m = mask.constScanLine(y);
        for (int x = 0; x < w; ++x) {
            I[size_t(y) * w + x] = (0.25f * qRed(s[x]) + 0.4f * qGreen(s[x]) + 0.35f * qBlue(s[x])) / 255.f;
            p[size_t(y) * w + x] = m[x] / 255.f;
        }
    });
    std::vector<float> mI = I, mp = p, II(n), Ip(n);
    for (size_t i = 0; i < n; ++i) {
        II[i] = I[i] * I[i];
        Ip[i] = I[i] * p[i];
    }
    boxMean(mI, w, h, radius);
    boxMean(mp, w, h, radius);
    boxMean(II, w, h, radius);
    boxMean(Ip, w, h, radius);
    std::vector<float> a(n), b(n);
    for (size_t i = 0; i < n; ++i) {
        a[i] = (Ip[i] - mI[i] * mp[i]) / (II[i] - mI[i] * mI[i] + float(eps));
        b[i] = mp[i] - a[i] * mI[i];
    }
    boxMean(a, w, h, radius);
    boxMean(b, w, h, radius);
    QImage out(mask.size(), QImage::Format_Grayscale8);
    parallelRows(h, [&](int y) {
        uchar* o = out.scanLine(y);
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * w + x;
            o[x] = uchar(std::clamp(a[i] * I[i] + b[i], 0.f, 1.f) * 255.f + 0.5f);
        }
    });
    return out;
}

QImage snapToPicture(const QImage& picture, const QImage& mask, double radius)
{
    if (mask.isNull())
        return mask;
    const QImage m = mask.size() == picture.size() ? mask : mask.scaled(picture.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    return solve(picture, m, edgeBand(m, radius));
}

// ------------------------------------------------------------------ focus

namespace {

// Sharpness 0..1 per pixel of a reduced copy (longest side at most 1000).
std::vector<float> sharpness(const QImage& picture, double noise, int* sw, int* sh)
{
    QImage s = rgb32(picture);
    if (std::max(s.width(), s.height()) > 1000)
        s = s.scaled(1000, 1000, Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
    const int w = s.width(), h = s.height();
    *sw = w;
    *sh = h;
    const size_t n = size_t(w) * h;
    std::vector<float> L(n);
    for (int y = 0; y < h; ++y) {
        const QRgb* r = reinterpret_cast<const QRgb*>(s.constScanLine(y));
        for (int x = 0; x < w; ++x)
            L[size_t(y) * w + x] = qGray(r[x]) / 255.f;
    }
    // Fine detail against coarser detail: a blurred edge has plenty of the second and none of the first.
    std::vector<float> fine = L, mid = L, broad = L;
    boxMean(fine, w, h, 1);
    boxMean(mid, w, h, 3);
    boxMean(broad, w, h, 8);
    std::vector<float> hi(n), lo(n);
    const float floorV = 0.002f + 0.012f * float(noise);
    for (size_t i = 0; i < n; ++i) {
        hi[i] = std::max(0.f, std::fabs(L[i] - fine[i]) - floorV);
        lo[i] = std::fabs(mid[i] - broad[i]);
    }
    const int r = std::max(4, std::max(w, h) / 60);
    // The strongest detail nearby counts more than the average (flat parts of a sharp thing).
    for (size_t i = 0; i < n; ++i)
        hi[i] *= hi[i];
    boxMean(hi, w, h, r);
    boxMean(lo, w, h, r);
    std::vector<float> out(n);
    float mx = 1e-6f;
    for (size_t i = 0; i < n; ++i) {
        // Weak detail of a dark or pale subject still counts when there is little coarse detail around it.
        const float h2 = std::sqrt(std::max(0.f, hi[i]));
        out[i] = std::sqrt(h2) * std::min(1.f, h2 / (std::max(0.f, lo[i]) + 0.012f));
        mx = std::max(mx, out[i]);
    }
    std::vector<float> sorted = out;
    const size_t top = size_t(0.98 * double(n - 1));
    std::nth_element(sorted.begin(), sorted.begin() + std::ptrdiff_t(top), sorted.end());
    mx = std::max(1e-4f, sorted[top]);
    for (float& v : out)
        v = std::min(1.f, v / mx);
    return out;
}

} // namespace

QImage focusMap(const QImage& picture, double noise)
{
    int w = 0, h = 0;
    const std::vector<float> s = sharpness(picture, noise, &w, &h);
    QImage m(w, h, QImage::Format_Grayscale8);
    for (int y = 0; y < h; ++y) {
        uchar* d = m.scanLine(y);
        for (int x = 0; x < w; ++x)
            d[x] = uchar(s[size_t(y) * w + x] * 255.f);
    }
    return m;
}

double autoFocusRange(const QImage& picture, double noise)
{
    int w = 0, h = 0;
    const std::vector<float> s = sharpness(picture, noise, &w, &h);
    // The level that best splits sharp from blurred (Otsu).
    std::array<double, 101> hist{};
    for (float v : s)
        hist[size_t(std::clamp(int(v * 100), 0, 100))] += 1;
    double total = 0, sum = 0;
    for (int i = 0; i <= 100; ++i) {
        total += hist[size_t(i)];
        sum += i * hist[size_t(i)];
    }
    double wb = 0, sb = 0, best = -1;
    int at = 30;
    for (int i = 0; i < 100; ++i) {
        wb += hist[size_t(i)];
        sb += i * hist[size_t(i)];
        const double wf = total - wb;
        if (wb <= 0 || wf <= 0)
            continue;
        const double d = sb / wb - (sum - sb) / wf, v = wb * wf * d * d;
        if (v > best) {
            best = v;
            at = i;
        }
    }
    return std::clamp(1.0 - at / 100.0, 0.05, 0.95);
}

QImage focusMask(const QImage& picture, double range, double noise)
{
    int w = 0, h = 0;
    std::vector<float> s = sharpness(picture, noise, &w, &h);
    const float level = float(1.0 - std::clamp(range, 0.0, 1.0));
    QImage m(w, h, QImage::Format_Grayscale8);
    for (int y = 0; y < h; ++y) {
        uchar* d = m.scanLine(y);
        for (int x = 0; x < w; ++x)
            d[x] = uchar(std::clamp((s[size_t(y) * w + x] - level) / 0.08f + 0.5f, 0.f, 1.f) * 255.f);
    }
    // Close small holes inside sharp things, drop specks, then follow the picture's own outlines.
    const int k = std::max(2, std::max(w, h) / 90);
    m = SelectOps::expand(m, k);
    m = shrink(m, k);
    m = shrink(m, std::max(1, k / 2));
    m = SelectOps::expand(m, std::max(1, k / 2));
    m = guided(rgb32(picture).scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation), m, std::max(6, k * 2), 0.0008);
    for (int y = 0; y < h; ++y) {
        uchar* d = m.scanLine(y);
        for (int x = 0; x < w; ++x)
            d[x] = uchar(std::clamp((d[x] - 128) * 3 + 128, 0, 255));
    }
    if (m.size() == picture.size())
        return m;
    return m.scaled(picture.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
}

// ------------------------------------------------------------------ sky without AI

QImage classicSky(const QImage& picture)
{
    QImage s = rgb32(picture);
    if (std::max(s.width(), s.height()) > 700)
        s = s.scaled(700, 700, Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
    const int w = s.width(), h = s.height();
    const QImage edges = SelectOps::edgeMap(s);
    // Likely sky: blue or bright, and smooth. It must reach the top edge.
    auto likely = [&](int x, int y) {
        const QRgb c = reinterpret_cast<const QRgb*>(s.constScanLine(y))[x];
        const int r = qRed(c), g = qGreen(c), b = qBlue(c);
        const int mx = std::max({r, g, b}), mn = std::min({r, g, b});
        const bool blue = b >= r + 8 && b >= g - 4 && b > 60;
        const bool cloud = mx > 150 && mx - mn < 45;
        const bool sunset = r > 130 && r >= g && g + 40 > b && mx - mn < 150 && y < h * 6 / 10 && g > 70;
        return (blue || cloud || sunset) && edges.constScanLine(y)[x] < 36;
    };
    QImage m(w, h, QImage::Format_Grayscale8);
    m.fill(0);
    std::vector<QPoint> stack;
    for (int x = 0; x < w; ++x)
        for (int y = 0; y < std::min(h, 3); ++y)
            if (likely(x, y))
                stack.push_back(QPoint(x, y));
    while (!stack.empty()) {
        const QPoint p = stack.back();
        stack.pop_back();
        if (p.x() < 0 || p.y() < 0 || p.x() >= w || p.y() >= h)
            continue;
        uchar& v = m.scanLine(p.y())[p.x()];
        if (v || !likely(p.x(), p.y()))
            continue;
        v = 255;
        stack.push_back(QPoint(p.x() + 1, p.y()));
        stack.push_back(QPoint(p.x() - 1, p.y()));
        stack.push_back(QPoint(p.x(), p.y() + 1));
        stack.push_back(QPoint(p.x(), p.y() - 1));
    }
    m = shrink(SelectOps::expand(m, 3), 3);
    qint64 n = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            n += m.constScanLine(y)[x] > 127;
    if (n < qint64(w) * h / 100)
        return QImage();
    return m.scaled(picture.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
}

} // namespace Matting
