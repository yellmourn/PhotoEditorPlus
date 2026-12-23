#include "StarStack.h"

#include "Compositor.h"
#include "Document.h"
#include "ExtraFormats.h"
#include "FilterUtil.h"
#include "HighBit.h"
#include "Layer.h"
#include "RawDecode.h"

#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRgba64>

#include <algorithm>
#include <cmath>
#include <memory>

using Filters::util::parallelRows;

namespace StarStack {
namespace {

inline float lum(const float* p) { return 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2]; }

const std::vector<float>& linearTable()
{
    static const std::vector<float> t = [] {
        std::vector<float> v(65536);
        for (int i = 0; i < 65536; ++i)
            v[size_t(i)] = HighBit::toLinear(i / 65535.f);
        return v;
    }();
    return t;
}

float medianOf(std::vector<float>& v)
{
    if (v.empty())
        return 0;
    std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end());
    return v[v.size() / 2];
}

// Least squares for up to 6 unknowns. `rows` hold the terms, `rhs` the values.
bool solve(std::vector<std::array<double, 6>> rows, const std::vector<double>& rhs, const std::vector<double>& weight, int n,
           std::array<double, 6>* out)
{
    double a[6][7] = {};
    for (size_t k = 0; k < rows.size(); ++k) {
        const double w = weight.empty() ? 1.0 : weight[k];
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j)
                a[i][j] += w * rows[k][size_t(i)] * rows[k][size_t(j)];
            a[i][6] += w * rows[k][size_t(i)] * rhs[k];
        }
    }
    for (int i = 0; i < n; ++i) {
        int best = i;
        for (int j = i + 1; j < n; ++j)
            if (std::fabs(a[j][i]) > std::fabs(a[best][i]))
                best = j;
        if (std::fabs(a[best][i]) < 1e-9)
            return false;
        std::swap(a[i], a[best]);
        for (int j = 0; j < n; ++j)
            if (j != i) {
                const double f = a[j][i] / a[i][i];
                for (int c = i; c < 7; ++c)
                    a[j][c] -= f * a[i][c];
            }
    }
    out->fill(0);
    for (int i = 0; i < n; ++i)
        (*out)[size_t(i)] = a[i][6] / a[i][i];
    return true;
}

std::array<double, 6> terms(double u, double v) { return {1, u, v, u * u, u * v, v * v}; }

// Bicubic (Catmull-Rom) without going below the darkest or above the brightest neighbour.
bool sample(const Frame& f, double x, double y, float* out)
{
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    if (x0 < 0 || y0 < 0 || x0 + 1 >= f.w || y0 + 1 >= f.h)
        return false;
    const float tx = float(x - x0), ty = float(y - y0);
    auto w = [](float t, float* k) {
        k[0] = ((-0.5f * t + 1.f) * t - 0.5f) * t;
        k[1] = (1.5f * t - 2.5f) * t * t + 1.f;
        k[2] = ((-1.5f * t + 2.f) * t + 0.5f) * t;
        k[3] = (0.5f * t - 0.5f) * t * t;
    };
    float kx[4], ky[4];
    w(tx, kx);
    w(ty, ky);
    float sum[3] = {}, lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
    for (int j = 0; j < 4; ++j) {
        const int yy = std::clamp(y0 - 1 + j, 0, f.h - 1);
        for (int i = 0; i < 4; ++i) {
            const int xx = std::clamp(x0 - 1 + i, 0, f.w - 1);
            const float* p = f.d.data() + (size_t(yy) * f.w + xx) * 3;
            const float k = kx[i] * ky[j];
            const bool near = i > 0 && i < 3 && j > 0 && j < 3;
            for (int c = 0; c < 3; ++c) {
                sum[c] += k * p[c];
                if (near) {
                    lo[c] = std::min(lo[c], p[c]);
                    hi[c] = std::max(hi[c], p[c]);
                }
            }
        }
    }
    for (int c = 0; c < 3; ++c)
        out[c] = std::clamp(sum[c], lo[c], hi[c]);
    return true;
}

// Running sums per pixel; the two brightest and the darkest values are kept aside so that a plane or a
// satellite, which is in one or two of the photos at any one place, can be left out at the end.
struct Pile {
    int w = 0, h = 0;
    Mode mode = Mode::Clean;
    std::vector<float> sum, sq, top, top2, low;
    std::vector<quint16> count;
    void start(int ww, int hh, Mode m)
    {
        w = ww;
        h = hh;
        mode = m;
        const size_t n = size_t(w) * h * 3;
        sum.assign(n, 0.f);
        count.assign(size_t(w) * h, 0);
        if (m == Mode::Clean) {
            sq.assign(n, 0.f);
            top.assign(n, -1.f);
            top2.assign(n, -1.f);
            low.assign(n, 1e9f);
        }
    }
    void add(size_t pixel, const float* v)
    {
        ++count[pixel];
        for (size_t i = pixel * 3, c = 0; c < 3; ++c, ++i) {
            const float x = v[c];
            if (mode == Mode::Trails) {
                sum[i] = std::max(sum[i], x);
                continue;
            }
            sum[i] += x;
            if (mode == Mode::Clean) {
                sq[i] += x * x;
                low[i] = std::min(low[i], x);
                if (x > top[i]) {
                    top2[i] = top[i];
                    top[i] = x;
                } else if (x > top2[i]) {
                    top2[i] = x;
                }
            }
        }
    }
    Frame result() const
    {
        Frame f;
        f.w = w;
        f.h = h;
        f.d.resize(sum.size());
        parallelRows(h, [&](int y) {
            for (size_t p = size_t(y) * w, e = p + size_t(w); p < e; ++p)
                for (size_t i = p * 3; i < p * 3 + 3; ++i) {
                    const int n = count[p];
                    if (mode == Mode::Trails || n == 0) {
                        f.d[i] = sum[i];
                        continue;
                    }
                    double s = sum[i], q = mode == Mode::Clean ? sq[i] : 0;
                    int left = n;
                    if (mode == Mode::Clean && n >= 4) {
                        // How far apart the others are (without the odd ones out themselves).
                        const double core = s - top[i] - top2[i] - low[i], coreSq = q - double(top[i]) * top[i] - double(top2[i]) * top2[i] - double(low[i]) * low[i];
                        const int m = n - 3;
                        const double mean = core / m;
                        // Few photos say little about the spread: allow for noise that grows with brightness.
                        const double sd = std::sqrt(std::max(0.0, coreSq / m - mean * mean)) + 0.0015 + 0.03 * std::fabs(mean);
                        const double far = n < 8 ? 5.0 : 3.5;
                        for (float v : {top[i], top2[i], low[i]})
                            if (std::fabs(v - mean) > far * sd) {
                                s -= v;
                                --left;
                            }
                    }
                    f.d[i] = float(std::max(0.0, s / std::max(1, left)));
                }
        });
        return f;
    }
};

// Everything below the lowest stars: the landscape. Found from all photos' stars together, in the first
// photo's own coordinates. `limit` gets the row for every column; h = no ground.
std::vector<double> skyline(const std::vector<Star>& stars, int w, int h)
{
    const int bins = 24;
    std::vector<double> low(bins, 0);
    std::vector<int> n(bins, 0);
    for (const Star& s : stars) {
        const int b = std::clamp(int(s.at.x() * bins / w), 0, bins - 1);
        low[size_t(b)] = std::max(low[size_t(b)], s.at.y());
        ++n[size_t(b)];
    }
    // A single light in the landscape (a lamp) must not pull the line down: compare with the neighbours.
    std::vector<double> line(bins);
    for (int b = 0; b < bins; ++b) {
        std::vector<double> v;
        for (int k = -2; k <= 2; ++k)
            if (b + k >= 0 && b + k < bins && n[size_t(b + k)] > 0)
                v.push_back(low[size_t(b + k)]);
        std::sort(v.begin(), v.end());
        line[size_t(b)] = v.empty() ? 0 : v[v.size() / 2];
    }
    std::vector<double> out(static_cast<size_t>(w));
    for (int x = 0; x < w; ++x) {
        const double b = std::clamp((x + 0.5) * bins / w - 0.5, 0.0, bins - 1.0);
        const int i = std::min(bins - 2, int(b));
        out[size_t(x)] = line[size_t(i)] + (line[size_t(i) + 1] - line[size_t(i)]) * (b - i);
    }
    return out;
}

} // namespace

Frame fromImage(const QImage& in)
{
    Frame f;
    if (in.isNull())
        return f;
    const QImage img = in.convertToFormat(QImage::Format_RGBA64);
    const auto& t = linearTable();
    f.w = img.width();
    f.h = img.height();
    f.d.resize(size_t(f.w) * f.h * 3);
    parallelRows(f.h, [&](int y) {
        const QRgba64* s = reinterpret_cast<const QRgba64*>(img.constScanLine(y));
        float* o = f.d.data() + size_t(y) * f.w * 3;
        for (int x = 0; x < f.w; ++x, o += 3) {
            o[0] = t[s[x].red()];
            o[1] = t[s[x].green()];
            o[2] = t[s[x].blue()];
        }
    });
    return f;
}

Frame load(const QString& path, QString* why)
{
    if (ExtraFormats::isRaw(QFileInfo(path).suffix())) {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
            RawDecode::Options o;
            o.autoBright = false; // every photo has to keep the same brightness
            o.highlights = 0;
            const QImage img = RawDecode::decode(file.readAll(), why, nullptr, o);
            if (!img.isNull())
                return fromImage(img);
        }
    }
    std::unique_ptr<Document> d(Document::load(path, why, nullptr));
    if (!d)
        return {};
    return fromImage(HighBit::isDeep(d.get()) ? Compositor::render16(*d->root(), d->size()) : d->image());
}

QImage toImage(const Frame& f)
{
    if (f.isNull())
        return {};
    QImage img(f.w, f.h, QImage::Format_RGBA64_Premultiplied);
    parallelRows(f.h, [&](int y) {
        const float* s = f.d.data() + size_t(y) * f.w * 3;
        QRgba64* o = reinterpret_cast<QRgba64*>(img.scanLine(y));
        for (int x = 0; x < f.w; ++x, s += 3) {
            auto c = [](float v) { return quint16(std::clamp(HighBit::fromLinear(v), 0.f, 1.f) * 65535.f + 0.5f); };
            o[x] = qRgba64(c(s[0]), c(s[1]), c(s[2]), 65535);
        }
    });
    return img;
}

std::vector<Star> findStars(const Frame& f, int most)
{
    if (f.w < 16 || f.h < 16)
        return {};
    // Brightness, lightly smoothed so that single hot pixels don't count as stars.
    std::vector<float> raw(size_t(f.w) * f.h), g(raw.size());
    parallelRows(f.h, [&](int y) {
        for (int x = 0; x < f.w; ++x)
            raw[size_t(y) * f.w + x] = std::sqrt(std::max(0.f, lum(f.d.data() + (size_t(y) * f.w + x) * 3)));
    });
    parallelRows(f.h, [&](int y) {
        for (int x = 0; x < f.w; ++x) {
            float s = 0;
            const int y0 = std::max(0, y - 1), y2 = std::min(f.h - 1, y + 1), x0 = std::max(0, x - 1), x2 = std::min(f.w - 1, x + 1);
            const int ys[3] = {y0, y, y2}, xs[3] = {x0, x, x2};
            for (int j = 0; j < 3; ++j)
                for (int i = 0; i < 3; ++i)
                    s += raw[size_t(ys[j]) * f.w + xs[i]] * (j == 1 ? 2.f : 1.f) * (i == 1 ? 2.f : 1.f);
            g[size_t(y) * f.w + x] = s / 16.f;
        }
    });
    // Sky brightness and noise per tile.
    const int tile = std::clamp(std::min(f.w, f.h) / 16, 16, 128);
    const int tw = (f.w + tile - 1) / tile, th = (f.h + tile - 1) / tile;
    std::vector<float> base(size_t(tw) * th), noise(base.size());
    parallelRows(th, [&](int ty) {
        std::vector<float> v;
        for (int tx = 0; tx < tw; ++tx) {
            v.clear();
            for (int y = ty * tile; y < std::min(f.h, (ty + 1) * tile); y += 2)
                for (int x = tx * tile; x < std::min(f.w, (tx + 1) * tile); x += 2)
                    v.push_back(g[size_t(y) * f.w + x]);
            const float m = medianOf(v);
            for (float& x : v)
                x = std::fabs(x - m);
            base[size_t(ty) * tw + tx] = m;
            noise[size_t(ty) * tw + tx] = medianOf(v) * 1.48f;
        }
    });
    // Between the tiles' middles.
    auto smooth = [&](const std::vector<float>& t, int x, int y) {
        const float u = std::clamp((x + 0.5f) / tile - 0.5f, 0.f, float(tw - 1)), v = std::clamp((y + 0.5f) / tile - 0.5f, 0.f, float(th - 1));
        const int i = std::min(int(u), std::max(0, tw - 2)), j = std::min(int(v), std::max(0, th - 2));
        const int i1 = std::min(i + 1, tw - 1), j1 = std::min(j + 1, th - 1);
        const float a = u - i, b = v - j;
        return (t[size_t(j) * tw + i] * (1 - a) + t[size_t(j) * tw + i1] * a) * (1 - b) + (t[size_t(j1) * tw + i] * (1 - a) + t[size_t(j1) * tw + i1] * a) * b;
    };
    std::vector<std::vector<Star>> perRow(static_cast<size_t>(f.h));
    const int r = 4;
    parallelRows(f.h, [&](int y) {
        if (y < r || y >= f.h - r)
            return;
        for (int x = r; x < f.w - r; ++x) {
            const float v = g[size_t(y) * f.w + x];
            const float bg = smooth(base, x, y), nz = smooth(noise, x, y);
            if (v < bg + std::max(6.f * nz, 0.012f))
                continue;
            bool peak = true;
            for (int j = -2; j <= 2 && peak; ++j)
                for (int i = -2; i <= 2; ++i) {
                    if (!i && !j)
                        continue;
                    const float o = g[size_t(y + j) * f.w + x + i];
                    if (o > v || (o == v && (j < 0 || (j == 0 && i < 0)))) {
                        peak = false;
                        break;
                    }
                }
            if (!peak)
                continue;
            // The centre of its light, and whether it is a small round spot (not an edge or a lit window).
            double s = 0, sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0;
            for (int j = -r; j <= r; ++j)
                for (int i = -r; i <= r; ++i) {
                    const double k = std::max(0.f, g[size_t(y + j) * f.w + x + i] - bg - 2 * nz);
                    s += k;
                    sx += k * i;
                    sy += k * j;
                    sxx += k * i * i;
                    syy += k * j * j;
                    sxy += k * i * j;
                }
            if (s <= 0)
                continue;
            const double mx = sx / s, my = sy / s, vx = sxx / s - mx * mx, vy = syy / s - my * my, vxy = sxy / s - mx * my;
            const double mid = (vx + vy) / 2, dif = std::sqrt((vx - vy) * (vx - vy) / 4 + vxy * vxy);
            if (mid + dif > 6.0 || (mid + dif) > 5.0 * std::max(0.25, mid - dif) || std::hypot(mx, my) > 1.6)
                continue;
            perRow[size_t(y)].push_back({QPointF(x + mx, y + my), float(s)});
        }
    });
    std::vector<Star> all;
    for (auto& v : perRow)
        all.insert(all.end(), v.begin(), v.end());
    std::sort(all.begin(), all.end(), [](const Star& a, const Star& b) { return a.flux > b.flux; });
    // The brightest ones, but no more than a share from each part of the picture.
    const int parts = 6;
    std::vector<int> have(size_t(parts) * parts, 0);
    std::vector<Star> out;
    for (const Star& s : all) {
        int& n = have[size_t(std::min(parts - 1, int(s.at.y() * parts / f.h))) * parts + size_t(std::min(parts - 1, int(s.at.x() * parts / f.w)))];
        if (n >= std::max(3, most / 12))
            continue;
        ++n;
        out.push_back(s);
        if (int(out.size()) >= most)
            break;
    }
    return out;
}

QPointF Warp::map(double px, double py) const
{
    const auto t = terms((px - cx) / scale, (py - cy) / scale);
    double ox = 0, oy = 0;
    for (size_t i = 0; i < 6; ++i) {
        ox += x[i] * t[i];
        oy += y[i] * t[i];
    }
    return {ox, oy};
}

Warp Warp::identity(int w, int h)
{
    Warp p;
    p.cx = w / 2.0;
    p.cy = h / 2.0;
    p.scale = w / 2.0;
    p.x = {p.cx, p.scale, 0, 0, 0, 0};
    p.y = {p.cy, 0, p.scale, 0, 0, 0};
    p.matched = 1;
    return p;
}

Warp match(const std::vector<Star>& ref, const std::vector<Star>& stars, int w, int h)
{
    Warp none = Warp::identity(w, h);
    none.matched = 0;
    if (ref.size() < 5 || stars.size() < 5)
        return none;
    const double size = std::hypot(w, h);
    // Triangles of bright stars look the same however the picture is turned or moved: the lengths of their
    // sides, divided by the longest one, find the partner.
    struct Tri {
        double a, b;   // shorter sides / longest
        double len;
        int p[3];      // opposite the longest, middle, shortest side
        bool turn;     // clockwise or not
    };
    auto triangles = [&](const std::vector<Star>& s) {
        std::vector<Tri> out;
        const int n = std::min(int(s.size()), 60);
        for (int i = 0; i < n; ++i) {
            // Each star with its nearest neighbours: these stay together when the edge of the picture moves.
            std::vector<std::pair<double, int>> near;
            for (int j = 0; j < n; ++j)
                if (j != i)
                    near.push_back({std::hypot(s[size_t(i)].at.x() - s[size_t(j)].at.x(), s[size_t(i)].at.y() - s[size_t(j)].at.y()), j});
            std::sort(near.begin(), near.end());
            near.resize(std::min<size_t>(near.size(), 8));
            for (size_t a = 0; a < near.size(); ++a)
                for (size_t b = a + 1; b < near.size(); ++b) {
                    const int v[3] = {i, near[a].second, near[b].second};
                    if (i > v[1] && i > v[2])
                        continue;
                    const QPointF p[3] = {s[size_t(v[0])].at, s[size_t(v[1])].at, s[size_t(v[2])].at};
                    std::array<std::pair<double, int>, 3> side;
                    for (int k = 0; k < 3; ++k) {
                        const QPointF d = p[(k + 1) % 3] - p[(k + 2) % 3];
                        side[size_t(k)] = {std::hypot(d.x(), d.y()), k};
                    }
                    std::sort(side.begin(), side.end());
                    if (side[2].first < size * 0.015 || side[0].first < side[2].first * 0.15)
                        continue;
                    Tri t;
                    t.len = side[2].first;
                    t.a = side[1].first / t.len;
                    t.b = side[0].first / t.len;
                    for (int k = 0; k < 3; ++k)
                        t.p[k] = v[side[size_t(2 - k)].second];
                    const QPointF u = s[size_t(t.p[1])].at - s[size_t(t.p[0])].at, q = s[size_t(t.p[2])].at - s[size_t(t.p[0])].at;
                    t.turn = u.x() * q.y() - u.y() * q.x() > 0;
                    out.push_back(t);
                }
        }
        std::sort(out.begin(), out.end(), [](const Tri& x, const Tri& y) { return x.a < y.a; });
        return out;
    };
    const auto ta = triangles(ref), tb = triangles(stars);
    QHash<int, int> votes; // ref index * 1000 + star index
    for (const Tri& t : ta) {
        const double tol = 0.004 + 1.0 / t.len;
        auto it = std::lower_bound(tb.begin(), tb.end(), t.a - tol, [](const Tri& x, double v) { return x.a < v; });
        for (; it != tb.end() && it->a <= t.a + tol; ++it)
            if (it->turn == t.turn && std::fabs(it->b - t.b) < tol && std::fabs(it->len / t.len - 1) < 0.03)
                for (int k = 0; k < 3; ++k)
                    ++votes[t.p[k] * 1000 + it->p[k]];
    }
    std::vector<std::pair<int, int>> ranked;
    for (auto it = votes.begin(); it != votes.end(); ++it)
        ranked.push_back({it.value(), it.key()});
    std::sort(ranked.begin(), ranked.end(), [](auto& a, auto& b) { return a.first != b.first ? a.first > b.first : a.second < b.second; });
    ranked.resize(std::min<size_t>(ranked.size(), 50));

    // Quick look-up of the star nearest to a place.
    const double cell = std::max(8.0, size / 80);
    QHash<quint64, std::vector<int>> grid;
    auto key = [&](double x, double y) { return (quint64(quint32(int(std::floor(x / cell)))) << 32) | quint32(int(std::floor(y / cell))); };
    for (size_t i = 0; i < stars.size(); ++i)
        grid[key(stars[i].at.x(), stars[i].at.y())].push_back(int(i));
    auto nearest = [&](QPointF p, double within) {
        int best = -1;
        double bd = within;
        for (int j = -1; j <= 1; ++j)
            for (int i = -1; i <= 1; ++i) {
                const auto it = grid.constFind(key(p.x() + i * cell, p.y() + j * cell));
                if (it == grid.constEnd())
                    continue;
                for (int s : it.value()) {
                    const double d = std::hypot(stars[size_t(s)].at.x() - p.x(), stars[size_t(s)].at.y() - p.y());
                    if (d < bd) {
                        bd = d;
                        best = s;
                    }
                }
            }
        return best;
    };
    // Any two pairs that agree give a turn and a shift: keep the one that most stars go along with.
    Warp best = none;
    const double loose = std::max(3.0, size * 0.0015);
    for (size_t i = 0; i < ranked.size(); ++i)
        for (size_t j = i + 1; j < ranked.size(); ++j) {
            const Star &r1 = ref[size_t(ranked[i].second / 1000)], &r2 = ref[size_t(ranked[j].second / 1000)];
            const Star &s1 = stars[size_t(ranked[i].second % 1000)], &s2 = stars[size_t(ranked[j].second % 1000)];
            const QPointF dr = r2.at - r1.at, ds = s2.at - s1.at;
            const double lr = std::hypot(dr.x(), dr.y()), ls = std::hypot(ds.x(), ds.y());
            if (lr < size * 0.05 || std::fabs(ls / lr - 1) > 0.03)
                continue;
            const double c = (dr.x() * ds.x() + dr.y() * ds.y()) / (lr * lr), s = (dr.x() * ds.y() - dr.y() * ds.x()) / (lr * lr);
            Warp t = none;
            const double ox = t.cx - r1.at.x(), oy = t.cy - r1.at.y();
            t.x = {s1.at.x() + c * ox - s * oy, c * t.scale, -s * t.scale, 0, 0, 0};
            t.y = {s1.at.y() + s * ox + c * oy, s * t.scale, c * t.scale, 0, 0, 0};
            for (size_t k = 0; k < std::min<size_t>(ref.size(), 120); ++k)
                t.matched += nearest(t.map(ref[k].at.x(), ref[k].at.y()), loose) >= 0;
            if (t.matched > best.matched)
                best = t;
        }
    if (best.matched < 5)
        return none;
    // Refine with every star: first straight, then with the curve that wide lenses need.
    for (int step = 0; step < 6; ++step) {
        const double within = step == 0 ? loose * 1.5 : step < 3 ? loose : std::max(1.5, loose * 0.5);
        std::vector<std::array<double, 6>> rows;
        std::vector<double> tx, ty;
        for (const Star& r : ref) {
            const int s = nearest(best.map(r.at.x(), r.at.y()), within);
            if (s < 0)
                continue;
            rows.push_back(terms((r.at.x() - best.cx) / best.scale, (r.at.y() - best.cy) / best.scale));
            tx.push_back(stars[size_t(s)].at.x());
            ty.push_back(stars[size_t(s)].at.y());
        }
        const int n = step >= 1 && rows.size() >= 30 ? 6 : 3;
        Warp t = best;
        if (rows.size() < 5 || !solve(rows, tx, {}, n, &t.x) || !solve(rows, ty, {}, n, &t.y))
            break;
        t.matched = int(rows.size());
        best = t;
    }
    // By chance a few stars always fall together: ask for a fair share of them.
    const int expected = int(std::min(ref.size(), stars.size()));
    if (best.matched < std::max(5, expected / 6))
        return none;
    return best;
}

Result runFrames(int count, const std::function<Frame(int)>& light, const Frame& dark, const Options& o,
                 const std::function<bool(double, const QString&)>& progress, QString* why)
{
    Result r;
    Pile sky, still;
    std::vector<Star> refStars, allStars;
    int w = 0, h = 0;
    const bool align = o.mode != Mode::Trails;
    const bool ground = align && o.keepGround;
    double drift = 0;
    for (int i = 0; i < count; ++i) {
        if (progress && !progress(double(i) / count, QString("Photo %1 of %2").arg(i + 1).arg(count)))
            return {};
        Frame f = light(i);
        if (f.isNull()) {
            r.skipped.push_back(QString::number(i));
            continue;
        }
        if (!w) {
            w = f.w;
            h = f.h;
            sky.start(w, h, o.mode);
            if (ground)
                still.start(w, h, Mode::Clean);
        } else if (f.w != w || f.h != h) {
            r.skipped.push_back(QString::number(i));
            continue;
        }
        if (dark.w == w && dark.h == h)
            parallelRows(h, [&](int y) {
                for (size_t k = size_t(y) * w * 3, e = k + size_t(w) * 3; k < e; ++k)
                    f.d[k] = std::max(0.f, f.d[k] - dark.d[k]);
            });
        Warp warp = Warp::identity(w, h);
        if (align) {
            const std::vector<Star> stars = findStars(f);
            if (refStars.empty()) {
                if (stars.size() < 5) {
                    r.skipped.push_back(QString::number(i));
                    continue;
                }
                refStars = stars;
            } else {
                warp = match(refStars, stars, w, h);
                if (!warp.matched) {
                    r.skipped.push_back(QString::number(i));
                    continue;
                }
                for (const QPointF& c : {QPointF(0, 0), QPointF(w, 0), QPointF(0, h), QPointF(w, h)})
                    drift = std::max(drift, std::hypot(warp.map(c.x(), c.y()).x() - c.x(), warp.map(c.x(), c.y()).y() - c.y()));
            }
            // Only stars that moved along with the sky say where the sky ends; lamps stand still.
            for (const Star& s : stars)
                allStars.push_back(s);
        }
        const bool same = !align || r.used == 0;
        parallelRows(h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const size_t p = size_t(y) * w + x;
                const float* here = f.d.data() + p * 3;
                float v[3];
                if (same) {
                    sky.add(p, here);
                } else {
                    const QPointF q = warp.map(x, y);
                    if (sample(f, q.x(), q.y(), v))
                        sky.add(p, v);
                }
                if (ground)
                    still.add(p, here);
            }
        });
        ++r.used;
    }
    if (r.used == 0) {
        if (why)
            *why = align ? "No stars were found in these photos. Star trails don't need them: choose \"Star trails\" instead."
                         : "None of the photos could be read.";
        return {};
    }
    if (progress && !progress(1.0, "Putting it together"))
        return {};
    r.sky = sky.result();
    sky = Pile();
    // The landscape only needs care when the sky moved against it.
    if (ground && r.used > 1 && drift > 1.5) {
        const std::vector<double> line = skyline(allStars, w, h);
        const double soft = std::max(6.0, h * 0.02), gap = h * 0.02;
        QImage mask(w, h, QImage::Format_Grayscale8);
        double most = 0;
        for (double v : line)
            most = std::max(most, h - v);
        if (most > h * 0.06) {
            for (int y = 0; y < h; ++y) {
                uchar* m = mask.scanLine(y);
                for (int x = 0; x < w; ++x)
                    m[x] = uchar(std::clamp((y - line[size_t(x)] - gap) / soft, 0.0, 1.0) * 255 + 0.5);
            }
            r.groundMask = mask;
            r.ground = still.result();
        }
    }
    return r;
}

Result run(const QStringList& lights, const QStringList& darks, const Options& o,
           const std::function<bool(double, const QString&)>& progress, QString* why)
{
    // Dark photos (taken with the cap on) show the sensor's own glow and hot pixels.
    Frame dark;
    if (!darks.isEmpty()) {
        Pile pile;
        int n = 0;
        for (const QString& p : darks) {
            if (progress && !progress(0, "Dark photo " + QFileInfo(p).fileName()))
                return {};
            const Frame f = load(p, nullptr);
            if (f.isNull() || (n && (f.w != pile.w || f.h != pile.h)))
                continue;
            if (!n++)
                pile.start(f.w, f.h, Mode::Average);
            parallelRows(f.h, [&](int y) {
                for (int x = 0; x < f.w; ++x)
                    pile.add(size_t(y) * f.w + x, f.d.data() + (size_t(y) * f.w + x) * 3);
            });
        }
        if (n)
            dark = pile.result();
    }
    QString lastWhy;
    Result r = runFrames(int(lights.size()), [&](int i) { return load(lights[i], &lastWhy); }, dark, o, progress, why);
    for (QString& s : r.skipped)
        s = QFileInfo(lights[s.toInt()]).fileName();
    return r;
}

void finish(Frame& sky, Frame& ground, const QImage& mask, const Finish& f)
{
    if (sky.isNull())
        return;
    const int w = sky.w, h = sky.h;
    // The sky's own brightness in a grid of small areas (median, so stars don't count).
    const int nx = 16, ny = 12;
    struct Spot {
        double u, v;
        float c[3];
    };
    std::vector<Spot> spots;
    for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i) {
            const int x0 = i * w / nx, x1 = (i + 1) * w / nx, y0 = j * h / ny, y1 = (j + 1) * h / ny;
            if (!mask.isNull() && qMax(mask.constScanLine((y0 + y1) / 2)[(x0 + x1) / 2], mask.constScanLine(std::min(h, y1) - 1)[(x0 + x1) / 2]) > 8)
                continue;
            const int step = std::max(1, (x1 - x0) / 24);
            std::vector<float> v[3];
            for (int y = y0; y < y1; y += step)
                for (int x = x0; x < x1; x += step)
                    for (size_t c = 0; c < 3; ++c)
                        v[c].push_back(sky.d[(size_t(y) * w + x) * 3 + c]);
            Spot s{((x0 + x1) / 2.0 - w / 2.0) / (w / 2.0), ((y0 + y1) / 2.0 - h / 2.0) / (w / 2.0), {}};
            for (size_t c = 0; c < 3; ++c)
                s.c[c] = medianOf(v[c]);
            spots.push_back(s);
        }
    std::array<double, 6> fit[3]{};
    float floor_[3] = {};
    for (size_t c = 0; c < 3; ++c) {
        std::vector<std::array<double, 6>> rows;
        std::vector<double> val, weight;
        std::vector<float> all;
        for (const Spot& s : spots) {
            rows.push_back(terms(s.u, s.v));
            val.push_back(s.c[c]);
            weight.push_back(1);
            all.push_back(s.c[c]);
        }
        if (all.empty())
            break;
        std::sort(all.begin(), all.end());
        floor_[c] = all[all.size() / 10];
        // The Milky Way is brighter than the glow around it: places above the curve count less each round.
        for (int round = 0; round < 5; ++round) {
            if (!solve(rows, val, weight, rows.size() >= 12 ? 6 : 1, &fit[c]))
                break;
            double spread = 1e-5;
            std::vector<float> off;
            for (size_t k = 0; k < rows.size(); ++k) {
                double e = val[k];
                for (size_t t = 0; t < 6; ++t)
                    e -= fit[c][t] * rows[k][t];
                off.push_back(float(e));
            }
            std::vector<float> a;
            for (float e : off)
                a.push_back(std::fabs(e));
            spread += medianOf(a) * 1.5;
            for (size_t k = 0; k < off.size(); ++k)
                weight[k] = off[k] <= 0 ? 1.0 : 1.0 / (1.0 + std::pow(off[k] / spread, 2.0));
        }
    }
    // Take the glow away, down to an even, colorless dark sky.
    const float even = std::min({floor_[0], floor_[1], floor_[2]}) * 0.6f;
    if (f.glow > 0)
        parallelRows(h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const auto t = terms((x - w / 2.0) / (w / 2.0), (y - h / 2.0) / (w / 2.0));
                for (size_t c = 0; c < 3; ++c) {
                    double g = 0;
                    for (size_t k = 0; k < 6; ++k)
                        g += fit[c][k] * t[k];
                    float& v = sky.d[(size_t(y) * w + x) * 3 + c];
                    v = std::max(0.f, v - float(f.glow * std::max(0.0, g - even)));
                }
            }
        });
    // Brighten: the dark sky goes to a fixed soft grey, bright stars stay below white.
    std::vector<float> dark;
    for (const Spot& s : spots) {
        const int x = std::clamp(int(s.u * w / 2 + w / 2.0), 0, w - 1), y = std::clamp(int(s.v * w / 2 + h / 2.0), 0, h - 1);
        std::vector<float> v;
        for (int j = -6; j <= 6; ++j)
            for (int i = -6; i <= 6; ++i)
                v.push_back(lum(sky.d.data() + (size_t(std::clamp(y + j, 0, h - 1)) * w + std::clamp(x + i, 0, w - 1)) * 3));
        dark.push_back(medianOf(v));
    }
    const float bg = std::max(1e-5f, medianOf(dark));
    const float target = HighBit::toLinear(0.12f + 0.10f * float(f.brighten));
    auto curve = [](float v, float k) { return k < 1e-3f ? v : std::asinh(v * k) / std::asinh(k); };
    // Strength of the curve that brings the sky's brightness to the target (more brightening = a brighter sky).
    float k = 0;
    if (f.brighten > 0 && bg < target) {
        float lo = 0, hi = 20000;
        for (int i = 0; i < 40; ++i) {
            const float m = (lo + hi) / 2;
            (curve(bg, m) < target ? lo : hi) = m;
        }
        k = lo * float(f.brighten);
    }
    const float sat = 1.f + float(f.saturation);
    auto apply = [&](Frame& img, float strength) {
        parallelRows(img.h, [&](int y) {
            float* p = img.d.data() + size_t(y) * img.w * 3;
            for (int x = 0; x < img.w; ++x, p += 3) {
                const float l = std::max(1e-6f, lum(p));
                const float gain = curve(std::min(l, 1.f), strength) / l;
                const float nl = l * gain;
                for (int c = 0; c < 3; ++c)
                    p[c] = std::clamp(nl + (p[c] * gain - nl) * sat, 0.f, 1.f);
            }
        });
    };
    apply(sky, k);
    if (!ground.isNull())
        apply(ground, k * 0.6f);
}

} // namespace StarStack
