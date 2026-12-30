#include "LayerSplit.h"

#include "FilterUtil.h"
#include "Matting.h"

#include <QPainter>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <vector>

using Filters::util::parallelRows;

namespace LayerSplit {

namespace {

float smooth(float from, float to, float v)
{
    const float t = std::clamp((v - from) / (to - from), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

// Four floats per pixel: color 0..1 (not multiplied) and one more value.
struct Plane {
    int w = 0, h = 0;
    std::vector<std::array<float, 4>> px;
    Plane() = default;
    Plane(int ww, int hh) : w(ww), h(hh), px(size_t(ww) * hh, {0, 0, 0, 0}) {}
    std::array<float, 4>& at(int x, int y) { return px[size_t(y) * w + x]; }
    const std::array<float, 4>& at(int x, int y) const { return px[size_t(y) * w + x]; }
    std::array<float, 4> between(float x, float y) const
    {
        x = std::clamp(x, 0.f, float(w - 1));
        y = std::clamp(y, 0.f, float(h - 1));
        const int x0 = int(x), y0 = int(y), x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
        const float fx = x - x0, fy = y - y0;
        const auto &a = at(x0, y0), &b = at(x1, y0), &c = at(x0, y1), &d = at(x1, y1);
        std::array<float, 4> r;
        for (int i = 0; i < 4; ++i)
            r[i] = (a[i] * (1 - fx) + b[i] * fx) * (1 - fy) + (c[i] * (1 - fx) + d[i] * fx) * fy;
        return r;
    }
};

Plane planeOf(const QImage& img)
{
    const QImage s = img.convertToFormat(QImage::Format_RGBA8888);
    Plane p(s.width(), s.height());
    parallelRows(p.h, [&](int y) {
        const uchar* r = s.constScanLine(y);
        for (int x = 0; x < p.w; ++x)
            for (int i = 0; i < 4; ++i)
                p.at(x, y)[i] = r[x * 4 + i] / 255.f;
    });
    return p;
}

// Spreads values into the places that have none: the 4th number says how much a pixel's value counts (0..1).
// Averages go down a pyramid, and come up again into the gaps.
void fillGaps(Plane& p)
{
    if (p.w <= 1 && p.h <= 1)
        return;
    Plane half((p.w + 1) / 2, (p.h + 1) / 2);
    for (int y = 0; y < half.h; ++y)
        for (int x = 0; x < half.w; ++x) {
            float sum = 0, most = 0;
            std::array<float, 4>& o = half.at(x, y);
            for (int j = 0; j < 2; ++j)
                for (int i = 0; i < 2; ++i) {
                    if (2 * x + i >= p.w || 2 * y + j >= p.h)
                        continue;
                    const auto& s = p.at(2 * x + i, 2 * y + j);
                    for (int c = 0; c < 3; ++c)
                        o[c] += s[c] * s[3];
                    sum += s[3];
                    most = std::max(most, s[3]);
                }
            if (sum > 0)
                for (int c = 0; c < 3; ++c)
                    o[c] /= sum;
            o[3] = most;
        }
    fillGaps(half);
    parallelRows(p.h, [&](int y) {
        for (int x = 0; x < p.w; ++x) {
            auto& o = p.at(x, y);
            if (o[3] >= 1)
                continue;
            const auto s = half.between((x - 0.5f) / 2, (y - 0.5f) / 2);
            for (int c = 0; c < 3; ++c)
                o[c] = o[c] * o[3] + s[c] * (1 - o[3]);
            o[3] = 1; // (everything is filled from here up; only the first level's gaps matter)
        }
    });
}

// The highest value within `radius` of each pixel.
std::vector<float> spread(std::vector<float> v, int w, int h, int radius)
{
    std::vector<float> o(v.size());
    parallelRows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            float m = 0;
            for (int i = std::max(0, x - radius); i <= std::min(w - 1, x + radius); ++i)
                m = std::max(m, v[size_t(y) * w + i]);
            o[size_t(y) * w + x] = m;
        }
    });
    parallelRows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            float m = 0;
            for (int i = std::max(0, y - radius); i <= std::min(h - 1, y + radius); ++i)
                m = std::max(m, o[size_t(i) * w + x]);
            v[size_t(y) * w + x] = m;
        }
    });
    return v;
}

QImage alphaImage(const Plane& p)
{
    QImage a(p.w, p.h, QImage::Format_Grayscale8);
    for (int y = 0; y < p.h; ++y)
        for (int x = 0; x < p.w; ++x)
            a.scanLine(y)[x] = uchar(std::lround(std::clamp(p.at(x, y)[3], 0.f, 1.f) * 255));
    return a;
}

QRect boundsOf(const std::vector<float>& a, int w, int h, float above)
{
    int l = w, t = h, r = -1, b = -1;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (a[size_t(y) * w + x] > above) {
                l = std::min(l, x);
                r = std::max(r, x);
                t = std::min(t, y);
                b = std::max(b, y);
            }
    return r < 0 ? QRect() : QRect(QPoint(l, t), QPoint(r, b));
}

} // namespace

QList<QImage> apart(const QImage& given, int most)
{
    const int w = given.width(), h = given.height();
    // A little wider first: letters of a word, and a dot and its i, belong together.
    std::vector<float> wide(size_t(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            wide[size_t(y) * w + x] = given.constScanLine(y)[x];
    wide = spread(std::move(wide), w, h, std::max(1, int(std::lround(std::sqrt(double(w) * h) * 0.007))));
    QImage alpha(w, h, QImage::Format_Grayscale8);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            alpha.scanLine(y)[x] = uchar(wide[size_t(y) * w + x]);
    std::vector<int> label(size_t(w) * h, -1);
    struct Thing {
        int number;
        qint64 area;
        double cx, cy;
    };
    std::vector<Thing> things;
    std::vector<int> stack;
    for (int start = 0; start < w * h; ++start) {
        if (label[size_t(start)] >= 0 || alpha.constScanLine(start / w)[start % w] <= 24)
            continue;
        Thing t{int(things.size()), 0, 0, 0};
        label[size_t(start)] = t.number;
        stack.assign(1, start);
        while (!stack.empty()) {
            const int i = stack.back(), x = i % w, y = i / w;
            stack.pop_back();
            ++t.area;
            t.cx += x;
            t.cy += y;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = x + dx, ny = y + dy;
                    if (nx < 0 || ny < 0 || nx >= w || ny >= h || label[size_t(ny) * w + nx] >= 0 || alpha.constScanLine(ny)[nx] <= 24)
                        continue;
                    label[size_t(ny) * w + nx] = t.number;
                    stack.push_back(ny * w + nx);
                }
        }
        t.cx /= double(t.area);
        t.cy /= double(t.area);
        things.push_back(t);
    }
    std::vector<Thing> big = things;
    std::sort(big.begin(), big.end(), [](const Thing& a, const Thing& b) { return a.area > b.area; });
    const qint64 speck = std::max<qint64>(16, qint64(w) * h / 1500);
    size_t keep = 0;
    while (keep < big.size() && keep < size_t(std::max(1, most)) && (keep == 0 || big[keep].area >= speck))
        ++keep;
    big.resize(keep);
    if (big.empty())
        return {};
    // Every pixel goes to the nearest kept thing, also the soft rim around it: a wave that starts at all of them.
    std::vector<int> owner(size_t(w) * h, -1);
    std::vector<int> wave, next;
    for (int i = 0; i < w * h; ++i)
        for (size_t k = 0; k < big.size(); ++k)
            if (label[size_t(i)] == big[k].number) {
                owner[size_t(i)] = int(k);
                wave.push_back(i);
            }
    while (!wave.empty()) {
        next.clear();
        for (int i : wave) {
            const int x = i % w, y = i / w;
            for (const auto& [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
                const int nx = x + dx, ny = y + dy;
                if (nx < 0 || ny < 0 || nx >= w || ny >= h || owner[size_t(ny) * w + nx] >= 0)
                    continue;
                owner[size_t(ny) * w + nx] = owner[size_t(i)];
                next.push_back(ny * w + nx);
            }
        }
        wave.swap(next);
    }
    // A thing in several parts (a word and its dots) stays whole: small parts take the owner of their middle.
    for (const Thing& t : things) {
        const bool kept = std::any_of(big.begin(), big.end(), [&](const Thing& b) { return b.number == t.number; });
        if (kept)
            continue;
        const int to = owner[size_t(std::clamp(int(t.cy), 0, h - 1)) * w + std::clamp(int(t.cx), 0, w - 1)];
        for (size_t i = 0; i < label.size(); ++i)
            if (label[i] == t.number)
                owner[i] = to;
    }
    QList<QImage> out;
    for (size_t k = 0; k < big.size(); ++k) {
        QImage m(w, h, QImage::Format_Grayscale8);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                m.scanLine(y)[x] = owner[size_t(y) * w + x] == int(k) ? 255 : 0;
        out << m;
    }
    return out;
}

QList<Piece> rebuild(const QImage& picture, const QList<QImage>& given, const Options& o, const std::function<bool(double)>& progress)
{
    if (picture.isNull())
        return {};
    // What each of the model's layers has on it. Nearly empty ones go.
    struct Small {
        Plane p;
        int from = 0;
    };
    std::vector<Small> small;
    const QSize s = given.isEmpty() ? QSize() : given.first().size();
    for (int i = 0; i < given.size(); ++i) {
        if (given[i].isNull())
            continue;
        Small l{planeOf(given[i].size() == s ? given[i] : given[i].scaled(s, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)), i};
        double solid = 0;
        for (auto& v : l.p.px) {
            v[3] = v[3] < 0.03f ? 0.f : v[3] > 0.97f ? 1.f : v[3]; // (the model never quite reaches the ends)
            solid += v[3];
        }
        if (solid > double(l.p.px.size()) * 0.0006)
            small.push_back(std::move(l));
    }
    if (small.empty())
        return {};
    const int sw = s.width(), sh = s.height();
    int n = int(small.size());
    // Sometimes the model puts the same thing on two layers. Only the upper one keeps it, or a copy would stay when it is moved.
    for (int up = 2; up < n; ++up) {
        const QList<QImage> things = apart(alphaImage(small[size_t(up)].p), 40);
        for (int low = 1; low < up; ++low) {
            Plane &a = small[size_t(up)].p, &b = small[size_t(low)].p;
            for (const QImage& thing : things) {
                double solid = 0, same = 0;
                std::vector<float> twice(a.px.size(), 0.f);
                for (int y = 0; y < sh; ++y)
                    for (int x = 0; x < sw; ++x) {
                        const auto &c = a.at(x, y), &d = b.at(x, y);
                        if (!thing.constScanLine(y)[x] || c[3] < 0.1f)
                            continue;
                        twice[size_t(y) * sw + x] = 1;
                        if (c[3] < 0.8f)
                            continue;
                        ++solid;
                        same += d[3] > 0.6f && (std::abs(c[0] - d[0]) + std::abs(c[1] - d[1]) + std::abs(c[2] - d[2])) / 3 < 0.12f;
                    }
                if (solid < 30 || same < solid * 0.5)
                    continue;
                twice = spread(std::move(twice), sw, sh, 2); // with the soft edge of the copy
                for (size_t k = 0; k < twice.size(); ++k)
                    if (twice[k] > 0)
                        b.px[k][3] = 0;
            }
        }
    }
    for (int i = n - 1; i > 0; --i) {
        double solid = 0;
        for (const auto& v : small[size_t(i)].p.px)
            solid += v[3];
        if (solid <= double(sw) * sh * 0.0006)
            small.erase(small.begin() + i);
    }
    n = int(small.size());
    // The bottom layer is what everything stands on, so it has no holes.
    for (auto& v : small[0].p.px)
        v[3] = 1;

    // The model's colors are a little off. Where a layer can be seen, the picture says by how much; from there the
    // difference is spread over its hidden part, so no edge shows between the two.
    const Plane seen = planeOf(picture.convertToFormat(QImage::Format_RGBA8888).scaled(s, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    std::vector<float> open(seen.px.size(), 1.f); // how much of the picture's pixel is what lies below the layers done so far
    for (int i = n - 1; i >= 0; --i) {
        Plane& p = small[size_t(i)].p;
        Plane off(sw, sh);
        double known = 0;
        // Right beside something that lies above, the picture's pixels are mixed with it.
        std::vector<float> above(open.size());
        for (size_t k = 0; k < open.size(); ++k)
            above[k] = 1 - open[k];
        above = spread(std::move(above), sw, sh, 2);
        for (size_t k = 0; k < p.px.size(); ++k) {
            const float sure = smooth(0.85f, 0.98f, (1 - above[k]) * p.px[k][3]) * (seen.px[k][3] > 0.98f ? 1.f : 0.f);
            for (int c = 0; c < 3; ++c)
                off.px[k][c] = seen.px[k][c] - p.px[k][c];
            off.px[k][3] = sure;
            known += sure;
            open[k] *= 1 - p.px[k][3];
        }
        if (known < 8)
            continue;
        fillGaps(off);
        for (size_t k = 0; k < p.px.size(); ++k)
            for (int c = 0; c < 3; ++c)
                p.px[k][c] = std::clamp(p.px[k][c] + off.px[k][c], 0.f, 1.f);
    }
    // under[i]: what the layers below i look like together. (The 4th value isn't used.)
    std::vector<Plane> under(static_cast<size_t>(n));
    under[0] = small[0].p;
    for (int i = 1; i < n; ++i) {
        const Plane& below = i == 1 ? small[0].p : under[size_t(i - 1)];
        under[size_t(i)] = below;
        if (i > 1) {
            const Plane& l = small[size_t(i - 1)].p;
            for (size_t k = 0; k < l.px.size(); ++k)
                for (int c = 0; c < 3; ++c)
                    under[size_t(i)].px[k][c] = l.px[k][c] * l.px[k][3] + below.px[k][c] * (1 - l.px[k][3]);
        }
    }

    const QImage pic = picture.convertToFormat(QImage::Format_RGBA8888);
    const int w = pic.width(), h = pic.height();
    const float kx = float(sw) / w, ky = float(sh) / h;
    const double scale = std::max(double(w) / sw, double(h) / sh);
    // What is left to explain at each pixel: a color, and how sure it is (0 = hidden, only the model knows).
    Plane target(w, h);
    parallelRows(h, [&](int y) {
        const uchar* r = pic.constScanLine(y);
        for (int x = 0; x < w; ++x)
            target.at(x, y) = {r[x * 4] / 255.f, r[x * 4 + 1] / 255.f, r[x * 4 + 2] / 255.f, r[x * 4 + 3] >= 250 ? 1.f : 0.f};
    });
    const bool clear = picture.hasAlphaChannel();

    std::vector<std::vector<Piece>> made(static_cast<size_t>(n)); // for each layer
    int left = std::max(1, o.mostPieces);
    for (int i = n - 1; i >= 0; --i) {
        if (progress && !progress(double(n - 1 - i) / n))
            return {};
        const Plane& p = small[size_t(i)].p;
        std::vector<float> a(size_t(w) * h, 1.f);
        // Two kinds of half-transparent pixels. At the rim of something solid the layer takes what the model's background
        // doesn't explain, and the background there is the model's: otherwise it would keep an outline of the thing. In
        // something thin all over (smoke, a web, a shadow) the picture's detail belongs to what is behind it.
        Plane rim(sw, sh); // how solid it is close by, and how close the layer is
        if (i > 0) {
            std::vector<float> v(p.px.size());
            for (size_t k = 0; k < v.size(); ++k)
                v[k] = p.px[k][3];
            const std::vector<float> wide = spread(v, sw, sh, 4), close = spread(v, sw, sh, 1);
            for (size_t k = 0; k < v.size(); ++k)
                rim.px[k] = {smooth(0.5f, 0.8f, wide[k]), close[k], 0, 0};
        }
        Plane solid = p; // the color of the solid part close by, everywhere
        if (i > 0) {
            for (auto& v : solid.px)
                v[3] = smooth(0.85f, 0.97f, v[3]);
            fillGaps(solid);
        }
        if (i > 0) {
            QImage big = alphaImage(p);
            if (big.size() != pic.size())
                big = big.scaled(pic.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
            // The outline follows the picture's own edges where the layer can be seen there.
            const QImage fine = scale > 1.2 ? Matting::guided(picture, big, std::max(2, int(std::lround(scale * 2))), 2e-4) : big;
            parallelRows(h, [&](int y) {
                const uchar *b = big.constScanLine(y), *f = fine.constScanLine(y);
                for (int x = 0; x < w; ++x) {
                    const float rough = b[x] / 255.f, t = target.at(x, y)[3];
                    float v = rough + (f[x] / 255.f - rough) * t;
                    // Between the color of the thing and the color behind it, a pixel's own color tells how much it is of each.
                    if (t > 0 && rough > 0.01f && rough < 0.99f) {
                        const float fx = (x + 0.5f) * kx - 0.5f, fy = (y + 0.5f) * ky - 0.5f;
                        const auto front = solid.between(fx, fy), back = under[size_t(i)].between(fx, fy);
                        const auto& c = target.at(x, y);
                        float along = 0, apartness = 0;
                        for (int k = 0; k < 3; ++k) {
                            along += (c[k] - back[k]) * (front[k] - back[k]);
                            apartness += (front[k] - back[k]) * (front[k] - back[k]);
                        }
                        const float sure = smooth(0.03f, 0.12f, apartness) * t * rim.between(fx, fy)[0] * smooth(0.01f, 0.04f, rough) * (1 - smooth(0.96f, 0.99f, rough));
                        if (sure > 0)
                            v += (std::clamp((along / apartness - 0.06f) / 0.88f, 0.f, 1.f) - v) * sure;
                    }
                    v = std::clamp(v, 1 - (1 - rough) * 3, rough * 3); // no faint seam around things, or inside them
                    if (v > 0 && v < 0.1f)
                        v += (std::max(0.f, (v - 0.06f) * 2.5f) - v) * rim.between((x + 0.5f) * kx - 0.5f, (y + 0.5f) * ky - 0.5f)[0];
                    v = v < 0.02f ? 0.f : v > 0.98f ? 1.f : v;
                    a[size_t(y) * w + x] = v;
                }
            });
        }
        // The layer's color: what the picture shows, minus what shines through from below.
        QImage out(w, h, QImage::Format_ARGB32_Premultiplied);
        parallelRows(h, [&](int y) {
            QRgb* line = reinterpret_cast<QRgb*>(out.scanLine(y));
            for (int x = 0; x < w; ++x) {
                const float al = a[size_t(y) * w + x];
                auto& t = target.at(x, y);
                const float fx = (x + 0.5f) * kx - 0.5f, fy = (y + 0.5f) * ky - 0.5f;
                const auto edge = i > 0 ? rim.between(fx, fy) : std::array<float, 4>{0, 0, 0, 0};
                const float hides = edge[0] * smooth(0.02f, 0.3f, std::max(edge[1], al)); // here only the model knows what is behind
                if (al <= 0) {
                    line[x] = 0;
                    t[3] *= 1 - hides;
                    continue;
                }
                const auto model = p.between(fx, fy);
                const auto below = i > 0 ? under[size_t(i)].between(fx, fy) : model;
                const float own = (smooth(0.35f, 0.65f, al) * (1 - edge[0]) + edge[0]) * t[3];
                float color[3];
                for (int c = 0; c < 3; ++c) {
                    const float solved = std::clamp((t[c] - (1 - al) * below[c]) / al, 0.f, 1.f);
                    color[c] = model[c] + (solved - model[c]) * own;
                    if (al < 0.97f)
                        t[c] = std::clamp((t[c] - al * color[c]) / (1 - al), 0.f, 1.f);
                }
                t[3] *= (1 - smooth(0.6f, 0.95f, al)) * (1 - hides);
                line[x] = qRgba(int(std::lround(color[0] * al * 255)), int(std::lround(color[1] * al * 255)), int(std::lround(color[2] * al * 255)),
                                int(std::lround(al * 255)));
            }
        });
        if (clear && i == 0) { // what was clear in the picture stays clear
            QPainter q(&out);
            q.setCompositionMode(QPainter::CompositionMode_DestinationIn);
            q.drawImage(0, 0, picture);
        }
        QList<QImage> parts;
        if (o.separate && i > 0 && left > i)
            parts = apart(alphaImage(p), left - i); // (at least one for each layer below)
        if (parts.size() < 2)
            parts = {QImage()};
        std::vector<float> own;
        for (const QImage& part : std::as_const(parts)) {
            if (!part.isNull()) {
                const QImage m = part.scaled(pic.size(), Qt::IgnoreAspectRatio, Qt::FastTransformation);
                own = a;
                parallelRows(h, [&](int y) {
                    const uchar* r = m.constScanLine(y);
                    for (int x = 0; x < w; ++x)
                        if (!r[x])
                            own[size_t(y) * w + x] = 0;
                });
            }
            const std::vector<float>& use = part.isNull() ? a : own;
            const QRect box = i == 0 ? pic.rect() : boundsOf(use, w, h, 0.f);
            if (box.isEmpty())
                continue;
            QImage img = out.copy(box);
            if (!part.isNull())
                for (int y = 0; y < box.height(); ++y) {
                    QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
                    for (int x = 0; x < box.width(); ++x)
                        if (use[size_t(y + box.top()) * w + x + box.left()] <= 0)
                            line[x] = 0;
                }
            made[size_t(i)].push_back({img, box.topLeft(), QString(), small[size_t(i)].from});
        }
        left -= int(made[size_t(i)].size());
    }
    QList<Piece> all;
    for (const auto& layer : made)
        for (const Piece& p : layer)
            all << p;
    if (progress && !progress(1))
        return {};
    return all;
}

QImage leftBehind(const QList<QImage>& layers)
{
    if (layers.size() < 2 || layers.first().isNull())
        return QImage();
    const Plane back = planeOf(layers.first());
    const int w = back.w, h = back.h;
    std::vector<float> hole(size_t(w) * h, 0.f);
    const int around = std::max(2, int(std::lround(std::sqrt(double(w) * h) * 0.012)));
    bool any = false;
    for (int i = 1; i < layers.size(); ++i) {
        if (layers[i].size() != layers.first().size())
            continue;
        const Plane l = planeOf(layers[i]);
        const QList<QImage> things = apart(alphaImage(l), 40);
        for (const QImage& thing : things) {
            // Sums over everything above and to the left: how many pixels there are, and how many look alike.
            std::vector<std::array<int, 2>> sum(size_t(w + 1) * (h + 1), {0, 0});
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const auto &a = l.at(x, y), &b = back.at(x, y);
                    const bool in = thing.constScanLine(y)[x] && a[3] >= 0.8f;
                    const int v[2] = {in, in && (std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2])) / 3 < 0.09f};
                    for (int c = 0; c < 2; ++c)
                        sum[size_t(y + 1) * (w + 1) + x + 1][c] =
                            v[c] + sum[size_t(y) * (w + 1) + x + 1][c] + sum[size_t(y + 1) * (w + 1) + x][c] - sum[size_t(y) * (w + 1) + x][c];
                }
            const int solid = sum.back()[0];
            if (solid < 30)
                continue;
            // A copy is where most pixels of a small neighborhood are alike; a few by chance are none. Often it is only a part of the thing.
            std::vector<size_t> copy;
            int count = 0;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    if (!thing.constScanLine(y)[x] || l.at(x, y)[3] <= 0.1f)
                        continue;
                    const int x0 = std::max(0, x - around), x1 = std::min(w, x + around + 1), y0 = std::max(0, y - around), y1 = std::min(h, y + around + 1);
                    int n[2];
                    for (int c = 0; c < 2; ++c)
                        n[c] = sum[size_t(y1) * (w + 1) + x1][c] - sum[size_t(y0) * (w + 1) + x1][c] - sum[size_t(y1) * (w + 1) + x0][c] + sum[size_t(y0) * (w + 1) + x0][c];
                    if (n[1] * 2 < n[0] || n[0] == 0)
                        continue;
                    copy.push_back(size_t(y) * w + x);
                    count += l.at(x, y)[3] >= 0.8f;
                }
            if (count < std::max(30., solid * 0.06))
                continue;
            any = true;
            if (count > solid * 0.4) { // most of it: then all of it, or bits of its rim stay
                for (int y = 0; y < h; ++y)
                    for (int x = 0; x < w; ++x)
                        if (thing.constScanLine(y)[x] && l.at(x, y)[3] > 0.1f)
                            hole[size_t(y) * w + x] = 1;
                continue;
            }
            for (size_t k : copy)
                hole[k] = 1;
        }
    }
    if (!any)
        return QImage();
    hole = spread(std::move(hole), w, h, std::max(2, int(std::lround(std::sqrt(double(w) * h) * 0.012))));
    if (std::count_if(hole.begin(), hole.end(), [](float v) { return v > 0; }) > qint64(hole.size()) * 9 / 10)
        return QImage(); // nothing would be left to fill it from
    QImage out(w, h, QImage::Format_Grayscale8);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            out.scanLine(y)[x] = hole[size_t(y) * w + x] > 0 ? 255 : 0;
    return out;
}

double difference(const QImage& picture, const QList<Piece>& pieces)
{
    QImage stack(picture.size(), QImage::Format_ARGB32_Premultiplied);
    stack.fill(0);
    {
        QPainter p(&stack);
        for (const Piece& x : pieces)
            p.drawImage(x.at, x.image);
    }
    const QImage a = picture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    double sum = 0;
    for (int y = 0; y < a.height(); ++y) {
        const QRgb *s = reinterpret_cast<const QRgb*>(a.constScanLine(y)), *t = reinterpret_cast<const QRgb*>(stack.constScanLine(y));
        for (int x = 0; x < a.width(); ++x)
            sum += std::abs(qRed(s[x]) - qRed(t[x])) + std::abs(qGreen(s[x]) - qGreen(t[x])) + std::abs(qBlue(s[x]) - qBlue(t[x]));
    }
    return sum / (3.0 * a.width() * a.height());
}

} // namespace LayerSplit
