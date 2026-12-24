#include "ImageTrace.h"

#include "Resample.h"

#include <QPainter>
#include <QPainterPath>
#include <QtConcurrent>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <unordered_map>

namespace ImageTrace {

namespace {

constexpr double kPi = 3.14159265358979323846;
using Points = std::vector<QPointF>;

double len(const QPointF& p) { return std::hypot(p.x(), p.y()); }
double dot(const QPointF& a, const QPointF& b) { return a.x() * b.x() + a.y() * b.y(); }
double cross(const QPointF& a, const QPointF& b) { return a.x() * b.y() - a.y() * b.x(); }
QPointF unit(const QPointF& p)
{
    const double l = len(p);
    return l < 1e-12 ? QPointF(1, 0) : p / l;
}
bool before(const QPointF& a, const QPointF& b) { return a.x() < b.x() || (a.x() == b.x() && a.y() < b.y()); }

// ================================================================== colors

struct Lab {
    float l = 0, a = 0, b = 0;
    float dist2(const Lab& o) const { return (l - o.l) * (l - o.l) + (a - o.a) * (a - o.a) + (b - o.b) * (b - o.b); }
};

Lab toLab(int r, int g, int b)
{
    static const std::array<float, 256> lin = [] {
        std::array<float, 256> t{};
        for (int i = 0; i < 256; ++i) {
            const double v = i / 255.0;
            t[size_t(i)] = float(v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4));
        }
        return t;
    }();
    const float R = lin[size_t(r)], G = lin[size_t(g)], B = lin[size_t(b)];
    auto f = [](float t) { return t > 0.008856f ? std::cbrt(t) : 7.787f * t + 16.f / 116.f; };
    const float x = f((0.4124f * R + 0.3576f * G + 0.1805f * B) / 0.95047f), y = f(0.2126f * R + 0.7152f * G + 0.0722f * B),
                z = f((0.0193f * R + 0.1192f * G + 0.9505f * B) / 1.08883f);
    return {116 * y - 16, 500 * (x - y), 200 * (y - z)};
}

int grey(QRgb c) { return (qRed(c) * 299 + qGreen(c) * 587 + qBlue(c) * 114 + 500) / 1000; }
int apart(QRgb a, QRgb b) { return std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)), std::abs(qBlue(a) - qBlue(b))}); }

// ================================================================== the picture as labels

constexpr int kNone = -1;  // see-through or left out
constexpr int kFrame = -2; // outside the picture

struct Map {
    int w = 0, h = 0;
    QImage pic;                    // ARGB32, not premultiplied
    std::vector<short> label;      // palette index or kNone
    std::vector<short> found;      // the same before the background was left out
    std::vector<QRgb> palette;
    int threshold = -1;            // black and white: where the edge is, 0..255; -1 = halfway between the colors
    double scale = 1;              // how much bigger than the original the picture was made
    double unit = 1;               // how wide a soft edge is here: 1 = as sharp as can be
    bool hard = false;             // edges without soft pixels

    int at(int x, int y) const { return x < 0 || y < 0 || x >= w || y >= h ? kFrame : label[size_t(y) * size_t(w) + size_t(x)]; }
    QRgb pixel(int x, int y) const { return reinterpret_cast<const QRgb*>(pic.constScanLine(y))[x]; }

    // Where the edge between two neighbors is: 0 = at the middle of the first, 1 = of the second.
    double crossing(int x0, int y0, int x1, int y1) const
    {
        if (y1 < y0 || (y1 == y0 && x1 < x0))
            return 1 - crossing(x1, y1, x0, y0); // (always worked out the same way round)
        const QRgb p = pixel(x0, y0), q = pixel(x1, y1);
        const int a = found[size_t(y0) * size_t(w) + size_t(x0)], b = found[size_t(y1) * size_t(w) + size_t(x1)];
        double v0, v1, mid = 0.5;
        if (a == b)
            return 0.5;
        if (a < 0 || b < 0) {
            v0 = qAlpha(p) / 255.0;
            v1 = qAlpha(q) / 255.0;
        } else if (threshold >= 0) {
            v0 = grey(p) / 255.0;
            v1 = grey(q) / 255.0;
            mid = (threshold - 0.5) / 255.0;
        } else {
            const QRgb ca = palette[size_t(a)], cb = palette[size_t(b)];
            const double dr = qRed(cb) - qRed(ca), dg = qGreen(cb) - qGreen(ca), db = qBlue(cb) - qBlue(ca);
            const double n = dr * dr + dg * dg + db * db;
            if (n < 1)
                return 0.5;
            auto along = [&](QRgb c) { return ((qRed(c) - qRed(ca)) * dr + (qGreen(c) - qGreen(ca)) * dg + (qBlue(c) - qBlue(ca)) * db) / n; };
            v0 = along(p);
            v1 = along(q);
        }
        if (std::abs(v1 - v0) < 0.02 || (v0 - mid) * (v1 - mid) > 0)
            return 0.5;
        return std::clamp((mid - v0) / (v1 - v0), 0.02, 0.98);
    }
};

struct Stopped {};
struct Stopper {
    const std::atomic<bool>* flag;
    void check() const
    {
        if (flag && flag->load())
            throw Stopped();
    }
};

template<typename Fn> void rows(int h, Fn fn)
{
    std::vector<std::pair<int, int>> bands;
    const int step = std::max(16, h / 32 + 1);
    for (int y = 0; y < h; y += step)
        bands.push_back({y, std::min(h, y + step)});
    QtConcurrent::blockingMap(bands, [&](const std::pair<int, int>& b) {
        for (int y = b.first; y < b.second; ++y)
            fn(y);
    });
}

// Evens out grain and JPEG noise but keeps edges.
QImage evened(const QImage& src, int amount)
{
    const int w = src.width(), h = src.height(), r = std::min(3, 1 + amount / 3);
    const double range = 8 + amount * 5.0, space = 0.6 * r + 0.4;
    std::array<float, 766> tone{};
    for (int i = 0; i < 766; ++i)
        tone[size_t(i)] = float(std::exp(-(i / 3.0) * (i / 3.0) / (2 * range * range)));
    std::vector<float> dist(size_t((2 * r + 1) * (2 * r + 1)));
    for (int j = -r; j <= r; ++j)
        for (int i = -r; i <= r; ++i)
            dist[size_t((j + r) * (2 * r + 1) + i + r)] = float(std::exp(-(i * i + j * j) / (2 * space * space)));
    QImage out(src.size(), src.format());
    uchar* bits = out.bits();
    const qsizetype stride = out.bytesPerLine();
    rows(h, [&](int y) {
        QRgb* o = reinterpret_cast<QRgb*>(bits + y * stride);
        const QRgb* mid = reinterpret_cast<const QRgb*>(src.constScanLine(y));
        for (int x = 0; x < w; ++x) {
            const QRgb c = mid[x];
            float sr = 0, sg = 0, sb = 0, sw = 0;
            for (int j = std::max(-r, -y); j <= std::min(r, h - 1 - y); ++j) {
                const QRgb* l = reinterpret_cast<const QRgb*>(src.constScanLine(y + j));
                for (int i = std::max(-r, -x); i <= std::min(r, w - 1 - x); ++i) {
                    const QRgb q = l[x + i];
                    if (qAlpha(q) < 128)
                        continue;
                    const int d = std::abs(qRed(q) - qRed(c)) + std::abs(qGreen(q) - qGreen(c)) + std::abs(qBlue(q) - qBlue(c));
                    const float k = tone[size_t(d)] * dist[size_t((j + r) * (2 * r + 1) + i + r)];
                    sr += k * float(qRed(q));
                    sg += k * float(qGreen(q));
                    sb += k * float(qBlue(q));
                    sw += k;
                }
            }
            o[x] = sw > 0 ? qRgba(int(sr / sw + 0.5f), int(sg / sw + 0.5f), int(sb / sw + 0.5f), qAlpha(c)) : c;
        }
    });
    return out;
}

// Pixels on the way from one color to another (soft edges): 0 = no, else 1 + direction of the change.
constexpr int kDirX[4] = {1, 0, 1, 1}, kDirY[4] = {0, 1, 1, -1};
std::vector<uchar> softPixels(const Map& m)
{
    std::vector<uchar> soft(m.label.size(), 0);
    const int f = std::max(1, int(std::lround(m.unit)));
    rows(m.h, [&](int y) {
        for (int x = 0; x < m.w; ++x) {
            const QRgb p = m.pixel(x, y);
            if (qAlpha(p) < 128)
                continue;
            int best = 24;
            for (int d = 0; d < 4; ++d) {
                const int ax = x - kDirX[d] * f, ay = y - kDirY[d] * f, bx = x + kDirX[d] * f, by = y + kDirY[d] * f;
                if (ax < 0 || bx >= m.w || std::min(ay, by) < 0 || std::max(ay, by) >= m.h)
                    continue;
                const QRgb a = m.pixel(ax, ay), b = m.pixel(bx, by);
                if (qAlpha(a) < 128 || qAlpha(b) < 128)
                    continue;
                const int far = apart(a, b);
                if (far <= best)
                    continue;
                const double r = qRed(b) - qRed(a), g = qGreen(b) - qGreen(a), bl = qBlue(b) - qBlue(a), n = r * r + g * g + bl * bl;
                const double t = ((qRed(p) - qRed(a)) * r + (qGreen(p) - qGreen(a)) * g + (qBlue(p) - qBlue(a)) * bl) / n;
                if (t < 0.06 || t > 0.94)
                    continue;
                const double off = std::max({std::abs(qRed(a) + t * r - qRed(p)), std::abs(qGreen(a) + t * g - qGreen(p)), std::abs(qBlue(a) + t * bl - qBlue(p))});
                if (off > 10 + far * 0.12)
                    continue;
                best = far;
                soft[size_t(y) * size_t(m.w) + size_t(x)] = uchar(1 + d);
            }
        }
    });
    return soft;
}

// How many pixels wide the edges are: 1 in a sharp picture, more in one that was enlarged or is out of focus.
double edgeWidth(const Map& m)
{
    std::array<int, 64> hist{};
    int num = 0;
    const int stepY = std::max(1, m.h / 700);
    for (int y = 0; y < m.h; y += stepY)
        for (int x = 14; x + 15 < m.w; ++x) {
            const int g = apart(m.pixel(x, y), m.pixel(x + 1, y));
            if (g < 10 || g < apart(m.pixel(x - 1, y), m.pixel(x, y)) || g <= apart(m.pixel(x + 1, y), m.pixel(x + 2, y)))
                continue;
            // Outwards on both sides as long as the color keeps changing.
            int a = x, b = x + 1;
            while (x - a < 12 && apart(m.pixel(a - 1, y), m.pixel(b, y)) > apart(m.pixel(a, y), m.pixel(b, y)) + 1)
                --a;
            while (b - x < 13 && apart(m.pixel(a, y), m.pixel(b + 1, y)) > apart(m.pixel(a, y), m.pixel(b, y)) + 1)
                ++b;
            const int far = apart(m.pixel(a, y), m.pixel(b, y));
            if (far < 60)
                continue;
            ++hist[size_t(std::min(63, far * 4 / g))];
            ++num;
        }
    int sum = 0;
    for (size_t i = 0; i < hist.size() && num > 20; ++i)
        if ((sum += hist[i]) * 2 >= num)
            return std::clamp((double(i) + 0.5) / 4 / 1.6, 1.0, 6.0);
    return 1;
}

struct Bin {
    double n = 0, r = 0, g = 0, b = 0;
    Lab lab;
    QRgb color = 0;
};

// The main colors. `count` = 0 finds out how many there are.
std::vector<QRgb> findPalette(const Map& m, const std::vector<uchar>& soft, int count)
{
    std::unordered_map<QRgb, int> exact; // whole colors, to give flat areas their very own color
    std::vector<Bin> cube(32768);
    double total = 0;
    for (int pass = 0; pass < 2 && total < 0.02 * double(m.label.size()); ++pass) {
        // Only real areas; when there are none (a soft or tiny picture), every pixel.
        cube.assign(32768, Bin());
        exact.clear();
        total = 0;
        for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x) {
                const QRgb c = m.pixel(x, y);
                if (qAlpha(c) < 128 || (pass == 0 && soft[size_t(y) * size_t(m.w) + size_t(x)]))
                    continue;
                Bin& b = cube[size_t((qRed(c) >> 3) << 10 | (qGreen(c) >> 3) << 5 | qBlue(c) >> 3)];
                b.n += 1;
                b.r += qRed(c);
                b.g += qGreen(c);
                b.b += qBlue(c);
                total += 1;
                if (exact.size() < 200000 || exact.count(c & 0xffffff))
                    ++exact[c & 0xffffff];
            }
    }
    std::vector<Bin> bins;
    for (Bin& b : cube)
        if (b.n > 0) {
            b.color = qRgb(int(b.r / b.n + 0.5), int(b.g / b.n + 0.5), int(b.b / b.n + 0.5));
            b.lab = toLab(qRed(b.color), qGreen(b.color), qBlue(b.color));
            bins.push_back(b);
        }
    if (bins.empty())
        return {};
    // Start with the most common color, then always the one that is worst off: common and far from all so far.
    const int most = count > 0 ? count : 32;
    std::vector<Lab> centre;
    std::vector<float> gap(bins.size(), 1e9f);
    std::vector<int> owner(bins.size(), 0);
    size_t next = size_t(std::max_element(bins.begin(), bins.end(), [](const Bin& a, const Bin& b) { return a.n < b.n; }) - bins.begin());
    while (int(centre.size()) < most) {
        centre.push_back(bins[next].lab);
        double worst = 0;
        for (size_t i = 0; i < bins.size(); ++i)
            gap[i] = std::min(gap[i], bins[i].lab.dist2(centre.back()));
        // How much a new color there would take over counts, so that a few odd pixels don't get one.
        std::array<double, 4096> around{};
        auto cell = [](QRgb c) { return size_t((qRed(c) >> 4) << 8 | (qGreen(c) >> 4) << 4 | qBlue(c) >> 4); };
        for (size_t i = 0; i < bins.size(); ++i)
            around[cell(bins[i].color)] += bins[i].n;
        for (size_t i = 0; i < bins.size(); ++i) {
            const double n = around[cell(bins[i].color)];
            if (count == 0 && (gap[i] < 12 * 12 || n < std::max(12.0 * m.scale * m.scale, total * 0.0008)))
                continue;
            if (gap[i] < 9)
                continue;
            const double score = std::sqrt(n) * double(gap[i]) + bins[i].n * 1e-6;
            if (score > worst) {
                worst = score;
                next = i;
            }
        }
        if (worst <= 0)
            break;
    }
    for (int round = 0; round < 12; ++round) {
        std::vector<std::array<double, 4>> sum(centre.size(), {0, 0, 0, 0});
        for (size_t i = 0; i < bins.size(); ++i) {
            float d = 1e12f;
            for (size_t k = 0; k < centre.size(); ++k)
                if (const float e = bins[i].lab.dist2(centre[k]); e < d) {
                    d = e;
                    owner[i] = int(k);
                }
            auto& s = sum[size_t(owner[i])];
            s[0] += bins[i].n * double(bins[i].lab.l);
            s[1] += bins[i].n * double(bins[i].lab.a);
            s[2] += bins[i].n * double(bins[i].lab.b);
            s[3] += bins[i].n;
        }
        for (size_t k = 0; k < centre.size(); ++k)
            if (sum[k][3] > 0)
                centre[k] = {float(sum[k][0] / sum[k][3]), float(sum[k][1] / sum[k][3]), float(sum[k][2] / sum[k][3])};
    }
    // Each group's color: the one most of it has, else the average.
    std::vector<std::array<double, 4>> mean(centre.size(), {0, 0, 0, 0});
    std::vector<int> ownerOf(32768, -1);
    for (size_t i = 0; i < bins.size(); ++i) {
        auto& s = mean[size_t(owner[i])];
        s[0] += bins[i].r;
        s[1] += bins[i].g;
        s[2] += bins[i].b;
        s[3] += bins[i].n;
        const QRgb c = bins[i].color;
        ownerOf[size_t((qRed(c) >> 3) << 10 | (qGreen(c) >> 3) << 5 | qBlue(c) >> 3)] = owner[i];
    }
    std::vector<std::pair<int, QRgb>> top(centre.size(), {0, 0});
    for (const auto& [c, n] : exact) {
        const int k = ownerOf[size_t((qRed(c) >> 3) << 10 | (qGreen(c) >> 3) << 5 | qBlue(c) >> 3)];
        if (k >= 0 && (n > top[size_t(k)].first || (n == top[size_t(k)].first && c < top[size_t(k)].second)))
            top[size_t(k)] = {n, c};
    }
    std::vector<std::pair<double, QRgb>> out;
    for (size_t k = 0; k < centre.size(); ++k) {
        const auto& s = mean[k];
        if (s[3] <= 0)
            continue;
        const QRgb avg = qRgb(int(s[0] / s[3] + 0.5), int(s[1] / s[3] + 0.5), int(s[2] / s[3] + 0.5));
        out.push_back({s[3], top[k].first > 0.3 * s[3] ? (top[k].second | 0xff000000) : avg});
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.first > b.first || (a.first == b.first && a.second < b.second); });
    std::vector<QRgb> palette;
    for (const auto& p : out)
        if (std::find(palette.begin(), palette.end(), p.second) == palette.end())
            palette.push_back(p.second);
    return palette;
}

void assignLabels(Map& m, const std::vector<uchar>& soft)
{
    std::vector<Lab> pal;
    for (QRgb c : m.palette)
        pal.push_back(toLab(qRed(c), qGreen(c), qBlue(c)));
    std::vector<short> nearest(64 * 64 * 64);
    rows(64, [&](int r) {
        for (int g = 0; g < 64; ++g)
            for (int b = 0; b < 64; ++b) {
                const Lab c = toLab(r * 4 + 2, g * 4 + 2, b * 4 + 2);
                size_t best = 0;
                for (size_t k = 1; k < pal.size(); ++k)
                    if (c.dist2(pal[k]) < c.dist2(pal[best]))
                        best = k;
                nearest[size_t(r << 12 | g << 6 | b)] = short(best);
            }
    });
    auto plain = [&](int x, int y) {
        const QRgb c = m.pixel(x, y);
        return qAlpha(c) < 128 ? short(kNone) : nearest[size_t((qRed(c) >> 2) << 12 | (qGreen(c) >> 2) << 6 | qBlue(c) >> 2)];
    };
    const int reach = std::max(4, int(std::lround(4 * m.unit)));
    rows(m.h, [&](int y) {
        for (int x = 0; x < m.w; ++x) {
            const size_t i = size_t(y) * size_t(m.w) + size_t(x);
            short k = plain(x, y);
            if (k >= 0 && soft[i]) {
                // Part of a soft edge: it can only be one of the two colors that meet there.
                const int d = soft[i] - 1;
                int side[2] = {kNone, kNone};
                for (int s = 0; s < 2; ++s)
                    for (int t = 1; t <= reach; ++t) {
                        const int sx = x + (s ? t : -t) * kDirX[d], sy = y + (s ? t : -t) * kDirY[d];
                        if (sx < 0 || sy < 0 || sx >= m.w || sy >= m.h)
                            break;
                        if (!soft[size_t(sy) * size_t(m.w) + size_t(sx)]) {
                            side[s] = plain(sx, sy);
                            break;
                        }
                    }
                if (side[0] >= 0 && side[1] >= 0) {
                    // The nearer one along the way between the two (as numbers, the way edges are smoothed).
                    const QRgb a = m.palette[size_t(side[0])], b = m.palette[size_t(side[1])], c = m.pixel(x, y);
                    auto far = [&](QRgb q) {
                        const double r = qRed(q) - qRed(c), g = qGreen(q) - qGreen(c), bl = qBlue(q) - qBlue(c);
                        return r * r + g * g + bl * bl;
                    };
                    k = short(far(a) <= far(b) ? side[0] : side[1]);
                }
            }
            m.label[i] = k;
        }
    });
}

// Colors that are only found as thin rims next to a similar color come from JPEG noise and the like.
bool dropRims(Map& m)
{
    const size_t k = m.palette.size();
    if (k < 3)
        return false;
    std::vector<int> all(k, 0), core(k, 0);
    const int r = std::max(1, int(std::lround(1.2 * m.unit)));
    for (int y = r; y + r < m.h; ++y)
        for (int x = r; x + r < m.w; ++x) {
            const int l = m.at(x, y);
            if (l < 0)
                continue;
            ++all[size_t(l)];
            core[size_t(l)] += m.at(x - r, y) == l && m.at(x + r, y) == l && m.at(x, y - r) == l && m.at(x, y + r) == l;
        }
    std::vector<Lab> lab;
    for (QRgb c : m.palette)
        lab.push_back(toLab(qRed(c), qGreen(c), qBlue(c)));
    std::vector<QRgb> keep;
    for (size_t i = 0; i < k; ++i) {
        bool rim = false;
        for (size_t j = 0; j < k && core[i] < 0.12 * all[i]; ++j)
            rim |= j != i && all[j] > all[i] * 3 && lab[i].dist2(lab[j]) < 32 * 32;
        if (!rim)
            keep.push_back(m.palette[i]);
    }
    if (keep.size() == k)
        return false;
    m.palette = keep;
    return true;
}

// Where two colors meet, their mixture can look like a third color. Such rims are thin, lie between two different
// colors and aren't really of their own color: they are shared out between the two.
void dissolveRims(Map& m)
{
    const int w = m.w, h = m.h, r = std::max(1, int(std::lround(1.5 * m.unit)));
    std::vector<uchar> seen(m.label.size(), 0);
    std::vector<int> area;
    std::unordered_map<int, int> touch;
    std::vector<int> off;
    for (size_t start = 0; start < seen.size(); ++start) {
        if (seen[start] || m.label[start] < 0)
            continue;
        const short k = m.label[start];
        const QRgb own = m.palette[size_t(k)];
        area.assign(1, int(start));
        seen[start] = 1;
        touch.clear();
        off.clear();
        int border = 0, thick = 0;
        for (size_t at = 0; at < area.size(); ++at) { // (grows while it runs)
            const int i = area[at], x = i % w, y = i / w;
            thick += m.at(x - r, y) == k && m.at(x + r, y) == k && m.at(x, y - r) == k && m.at(x, y + r) == k;
            off.push_back(apart(m.pixel(x, y), own));
            for (const int j : {x > 0 ? i - 1 : -1, x + 1 < w ? i + 1 : -1, y > 0 ? i - w : -1, y + 1 < h ? i + w : -1}) {
                if (j < 0)
                    continue;
                if (m.label[size_t(j)] != k) {
                    ++touch[m.label[size_t(j)]];
                    ++border;
                } else if (!seen[size_t(j)]) {
                    seen[size_t(j)] = 1;
                    area.push_back(j);
                }
            }
        }
        if (thick * 12 > int(area.size()) || touch.size() < 2)
            continue;
        std::nth_element(off.begin(), off.begin() + std::ptrdiff_t(off.size() / 3), off.end());
        if (off[off.size() / 3] < 14)
            continue;
        std::pair<int, int> one{0, 0}, two{0, 0};
        for (const auto& t : touch) {
            const std::pair<int, int> e{t.second, t.first};
            if (e > one) {
                two = one;
                one = e;
            } else if (e > two) {
                two = e;
            }
        }
        if (two.first * 5 < border || one.second < 0 || two.second < 0)
            continue;
        const QRgb a = m.palette[size_t(one.second)], b = m.palette[size_t(two.second)];
        for (int i : area) {
            const QRgb c = m.pixel(i % w, i / w);
            auto far = [&](QRgb q) {
                const int dr = qRed(q) - qRed(c), dg = qGreen(q) - qGreen(c), db = qBlue(q) - qBlue(c);
                return dr * dr + dg * dg + db * db;
            };
            m.label[size_t(i)] = short(far(a) <= far(b) ? one.second : two.second);
        }
    }
}

// Gives areas with fewer than `least` pixels to the neighbor they touch most.
void removeSpecks(Map& m, int least, const Stopper& stop)
{
    if (least <= 1)
        return;
    const size_t n = m.label.size();
    std::vector<uchar> seen(n, 0);
    std::vector<std::pair<int, int>> small; // size, first pixel
    std::vector<int> stack, area;
    const int w = m.w, h = m.h;
    // Collects the area at `start`; stops when it is too big to matter.
    auto collect = [&](int start, std::vector<uchar>* mark, int limit) {
        area.clear();
        stack.assign(1, start);
        const short k = m.label[size_t(start)];
        (*mark)[size_t(start)] = 1;
        while (!stack.empty()) {
            const int i = stack.back();
            stack.pop_back();
            if (int(area.size()) <= limit)
                area.push_back(i);
            const int x = i % w, y = i / w;
            for (const int j : {x > 0 ? i - 1 : -1, x + 1 < w ? i + 1 : -1, y > 0 ? i - w : -1, y + 1 < h ? i + w : -1})
                if (j >= 0 && !(*mark)[size_t(j)] && m.label[size_t(j)] == k) {
                    (*mark)[size_t(j)] = 1;
                    stack.push_back(j);
                }
        }
    };
    for (size_t i = 0; i < n; ++i)
        if (!seen[i]) {
            collect(int(i), &seen, least);
            if (int(area.size()) < least)
                small.push_back({int(area.size()), int(i)});
        }
    stop.check();
    std::sort(small.begin(), small.end());
    std::vector<uchar> mark(n, 0);
    std::unordered_map<int, int> touch;
    int count = 0;
    for (const auto& s : small) {
        if ((++count & 4095) == 0)
            stop.check();
        // (It may have grown since: earlier ones were added to it.) Only as far as needed, with the marks taken back.
        area.clear();
        stack.assign(1, s.second);
        const short k = m.label[size_t(s.second)];
        mark[size_t(s.second)] = 1;
        area.push_back(s.second);
        bool big = false;
        touch.clear();
        while (!stack.empty() && !big) {
            const int i = stack.back();
            stack.pop_back();
            const int x = i % w, y = i / w;
            for (const int j : {x > 0 ? i - 1 : -1, x + 1 < w ? i + 1 : -1, y > 0 ? i - w : -1, y + 1 < h ? i + w : -1}) {
                if (j < 0)
                    continue;
                if (m.label[size_t(j)] != k) {
                    ++touch[m.label[size_t(j)]];
                } else if (!mark[size_t(j)]) {
                    mark[size_t(j)] = 1;
                    stack.push_back(j);
                    area.push_back(j);
                    if (int(area.size()) >= least) {
                        big = true;
                        break;
                    }
                }
            }
        }
        for (int i : area)
            mark[size_t(i)] = 0;
        if (big || touch.empty())
            continue;
        std::pair<int, int> best{-1, 0};
        for (const auto& t : touch)
            best = std::max(best, {t.second, t.first});
        for (int i : area)
            m.label[size_t(i)] = short(best.second);
    }
}

void leaveOutBackground(Map& m, int how)
{
    if (how == Options::Keep)
        return;
    std::vector<int> count(m.palette.size() + 1, 0);
    std::vector<int> edge;
    for (int x = 0; x < m.w; ++x)
        for (int y : {0, m.h - 1})
            edge.push_back(y * m.w + x);
    for (int y = 0; y < m.h; ++y)
        for (int x : {0, m.w - 1})
            edge.push_back(y * m.w + x);
    for (int i : edge)
        ++count[size_t(m.label[size_t(i)] + 1)];
    const int back = int(std::max_element(count.begin(), count.end()) - count.begin()) - 1;
    if (back < 0)
        return; // the picture is see-through there already
    if (how == Options::LeaveOutEverywhere) {
        std::replace(m.label.begin(), m.label.end(), short(back), short(kNone));
        return;
    }
    std::vector<int> stack;
    auto take = [&](int i) {
        if (m.label[size_t(i)] == back) {
            m.label[size_t(i)] = short(kNone);
            stack.push_back(i);
        }
    };
    for (int i : edge)
        take(i);
    while (!stack.empty()) {
        const int i = stack.back(), x = i % m.w, y = i / m.w;
        stack.pop_back();
        if (x > 0)
            take(i - 1);
        if (x + 1 < m.w)
            take(i + 1);
        if (y > 0)
            take(i - m.w);
        if (y + 1 < m.h)
            take(i + m.w);
    }
}

// ================================================================== fitting curves

struct Curve {
    QPointF a, c1, c2, b;
    bool line = false;
    Curve reversed() const { return {b, c2, c1, a, line}; }
    QPointF at(double t) const
    {
        const double u = 1 - t;
        return a * (u * u * u) + c1 * (3 * u * u * t) + c2 * (3 * u * t * t) + b * (t * t * t);
    }
};
using Curves = std::vector<Curve>;

struct Fit {
    double tolerance = 0.5;  // how far a curve may be off (pixels of the working picture)
    double corner = 0.8;     // turns sharper than this (radians) are corners
    double skip = 0.8, near_ = 2.8, far_ = 5; // the stretches before and after a point that are compared there
    bool regular = true;
    bool closedMayBeEllipse = true;
    bool stairs = false;     // the outline comes from whole pixels
    double unitSize = 1;     // one pixel of the original picture
};

// Middle and direction of the points i..j (the direction goes from i to j); `rms` = how far they are off that line.
struct Line {
    QPointF mid, dir;
    double rms = 0;
};

struct Sums {
    std::vector<std::array<double, 5>> s; // x, y, xx, xy, yy up to a point
    explicit Sums(const Points& p) : s(p.size() + 1, {0, 0, 0, 0, 0})
    {
        for (size_t i = 0; i < p.size(); ++i) {
            const double x = p[i].x() - p[0].x(), y = p[i].y() - p[0].y();
            const auto& o = s[i];
            s[i + 1] = {o[0] + x, o[1] + y, o[2] + x * x, o[3] + x * y, o[4] + y * y};
        }
    }
};

Line lineThrough(const Points& p, const Sums& sums, int i, int j)
{
    const auto &a = sums.s[size_t(i)], &b = sums.s[size_t(j) + 1];
    const double n = j - i + 1, mx = (b[0] - a[0]) / n, my = (b[1] - a[1]) / n;
    const double xx = (b[2] - a[2]) / n - mx * mx, xy = (b[3] - a[3]) / n - mx * my, yy = (b[4] - a[4]) / n - my * my;
    const double angle = 0.5 * std::atan2(2 * xy, xx - yy);
    Line l;
    l.mid = QPointF(mx, my) + p[0];
    l.dir = QPointF(std::cos(angle), std::sin(angle));
    if (dot(l.dir, p[size_t(j)] - p[size_t(i)]) < 0)
        l.dir = -l.dir;
    const double small = (xx + yy) / 2 - std::sqrt((xx - yy) * (xx - yy) / 4 + xy * xy);
    l.rms = std::sqrt(std::max(0.0, small));
    return l;
}

// The curve from p[i] to p[j]. Directions at the ends are kept when given (null = whatever fits best).
Curve fitCurve(const Points& p, const std::vector<double>& u, int i, int j, const QPointF* t0, const QPointF* t1)
{
    Curve c{p[size_t(i)], {}, {}, p[size_t(j)], false};
    // Unknowns: how far each handle goes along its direction, or both its coordinates.
    const int n0 = t0 ? 1 : 2, n1 = t1 ? 1 : 2, n = n0 + n1;
    double A[4][5] = {};
    for (int k = i; k <= j; ++k) {
        const double t = u[size_t(k - i)], v = 1 - t, b0 = v * v * v, b1 = 3 * v * v * t, b2 = 3 * v * t * t, b3 = t * t * t;
        const QPointF rest = p[size_t(k)] - c.a * (b0 + b1) - c.b * (b2 + b3);
        for (int axis = 0; axis < 2; ++axis) {
            double row[4] = {};
            if (t0)
                row[0] = b1 * (axis ? t0->y() : t0->x());
            else
                row[axis] = b1;
            if (t1)
                row[n0] = b2 * (axis ? t1->y() : t1->x());
            else
                row[n0 + axis] = b2;
            const double y = axis ? rest.y() : rest.x();
            for (int r = 0; r < n; ++r) {
                for (int q = 0; q < n; ++q)
                    A[r][q] += row[r] * row[q];
                A[r][4] += row[r] * y;
            }
        }
    }
    const double chord = len(c.b - c.a);
    bool ok = true;
    for (int r = 0; r < n; ++r)
        A[r][r] += 1e-9 * (A[r][r] + 1e-9);
    for (int r = 0; r < n && ok; ++r) {
        int best = r;
        for (int q = r + 1; q < n; ++q)
            if (std::abs(A[q][r]) > std::abs(A[best][r]))
                best = q;
        if (std::abs(A[best][r]) < 1e-12) {
            ok = false;
            break;
        }
        std::swap(A[r], A[best]);
        for (int q = 0; q < n; ++q)
            if (q != r) {
                const double k = A[q][r] / A[r][r];
                for (int z = r; z < 5; ++z)
                    A[q][z] -= k * A[r][z];
            }
    }
    double length = 0;
    for (int k = i; k < j; ++k)
        length += len(p[size_t(k) + 1] - p[size_t(k)]);
    if (ok) {
        double x[4] = {};
        for (int r = 0; r < n; ++r)
            x[r] = A[r][4] / A[r][r];
        const QPointF h0 = t0 ? *t0 * x[0] : QPointF(x[0], x[1]);
        const QPointF h1 = t1 ? *t1 * x[n0] : QPointF(x[n0], x[n0 + 1]);
        const bool forward = (!t0 || x[0] > 0.01 * chord) && (!t1 || x[n0] > 0.01 * chord);
        if (forward && len(h0) < 0.8 * length && len(h1) < 0.8 * length) {
            c.c1 = c.a + h0;
            c.c2 = c.b + h1;
            return c;
        }
    }
    const QPointF d = unit(c.b - c.a);
    c.c1 = c.a + (t0 ? *t0 : d) * (length / 3);
    c.c2 = c.b + (t1 ? *t1 : -d) * (length / 3);
    return c;
}

double worstOf(const Curve& c, const Points& p, const std::vector<double>& u, int i, int j, int* where)
{
    double worst = 0;
    *where = (i + j) / 2;
    for (int k = i + 1; k < j; ++k) {
        const double d = len(c.at(u[size_t(k - i)]) - p[size_t(k)]);
        if (d > worst) {
            worst = d;
            *where = k;
        }
    }
    return worst;
}

// Direction of the outline at a point inside a smooth stretch.
QPointF directionAt(const Points& p, const Sums& sums, int k, int lo, int hi, double span)
{
    int a = k, b = k;
    while (a > lo && len(p[size_t(a)] - p[size_t(k)]) < span)
        --a;
    while (b < hi && len(p[size_t(b)] - p[size_t(k)]) < span)
        ++b;
    const int n = std::min(k - a, b - k); // the same on both sides, or a curve pulls it to one
    if (n < 1)
        return unit(p[size_t(std::min(hi, k + 1))] - p[size_t(std::max(lo, k - 1))]);
    return lineThrough(p, sums, k - n, k + n).dir;
}

void fitSmooth(const Points& p, const Sums& sums, int i, int j, const QPointF* t0, const QPointF* t1, const Fit& f, Curves* out, int depth = 0)
{
    const QPointF a = p[size_t(i)], b = p[size_t(j)];
    if (j - i < 2) {
        const double third = len(b - a) / 3;
        if (t0 || t1)
            out->push_back({a, a + (t0 ? *t0 : unit(b - a)) * third, b + (t1 ? *t1 : unit(a - b)) * third, b, false});
        else
            out->push_back({a, a, b, b, true});
        return;
    }
    std::vector<double> u(size_t(j - i) + 1, 0);
    for (int k = i + 1; k <= j; ++k)
        u[size_t(k - i)] = u[size_t(k - i) - 1] + len(p[size_t(k)] - p[size_t(k) - 1]);
    const double total = std::max(1e-9, u.back());
    for (double& v : u)
        v /= total;
    int where = (i + j) / 2;
    Curve c, good;
    bool fine = false;
    double off = 1e9;
    for (int round = 0; round < 6; ++round) {
        c = fitCurve(p, u, i, j, t0, t1);
        const double now = worstOf(c, p, u, i, j, &where);
        if (now <= f.tolerance && (round >= 3 || now < f.tolerance * 0.4)) {
            out->push_back(c);
            return;
        }
        if (now <= f.tolerance && now < off) {
            good = c;
            fine = true;
        }
        if (now > f.tolerance * 5 || now > off * 0.97)
            break;
        off = now;
        // Better places on the curve for the points (one Newton step each).
        for (int k = i + 1; k < j; ++k) {
            double& t = u[size_t(k - i)];
            const double v = 1 - t;
            const QPointF d1 = ((c.c1 - c.a) * (v * v) + (c.c2 - c.c1) * (2 * v * t) + (c.b - c.c2) * (t * t)) * 3;
            const QPointF d2 = ((c.c2 - c.c1 * 2 + c.a) * v + (c.b - c.c2 * 2 + c.c1) * t) * 6;
            const QPointF e = c.at(t) - p[size_t(k)];
            const double den = dot(d1, d1) + dot(e, d2);
            if (std::abs(den) > 1e-9)
                t = std::clamp(t - dot(e, d1) / den, 0.0, 1.0);
        }
        for (size_t k = 1; k < u.size(); ++k)
            u[k] = std::max(u[k], u[k - 1]);
    }
    if (fine) {
        out->push_back(good);
        return;
    }
    if (depth > 40) {
        out->push_back({a, a, b, b, true});
        return;
    }
    // Not too close to an end: that gives stubby curves.
    const int margin = std::min((j - i) / 4, 6);
    where = std::clamp(where, i + std::max(1, margin), j - std::max(1, margin));
    const QPointF dir = directionAt(p, sums, where, i, j, f.near_ * 1.3), back = -dir;
    fitSmooth(p, sums, i, where, t0, &back, f, out, depth + 1);
    fitSmooth(p, sums, where, j, &dir, t1, f, out, depth + 1);
}

struct Straight {
    int i, j;
    Line line;
};

// Long straight stretches of an outline (not flat pieces of a big curve).
std::vector<Straight> straights(const Points& p, const Sums& sums, const Fit& f)
{
    std::vector<Straight> out;
    const int n = int(p.size());
    const double flat = f.stairs ? 0.36 : 0.12 * std::sqrt(f.unitSize) + 0.08 * f.tolerance, least = f.stairs ? 12 : std::max(9.0, 7 * f.unitSize);
    for (int i = 0; i + 5 < n;) {
        int step = 4, j = i + 4;
        if (lineThrough(p, sums, i, j).rms > flat) {
            ++i;
            continue;
        }
        while (step > 0) {
            if (j + step < n && lineThrough(p, sums, i, j + step).rms <= flat) {
                j += step;
                step *= 2;
            } else {
                step /= 2;
            }
        }
        // The ends may already belong to a curve: measure on the middle and cut off what leaves that line.
        const int cut = (j - i) / 8;
        const Line l = lineThrough(p, sums, i + cut, j - cut);
        const QPointF side(-l.dir.y(), l.dir.x());
        auto off = [&](int k) { return dot(p[size_t(k)] - l.mid, side); };
        int a = i, b = j;
        while (a < b && std::abs(off(a)) > flat * 1.6)
            ++a;
        while (b > a && std::abs(off(b)) > flat * 1.6)
            --b;
        bool good = b - a >= 4 && len(p[size_t(b)] - p[size_t(a)]) >= least;
        if (good) {
            // A curve bulges: its middle is on the other side than its ends.
            double part[3] = {}, num[3] = {};
            for (int k = a; k <= b; ++k) {
                const int third = std::min(2, (k - a) * 3 / (b - a + 1));
                part[third] += off(k);
                ++num[third];
            }
            const double bulge = part[1] / num[1] - (part[0] / num[0] + part[2] / num[2]) / 2;
            good = std::abs(bulge) < flat * (f.stairs ? 0.55 : 0.25);
        }
        if (good) {
            out.push_back({a, b, l});
            i = b + 1;
        } else {
            i += std::max(1, (j - i) / 3);
        }
    }
    return out;
}

// An open stretch without corners. Its two end points stay where they are.
void fitStretch(const Points& p, const QPointF* t0, const QPointF* t1, const Fit& f, Curves* out)
{
    const int n = int(p.size());
    if (n < 2)
        return;
    const QPointF a = p.front(), b = p.back();
    double worst = 0, sum = 0;
    const QPointF d = unit(b - a), side(-d.y(), d.x());
    for (int k = 1; k + 1 < n; ++k) {
        const double off = dot(p[size_t(k)] - a, side);
        worst = std::max(worst, std::abs(off));
        sum += off;
    }
    const double mean = n > 2 ? std::abs(sum) / (n - 2) : 0;
    // One straight line? (A shallow curve isn't one: its points are all on the same side.)
    const double loose = std::min(f.tolerance, 0.7 * f.unitSize);
    if (n == 2 || (!t0 && !t1 && len(b - a) > 1e-6 && worst < loose + 0.15 && (mean < 0.3 * loose || len(b - a) < 6 * f.unitSize))) {
        out->push_back({a, a, b, b, true});
        return;
    }
    const Sums sums(p);
    std::vector<Straight> lines;
    if (f.regular)
        lines = straights(p, sums, f);
    if (lines.empty()) {
        fitSmooth(p, sums, 0, n - 1, t0, t1, f, out);
        return;
    }
    Points q = p;
    for (const Straight& s : lines)
        for (int k : {s.i, s.j})
            if (k != 0 && k != n - 1)
                q[size_t(k)] = s.line.mid + s.line.dir * dot(p[size_t(k)] - s.line.mid, s.line.dir);
    int at = 0;
    QPointF now = t0 ? *t0 : QPointF();
    bool has = t0 != nullptr;
    for (const Straight& s : lines) {
        const int from = s.i <= 2 ? 0 : s.i, to = s.j >= n - 3 ? n - 1 : s.j;
        const QPointF dir = unit(q[size_t(to)] - q[size_t(from)]), back = -dir;
        if (from > at)
            fitSmooth(q, sums, at, from, has ? &now : nullptr, &back, f, out);
        out->push_back({q[size_t(from)], q[size_t(from)], q[size_t(to)], q[size_t(to)], true});
        at = to;
        now = dir;
        has = true;
    }
    if (at < n - 1)
        fitSmooth(q, sums, at, n - 1, &now, t1, f, out);
}

// Corners of an outline, with the exact place where its two sides meet.
struct Corner {
    int from, to; // the points that belong to it (usually one)
    QPointF at;
};
std::vector<Corner> findCorners(const Points& p, bool closed, const Fit& f)
{
    const int n = int(p.size());
    std::vector<Corner> out;
    if (n < 5)
        return out;
    std::vector<double> along(size_t(n) + 1, 0); // length up to a point
    for (int i = 0; i < n; ++i)
        along[size_t(i) + 1] = along[size_t(i)] + len(p[size_t((i + 1) % n)] - p[size_t(i)]);
    const double total = closed ? along[size_t(n)] : along[size_t(n) - 1];
    const double most = closed ? total / 5 : total;
    const double farW = std::min(f.far_, most), nearW = std::min(f.near_, most * 0.7);
    // The line through the points between `from` and `to` (length) before or after point i.
    auto sideLine = [&](int i, int step, double from, double to, Line* l) {
        double sx = 0, sy = 0, xx = 0, xy = 0, yy = 0, num = 0;
        QPointF first, last;
        const QPointF o = p[size_t(i)];
        double s = 0;
        int k = i;
        for (int guard = 0; guard < n; ++guard) {
            int next = k + step;
            if (closed)
                next = (next + n) % n;
            else if (next < 0 || next >= n)
                break;
            s += len(p[size_t(next)] - p[size_t(k)]);
            k = next;
            if (s > to && num >= 2)
                break;
            if (s < from)
                continue;
            const QPointF q = p[size_t(k)] - o;
            if (num == 0)
                first = q;
            last = q;
            sx += q.x();
            sy += q.y();
            xx += q.x() * q.x();
            xy += q.x() * q.y();
            yy += q.y() * q.y();
            ++num;
            if (s > to)
                break;
        }
        if (num < 2)
            return false;
        const double mx = sx / num, my = sy / num;
        const double angle = 0.5 * std::atan2(2 * (xy / num - mx * my), xx / num - mx * mx - (yy / num - my * my));
        l->mid = o + QPointF(mx, my);
        l->dir = QPointF(std::cos(angle), std::sin(angle));
        if (dot(l->dir, last - first) < 0)
            l->dir = -l->dir;
        const double vx = xx / num - mx * mx, vy = yy / num - my * my, vxy = xy / num - mx * my;
        l->rms = std::sqrt(std::max(0.0, (vx + vy) / 2 - std::sqrt((vx - vy) * (vx - vy) / 4 + vxy * vxy)));
        return true;
    };
    std::vector<double> sharp(size_t(n), 0);
    for (int i = closed ? 0 : 1; i < (closed ? n : n - 1); ++i) {
        // Not right beside the end of an open stretch.
        if (!closed && std::min(along[size_t(i)], total - along[size_t(i)]) < f.skip + f.unitSize)
            continue;
        Line b1, a1, b2, a2;
        if (!sideLine(i, -1, f.skip, nearW, &b1) || !sideLine(i, 1, f.skip, nearW, &a1) || !sideLine(i, -1, f.skip, farW, &b2) || !sideLine(i, 1, f.skip, farW, &a2))
            continue;
        auto turn = [](const Line& b, const Line& a) { return std::acos(std::clamp(dot(-b.dir, a.dir), -1.0, 1.0)); };
        const double close = turn(b1, a1), wide = turn(b2, a2);
        // A corner turns at once; on a curve the turn grows with the length that is looked at.
        if (close > f.corner && wide > f.corner && close > 0.68 * wide)
            sharp[size_t(i)] = close + wide;
    }
    std::vector<int> order;
    for (int i = 0; i < n; ++i)
        if (sharp[size_t(i)] > 0)
            order.push_back(i);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return sharp[size_t(a)] > sharp[size_t(b)]; });
    std::vector<int> chosen;
    for (int i : order) {
        const bool taken = std::any_of(chosen.begin(), chosen.end(), [&](int c) {
            double d = std::abs(along[size_t(c)] - along[size_t(i)]);
            if (closed)
                d = std::min(d, total - d);
            return d < f.skip + 1.6 * f.unitSize;
        });
        if (!taken)
            chosen.push_back(i);
    }
    std::sort(chosen.begin(), chosen.end());
    // The exact places: where the sides meet. A side is only looked at as far as the next corner.
    struct Sides {
        Line in, out;
        bool hasIn = false, hasOut = false;
    };
    const int count = int(chosen.size());
    std::vector<Sides> sides(chosen.size());
    auto gapAfter = [&](int c) { // length to the next corner
        if (c + 1 < count)
            return along[size_t(chosen[size_t(c) + 1])] - along[size_t(chosen[size_t(c)])];
        return closed ? total - along[size_t(chosen[size_t(c)])] + along[size_t(chosen[0])] : 1e9;
    };
    for (int c = 0; c < count; ++c) {
        const int i = chosen[size_t(c)];
        const bool first = c == 0 && !closed;
        const int prev = chosen[size_t((c + count - 1) % count)], next = chosen[size_t((c + 1) % count)];
        const double gapIn = first ? 1e9 : gapAfter((c + count - 1) % count), gapOut = gapAfter(c);
        auto side = [&](int step, double gap, int other, Line* l) {
            // As long as it is straight: the longer, the more exact.
            const double flat = f.stairs ? 0.33 : 0.09 * f.unitSize;
            for (double to = std::min({farW * 4, gap - f.skip, most * 2}); to > f.skip + 1.5; to *= 0.7)
                if (sideLine(i, step, f.skip, to, l) && (l->rms < flat || to < nearW))
                    return true;
            if (gap > 1e8 || other == i)
                return false;
            const QPointF d = p[size_t(other)] - p[size_t(i)]; // too short: from corner to corner
            *l = {p[size_t(i)] + d / 2, unit(d), 0};
            return len(d) > 1e-6;
        };
        sides[size_t(c)].hasIn = side(-1, gapIn, prev, &sides[size_t(c)].in);
        sides[size_t(c)].hasOut = side(1, gapOut, next, &sides[size_t(c)].out);
    }
    auto meet = [&](const Line& b, const Line& a, const QPointF& near, double most_, QPointF* at) {
        const double k = cross(b.dir, a.dir);
        if (std::abs(k) < 0.15)
            return false;
        const QPointF q = b.mid + b.dir * (cross(a.mid - b.mid, a.dir) / k);
        // In front of both sides, not behind them.
        if (dot(q - b.mid, b.dir) > 0 || dot(q - a.mid, a.dir) > 0 || len(q - near) > most_)
            return false;
        *at = q;
        return true;
    };
    // The outline is worn off beside a corner. Those points belong to it, up to where the outline is on its side again.
    auto worn = [&](int i, int step, const Line& l, double gap) {
        double gone = 0;
        const double limit = std::min(3.0 * f.unitSize, gap / 3);
        for (int k = i;;) {
            int next = k + step;
            if (closed)
                next = (next + n) % n;
            else if (next < 1 || next > n - 2)
                return k;
            gone += len(p[size_t(next)] - p[size_t(k)]);
            if (gone > limit || std::abs(cross(p[size_t(k)] - l.mid, l.dir)) < 0.1 * f.unitSize)
                return k;
            k = next;
        }
    };
    for (int c = 0; c < count; ++c) {
        const int i = chosen[size_t(c)];
        const Sides& s = sides[size_t(c)];
        const double gapIn = c == 0 && !closed ? 1e9 : gapAfter((c + count - 1) % count);
        // The worn tip of a sharp corner looks like two corners: they are one where its long sides meet.
        if (c + 1 < count && gapAfter(c) < 3.2 * f.unitSize + 0.6 && s.hasIn && sides[size_t(c) + 1].hasOut) {
            const QPointF mid = (p[size_t(i)] + p[size_t(chosen[size_t(c) + 1])]) / 2;
            QPointF at;
            if (dot(-s.in.dir, sides[size_t(c) + 1].out.dir) < 0.2 && meet(s.in, sides[size_t(c) + 1].out, mid, 3.5 * f.unitSize + 0.6, &at)) {
                out.push_back({worn(i, -1, s.in, gapIn), worn(chosen[size_t(c) + 1], 1, sides[size_t(c) + 1].out, gapAfter(c + 1)), at});
                ++c;
                continue;
            }
        }
        Corner k{i, i, p[size_t(i)]};
        if (s.hasIn && s.hasOut) {
            const double inner = kPi - std::acos(std::clamp(dot(-s.in.dir, s.out.dir), -1.0, 1.0));
            if (meet(s.in, s.out, k.at, std::min(2.6, 0.75 / std::max(0.25, std::sin(inner / 2))) * f.unitSize + 0.6, &k.at)) {
                k.from = worn(i, -1, s.in, gapIn);
                k.to = worn(i, 1, s.out, gapAfter(c));
            }
        }
        out.push_back(k);
    }
    return out;
}

// An open stretch that may have corners; the ends stay where they are.
void fitOpen(const Points& p, const Fit& f, Curves* out)
{
    const std::vector<Corner> corners = findCorners(p, false, f);
    Points part;
    size_t from = 0;
    QPointF start = p.front();
    for (size_t c = 0; c <= corners.size(); ++c) {
        const bool last = c == corners.size();
        const size_t to = last ? p.size() - 1 : size_t(corners[c].from);
        const QPointF end = last ? p.back() : corners[c].at;
        part.assign(1, start);
        for (size_t k = from + 1; k < to; ++k)
            if ((from == 0 || len(p[k] - p[from]) > f.skip) && (last || len(p[k] - p[to]) > f.skip))
                part.push_back(p[k]);
        part.push_back(end);
        fitStretch(part, nullptr, nullptr, f, out);
        from = last ? to : size_t(corners[c].to);
        start = end;
    }
}

double areaOf(const Points& p)
{
    double a = 0;
    for (size_t i = 0; i < p.size(); ++i)
        a += cross(p[i] - p[0], p[(i + 1) % p.size()] - p[0]);
    return a / 2;
}

// A closed outline that is a circle or an ellipse.
bool asEllipse(const Points& p, const Fit& f, Curves* out)
{
    double A = 0, cx = 0, cy = 0, xx = 0, xy = 0, yy = 0;
    const QPointF o = p[0];
    for (size_t i = 0; i < p.size(); ++i) {
        const QPointF a = p[i] - o, b = p[(i + 1) % p.size()] - o;
        const double k = cross(a, b);
        A += k / 2;
        cx += (a.x() + b.x()) * k / 6;
        cy += (a.y() + b.y()) * k / 6;
        xx += (a.x() * a.x() + a.x() * b.x() + b.x() * b.x()) * k / 12;
        yy += (a.y() * a.y() + a.y() * b.y() + b.y() * b.y()) * k / 12;
        xy += (a.x() * b.y() + 2 * a.x() * a.y() + 2 * b.x() * b.y() + b.x() * a.y()) * k / 24;
    }
    if (std::abs(A) < 3)
        return false;
    cx /= A;
    cy /= A;
    xx = xx / A - cx * cx;
    yy = yy / A - cy * cy;
    xy = xy / A - cx * cy;
    double angle = 0.5 * std::atan2(2 * xy, xx - yy);
    const double mid = (xx + yy) / 2, dif = std::sqrt((xx - yy) * (xx - yy) / 4 + xy * xy);
    double ra = 2 * std::sqrt(std::max(0.0, mid + dif)), rb = 2 * std::sqrt(std::max(0.0, mid - dif));
    if (rb < 1)
        return false;
    if (ra - rb < std::max(0.35 * f.unitSize, 0.012 * ra)) {
        ra = rb = std::sqrt(ra * rb);
        angle = 0;
    } else if (std::abs(std::remainder(angle, kPi / 2)) < 0.03) {
        angle = std::round(angle / (kPi / 2)) * kPi / 2;
    }
    const QPointF c = o + QPointF(cx, cy), ex(std::cos(angle), std::sin(angle)), ey(-std::sin(angle), std::cos(angle));
    const double allowed = f.stairs ? 0.8 : std::min(std::max(0.33 * f.unitSize, 0.55 * f.tolerance), 0.16 * rb + 0.15);
    for (const QPointF& q : p) {
        const double x = dot(q - c, ex) / ra, y = dot(q - c, ey) / rb, r = std::hypot(x, y);
        if (r < 1e-6 || std::abs(1 - 1 / r) * len(q - c) > allowed)
            return false;
    }
    const double k = 0.5522847498;
    auto at = [&](double x, double y) { return c + ex * (x * ra) + ey * (y * rb); };
    const double s = areaOf(p) > 0 ? 1 : -1;
    const double x[4] = {1, 0, -1, 0}, y[4] = {0, s, 0, -s};
    for (int i = 0; i < 4; ++i) {
        const int j = (i + 1) % 4;
        out->push_back({at(x[i], y[i]), at(x[i] + k * x[j], y[i] + k * y[j]), at(x[j] + k * x[i], y[j] + k * y[i]), at(x[j], y[j]), false});
    }
    return true;
}

// A closed outline without fixed points.
Curves fitClosed(Points p, const Fit& f)
{
    Curves out;
    if (p.size() < 3)
        return out;
    // The same result whichever side it is seen from (areas that lie side by side share it).
    const bool turned = areaOf(p) < 0;
    if (turned)
        std::reverse(p.begin(), p.end());
    std::rotate(p.begin(), std::min_element(p.begin(), p.end(), before), p.end());
    if (!(f.regular && asEllipse(p, f, &out))) {
        const std::vector<Corner> corners = findCorners(p, true, f);
        if (!corners.empty()) {
            const size_t n = p.size();
            for (size_t c = 0; c < corners.size(); ++c) {
                const Corner &a = corners[c], &b = corners[(c + 1) % corners.size()];
                size_t count = (size_t(b.from) + n - size_t(a.to)) % n;
                if (count == 0)
                    count = n;
                Points part{a.at};
                for (size_t k = 1; k < count; ++k) {
                    const QPointF q = p[(size_t(a.to) + k) % n];
                    if (len(q - p[size_t(a.to)]) > f.skip && len(q - p[size_t(b.from)]) > f.skip)
                        part.push_back(q);
                }
                part.push_back(b.at);
                if (part.size() == 2 && len(part[0] - part[1]) < 1e-9)
                    continue;
                fitStretch(part, nullptr, nullptr, f, &out);
            }
        } else {
            // Start in the middle of a straight stretch when there is one, so that it isn't cut in two.
            const Points ring = p;
            if (f.regular) {
                const std::vector<Straight> s = straights(ring, Sums(ring), f);
                if (!s.empty()) {
                    const auto longest = std::max_element(s.begin(), s.end(), [](const Straight& a, const Straight& b) { return a.j - a.i < b.j - b.i; });
                    std::rotate(p.begin(), p.begin() + longest->i, p.end());
                }
            }
            const size_t n = p.size();
            // The direction at the seam, from both of its sides.
            Points around;
            const int reach = int(std::min<size_t>(12, n / 4));
            for (int k = -reach; k <= reach; ++k)
                around.push_back(p[size_t((k + int(n)) % int(n))]);
            const QPointF dir = directionAt(around, Sums(around), reach, 0, 2 * reach, f.near_ * 1.3), back = -dir;
            p.push_back(p.front());
            fitStretch(p, &dir, &back, f, &out);
        }
    }
    if (turned) {
        std::reverse(out.begin(), out.end());
        for (Curve& c : out)
            c = c.reversed();
    }
    return out;
}

SubPath toSubPath(const Curves& curves, bool closed, double scale)
{
    SubPath s;
    s.closed = closed;
    s.op = closed ? 3 : 0; // holes cut out ("exclude", as for letters)
    if (curves.empty())
        return s;
    const size_t n = curves.size();
    for (size_t i = 0; i < n + (closed ? 0 : 1); ++i) {
        PathPoint pt;
        const Curve* next = i < n ? &curves[i] : nullptr;
        const Curve* prev = i > 0 ? &curves[i - 1] : closed ? &curves[n - 1] : nullptr;
        pt.p = (next ? next->a : prev->b) / scale;
        pt.out = next && !next->line ? next->c1 / scale : pt.p;
        pt.in = prev && !prev->line ? prev->c2 / scale : pt.p;
        const QPointF a = pt.p - pt.in, b = pt.out - pt.p;
        pt.smooth = len(a) > 1e-6 && len(b) > 1e-6 && std::abs(cross(a, b)) < 0.02 * len(a) * len(b) && dot(a, b) > 0;
        s.pts.push_back(pt);
    }
    return s;
}

// Lines that are a hair away from level or upright become exactly that.
void squareUp(Curves& c, double unitSize)
{
    const size_t n = c.size();
    for (int axis = 0; axis < 2; ++axis)
        for (size_t i = 0; i < n; ++i) {
            if (!c[i].line)
                continue;
            const QPointF d = c[i].b - c[i].a;
            const double across = axis ? d.x() : d.y(), along = axis ? d.y() : d.x();
            if (std::abs(across) > 0.35 * unitSize || std::abs(along) < 5 * unitSize || std::abs(across) < 1e-12)
                continue;
            const double mid = axis ? (c[i].a.x() + c[i].b.x()) / 2 : (c[i].a.y() + c[i].b.y()) / 2;
            auto put = [&](QPointF& p) { axis ? p.setX(mid) : p.setY(mid); };
            Curve &prev = c[(i + n - 1) % n], &next = c[(i + 1) % n];
            const QPointF a0 = c[i].a, b0 = c[i].b;
            put(c[i].a);
            put(c[i].b);
            c[i].c1 = c[i].a;
            c[i].c2 = c[i].b;
            prev.c2 += c[i].a - a0;
            prev.b = c[i].a;
            next.c1 += c[i].b - b0;
            next.a = c[i].b;
        }
}

// ================================================================== outlines of areas

// What one shape covers: the pixels x0..x0+w, y0..y0+h with an empty border around them.
struct Cover {
    int x0 = 0, y0 = 0, w = 0, h = 0;
    std::vector<uchar> in;
    uchar at(int x, int y) const { return x < x0 || y < y0 || x >= x0 + w || y >= y0 + h ? 0 : in[size_t(y - y0) * size_t(w) + size_t(x - x0)]; }
    uchar& ref(int x, int y) { return in[size_t(y - y0) * size_t(w) + size_t(x - x0)]; }
};

// The areas of a color, reaching under the colors above it. `rank`: position in the pile (kNone and kFrame = -1).
Cover coverOf(const Map& m, const std::vector<int>& rank, int color, bool overlap, const QRect& box)
{
    auto rankAt = [&](int x, int y) {
        const int l = m.at(x, y);
        return l < 0 ? -1 : rank[size_t(l)];
    };
    const int mine = rank[size_t(color)];
    const int reach = overlap ? std::max(3, int(std::lround(3 * m.unit))) : 0;
    Cover c;
    // Under a color above it, an area may grow over everything, so the whole picture is looked at then.
    const QRect all(0, 0, m.w, m.h), look = overlap ? all : box;
    c.x0 = look.left();
    c.y0 = look.top();
    c.w = look.width();
    c.h = look.height();
    c.in.assign(size_t(c.w) * size_t(c.h), 0);
    for (int y = box.top(); y <= box.bottom(); ++y)
        for (int x = box.left(); x <= box.right(); ++x)
            c.ref(x, y) = m.at(x, y) == color;
    if (!overlap)
        return c;
    // 1. Parts of colors above that touch nothing below this one: filled up, so there is no hole at all.
    std::vector<int> stack, area;
    const int w = m.w, h = m.h;
    for (int y = box.top(); y <= box.bottom(); ++y)
        for (int x = box.left(); x <= box.right(); ++x) {
            if (c.in[size_t(y) * size_t(w) + size_t(x)] != 1)
                continue;
            for (int d = 0; d < 4; ++d) {
                const int sx = x + (d == 0) - (d == 1), sy = y + (d == 2) - (d == 3);
                if (sx < 0 || sy < 0 || sx >= w || sy >= h || c.in[size_t(sy) * size_t(w) + size_t(sx)] || rankAt(sx, sy) < mine)
                    continue;
                bool alone = true;
                area.clear();
                stack.assign(1, sy * w + sx);
                c.in[size_t(stack[0])] = 2; // looked at
                while (!stack.empty()) {
                    const int i = stack.back(), px = i % w, py = i / w;
                    stack.pop_back();
                    area.push_back(i);
                    for (int ny = std::max(0, py - 1); ny <= std::min(h - 1, py + 1); ++ny)
                        for (int nx = std::max(0, px - 1); nx <= std::min(w - 1, px + 1); ++nx) {
                            const size_t j = size_t(ny) * size_t(w) + size_t(nx);
                            if (c.in[j])
                                continue;
                            if (rankAt(nx, ny) < mine) {
                                alone = false;
                            } else if (nx == px || ny == py) {
                                c.in[j] = 2;
                                stack.push_back(int(j));
                            }
                        }
                }
                if (alone)
                    for (int i : area)
                        c.in[size_t(i)] = 3;
            }
        }
    // 2. Otherwise a few pixels, but never up to an edge that shows: there the color above has to end alone.
    std::vector<int> now, next;
    for (int y = box.top(); y <= box.bottom(); ++y)
        for (int x = box.left(); x <= box.right(); ++x)
            if (c.in[size_t(y) * size_t(w) + size_t(x)] == 1)
                now.push_back(y * w + x);
    auto free = [&](int x, int y) {
        for (int ny = y - 1; ny <= y + 1; ++ny)
            for (int nx = x - 1; nx <= x + 1; ++nx)
                if (nx >= 0 && ny >= 0 && nx < w && ny < h && rankAt(nx, ny) < mine)
                    return false;
        return true;
    };
    for (int step = 0; step < reach && !now.empty(); ++step) {
        next.clear();
        for (int i : now) {
            const int px = i % w, py = i / w;
            for (int d = 0; d < 4; ++d) {
                const int nx = px + (d == 0) - (d == 1), ny = py + (d == 2) - (d == 3);
                if (nx < 0 || ny < 0 || nx >= w || ny >= h)
                    continue;
                const size_t j = size_t(ny) * size_t(w) + size_t(nx);
                if (c.in[j] == 2 && free(nx, ny)) {
                    c.in[j] = 4;
                    next.push_back(int(j));
                }
            }
        }
        now.swap(next);
    }
    for (uchar& v : c.in)
        v = v == 1 || v == 3 || v == 4;
    return c;
}

// All outlines of what `c` covers, as curves.
void outlines(const Map& m, const Cover& c, int color, bool shared, const Fit& f, double scale, Shape* out, const Stopper& stop)
{
    // Pieces, to know which hole belongs to which outline.
    std::vector<int> piece(c.in.size(), -1), stack;
    int pieces = 0;
    std::vector<uchar> done(c.in.size(), 0); // upper edges that were followed already
    static const int dx[4] = {1, 0, -1, 0}, dy[4] = {0, 1, 0, -1};
    struct Node {
        QPointF p;
        bool fixed;
    };
    auto visibleEdge = [&](int ix, int iy, int ox, int oy) { return shared || (m.at(ix, iy) == color && m.at(ox, oy) != kFrame); };
    auto cut = [&](int ix, int iy, int ox, int oy) {
        const double t = visibleEdge(ix, iy, ox, oy) ? m.crossing(ix, iy, ox, oy) : 0.5;
        return QPointF(ix + 0.5 + t * (ox - ix), iy + 0.5 + t * (oy - iy));
    };
    auto inside = [&](int x, int y) { return x >= 0 && y >= 0 && x < m.w && y < m.h; };
    for (int y = c.y0; y < c.y0 + c.h; ++y) {
        if ((y & 63) == 0)
            stop.check();
        for (int x = c.x0; x < c.x0 + c.w; ++x) {
            const size_t i = size_t(y - c.y0) * size_t(c.w) + size_t(x - c.x0);
            if (!c.in[i])
                continue;
            if (piece[i] < 0) {
                piece[i] = pieces;
                stack.assign(1, int(i));
                while (!stack.empty()) {
                    const int k = stack.back(), px = k % c.w, py = k / c.w;
                    stack.pop_back();
                    for (const int j : {px > 0 ? k - 1 : -1, px + 1 < c.w ? k + 1 : -1, py > 0 ? k - c.w : -1, py + 1 < c.h ? k + c.w : -1})
                        if (j >= 0 && c.in[size_t(j)] && piece[size_t(j)] < 0) {
                            piece[size_t(j)] = pieces;
                            stack.push_back(j);
                        }
                }
                ++pieces;
            }
            if (c.at(x, y - 1) || done[i])
                continue;
            // Follow the outline with the area on the right.
            std::vector<Node> nodes;
            int vx = x, vy = y, d = 0;
            do {
                int ix, iy, ox, oy;
                switch (d) {
                case 0: ix = vx; iy = vy; ox = vx; oy = vy - 1; break;
                case 1: ix = vx - 1; iy = vy; ox = vx; oy = vy; break;
                case 2: ix = vx - 1; iy = vy - 1; ox = vx - 1; oy = vy; break;
                default: ix = vx; iy = vy - 1; ox = vx - 1; oy = vy - 1; break;
                }
                if (d == 0)
                    done[size_t(iy - c.y0) * size_t(c.w) + size_t(ix - c.x0)] = 1;
                if (inside(ox, oy))
                    nodes.push_back({cut(ix, iy, ox, oy), false});
                vx += dx[d];
                vy += dy[d];
                // The four pixels around the new grid point: does something have to stay exactly here?
                {
                    const int px[4] = {vx - 1, vx, vx, vx - 1}, py[4] = {vy - 1, vy - 1, vy, vy};
                    int kind[4], outsideCount = 0;
                    for (int k = 0; k < 4; ++k) {
                        kind[k] = !inside(px[k], py[k]) ? kFrame : shared ? m.at(px[k], py[k]) : c.at(px[k], py[k]);
                        outsideCount += kind[k] == kFrame;
                    }
                    if (outsideCount == 3) {
                        nodes.push_back({QPointF(vx, vy), true}); // a corner of the picture
                    } else {
                        int distinct = 0;
                        for (int k = 0; k < 4; ++k) {
                            bool first = true;
                            for (int q = 0; q < k; ++q)
                                first &= kind[q] != kind[k];
                            distinct += first;
                        }
                        if (distinct >= 3 || (distinct == 2 && !outsideCount && shared && kind[0] == kind[2] && kind[1] == kind[3])) {
                            // Where several areas meet, or one meets the edge of the picture.
                            QPointF sum;
                            int num = 0;
                            for (int k = 0; k < 4; ++k) {
                                const int q = (k + 1) % 4;
                                if (kind[k] == kFrame || kind[q] == kFrame || kind[k] == kind[q])
                                    continue;
                                sum += cut(px[k], py[k], px[q], py[q]);
                                ++num;
                            }
                            QPointF at = num ? sum / num : QPointF(vx, vy);
                            if (outsideCount) {
                                if (vx == 0 || vx == m.w)
                                    at.setX(vx);
                                if (vy == 0 || vy == m.h)
                                    at.setY(vy);
                            }
                            nodes.push_back({at, distinct >= 3});
                        }
                    }
                }
                // Which way on: right when the pixel ahead on the right is outside, else straight or left.
                int rx, ry, lx, ly;
                switch (d) {
                case 0: rx = vx; ry = vy; lx = vx; ly = vy - 1; break;
                case 1: rx = vx - 1; ry = vy; lx = vx; ly = vy; break;
                case 2: rx = vx - 1; ry = vy - 1; lx = vx - 1; ly = vy; break;
                default: rx = vx; ry = vy - 1; lx = vx - 1; ly = vy - 1; break;
                }
                if (!c.at(rx, ry))
                    d = (d + 1) % 4;
                else if (c.at(lx, ly))
                    d = (d + 3) % 4;
            } while (vx != x || vy != y || d != 0);

            Curves curves;
            size_t firstFixed = 0;
            while (firstFixed < nodes.size() && !nodes[firstFixed].fixed)
                ++firstFixed;
            if (firstFixed == nodes.size()) {
                Points p;
                for (const Node& q : nodes)
                    if (p.empty() || len(q.p - p.back()) > 0.12)
                        p.push_back(q.p);
                while (p.size() > 3 && len(p.front() - p.back()) <= 0.12)
                    p.pop_back();
                curves = fitClosed(std::move(p), f);
            } else {
                std::rotate(nodes.begin(), nodes.begin() + std::ptrdiff_t(firstFixed), nodes.end());
                nodes.push_back(nodes.front());
                size_t from = 0;
                for (size_t k = 1; k < nodes.size(); ++k) {
                    if (!nodes[k].fixed)
                        continue;
                    const QPointF a = nodes[from].p, b = nodes[k].p;
                    Points p{a};
                    for (size_t q = from + 1; q < k; ++q)
                        if (len(nodes[q].p - p.back()) > 0.12 && len(nodes[q].p - a) > 0.7 && len(nodes[q].p - b) > 0.7)
                            p.push_back(nodes[q].p);
                    p.push_back(b);
                    from = k;
                    if (p.size() == 2 && len(a - b) < 1e-9)
                        continue;
                    // Always from the same end, so that neighbors get the very same curve.
                    const bool turned = before(b, a) || (a == b && p.size() > 3 && before(p[p.size() - 2], p[1]));
                    if (turned)
                        std::reverse(p.begin(), p.end());
                    Curves some;
                    fitOpen(p, f, &some);
                    if (turned) {
                        std::reverse(some.begin(), some.end());
                        for (Curve& q : some)
                            q = q.reversed();
                    }
                    curves.insert(curves.end(), some.begin(), some.end());
                }
            }
            if (f.regular && !shared)
                squareUp(curves, f.unitSize);
            SubPath s = toSubPath(curves, true, scale);
            if (s.pts.size() < 2)
                continue;
            out->path.subs.push_back(std::move(s));
            out->piece.push_back(piece[i]);
        }
    }
    if (!out->path.subs.empty())
        out->path.subs.front().op = 0;
}

// ================================================================== lines

// Distance of every pixel to the nearest one that isn't `in` (outside the picture doesn't count).
std::vector<float> distances(const std::vector<uchar>& in, int w, int h)
{
    const float far = 1e10f;
    std::vector<float> g(in.size());
    auto pass = [far](const float* f, float* d, int n, std::vector<int>& v, std::vector<float>& z) {
        // Lower envelope of parabolas (Felzenszwalb and Huttenlocher).
        int k = 0;
        v[0] = 0;
        z[0] = -far;
        z[1] = far;
        for (int q = 1; q < n; ++q) {
            float s;
            do {
                const int r = v[size_t(k)];
                s = ((f[q] + float(q) * float(q)) - (f[r] + float(r) * float(r))) / float(2 * (q - r));
            } while (s <= z[size_t(k)] && --k >= 0);
            ++k;
            v[size_t(k)] = q;
            z[size_t(k)] = s;
            z[size_t(k) + 1] = far;
        }
        k = 0;
        for (int q = 0; q < n; ++q) {
            while (z[size_t(k) + 1] < float(q))
                ++k;
            const int r = v[size_t(k)];
            d[q] = float(q - r) * float(q - r) + f[r];
        }
    };
    std::vector<std::pair<int, int>> bands;
    for (int x = 0; x < w; x += 64)
        bands.push_back({x, std::min(w, x + 64)});
    QtConcurrent::blockingMap(bands, [&](const std::pair<int, int>& b) {
        std::vector<float> f(static_cast<size_t>(h)), d(static_cast<size_t>(h)), z(size_t(h) + 1);
        std::vector<int> v(static_cast<size_t>(h));
        for (int x = b.first; x < b.second; ++x) {
            for (int y = 0; y < h; ++y)
                f[size_t(y)] = in[size_t(y) * size_t(w) + size_t(x)] ? 1e9f : 0.f;
            pass(f.data(), d.data(), h, v, z);
            for (int y = 0; y < h; ++y)
                g[size_t(y) * size_t(w) + size_t(x)] = d[size_t(y)];
        }
    });
    rows(h, [&](int y) {
        std::vector<float> d(static_cast<size_t>(w)), z(size_t(w) + 1);
        std::vector<int> v(static_cast<size_t>(w));
        float* row = g.data() + size_t(y) * size_t(w);
        pass(row, d.data(), w, v, z);
        for (int x = 0; x < w; ++x)
            row[x] = std::sqrt(d[size_t(x)]);
    });
    return g;
}

// Thins everything down to lines one pixel wide (Zhang and Suen).
void thin(std::vector<uchar>& in, int w, int h, int most, const Stopper& stop)
{
    std::vector<int> list, gone, keep;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uchar& v = in[size_t(y) * size_t(w) + size_t(x)];
            if (x == 0 || y == 0 || x == w - 1 || y == h - 1)
                v = 0;
            else if (v)
                list.push_back(y * w + x);
        }
    for (int round = 0; round < most; ++round) {
        stop.check();
        bool changed = false;
        for (int half = 0; half < 2; ++half) {
            gone.clear();
            keep.clear();
            for (int i : list) {
                const uchar* c = in.data() + i;
                const int n[8] = {c[-w], c[-w + 1], c[1], c[w + 1], c[w], c[w - 1], c[-1], c[-w - 1]};
                int sum = 0, steps = 0;
                for (int k = 0; k < 8; ++k) {
                    sum += n[k];
                    steps += !n[k] && n[(k + 1) % 8];
                }
                const bool side = half == 0 ? !(n[0] && n[2] && n[4]) && !(n[2] && n[4] && n[6]) : !(n[0] && n[2] && n[6]) && !(n[0] && n[4] && n[6]);
                (sum >= 2 && sum <= 6 && steps == 1 && side ? gone : keep).push_back(i);
            }
            for (int i : gone)
                in[size_t(i)] = 0;
            changed |= !gone.empty();
            list.swap(keep);
        }
        if (!changed)
            break;
    }
}

struct Stroke {
    Points p;
    double width = 1;
    int from = -1, to = -1; // junctions at its ends
    bool closed = false, dead = false;
};

std::vector<Stroke> followLines(const std::vector<uchar>& bone, const std::vector<float>& depth, int w, int h, double unitSize)
{
    auto on = [&](int x, int y) { return x >= 0 && y >= 0 && x < w && y < h && bone[size_t(y) * size_t(w) + size_t(x)]; };
    static const int nx[8] = {0, 1, 1, 1, 0, -1, -1, -1}, ny[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
    // How many lines leave a pixel: 1 = an end, 2 = part of a line, more = lines meet.
    auto ways = [&](int x, int y) {
        int steps = 0;
        for (int k = 0; k < 8; ++k)
            steps += !on(x + nx[k], y + ny[k]) && on(x + nx[(k + 1) % 8], y + ny[(k + 1) % 8]);
        return steps;
    };
    std::vector<int> node(bone.size(), -1); // junction a pixel belongs to
    std::vector<QPointF> centre;
    std::vector<uchar> used(bone.size(), 0);
    std::vector<int> stack, pixels;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * size_t(w) + size_t(x);
            if (!bone[i] || node[i] >= 0 || ways(x, y) < 3)
                continue;
            QPointF sum;
            int num = 0;
            node[i] = int(centre.size());
            stack.assign(1, int(i));
            while (!stack.empty()) {
                const int k = stack.back(), px = k % w, py = k / w;
                stack.pop_back();
                sum += QPointF(px + 0.5, py + 0.5);
                ++num;
                for (int d = 0; d < 8; ++d) {
                    const int qx = px + nx[d], qy = py + ny[d];
                    const size_t j = size_t(qy) * size_t(w) + size_t(qx);
                    if (on(qx, qy) && node[j] < 0 && ways(qx, qy) >= 3) {
                        node[j] = int(centre.size());
                        stack.push_back(int(j));
                    }
                }
            }
            centre.push_back(sum / num);
        }
    std::vector<Stroke> out;
    auto walk = [&](int x, int y, int fromNode) {
        Stroke s;
        s.from = fromNode;
        if (fromNode >= 0)
            s.p.push_back(centre[size_t(fromNode)]);
        double sum = 0;
        int num = 0;
        const int sx = x, sy = y;
        for (;;) {
            const size_t i = size_t(y) * size_t(w) + size_t(x);
            used[i] = 1;
            s.p.push_back(QPointF(x + 0.5, y + 0.5));
            sum += double(depth[i]);
            ++num;
            int go = -1, meet = -1;
            for (int k : {0, 2, 4, 6, 1, 3, 5, 7}) {
                const int qx = x + nx[k], qy = y + ny[k];
                if (!on(qx, qy))
                    continue;
                const size_t j = size_t(qy) * size_t(w) + size_t(qx);
                if (node[j] >= 0) {
                    if (node[j] != fromNode || s.p.size() > 4)
                        meet = meet < 0 ? node[j] : meet;
                } else if (!used[j] && go < 0) {
                    go = k;
                }
            }
            if (meet >= 0) {
                s.to = meet;
                s.p.push_back(centre[size_t(meet)]);
                break;
            }
            if (go < 0) {
                s.closed = fromNode < 0 && s.p.size() > 6 && std::abs(x - sx) <= 1 && std::abs(y - sy) <= 1;
                break;
            }
            x += nx[go];
            y += ny[go];
        }
        s.width = std::max(1.0, 2 * sum / num - 1);
        out.push_back(std::move(s));
    };
    for (int pass = 0; pass < 3; ++pass)
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y) * size_t(w) + size_t(x);
                if (!bone[i])
                    continue;
                if (pass == 0 && node[i] >= 0) {
                    for (int k = 0; k < 8; ++k) {
                        const int qx = x + nx[k], qy = y + ny[k];
                        const size_t j = size_t(qy) * size_t(w) + size_t(qx);
                        if (on(qx, qy) && node[j] < 0 && !used[j])
                            walk(qx, qy, node[i]);
                    }
                } else if (node[i] < 0 && !used[i] && (pass == 2 || (pass == 1 && ways(x, y) == 1))) {
                    walk(x, y, -1);
                }
            }
    // Little side branches come from bumps on the edge of a line, not from lines.
    for (Stroke& s : out) {
        double length = 0;
        for (size_t k = 1; k < s.p.size(); ++k)
            length += len(s.p[k] - s.p[k - 1]);
        const int j = s.from >= 0 ? s.from : s.to;
        if ((s.from < 0) != (s.to < 0)) {
            const QPointF c = centre[size_t(j)];
            const double thick = double(depth[size_t(int(c.y())) * size_t(w) + size_t(int(c.x()))]);
            s.dead = length < 1.6 * thick + 1.5 * unitSize;
        }
    }
    // Lines that go straight on through a junction are one line.
    std::vector<std::vector<std::pair<int, bool>>> at(centre.size()); // stroke, whether it starts there
    for (size_t i = 0; i < out.size(); ++i)
        if (!out[i].dead) {
            if (out[i].from >= 0)
                at[size_t(out[i].from)].push_back({int(i), true});
            if (out[i].to >= 0)
                at[size_t(out[i].to)].push_back({int(i), false});
        }
    for (size_t c = 0; c < centre.size(); ++c) {
        for (;;) {
            auto& list = at[c];
            list.erase(std::remove_if(list.begin(), list.end(), [&](const auto& e) {
                const Stroke& s = out[size_t(e.first)];
                return s.dead || (e.second ? s.from : s.to) != int(c);
            }), list.end());
            auto leaves = [&](const std::pair<int, bool>& e) {
                const Points& p = out[size_t(e.first)].p;
                const size_t k = std::min(p.size() - 1, size_t(4 + 3 * unitSize));
                return unit(e.second ? p[k] - p.front() : p[p.size() - 1 - k] - p.back());
            };
            double best = list.size() == 2 ? 0.0 : -0.85;
            int a = -1, b = -1;
            for (size_t i = 0; i < list.size(); ++i)
                for (size_t j = i + 1; j < list.size(); ++j)
                    if (list[i].first != list[j].first)
                        if (const double d = dot(leaves(list[i]), leaves(list[j])); d < best) {
                            best = d;
                            a = int(i);
                            b = int(j);
                        }
            if (a < 0)
                break;
            Stroke &s = out[size_t(list[size_t(a)].first)], &t = out[size_t(list[size_t(b)].first)];
            if (list[size_t(a)].second) {
                std::reverse(s.p.begin(), s.p.end());
                std::swap(s.from, s.to);
            }
            if (!list[size_t(b)].second) {
                std::reverse(t.p.begin(), t.p.end());
                std::swap(t.from, t.to);
            }
            const double ls = double(s.p.size()), lt = double(t.p.size());
            s.width = (s.width * ls + t.width * lt) / (ls + lt);
            s.p.insert(s.p.end(), t.p.begin() + 1, t.p.end());
            s.to = t.to;
            t.dead = true;
            const int joined = list[size_t(a)].first;
            list.clear();
            for (size_t i = 0; i < out.size(); ++i) // (few: only what still ends here)
                if (!out[i].dead && int(i) != joined) {
                    if (out[i].from == int(c))
                        list.push_back({int(i), true});
                    if (out[i].to == int(c))
                        list.push_back({int(i), false});
                }
            if (s.to >= 0 && s.to != int(c))
                at[size_t(s.to)].push_back({joined, false});
            if (s.from >= 0 && s.from != int(c))
                at[size_t(s.from)].push_back({joined, true});
            if (s.from == int(c) || s.to == int(c))
                break; // a loop back to the same place stays as it is
        }
    }
    out.erase(std::remove_if(out.begin(), out.end(), [](const Stroke& s) { return s.dead; }), out.end());
    return out;
}

// Moves the points of a line to the exact middle between its two edges, and measures its width.
void centreLine(Stroke& s, const Map& m)
{
    auto dark = [&](const QPointF& q) { // brightness between the pixels
        const double x = std::clamp(q.x() - 0.5, 0.0, m.w - 1.001), y = std::clamp(q.y() - 0.5, 0.0, m.h - 1.001);
        const int ix = int(x), iy = int(y);
        const double fx = x - ix, fy = y - iy;
        auto g = [&](int px, int py) {
            const QRgb c = m.pixel(std::min(px, m.w - 1), std::min(py, m.h - 1));
            return 255 - (255 - grey(c)) * qAlpha(c) / 255.0;
        };
        return (g(ix, iy) * (1 - fx) + g(ix + 1, iy) * fx) * (1 - fy) + (g(ix, iy + 1) * (1 - fx) + g(ix + 1, iy + 1) * fx) * fy;
    };
    const int n = int(s.p.size());
    if (n < 5)
        return;
    const Sums sums(s.p);
    Points p = s.p;
    std::vector<double> widths;
    const double limit = s.width * 0.9 + 2;
    for (int k = 0; k < n; ++k) {
        if ((k == 0 && s.from >= 0) || (k == n - 1 && s.to >= 0))
            continue;
        const QPointF dir = directionAt(s.p, sums, k, 0, n - 1, 4), side(-dir.y(), dir.x());
        if (dark(s.p[size_t(k)]) >= m.threshold)
            continue;
        double edge[2] = {-1, -1};
        for (int e = 0; e < 2; ++e) {
            double last = dark(s.p[size_t(k)]);
            for (double t = 0.5; t <= limit; t += 0.5) {
                const double v = dark(s.p[size_t(k)] + side * (e ? t : -t));
                if (v >= m.threshold) {
                    edge[e] = t - 0.5 * (v - m.threshold) / std::max(1e-6, v - last);
                    break;
                }
                last = v;
            }
        }
        if (edge[0] < 0 || edge[1] < 0)
            continue;
        const double wide = edge[0] + edge[1];
        widths.push_back(wide);
        if (wide < s.width * 1.5 + 1)
            p[size_t(k)] = s.p[size_t(k)] + side * ((edge[1] - edge[0]) / 2);
    }
    // One look at the neighbors takes out the jumps that are left.
    for (int k = 1; k + 1 < n; ++k)
        s.p[size_t(k)] = (p[size_t(k) - 1] + p[size_t(k)] * 2 + p[size_t(k) + 1]) / 4;
    s.p.front() = p.front();
    s.p.back() = p.back();
    if (widths.size() > 2) {
        std::nth_element(widths.begin(), widths.begin() + std::ptrdiff_t(widths.size() / 2), widths.end());
        s.width = widths[widths.size() / 2];
    }
    // Thinning eats a little of loose ends: they reach half a width before the place where the ink stops.
    if (s.closed)
        return;
    for (int e = 0; e < 2; ++e) {
        if ((e ? s.to : s.from) >= 0)
            continue;
        QPointF& tip = e ? s.p.back() : s.p.front();
        const int in = std::min(n - 1, int(std::ceil(s.width)) + 3);
        const QPointF dir = unit(tip - s.p[size_t(e ? n - 1 - in : in)]);
        double last = dark(tip);
        if (last >= m.threshold)
            continue;
        for (double t = 0.5; t <= limit; t += 0.5) {
            const double v = dark(tip + dir * t);
            if (v >= m.threshold) {
                const double more = t - 0.5 * (v - m.threshold) / std::max(1e-6, v - last) - s.width / 2;
                if (more > 0)
                    tip += dir * more;
                break;
            }
            last = v;
        }
    }
}

// What the lines are drawn with: the average of their darker half (the rest is their soft edge).
QRgb inkColor(const QImage& pic, int threshold)
{
    const QImage img = pic.convertToFormat(QImage::Format_ARGB32);
    int limit = threshold;
    std::array<double, 4> s{};
    for (int pass = 0; pass < 2; ++pass) {
        s = {0, 0, 0, 0};
        double tone = 0;
        for (int y = 0; y < img.height(); ++y) {
            const QRgb* l = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < img.width(); ++x)
                if (qAlpha(l[x]) >= 128 && grey(l[x]) < limit) {
                    s[0] += qRed(l[x]);
                    s[1] += qGreen(l[x]);
                    s[2] += qBlue(l[x]);
                    s[3] += 1;
                    tone += grey(l[x]);
                }
        }
        if (s[3] <= 0)
            return qRgb(0, 0, 0);
        limit = int(tone / s[3]) + 1;
    }
    return qRgb(int(s[0] / s[3] + 0.5), int(s[1] / s[3] + 0.5), int(s[2] / s[3] + 0.5));
}

void traceLines(const QImage& picture, Map& m, const Options& o, const Fit& f, Result* r, const Stopper& stop)
{
    const size_t n = m.label.size();
    std::vector<uchar> ink(n);
    for (size_t i = 0; i < n; ++i)
        ink[i] = m.label[i] == 1;
    const QRgb color = inkColor(picture, m.threshold);
    std::vector<float> depth = distances(ink, m.w, m.h);
    stop.check();
    const double half = std::max(0.5, o.thickest * m.scale / 2);
    // What is thicker than the thickest line, with its rim.
    std::vector<uchar> rest(n);
    bool anyThick = false;
    for (size_t i = 0; i < n; ++i) {
        rest[i] = double(depth[i]) <= half + 0.5;
        anyThick |= !rest[i];
    }
    std::vector<uchar> thick(n, 0);
    if (anyThick) {
        const std::vector<float> away = distances(rest, m.w, m.h);
        for (size_t i = 0; i < n; ++i)
            thick[i] = ink[i] && double(away[i]) <= half * 1.35 + 1; // (a bit more, or corners look like rows of dots)
    }
    stop.check();
    std::vector<uchar> bone = ink;
    thin(bone, m.w, m.h, anyThick ? int(half) + 3 : 100000, stop);
    for (size_t i = 0; i < n; ++i)
        if (thick[i])
            bone[i] = 0;
    std::vector<Stroke> lines = followLines(bone, depth, m.w, m.h, f.unitSize);
    stop.check();
    QtConcurrent::blockingMap(lines, [&](Stroke& s) { centreLine(s, m); });
    // Solid areas first, below the lines.
    if (anyThick) {
        Map solid = m;
        for (size_t i = 0; i < n; ++i)
            solid.label[i] = thick[i] ? 1 : short(kNone);
        removeSpecks(solid, std::max(o.noise, 4), stop);
        Shape s;
        s.color = QColor(color);
        outlines(solid, coverOf(solid, {0, 1}, 1, false, QRect(0, 0, m.w, m.h)), 1, true, f, m.scale, &s, stop);
        if (!s.path.subs.empty())
            r->shapes.push_back(std::move(s));
    }
    // Lines of about the same width share a shape.
    std::sort(lines.begin(), lines.end(), [](const Stroke& a, const Stroke& b) { return a.width > b.width; });
    Fit loose = f;
    loose.tolerance = std::max(f.tolerance, 0.55 * f.unitSize);
    for (size_t i = 0; i < lines.size();) {
        size_t j = i;
        double wide = 0, length = 0;
        Shape s;
        s.color = QColor(color);
        for (; j < lines.size() && lines[j].width > lines[i].width * 0.72 - 0.3; ++j) {
            const Stroke& l = lines[j];
            wide += l.width * double(l.p.size());
            length += double(l.p.size());
            Curves c;
            if (l.closed)
                c = fitClosed(l.p, loose);
            else if (l.p.size() > 1)
                fitOpen(l.p, loose, &c);
            else // a dot
                c.push_back({l.p[0] - QPointF(0.05, 0), l.p[0], l.p[0], l.p[0] + QPointF(0.05, 0), true});
            SubPath sub = toSubPath(c, l.closed, m.scale);
            sub.op = 0;
            if (sub.pts.size() < 2)
                continue;
            s.path.subs.push_back(std::move(sub));
            s.piece.push_back(int(s.piece.size()));
        }
        s.stroke = std::max(0.25, std::round(wide / std::max(1.0, length) / m.scale * 10) / 10);
        i = j;
        if (!s.path.subs.empty())
            r->shapes.push_back(std::move(s));
    }
    r->palette = {QColor(color)};
}

void count(Result* r)
{
    r->pieces = r->points = 0;
    for (const Shape& s : r->shapes) {
        r->pieces += s.piece.empty() ? 0 : 1 + *std::max_element(s.piece.begin(), s.piece.end());
        for (const SubPath& sub : s.path.subs)
            r->points += int(sub.pts.size());
    }
}

Result work(const QImage& picture, const Options& o, const Stopper& stop)
{
    Result r;
    r.size = picture.size();
    if (picture.isNull())
        return r;
    Map m;
    m.pic = picture.convertToFormat(QImage::Format_ARGB32);
    auto measure = [&m] {
        m.w = m.pic.width();
        m.h = m.pic.height();
        m.label.assign(size_t(m.w) * size_t(m.h), short(kNone));
    };
    measure();
    const bool tones = o.mode != Options::Color, two = o.mode == Options::BlackWhite || o.mode == Options::Lines;
    // Soft edges say exactly where an outline runs. Pictures without them (screenshots, pixel art, faxes) only say
    // on which side of the edge each pixel is, so their stairs have to be smoothed out more.
    std::vector<uchar> soft = softPixels(m);
    {
        size_t edges = 0, blended = 0;
        for (int y = 0; y + 1 < m.h; ++y)
            for (int x = 0; x + 1 < m.w; ++x)
                if (apart(m.pixel(x, y), m.pixel(x + 1, y)) > 40 || apart(m.pixel(x, y), m.pixel(x, y + 1)) > 40 ||
                    std::abs(qAlpha(m.pixel(x, y)) - qAlpha(m.pixel(x + 1, y))) > 40) {
                    ++edges;
                    const int a = qAlpha(m.pixel(x, y));
                    blended += soft[size_t(y) * size_t(m.w) + size_t(x)] || (a > 0 && a < 255);
                }
        m.hard = blended * 12 < edges;
    }
    stop.check();
    // Small pictures are worked on bigger, very big ones smaller.
    const int side = std::max(m.w, m.h);
    const double blur = m.hard ? 1 : edgeWidth(m);
    if (!m.hard && side <= 1200)
        m.scale = std::max(1.0, std::round((side <= 500 ? 4 : side <= 800 ? 3 : 2) / blur));
    const double area = double(m.w) * m.h * m.scale * m.scale;
    if (area > 14e6 && m.scale <= 1)
        m.scale = std::sqrt(14e6 / area);
    if (o.smooth > 0)
        m.pic = evened(m.pic, o.smooth);
    if (tones)
        rows(m.h, [bits = m.pic.bits(), stride = m.pic.bytesPerLine(), w = m.w](int y) {
            QRgb* l = reinterpret_cast<QRgb*>(bits + y * stride);
            for (int x = 0; x < w; ++x) {
                const int g = grey(l[x]);
                l[x] = qRgba(g, g, g, qAlpha(l[x]));
            }
        });
    if (m.scale != 1) {
        const QSize to(std::max(1, int(std::lround(m.w * m.scale))), std::max(1, int(std::lround(m.h * m.scale))));
        m.pic = Resample::scale(m.pic.convertToFormat(QImage::Format_ARGB32_Premultiplied), to, m.scale > 1 ? Resample::BicubicSmoother : Resample::Automatic)
                    .convertToFormat(QImage::Format_ARGB32);
        measure();
    }
    m.unit = std::max(1.0, m.scale * blur);
    stop.check();
    if (two) {
        m.threshold = std::clamp(o.threshold, 1, 255);
        m.palette = {qRgb(255, 255, 255), qRgb(0, 0, 0)};
        rows(m.h, [&](int y) {
            for (int x = 0; x < m.w; ++x) {
                const QRgb c = m.pixel(x, y);
                m.label[size_t(y) * size_t(m.w) + size_t(x)] = qAlpha(c) < 128 ? short(kNone) : short(grey(c) < m.threshold ? 1 : 0);
            }
        });
    } else {
        if (m.scale != 1 || o.smooth > 0 || tones)
            soft = softPixels(m);
        stop.check();
        m.palette = findPalette(m, soft, o.autoColors ? 0 : std::clamp(o.colors, 2, 64));
        if (m.palette.empty())
            return r;
        stop.check();
        assignLabels(m, soft);
        if (o.autoColors && dropRims(m))
            assignLabels(m, soft);
        stop.check();
        dissolveRims(m);
    }
    m.found = m.label;
    stop.check();
    removeSpecks(m, int(std::lround(o.noise * m.scale * m.scale)), stop);
    for (size_t i = 0; i < m.label.size(); ++i) // (a speck's own color says nothing about the edge around it)
        if (m.label[i] != m.found[i])
            m.found[i] = m.label[i];
    if (o.mode != Options::Lines)
        leaveOutBackground(m, o.background);
    stop.check();

    Fit f;
    f.unitSize = m.unit;
    const double away = std::clamp(o.detail, 0, 100) / 100.0;
    f.tolerance = 2.2 * std::pow(0.045, away) * f.unitSize; // 100 = 0.1 px, 70 = 0.25 px, 0 = 2.2 px
    f.corner = (75 - 0.6 * std::clamp(o.corners, 0, 100)) * kPi / 180;
    if (m.hard) {
        f.tolerance = std::max(f.tolerance, 0.7);
        f.stairs = true;
        f.corner = std::max(f.corner, 38 * kPi / 180);
        f.skip = 1;
        f.near_ = 4.2;
        f.far_ = 7.5;
    } else {
        f.skip = 0.8 + 0.45 * (f.unitSize - 1);
        f.near_ = 2.8 + 0.9 * (f.unitSize - 1);
        f.far_ = 5 + 1.6 * (f.unitSize - 1);
    }
    f.regular = o.regular;
    // Whole pixels aren't always exactly `scale` times as many: back to the picture's own size.
    const QTransform exact = QTransform::fromScale(r.size.width() * m.scale / m.w, r.size.height() * m.scale / m.h);
    auto finish = [&] {
        if (!exact.isIdentity())
            for (Shape& s : r.shapes)
                s.path.transform(exact);
        count(&r);
    };
    if (o.mode == Options::Lines) {
        traceLines(picture, m, o, f, &r, stop);
        finish();
        return r;
    }

    // The pile: big plain areas at the bottom, thin things (lines, letters) on top.
    const size_t k = m.palette.size();
    std::vector<double> pixels(k, 0), rim(k, 0);
    std::vector<QRect> box(k);
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x) {
            const int l = m.at(x, y);
            if (l < 0)
                continue;
            ++pixels[size_t(l)];
            rim[size_t(l)] += (x + 1 < m.w && m.at(x + 1, y) != l) + (y + 1 < m.h && m.at(x, y + 1) != l) + (x > 0 && m.at(x - 1, y) != l) + (y > 0 && m.at(x, y - 1) != l);
            QRect& b = box[size_t(l)];
            b = b.isNull() ? QRect(x, y, 1, 1) : QRect(QPoint(std::min(b.left(), x), std::min(b.top(), y)), QPoint(std::max(b.right(), x), std::max(b.bottom(), y)));
        }
    std::vector<int> order, rank(k, 0);
    for (size_t i = 0; i < k; ++i)
        if (pixels[i] > 0)
            order.push_back(int(i));
    if (!two)
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            return pixels[size_t(a)] / (rim[size_t(a)] + 1) > pixels[size_t(b)] / (rim[size_t(b)] + 1);
        });
    for (size_t i = 0; i < order.size(); ++i)
        rank[size_t(order[i])] = int(i);
    std::vector<Shape> shapes(order.size());
    std::vector<size_t> jobs(order.size());
    std::iota(jobs.begin(), jobs.end(), size_t(0));
    std::atomic<bool> given{false};
    QtConcurrent::blockingMap(jobs, [&](size_t i) {
        if (given)
            return;
        try {
            const int color = order[i];
            shapes[i].color = QColor(m.palette[size_t(color)]);
            stop.check();
            outlines(m, coverOf(m, rank, color, o.overlap, box[size_t(color)]), color, !o.overlap, f, m.scale, &shapes[i], stop);
        } catch (const Stopped&) {
            given = true; // (exceptions don't travel between threads)
        }
    });
    if (given)
        throw Stopped();
    for (Shape& s : shapes)
        if (!s.path.subs.empty()) {
            r.palette.push_back(s.color);
            r.shapes.push_back(std::move(s));
        }
    finish();
    return r;
}

} // namespace

// ================================================================== settings

QJsonObject Options::toJson() const
{
    return QJsonObject{{"mode", mode}, {"autoColors", autoColors}, {"colors", colors}, {"threshold", threshold}, {"detail", detail},
                       {"corners", corners}, {"noise", noise}, {"smooth", smooth}, {"background", background}, {"overlap", overlap},
                       {"regular", regular}, {"thickest", thickest}};
}

Options Options::fromJson(const QJsonObject& o)
{
    Options d;
    d.mode = std::clamp(o.value("mode").toInt(d.mode), 0, 3);
    d.autoColors = o.value("autoColors").toBool(d.autoColors);
    d.colors = std::clamp(o.value("colors").toInt(d.colors), 2, 64);
    d.threshold = std::clamp(o.value("threshold").toInt(d.threshold), 1, 255);
    d.detail = std::clamp(o.value("detail").toInt(d.detail), 0, 100);
    d.corners = std::clamp(o.value("corners").toInt(d.corners), 0, 100);
    d.noise = std::clamp(o.value("noise").toInt(d.noise), 1, 1000);
    d.smooth = std::clamp(o.value("smooth").toInt(d.smooth), 0, 10);
    d.background = std::clamp(o.value("background").toInt(d.background), 0, 2);
    d.overlap = o.value("overlap").toBool(d.overlap);
    d.regular = o.value("regular").toBool(d.regular);
    d.thickest = std::clamp(o.value("thickest").toDouble(d.thickest), 1.0, 200.0);
    return d;
}

const std::vector<Preset>& presets()
{
    static const std::vector<Preset> list = [] {
        std::vector<Preset> l;
        auto add = [&l](const char* name, const char* tip, auto change) {
            Options o;
            change(o);
            l.push_back({name, tip, o});
        };
        add("Logo", "Flat colors and clean edges. Finds the colors by itself.", [](Options&) {});
        add("Logo Without Background", "The same, but the color around the logo is left out.", [](Options& o) { o.background = Options::LeaveOutAround; });
        add("Black and White Logo", "Black shapes only, everything light is left out.", [](Options& o) {
            o.mode = Options::BlackWhite;
            o.background = Options::LeaveOutEverywhere;
        });
        add("Ink Drawing", "For scanned drawings and signatures: black shapes that keep the swing of the pen.", [](Options& o) {
            o.mode = Options::BlackWhite;
            o.background = Options::LeaveOutEverywhere;
            o.detail = 70;
            o.corners = 40;
            o.noise = 20;
            o.smooth = 2;
            o.regular = false;
        });
        add("Single Lines", "Every pen line becomes one line with a width that can be changed afterwards.", [](Options& o) { o.mode = Options::Lines; });
        add("Illustration", "For drawings with many colors.", [](Options& o) {
            o.autoColors = false;
            o.colors = 16;
            o.smooth = 2;
            o.noise = 15;
        });
        add("Shades of Gray", "Five grays, like a stencil in layers.", [](Options& o) {
            o.mode = Options::Gray;
            o.autoColors = false;
            o.colors = 5;
            o.smooth = 4;
            o.noise = 25;
            o.corners = 35;
            o.regular = false;
        });
        add("Photo as Poster", "Eight colors and big, simple shapes.", [](Options& o) {
            o.autoColors = false;
            o.colors = 8;
            o.smooth = 6;
            o.noise = 80;
            o.corners = 35;
            o.detail = 35;
            o.regular = false;
        });
        add("Photo with Detail", "Many colors and small shapes. Takes longer and makes thousands of points.", [](Options& o) {
            o.autoColors = false;
            o.colors = 40;
            o.smooth = 3;
            o.noise = 12;
            o.detail = 65;
            o.regular = false;
        });
        return l;
    }();
    return list;
}

// ================================================================== results

Result trace(const QImage& picture, const Options& o, const std::atomic<bool>* stop)
{
    try {
        return work(picture, o, Stopper{stop});
    } catch (const Stopped&) {
        return {};
    }
}

ShapeData Result::data(const Shape& s) const
{
    ShapeData d;
    d.path = s.path;
    d.fill.type = FillData::Solid;
    d.fill.color = s.color;
    if (s.stroke > 0) {
        d.fillEnabled = false;
        d.stroke.enabled = true;
        d.stroke.color = s.color;
        d.stroke.width = s.stroke;
        d.stroke.align = 1;
        d.stroke.cap = 1;
        d.stroke.join = 1;
    }
    return d;
}

std::vector<Shape> separate(const Shape& s)
{
    std::vector<Shape> out;
    std::unordered_map<int, size_t> where;
    for (size_t i = 0; i < s.path.subs.size(); ++i) {
        const auto [it, added] = where.insert({s.piece[i], out.size()});
        if (added) {
            Shape one;
            one.color = s.color;
            one.stroke = s.stroke;
            out.push_back(one);
        }
        Shape& one = out[it->second];
        one.path.subs.push_back(s.path.subs[i]);
        one.piece.push_back(0);
        if (one.path.subs.size() == 1)
            one.path.subs.front().op = 0;
    }
    return out;
}

void draw(QPainter& p, const Result& r)
{
    p.setRenderHint(QPainter::Antialiasing);
    for (const Shape& s : r.shapes) {
        const QPainterPath path = s.path.toPainterPath();
        if (s.stroke > 0)
            p.strokePath(path, QPen(s.color, s.stroke, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        else
            p.fillPath(path, s.color);
    }
}

QByteArray svg(const Result& r)
{
    QByteArray out = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" + QByteArray::number(r.size.width()) + "\" height=\"" +
                     QByteArray::number(r.size.height()) + "\" viewBox=\"0 0 " + QByteArray::number(r.size.width()) + " " +
                     QByteArray::number(r.size.height()) + "\">\n";
    auto num = [](double v) {
        QByteArray s = QByteArray::number(v, 'f', 2);
        while (s.endsWith('0'))
            s.chop(1);
        if (s.endsWith('.'))
            s.chop(1);
        return s == "-0" ? QByteArray("0") : s;
    };
    auto pt = [&num](const QPointF& p) { return num(p.x()) + " " + num(p.y()); };
    for (const Shape& s : r.shapes) {
        out += "<path d=\"";
        for (const SubPath& sub : s.path.subs) {
            const size_t n = sub.pts.size();
            out += "M" + pt(sub.pts.front().p);
            for (size_t i = 0; i + (sub.closed ? 0 : 1) < n; ++i) {
                const PathPoint &a = sub.pts[i], &b = sub.pts[(i + 1) % n];
                if (a.out == a.p && b.in == b.p)
                    out += i + 1 == n ? QByteArray() : "L" + pt(b.p);
                else
                    out += "C" + pt(a.out) + " " + pt(b.in) + " " + pt(b.p);
            }
            if (sub.closed)
                out += "Z";
        }
        const QByteArray color = s.color.name().toLatin1();
        if (s.stroke > 0)
            out += "\" fill=\"none\" stroke=\"" + color + "\" stroke-width=\"" + num(s.stroke) + "\" stroke-linecap=\"round\" stroke-linejoin=\"round\"/>\n";
        else
            out += "\" fill=\"" + color + "\" fill-rule=\"evenodd\"/>\n";
    }
    return out + "</svg>\n";
}

} // namespace ImageTrace
