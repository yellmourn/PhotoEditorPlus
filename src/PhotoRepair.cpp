#include "PhotoRepair.h"

#include "FilterUtil.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <queue>
#include <vector>

namespace PhotoRepair {
namespace {

using Filters::util::parallelRows;
using Plane = std::vector<float>;

// The largest (or smallest) value within `r` pixels along rows or columns (van Herk).
void extreme(const Plane& in, Plane& out, int w, int h, int r, bool most, bool upright)
{
    const int len = upright ? h : w, lines = upright ? w : h, n = 2 * r + 1;
    out.resize(in.size());
    const float none = most ? -1e9f : 1e9f;
    auto pick = [most](float a, float b) { return most ? std::max(a, b) : std::min(a, b); };
    parallelRows(lines, [&](int line) {
        auto at = [&](int i) { return upright ? size_t(i) * size_t(w) + size_t(line) : size_t(line) * size_t(w) + size_t(i); };
        const int padded = len + 2 * r;
        std::vector<float> a(size_t(padded), none), left(size_t(padded), none), right(size_t(padded), none);
        for (int i = 0; i < len; ++i)
            a[size_t(i + r)] = in[at(i)];
        for (int i = 0; i < padded; ++i)
            left[size_t(i)] = i % n ? pick(left[size_t(i - 1)], a[size_t(i)]) : a[size_t(i)];
        for (int i = padded - 1; i >= 0; --i)
            right[size_t(i)] = i == padded - 1 || (i + 1) % n == 0 ? a[size_t(i)] : pick(right[size_t(i + 1)], a[size_t(i)]);
        for (int i = 0; i < len; ++i)
            out[at(i)] = pick(right[size_t(i)], left[size_t(i + 2 * r)]);
    });
}

Plane square(const Plane& in, int w, int h, int r, bool most)
{
    Plane a, b;
    extreme(in, a, w, h, r, most, false);
    extreme(a, b, w, h, r, most, true);
    return b;
}

Plane boxMean(const Plane& in, int w, int h, int r)
{
    std::vector<double> sum(size_t(w + 1) * size_t(h + 1), 0.0);
    for (int y = 0; y < h; ++y) {
        double row = 0;
        for (int x = 0; x < w; ++x) {
            row += in[size_t(y) * size_t(w) + size_t(x)];
            sum[size_t(y + 1) * size_t(w + 1) + size_t(x + 1)] = sum[size_t(y) * size_t(w + 1) + size_t(x + 1)] + row;
        }
    }
    Plane out(in.size());
    parallelRows(h, [&](int y) {
        const int y0 = std::max(0, y - r), y1 = std::min(h, y + r + 1);
        for (int x = 0; x < w; ++x) {
            const int x0 = std::max(0, x - r), x1 = std::min(w, x + r + 1);
            auto s = [&](int u, int v) { return sum[size_t(v) * size_t(w + 1) + size_t(u)]; };
            out[size_t(y) * size_t(w) + size_t(x)] = float((s(x1, y1) - s(x0, y1) - s(x1, y0) + s(x0, y0)) / double((x1 - x0) * (y1 - y0)));
        }
    });
    return out;
}

} // namespace

QImage findDamage(const QImage& picture, int sensitivity, int width, bool light, bool dark)
{
    // Looked at in a size where a scratch is a few pixels wide.
    const int longest = std::max(picture.width(), picture.height());
    const double k = std::min(1.0, 2000.0 / std::max(1, longest));
    const QImage img = (k < 1 ? picture.scaled(std::max(1, int(picture.width() * k)), std::max(1, int(picture.height() * k)), Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : picture)
                           .convertToFormat(QImage::Format_RGB32);
    const int w = img.width(), h = img.height();
    QImage out(img.size(), QImage::Format_Grayscale8);
    out.fill(0);
    if (w < 8 || h < 8)
        return out.scaled(picture.size());
    Plane v(size_t(w) * size_t(h));
    for (int y = 0; y < h; ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < w; ++x)
            v[size_t(y) * size_t(w) + size_t(x)] = 0.299f * float(qRed(s[x])) + 0.587f * float(qGreen(s[x])) + 0.114f * float(qBlue(s[x]));
    }
    const int r = std::clamp(int(std::lround(width * std::max(w, h) / 1000.0 / 2)), 1, 20);
    std::vector<uchar> hit(v.size(), 0);
    for (const bool bright : {true, false}) {
        if (bright ? !light : !dark)
            continue;
        // What disappears when everything narrower than the brush is wiped away.
        const Plane wiped = square(square(v, w, h, r, !bright), w, h, r, bright);
        Plane narrow(v.size());
        for (size_t i = 0; i < v.size(); ++i)
            narrow[i] = bright ? v[i] - wiped[i] : wiped[i] - v[i];
        // Where the picture itself is full of fine detail (hair, leaves), more is needed to count.
        const Plane busy = boxMean(narrow, w, h, std::max(12, r * 7));
        const float need = 62.f - 0.5f * float(sensitivity), more = 2.6f - 0.016f * float(sensitivity);
        std::vector<uchar> strong(v.size(), 0);
        for (size_t i = 0; i < v.size(); ++i) {
            const float t = need + more * busy[i];
            strong[i] = narrow[i] > t ? 2 : narrow[i] > t * 0.5f ? 1 : 0;
        }
        // From the clear places on into the fainter ones beside them; what stays tiny is grain.
        std::vector<int> stack, all;
        for (int i0 = 0; i0 < w * h; ++i0) {
            if (strong[size_t(i0)] != 2)
                continue;
            stack.assign(1, i0);
            all.clear();
            strong[size_t(i0)] = 3;
            int x0 = w, x1 = 0, y0 = h, y1 = 0;
            while (!stack.empty()) {
                const int i = stack.back(), x = i % w, y = i / w;
                stack.pop_back();
                all.push_back(i);
                x0 = std::min(x0, x), x1 = std::max(x1, x), y0 = std::min(y0, y), y1 = std::max(y1, y);
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int a = x + dx, b = y + dy;
                        if (a < 0 || b < 0 || a >= w || b >= h)
                            continue;
                        uchar& s = strong[size_t(b) * size_t(w) + size_t(a)];
                        if (s == 1 || s == 2) {
                            s = 3;
                            stack.push_back(b * w + a);
                        }
                    }
            }
            const int span = std::max(x1 - x0, y1 - y0) + 1;
            if (span < 3 || all.size() < 5)
                continue;
            for (int i : all)
                hit[size_t(i)] = 1;
        }
    }
    // A little wider: the edge of a scratch is half damage.
    for (int y = 0; y < h; ++y) {
        uchar* o = out.scanLine(y);
        for (int x = 0; x < w; ++x) {
            bool on = false;
            for (int dy = -1; dy <= 1 && !on; ++dy)
                for (int dx = -1; dx <= 1 && !on; ++dx) {
                    const int a = x + dx, b = y + dy;
                    on = a >= 0 && b >= 0 && a < w && b < h && hit[size_t(b) * size_t(w) + size_t(a)];
                }
            o[x] = on ? 255 : 0;
        }
    }
    if (k >= 1)
        return out;
    QImage big = out.scaled(picture.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
    for (int y = 0; y < big.height(); ++y) {
        uchar* o = big.scanLine(y);
        for (int x = 0; x < big.width(); ++x)
            o[x] = o[x] > 80 ? 255 : 0;
    }
    return big;
}

int narrowReach(const QSize& s) { return std::clamp(std::max(s.width(), s.height()) / 250, 4, 24); }

// Fast marching inpainting after Telea: from the edge of the damage inwards, each pixel is made from the known ones
// around it, those along the lines of equal brightness counting most.
QImage fillNarrow(const QImage& picture, const QImage& mask, int reach, QImage* wide)
{
    QImage img = picture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int w = img.width(), h = img.height();
    const QImage m = mask.size() == img.size() ? mask.convertToFormat(QImage::Format_Grayscale8) : mask.scaled(img.size()).convertToFormat(QImage::Format_Grayscale8);
    enum : uchar { Known, Edge, Inside };
    std::vector<uchar> flag(size_t(w) * size_t(h), Known);
    std::vector<float> T(size_t(w) * size_t(h), 0.f);
    auto at = [w](int x, int y) { return size_t(y) * size_t(w) + size_t(x); };
    for (int y = 0; y < h; ++y) {
        const uchar* l = m.constScanLine(y);
        for (int x = 0; x < w; ++x)
            if (l[x] > 127) {
                flag[at(x, y)] = Inside;
                T[at(x, y)] = 1e6f;
            }
    }
    using Item = std::pair<float, int>;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> band;
    const QPoint near4[4] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (flag[at(x, y)] != Known)
                continue;
            for (const QPoint& d : near4) {
                const int u = x + d.x(), v = y + d.y();
                if (u >= 0 && v >= 0 && u < w && v < h && flag[at(u, v)] == Inside) {
                    flag[at(x, y)] = Edge;
                    band.push({0.f, int(at(x, y))});
                    break;
                }
            }
        }
    auto solve = [&](int x1, int y1, int x2, int y2) {
        const bool a = x1 >= 0 && y1 >= 0 && x1 < w && y1 < h && flag[at(x1, y1)] == Known, b = x2 >= 0 && y2 >= 0 && x2 < w && y2 < h && flag[at(x2, y2)] == Known;
        if (a && b) {
            const float t1 = T[at(x1, y1)], t2 = T[at(x2, y2)], d = 2 - (t1 - t2) * (t1 - t2);
            if (d > 0) {
                const float s = std::sqrt(d), v = (t1 + t2 + s) / 2;
                if (v >= t1 && v >= t2)
                    return v;
            }
            return 1 + std::min(t1, t2);
        }
        return a ? 1 + T[at(x1, y1)] : b ? 1 + T[at(x2, y2)] : 1e6f;
    };
    auto pixel = [&](int x, int y) { return reinterpret_cast<const QRgb*>(img.constScanLine(y))[x]; };
    const int R = 4;
    uchar* bits = img.bits();
    const qsizetype stride = img.bytesPerLine();
    std::vector<int> order; // the filled pixels, for the grain
    while (!band.empty()) {
        const auto [t, i] = band.top();
        band.pop();
        const int x = i % w, y = i / w;
        if (flag[size_t(i)] == Known)
            continue;
        flag[size_t(i)] = Known;
        if (t > float(reach))
            continue; // the rest is too wide for this
        for (const QPoint& d : near4) {
            const int u = x + d.x(), v = y + d.y();
            if (u < 0 || v < 0 || u >= w || v >= h || flag[at(u, v)] == Known)
                continue;
            const float to = std::min({solve(u - 1, v, u, v - 1), solve(u + 1, v, u, v - 1), solve(u - 1, v, u, v + 1), solve(u + 1, v, u, v + 1)});
            if (flag[at(u, v)] == Inside) {
                // Which way the edge runs here.
                auto dt = [&](int ax, int ay, int bx, int by) {
                    const bool a = ax >= 0 && ay >= 0 && ax < w && ay < h && flag[at(ax, ay)] != Inside, b = bx >= 0 && by >= 0 && bx < w && by < h && flag[at(bx, by)] != Inside;
                    return a && b ? (T[at(bx, by)] - T[at(ax, ay)]) / 2 : b ? T[at(bx, by)] - to : a ? to - T[at(ax, ay)] : 0.f;
                };
                const float gx = dt(u - 1, v, u + 1, v), gy = dt(u, v - 1, u, v + 1);
                float sum[4] = {0, 0, 0, 0}, total = 1e-6f;
                for (int b = std::max(0, v - R); b <= std::min(h - 1, v + R); ++b)
                    for (int a = std::max(0, u - R); a <= std::min(w - 1, u + R); ++a) {
                        if (flag[at(a, b)] == Inside || (a == u && b == v))
                            continue;
                        const float rx = float(u - a), ry = float(v - b), len2 = rx * rx + ry * ry;
                        if (len2 > R * R + 1)
                            continue;
                        const float dir = std::max(1e-3f, std::fabs(rx * gx + ry * gy)) / std::sqrt(len2);
                        const float weight = dir / len2 / (1 + std::fabs(T[at(a, b)] - to));
                        const QRgb c = pixel(a, b);
                        sum[0] += weight * float(qRed(c)), sum[1] += weight * float(qGreen(c)), sum[2] += weight * float(qBlue(c)), sum[3] += weight * float(qAlpha(c));
                        total += weight;
                    }
                auto c = [&](int k) { return std::clamp(int(std::lround(sum[k] / total)), 0, 255); };
                reinterpret_cast<QRgb*>(bits + v * stride)[u] = qRgba(c(0), c(1), c(2), c(3));
                flag[at(u, v)] = Edge;
                T[at(u, v)] = to;
                order.push_back(int(at(u, v)));
                band.push({to, int(at(u, v))});
            } else if (to < T[at(u, v)]) {
                T[at(u, v)] = to;
                band.push({to, int(at(u, v))});
            }
        }
    }
    // Filled spots are smooth; the picture's grain comes back from the nearest clean pixels beside them.
    const QImage src = picture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const QImage soft = [&] {
        QImage s = src;
        Filters::util::FImg f = Filters::util::toF(s);
        Filters::util::boxBlurF(f, 1, 2);
        Filters::util::fromF(f, s);
        return s;
    }();
    Filters::util::Rng rng(5, w, h);
    for (int i : order) {
        const int x = i % w, y = i / w, d = int(T[size_t(i)]) + reach + 2;
        for (int tries = 0; tries < 6; ++tries) {
            const int u = x + int((rng.uni() - 0.5f) * 4 * float(d)), v = y + int((rng.uni() - 0.5f) * 4 * float(d));
            if (u < 1 || v < 1 || u >= w - 1 || v >= h - 1 || m.constScanLine(v)[u] > 127)
                continue;
            const QRgb a = src.pixel(u, v), b = soft.pixel(u, v);
            const int g = std::clamp((qRed(a) - qRed(b) + qGreen(a) - qGreen(b) + qBlue(a) - qBlue(b)) / 3, -9, 9);
            QRgb& o = reinterpret_cast<QRgb*>(bits + y * stride)[x];
            const int A = qAlpha(o);
            o = qRgba(std::clamp(qRed(o) + g, 0, A), std::clamp(qGreen(o) + g, 0, A), std::clamp(qBlue(o) + g, 0, A), A);
            break;
        }
    }
    if (wide) {
        *wide = QImage(w, h, QImage::Format_Grayscale8);
        wide->fill(0);
        for (int y = 0; y < h; ++y) {
            uchar* o = wide->scanLine(y);
            for (int x = 0; x < w; ++x)
                o[x] = m.constScanLine(y)[x] > 127 && T[at(x, y)] > float(reach) * 0.999f ? 255 : 0;
        }
        // Whole areas, with the rim that was filled already: a hole filled half this way and half that way shows.
        bool any = false;
        for (int y = 0; y < h && !any; ++y)
            any = std::any_of(wide->constScanLine(y), wide->constScanLine(y) + w, [](uchar c) { return c > 0; });
        if (!any) {
            *wide = QImage();
        } else {
            std::vector<int> stack;
            for (int i = 0; i < w * h; ++i)
                if (wide->constScanLine(i / w)[i % w])
                    stack.push_back(i);
            std::vector<int> steps(size_t(w) * size_t(h), 0);
            for (size_t n = 0; n < stack.size(); ++n) {
                const int i = stack[n], x = i % w, y = i / w;
                if (steps[size_t(i)] > reach * 2)
                    continue;
                for (const QPoint& d : near4) {
                    const int u = x + d.x(), v = y + d.y();
                    if (u < 0 || v < 0 || u >= w || v >= h || wide->constScanLine(v)[u] || m.constScanLine(v)[u] <= 127)
                        continue;
                    wide->scanLine(v)[u] = 255;
                    steps[at(u, v)] = steps[size_t(i)] + 1;
                    stack.push_back(int(at(u, v)));
                }
            }
        }
    }
    return img;
}

QImage unfade(const QImage& picture, int amount, const QImage& mask)
{
    QImage out = picture.convertToFormat(QImage::Format_ARGB32);
    if (amount <= 0)
        return out.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    std::array<std::array<int, 256>, 3> n{};
    const bool masked = mask.size() == out.size();
    // (without the outermost rim: paper edges and the scanner's lid)
    const int bx = out.width() / 25, by = out.height() / 25;
    for (int y = by; y < out.height() - by; y += 2) {
        const QRgb* s = reinterpret_cast<const QRgb*>(out.constScanLine(y));
        const uchar* k = masked ? mask.constScanLine(y) : nullptr;
        for (int x = bx; x < out.width() - bx; x += 2) {
            if (qAlpha(s[x]) < 128 || (k && k[x]))
                continue;
            ++n[0][size_t(qRed(s[x]))];
            ++n[1][size_t(qGreen(s[x]))];
            ++n[2][size_t(qBlue(s[x]))];
        }
    }
    uchar lut[3][256];
    double lo[3], hi[3], mid[3];
    for (size_t c = 0; c < 3; ++c) {
        long total = 0;
        for (int v : n[c])
            total += v;
        auto place = [&](double part) {
            long sum = 0;
            for (int i = 0; i < 256; ++i)
                if ((sum += n[c][size_t(i)]) > total * part)
                    return i;
            return 255;
        };
        lo[c] = place(0.004);
        hi[c] = std::max(place(0.996), int(lo[c]) + 20);
        mid[c] = std::clamp((place(0.5) - lo[c]) / (hi[c] - lo[c]), 0.08, 0.92);
    }
    const double goal = std::clamp((mid[0] + mid[1] + mid[2]) / 3, 0.3, 0.6);
    const double k = amount / 100.0;
    for (int c = 0; c < 3; ++c) {
        // Half way to the shared middle: enough for the cast, without making a sunset gray.
        const double gamma = std::pow(std::log(goal) / std::log(mid[c]), 0.6);
        for (int i = 0; i < 256; ++i) {
            const double t = std::pow(std::clamp((i - lo[c]) / (hi[c] - lo[c]), 0.0, 1.0), gamma) * 246 + 5;
            lut[c][i] = uchar(std::clamp(std::lround(i + (t - i) * k), 0L, 255L));
        }
    }
    parallelRows(out.height(), [&](int y) {
        QRgb* s = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < out.width(); ++x)
            s[x] = qRgba(lut[0][qRed(s[x])], lut[1][qGreen(s[x])], lut[2][qBlue(s[x])], qAlpha(s[x]));
    });
    return out.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

} // namespace PhotoRepair
