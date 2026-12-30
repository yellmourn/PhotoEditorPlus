#include "PhotoText.h"

#include "MatchFont.h"

#include <QJsonArray>
#include <QPainter>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace PhotoText {
namespace {

constexpr int kLine = 112;   // the box around a line is looked at this high
constexpr int kMargin = 40;  // and this much around it
constexpr int kLetters = 64; // the drawn letters are compared this high

using Rgb = std::array<float, 3>;

double dist(const QPointF& a, const QPointF& b) { return std::hypot(a.x() - b.x(), a.y() - b.y()); }

struct Map { // a picture of numbers
    int w = 0, h = 0;
    std::vector<float> v;
    Map() = default;
    Map(int W, int H, float fill = 0) : w(W), h(H), v(size_t(W) * H, fill) {}
    float& at(int x, int y) { return v[size_t(y) * w + x]; }
    float at(int x, int y) const { return v[size_t(y) * w + x]; }
    float sample(double x, double y) const // pixel centers at .5; nothing outside
    {
        x -= 0.5;
        y -= 0.5;
        const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
        const float fx = float(x - x0), fy = float(y - y0);
        auto g = [this](int a, int b) { return a < 0 || b < 0 || a >= w || b >= h ? 0.f : at(a, b); };
        return (g(x0, y0) * (1 - fx) + g(x0 + 1, y0) * fx) * (1 - fy) + (g(x0, y0 + 1) * (1 - fx) + g(x0 + 1, y0 + 1) * fx) * fy;
    }
};

Map blurred(const Map& m, double sigma)
{
    if (sigma < 0.05)
        return m;
    const int r = int(std::ceil(sigma * 3));
    std::vector<float> k(size_t(2 * r + 1));
    float sum = 0;
    for (int i = -r; i <= r; ++i)
        sum += k[size_t(i + r)] = float(std::exp(-i * i / (2 * sigma * sigma)));
    for (float& f : k)
        f /= sum;
    Map a(m.w, m.h), b(m.w, m.h);
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x) {
            float s = 0;
            for (int i = std::max(-r, -x); i <= std::min(r, m.w - 1 - x); ++i)
                s += k[size_t(i + r)] * m.at(x + i, y);
            a.at(x, y) = s;
        }
    for (int y = 0; y < m.h; ++y)
        for (int i = std::max(-r, -y); i <= std::min(r, m.h - 1 - y); ++i) {
            const float f = k[size_t(i + r)];
            const float* s = &a.v[size_t(y + i) * size_t(m.w)];
            float* d = &b.v[size_t(y) * size_t(m.w)];
            for (int x = 0; x < m.w; ++x)
                d[x] += f * s[x];
        }
    return b;
}

QImage grey(const Map& m, float scale = 255)
{
    QImage g(m.w, m.h, QImage::Format_Grayscale8);
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x)
            g.scanLine(y)[x] = uchar(std::clamp(m.at(x, y) * scale, 0.f, 255.f));
    return g;
}

Map fromGrey(const QImage& g)
{
    Map m(g.width(), g.height());
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x)
            m.at(x, y) = g.constScanLine(y)[x] / 255.f;
    return m;
}

// `src` seen through a transform, without jagged edges when it gets much smaller.
QImage through(const QImage& src, const QRect& part, const QTransform& toOut, const QSize& size, double shrink)
{
    QImage p = src.copy(part);
    QTransform back = QTransform::fromTranslate(part.x(), part.y());
    if (shrink > 1.4) {
        const QSize s(std::max(1, qRound(part.width() / shrink)), std::max(1, qRound(part.height() / shrink)));
        back = QTransform::fromScale(double(part.width()) / s.width(), double(part.height()) / s.height()) * back;
        p = p.scaled(s, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    QImage out(size, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter q(&out);
    q.setRenderHint(QPainter::SmoothPixmapTransform);
    q.setTransform(back * toOut);
    q.drawImage(0, 0, p);
    return out;
}

// The line lying straight, taken apart into letters and what they are on.
struct Sheet {
    QTransform toPicture;       // sheet -> picture
    double scale = 1;           // picture pixels per sheet pixel
    int w = 0, h = 0;
    QRect core;                 // the box around the line
    std::vector<Rgb> px, diff;  // the picture, and how far each pixel is from the paper
    std::vector<uchar> known;   // inside the picture
    Rgb ink{};                  // from the paper to the ink
    double noise = 0;           // of the paper
    Map cover;                  // how much ink, 0..1
    Map strange;                // everything that isn't paper, 0 or 1
    bool plain = false;
    bool ok = false;
    bool second = false;        // there is another strong color: an outline, or the letters inside one
};

float length(const Rgb& c) { return std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]); }

// The most common color of the pixels `use` picks.
template <typename Use, typename Get>
Rgb commonest(const Sheet& s, Use use, Get get, float offset)
{
    std::vector<int> count(16 * 16 * 16, 0);
    auto cell = [offset](float v) { return std::clamp(int((v + offset) / 16), 0, 15); };
    const float squeeze = offset > 0 ? 0.5f : 1.f; // differences go from -255 to 255
    for (int i = 0; i < s.w * s.h; ++i)
        if (use(i)) {
            const Rgb c = get(i);
            ++count[size_t(cell(c[0] * squeeze) * 256 + cell(c[1] * squeeze) * 16 + cell(c[2] * squeeze))];
        }
    // Neighboring cells count too, so a color on the border between two isn't lost.
    int best = -1, most = 0;
    for (int r = 0; r < 16; ++r)
        for (int g = 0; g < 16; ++g)
            for (int b = 0; b < 16; ++b) {
                int n = 0;
                for (int dr = -1; dr <= 1; ++dr)
                    for (int dg = -1; dg <= 1; ++dg)
                        for (int db = -1; db <= 1; ++db)
                            if (r + dr >= 0 && r + dr < 16 && g + dg >= 0 && g + dg < 16 && b + db >= 0 && b + db < 16)
                                n += count[size_t((r + dr) * 256 + (g + dg) * 16 + b + db)] * (dr || dg || db ? 1 : 2);
                if (n > most) {
                    most = n;
                    best = r * 256 + g * 16 + b;
                }
            }
    Rgb c{(float(best / 256) * 16 + 8 - offset) / squeeze, (float(best / 16 % 16) * 16 + 8 - offset) / squeeze, (float(best % 16) * 16 + 8 - offset) / squeeze};
    // Settled on the middle of the pixels around it.
    for (int round = 0; round < 5; ++round) {
        std::array<double, 3> sum{};
        int n = 0;
        for (int i = 0; i < s.w * s.h; ++i)
            if (use(i)) {
                const Rgb p = get(i);
                if (length({p[0] - c[0], p[1] - c[1], p[2] - c[2]}) < 30) {
                    for (size_t k = 0; k < 3; ++k)
                        sum[k] += p[k];
                    ++n;
                }
            }
        if (n)
            for (size_t k = 0; k < 3; ++k)
                c[k] = float(sum[k] / n);
    }
    return c;
}

// Solves a x = b for a small symmetric system. False when there is no single answer.
bool solve(std::vector<double> a, std::vector<double> b, std::vector<double>* x)
{
    const size_t n = b.size();
    for (size_t i = 0; i < n; ++i) {
        size_t p = i;
        for (size_t r = i + 1; r < n; ++r)
            if (std::abs(a[r * n + i]) > std::abs(a[p * n + i]))
                p = r;
        if (std::abs(a[p * n + i]) < 1e-12)
            return false;
        if (p != i) {
            for (size_t c = 0; c < n; ++c)
                std::swap(a[p * n + c], a[i * n + c]);
            std::swap(b[p], b[i]);
        }
        for (size_t r = 0; r < n; ++r)
            if (r != i) {
                const double f = a[r * n + i] / a[i * n + i];
                for (size_t c = i; c < n; ++c)
                    a[r * n + c] -= f * a[i * n + c];
                b[r] -= f * b[i];
            }
    }
    x->resize(n);
    for (size_t i = 0; i < n; ++i)
        (*x)[i] = b[i] / a[i * n + i];
    return true;
}

// `other` = the letters are the second most common color instead of the first (light letters with a thick dark outline).
Sheet takeApart(const QImage& picture, const Line& line, bool other = false)
{
    Sheet s;
    const double high = std::max(1.0, line.height()), wide = std::max(1.0, dist(line.quad[0], line.quad[1]));
    double k = kLine / high;
    if (wide * k > 3000)
        k = 3000 / wide;
    const int cw = std::max(8, qRound(wide * k)), ch = std::max(8, qRound(high * k)), margin = std::max(6, qRound(double(kMargin) * ch / kLine));
    s.w = cw + 2 * margin;
    s.h = ch + 2 * margin;
    s.core = QRect(margin, margin, cw, ch);
    s.scale = 1 / k;
    const QPolygonF from({{double(margin), double(margin)}, {double(margin + cw), double(margin)}, {double(margin + cw), double(margin + ch)}, {double(margin), double(margin + ch)}});
    if (!QTransform::quadToQuad(from, line.quad, s.toPicture))
        return s;
    bool can = false;
    const QTransform toSheet = s.toPicture.inverted(&can);
    const QRect part = s.toPicture.mapRect(QRectF(0, 0, s.w, s.h)).toAlignedRect().adjusted(-2, -2, 2, 2) & picture.rect();
    if (!can || part.isEmpty())
        return s;
    const QImage flat = through(picture, part, toSheet, QSize(s.w, s.h), 1 / k);
    const size_t n = size_t(s.w) * s.h;
    s.px.resize(n);
    s.diff.resize(n);
    s.known.assign(n, 0);
    s.cover = Map(s.w, s.h);
    s.strange = Map(s.w, s.h);
    for (int y = 0; y < s.h; ++y) {
        const QRgb* p = reinterpret_cast<const QRgb*>(flat.constScanLine(y));
        for (int x = 0; x < s.w; ++x) {
            const size_t i = size_t(y) * s.w + x;
            s.known[i] = qAlpha(p[x]) > 250;
            s.px[i] = {float(qRed(p[x])), float(qGreen(p[x])), float(qBlue(p[x]))};
        }
    }
    // The paper is the most common color in and right around the line. It may get lighter or darker along the way.
    const QRect nearby = s.core.adjusted(-margin / 3, -margin / 4, margin / 3, margin / 4);
    auto inside = [&s](const QRect& r, int i) { return r.contains(i % s.w, i / s.w); };
    const Rgb base = commonest(s, [&](int i) { return s.known[size_t(i)] && inside(nearby, i); }, [&](int i) { return s.px[size_t(i)]; }, 0);
    std::array<std::vector<double>, 3> plane;
    for (size_t c = 0; c < 3; ++c)
        plane[c] = {base[c], 0, 0, 0, 0, 0};
    auto terms = [&s](int i) {
        const double x = 2.0 * (i % s.w) / s.w - 1, y = 2.0 * (i / s.w) / s.h - 1;
        return std::array<double, 6>{1, x, y, x * y, x * x, y * y};
    };
    auto subtract = [&] {
        for (int i = 0; i < int(n); ++i) {
            const auto t = terms(i);
            for (size_t c = 0; c < 3; ++c) {
                double v = 0;
                for (size_t j = 0; j < 6; ++j)
                    v += plane[c][j] * t[j];
                s.diff[size_t(i)][c] = float(s.px[size_t(i)][c] - v);
            }
        }
    };
    subtract();
    double limit = 34;
    for (int round = 0; round < 5; ++round) {
        const size_t used = round < 2 ? 3 : 6; // first only a slope, then a curve
        std::vector<double> a(used * used, 0);
        std::array<std::vector<double>, 3> b;
        b.fill(std::vector<double>(used, 0));
        double sq = 0;
        int count = 0;
        for (int i = 0; i < int(n); ++i) {
            const float d = length(s.diff[size_t(i)]);
            if (!s.known[size_t(i)] || !inside(nearby, i) || d > limit)
                continue;
            const auto t = terms(i);
            for (size_t r = 0; r < used; ++r) {
                for (size_t c = 0; c < used; ++c)
                    a[r * used + c] += t[r] * t[c];
                for (size_t c = 0; c < 3; ++c)
                    b[c][r] += t[r] * double(s.px[size_t(i)][c]);
            }
            sq += d * d;
            ++count;
        }
        if (count < 60)
            break;
        for (size_t r = 0; r < used; ++r)
            a[r * used + r] += r ? count * 0.002 : 0; // (nothing wild where there is little paper to see)
        for (size_t c = 0; c < 3; ++c) {
            std::vector<double> x;
            if (solve(a, b[c], &x)) {
                x.resize(6, 0);
                plane[c] = x;
            }
        }
        subtract();
        s.noise = std::sqrt(sq / count);
        limit = std::clamp(s.noise * 3.2, 14.0, 34.0);
    }
    // Ink: what differs clearly from the paper, in its most common color.
    const float apart = float(std::clamp(s.noise * 3.5, 22.0, 60.0));
    std::vector<float> marked;
    for (int i = 0; i < int(n); ++i)
        if (s.known[size_t(i)] && inside(s.core, i) && length(s.diff[size_t(i)]) > apart)
            marked.push_back(length(s.diff[size_t(i)]));
    if (marked.size() < 30)
        return s;
    std::nth_element(marked.begin(), marked.begin() + std::ptrdiff_t(marked.size() * 6 / 10), marked.end());
    const float strong = marked[marked.size() * 6 / 10] * 0.9f;
    s.ink = commonest(s, [&](int i) { return s.known[size_t(i)] && inside(s.core, i) && length(s.diff[size_t(i)]) >= strong; },
                      [&](int i) { return s.diff[size_t(i)]; }, 128);
    const Rgb most = s.ink;
    auto rest = [&](int i) {
        const Rgb& d = s.diff[size_t(i)];
        if (!s.known[size_t(i)] || !inside(s.core, i) || length(d) <= apart)
            return false;
        // (Soft edges lie between paper and ink: no color of their own.)
        const float f = std::clamp((d[0] * most[0] + d[1] * most[1] + d[2] * most[2]) / std::max(1.f, length(most) * length(most)), 0.f, 1.f);
        return length({d[0] - f * most[0], d[1] - f * most[1], d[2] - f * most[2]}) > 60;
    };
    const Rgb next = commonest(s, rest, [&](int i) { return s.diff[size_t(i)]; }, 128);
    int mine = 0, its = 0;
    for (int i = 0; i < int(n); ++i)
        if (rest(i)) {
            const Rgb& d = s.diff[size_t(i)];
            its += length({d[0] - next[0], d[1] - next[1], d[2] - next[2]}) < 40;
        } else if (s.known[size_t(i)] && inside(s.core, i)) {
            const Rgb& d = s.diff[size_t(i)];
            mine += length({d[0] - most[0], d[1] - most[1], d[2] - most[2]}) < 40;
        }
    s.second = its > 60 && its > mine / 4;
    if (other && s.second)
        s.ink = next;
    const float ink = length(s.ink);
    if (ink < apart)
        return s;
    for (int i = 0; i < int(n); ++i) {
        const Rgb& d = s.diff[size_t(i)];
        const float along = (d[0] * s.ink[0] + d[1] * s.ink[1] + d[2] * s.ink[2]) / (ink * ink);
        const float f = std::clamp(along, 0.f, 1.f), off = length({d[0] - f * s.ink[0], d[1] - f * s.ink[1], d[2] - f * s.ink[2]});
        // Another color than between paper and ink: an outline, a shadow, or something else.
        const float other = std::clamp((off / std::max(ink, 60.f) - 0.38f) / 0.25f, 0.f, 1.f);
        s.cover.v[size_t(i)] = s.known[size_t(i)] ? f * (1 - other) : 0;
        s.strange.v[size_t(i)] = s.known[size_t(i)] && (length(d) > std::max(apart * 0.6f, ink * 0.12f)) ? 1.f : 0.f;
    }
    // Pieces that belong to something else: they reach in from outside, or lie outside the line.
    const QRect fits = s.core.adjusted(-s.core.height() / 4, -s.core.height() / 12, s.core.height() / 4, s.core.height() / 12);
    bool touching = false;
    std::vector<int> mark(n, 0), stack;
    int label = 0;
    for (int start = 0; start < int(n); ++start) {
        if (mark[size_t(start)] || s.cover.v[size_t(start)] < 0.35f)
            continue;
        ++label;
        std::vector<int> piece;
        stack.assign(1, start);
        mark[size_t(start)] = label;
        int in = 0;
        bool rim = false;
        while (!stack.empty()) {
            const int i = stack.back(), x = i % s.w, y = i / s.w;
            stack.pop_back();
            piece.push_back(i);
            in += s.core.contains(x, y);
            rim = rim || x == 0 || y == 0 || x == s.w - 1 || y == s.h - 1;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int a = x + dx, b = y + dy;
                    if (a < 0 || b < 0 || a >= s.w || b >= s.h)
                        continue;
                    const size_t j = size_t(b) * s.w + a;
                    if (!mark[j] && s.cover.v[j] >= 0.35f) {
                        mark[j] = label;
                        stack.push_back(int(j));
                    }
                }
        }
        const double share = double(in) / double(piece.size());
        if (piece.size() >= 6 && share >= 0.5 && (!rim || share >= 0.93))
            continue;
        // A letter that touches the line above or below: what lies in this line belongs to it.
        QRect mine;
        for (int i : piece)
            if (s.core.contains(i % s.w, i / s.w))
                mine |= QRect(i % s.w, i / s.w, 1, 1);
        const bool letter = mine.height() > s.core.height() * 0.45 && mine.width() > s.core.height() * 0.12 && in < mine.width() * mine.height() * 0.8
            && in > s.core.height() * s.core.height() * 0.03 && share > 0.15;
        touching = touching || letter;
        for (int i : piece)
            if (!letter || !fits.contains(i % s.w, i / s.w))
                mark[size_t(i)] = -1;
    }
    // Soft edges belong to the piece they touch.
    Map keep(s.w, s.h);
    for (size_t i = 0; i < n; ++i)
        keep.v[i] = mark[i] > 0 ? 1.f : 0.f;
    const Map reach = blurred(keep, 1.6);
    double inked = 0;
    for (size_t i = 0; i < n; ++i) {
        if (mark[i] < 0 || (mark[i] == 0 && reach.v[i] < 0.04f))
            s.cover.v[i] = 0;
        inked += s.cover.v[i];
    }
    if (inked < 40)
        return s;
    // Plain paper: nothing around the letters differs from it.
    const Map around = blurred(keep, 3.5);
    double odd = 0, all = 0, sq = 0;
    for (int i = 0; i < int(n); ++i)
        if (s.known[size_t(i)] && inside(nearby, i) && around.v[size_t(i)] < 0.02f) {
            const float d = length(s.diff[size_t(i)]);
            ++all;
            odd += d > std::max(26.0, s.noise * 4);
            sq += d * d;
        }
    s.plain = touching ? false : all < 80 ? s.noise < 9 : odd / all < 0.03 && std::sqrt(sq / all) < 15;
    s.ok = true;
    return s;
}

// What has to go: the letters and whatever is joined to them that isn't paper (soft edges, outlines, shadows).
Map toRemove(const Sheet& s)
{
    Map grown(s.w, s.h);
    std::vector<int> now, next;
    for (int i = 0; i < s.w * s.h; ++i)
        if (s.cover.v[size_t(i)] > 0.18f) {
            grown.v[size_t(i)] = 1;
            now.push_back(i);
        }
    const int most = std::max(3, s.core.height() / 9); // an outline or shadow, not the frame of the sign
    for (int step = 0; step < most; ++step) {
        next.clear();
        for (int i : now)
            for (const int d : {-1, 1, -s.w, s.w}) {
                const int j = i + d;
                if (j < 0 || j >= s.w * s.h || std::abs(j % s.w - i % s.w) > 1 || grown.v[size_t(j)] > 0)
                    continue;
                if (s.strange.v[size_t(j)] > 0 || step < 2) {
                    grown.v[size_t(j)] = 1;
                    next.push_back(j);
                }
            }
        now.swap(next);
    }
    return grown;
}

QRectF boundsOf(const Map& m, float over)
{
    int x0 = m.w, y0 = m.h, x1 = -1, y1 = -1;
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x)
            if (m.at(x, y) > over) {
                x0 = std::min(x0, x);
                x1 = std::max(x1, x);
                y0 = std::min(y0, y);
                y1 = std::max(y1, y);
            }
    return x1 < 0 ? QRectF() : QRectF(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
}

// The corners of the letters when their tops and bottoms aren't level: a line laid along each.
QPolygonF leaning(const Map& m, const QRectF& box)
{
    const int bins = std::clamp(int(box.width() / box.height() * 2.5), 2, 60);
    std::array<std::vector<QPointF>, 2> rim;
    for (int b = 0; b < bins; ++b) {
        QPointF top(0, 1e9), bottom(0, -1e9);
        for (int x = int(box.left() + box.width() * b / bins); x < int(box.left() + box.width() * (b + 1) / bins); ++x)
            for (int y = int(box.top()); y < int(box.bottom()); ++y)
                if (m.at(x, y) > 0.5f) {
                    if (y < top.y())
                        top = QPointF(x + 0.5, y);
                    if (y + 1 > bottom.y())
                        bottom = QPointF(x + 0.5, y + 1);
                }
        if (bottom.y() > 0) {
            rim[0].push_back(top);
            rim[1].push_back(bottom);
        }
    }
    QPolygonF out(4);
    for (int side = 0; side < 2; ++side) {
        const auto& p = rim[size_t(side)];
        std::vector<double> slopes, starts;
        for (size_t i = 0; i < p.size(); ++i)
            for (size_t j = i + 1; j < p.size(); ++j)
                if (p[j].x() - p[i].x() > box.width() * 0.25)
                    slopes.push_back((p[j].y() - p[i].y()) / (p[j].x() - p[i].x()));
        double slope = 0;
        if (!slopes.empty()) {
            std::nth_element(slopes.begin(), slopes.begin() + std::ptrdiff_t(slopes.size() / 2), slopes.end());
            slope = slopes[slopes.size() / 2];
        }
        for (const QPointF& q : p)
            starts.push_back(q.y() - slope * q.x());
        std::sort(starts.begin(), starts.end());
        // The outermost, but for a stray one.
        const double start = starts.empty() ? (side ? box.bottom() : box.top()) : starts[side ? starts.size() - 1 - starts.size() / 10 : starts.size() / 10];
        out[side ? 3 : 0] = QPointF(box.left(), start + slope * box.left());
        out[side ? 2 : 1] = QPointF(box.right(), start + slope * box.right());
    }
    return out;
}

QPolygonF corners(const QRectF& r) { return QPolygonF({r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()}); }

QTransform between(const QPolygonF& from, const QPolygonF& to)
{
    QTransform t;
    QTransform::quadToQuad(from, to, t);
    return t;
}

QPainterPath pathOf(const TextData& data, double dpi)
{
    QPainterPath all;
    all.setFillRule(Qt::WindingFill);
    for (const auto& part : TextEngine::outlines(data, dpi))
        all.addPath(part.first);
    return all;
}

// The letters drawn kLetters high, to compare.
Map drawn(const QPainterPath& p, const QRectF& box, int width)
{
    QImage img(width, kLetters, QImage::Format_Grayscale8);
    img.fill(0);
    QPainter q(&img);
    q.setRenderHint(QPainter::Antialiasing);
    q.setPen(Qt::NoPen);
    q.setBrush(Qt::white);
    q.scale(width / box.width(), kLetters / box.height());
    q.translate(-box.topLeft());
    q.drawPath(p);
    q.end();
    return fromGrey(img);
}

// Moves the corners of the drawn letters until they lie on the ones in the sheet: first place and size, then slant and
// turn, then perspective. `agree` = how well they cover each other (1 = the same).
QPolygonF settle(const Map& letters, const Map& cover, QPolygonF at, double* agree)
{
    const QRectF box(0, 0, letters.w, letters.h);
    const QPolygonF from = corners(box);
    const double high = std::max(4.0, (dist(at[0], at[3]) + dist(at[1], at[2])) / 2), wide = std::max(4.0, dist(at[0], at[1]));
    const int stepX = std::max(1, letters.w / 420);
    // How the four corners move for each of the eight ways: (across, down) times 1, u, v, uv.
    const double U[4] = {-1, 1, 1, -1}, V[4] = {-1, -1, 1, 1};
    auto way = [&](int j, int corner) {
        const double f[4] = {1, U[corner], V[corner], U[corner] * V[corner]};
        return j < 4 ? QPointF(f[j], 0) : QPointF(0, f[j - 4]);
    };
    static const std::vector<std::vector<int>> stages{{0, 1, 4, 6}, {0, 1, 2, 4, 5, 6}, {0, 1, 2, 3, 4, 5, 6, 7}, {0, 1, 2, 3, 4, 5, 6, 7}};
    const double soft[] = {7, 3.5, 1.8, 0.9}; // in pixels of the drawn letters
    for (size_t stage = 0; stage < stages.size(); ++stage) {
        const Map want = blurred(letters, soft[stage]);
        const Map have = blurred(cover, soft[stage] * high / letters.h);
        auto error = [&](const QPolygonF& c) {
            const QTransform t = between(from, c);
            double e = 0;
            for (int y = 0; y < letters.h; y += 2)
                for (int x = 0; x < letters.w; x += stepX) {
                    const QPointF p = t.map(QPointF(x + 0.5, y + 0.5));
                    const double d = have.sample(p.x(), p.y()) - want.at(x, y);
                    e += d * d;
                }
            return e;
        };
        double e = error(at), damp = 1e-3;
        const auto& ways = stages[stage];
        const size_t n = ways.size();
        for (int round = 0; round < 14; ++round) {
            const QTransform t = between(from, at);
            std::vector<QTransform> moved;
            for (int j : ways) {
                QPolygonF c = at;
                for (int i = 0; i < 4; ++i)
                    c[i] += way(j, i) * 0.5;
                moved.push_back(between(from, c));
            }
            std::vector<double> a(n * n, 0), b(n, 0), g(n);
            for (int y = 0; y < letters.h; y += 2)
                for (int x = 0; x < letters.w; x += stepX) {
                    const QPointF q(x + 0.5, y + 0.5), p = t.map(q);
                    const double gx = have.sample(p.x() + 0.5, p.y()) - have.sample(p.x() - 0.5, p.y()), gy = have.sample(p.x(), p.y() + 0.5) - have.sample(p.x(), p.y() - 0.5);
                    if (gx == 0 && gy == 0)
                        continue;
                    const double d = want.at(x, y) - have.sample(p.x(), p.y());
                    for (size_t j = 0; j < n; ++j) {
                        const QPointF m = (moved[j].map(q) - p) * 2;
                        g[j] = gx * m.x() + gy * m.y();
                    }
                    for (size_t j = 0; j < n; ++j) {
                        b[j] += g[j] * d;
                        for (size_t i = 0; i < n; ++i)
                            a[j * n + i] += g[j] * g[i];
                    }
                }
            bool better = false;
            for (int tries = 0; tries < 6 && !better; ++tries) {
                std::vector<double> damped = a, x;
                for (size_t j = 0; j < n; ++j)
                    damped[j * n + j] += damp * a[j * n + j] + 1e-6;
                if (!solve(damped, b, &x))
                    break;
                QPolygonF c = at;
                double most = 0;
                for (int i = 0; i < 4; ++i) {
                    QPointF d;
                    for (size_t j = 0; j < n; ++j)
                        d += way(ways[j], i) * x[j];
                    most = std::max(most, std::hypot(d.x(), d.y()));
                    c[i] += d;
                }
                const double now = most > high ? 1e30 : error(c);
                if (now < e) {
                    better = e - now > e * 1e-4;
                    at = c;
                    e = now;
                    damp = std::max(1e-6, damp / 4);
                    if (!better)
                        tries = 6;
                } else {
                    damp *= 8;
                }
            }
            if (!better)
                break;
        }
    }
    const QTransform t = between(from, at);
    const Map have = blurred(cover, 0.6);
    double both = 0, any = 0;
    for (int y = 0; y < letters.h; ++y)
        for (int x = 0; x < letters.w; ++x) {
            const QPointF p = t.map(QPointF(x + 0.5, y + 0.5));
            const float a = have.sample(p.x(), p.y()), b = letters.at(x, y);
            both += std::min(a, b);
            any += std::max(a, b);
        }
    *agree = any > 0 ? both / any : 0;
    // Pulled out of shape: it settled on something else.
    const double left = dist(at[0], at[3]), right = dist(at[1], at[2]), top = dist(at[0], at[1]), bottom = dist(at[3], at[2]);
    if (std::min(left, right) < std::max(left, right) * 0.45 || std::min(top, bottom) < std::max(top, bottom) * 0.6 || left + right < high || left + right > high * 4
        || top + bottom < wide || top + bottom > wide * 3)
        *agree = 0;
    return at;
}

TextData textLike(const Line& line, const QString& family, const QString& style, double points)
{
    TextData d;
    CharStyle c;
    c.family = family;
    c.style = style;
    c.size = points;
    d.text = line.text;
    d.runs = {{int(d.text.size()), c}};
    d.typingStyle = c;
    ParaStyle p;
    p.align = 1; // a longer or shorter word stays in the middle of the sign
    d.paras = {p};
    d.normalize();
    return d;
}

// How soft the letters in the photo are (sheet pixels), from how steeply their edges rise. Says nothing about the font.
double softness(const Map& cover)
{
    std::vector<float> steep;
    for (int y = 1; y < cover.h - 1; ++y)
        for (int x = 1; x < cover.w - 1; ++x) {
            const float v = cover.at(x, y);
            if (v < 0.35f || v > 0.65f)
                continue;
            steep.push_back(std::hypot(cover.at(x + 1, y) - cover.at(x - 1, y), cover.at(x, y + 1) - cover.at(x, y - 1)) / 2);
        }
    if (steep.size() < 12)
        return 0;
    const auto at = steep.begin() + std::ptrdiff_t(steep.size() * 6 / 10);
    std::nth_element(steep.begin(), at, steep.end());
    return 1 / (std::sqrt(2 * 3.14159265358979323846) * std::max(0.01f, *at)); // the middle of a blurred edge
}

// The hole closed from its edge inwards (every place takes on the colors around it), with the grain of the paper.
QImage closed(const QImage& picture, const QImage& hole)
{
    const int w = picture.width(), h = picture.height();
    struct Level {
        int w, h;
        std::vector<std::array<float, 4>> c; // color times weight, weight
    };
    std::vector<Level> up(1);
    up[0] = {w, h, std::vector<std::array<float, 4>>(size_t(w) * h)};
    for (int y = 0; y < h; ++y) {
        const QRgb* p = reinterpret_cast<const QRgb*>(picture.constScanLine(y));
        for (int x = 0; x < w; ++x)
            if (!hole.constScanLine(y)[x])
                up[0].c[size_t(y) * w + x] = {float(qRed(p[x])), float(qGreen(p[x])), float(qBlue(p[x])), 1};
    }
    while (up.back().w > 1 || up.back().h > 1) {
        const Level& a = up.back();
        Level b{(a.w + 1) / 2, (a.h + 1) / 2, {}};
        b.c.assign(size_t(b.w) * b.h, {});
        for (int y = 0; y < a.h; ++y)
            for (int x = 0; x < a.w; ++x)
                for (size_t k = 0; k < 4; ++k)
                    b.c[size_t(y / 2) * b.w + x / 2][k] += a.c[size_t(y) * a.w + x][k];
        for (auto& c : b.c)
            if (c[3] > 1)
                for (size_t k = 0; k < 4; ++k) // (the weight last)
                    c[k] /= c[3];
        up.push_back(std::move(b));
    }
    for (size_t l = up.size() - 1; l-- > 0;) {
        Level& a = up[l];
        const Level& b = up[l + 1];
        for (int y = 0; y < a.h; ++y)
            for (int x = 0; x < a.w; ++x) {
                auto& c = a.c[size_t(y) * a.w + x];
                if (c[3] >= 1)
                    continue;
                const double sx = (x + 0.5) / 2 - 0.5, sy = (y + 0.5) / 2 - 0.5;
                const int x0 = int(std::floor(sx)), y0 = int(std::floor(sy));
                const float fx = float(sx - x0), fy = float(sy - y0);
                std::array<float, 4> m{};
                for (int j = 0; j < 2; ++j)
                    for (int i = 0; i < 2; ++i) {
                        const auto& s = b.c[size_t(std::clamp(y0 + j, 0, b.h - 1)) * b.w + std::clamp(x0 + i, 0, b.w - 1)];
                        const float f = (i ? fx : 1 - fx) * (j ? fy : 1 - fy);
                        for (size_t k = 0; k < 4; ++k)
                            m[k] += f * s[k];
                    }
                if (m[3] > 0)
                    for (size_t k = 0; k < 3; ++k)
                        c[k] += m[k] / m[3] * (1 - c[3]);
                c[3] = m[3] > 0 ? 1.f : 0.f;
            }
    }
    std::vector<std::array<float, 4>>& c = up[0].c;
    std::vector<int> in;
    for (int y = 1; y < h - 1; ++y)
        for (int x = 1; x < w - 1; ++x)
            if (hole.constScanLine(y)[x])
                in.push_back(y * w + x);
    for (int round = 0; round < 60; ++round)
        for (int i : in)
            for (size_t k = 0; k < 3; ++k)
                c[size_t(i)][k] = (c[size_t(i) - 1][k] + c[size_t(i) + 1][k] + c[size_t(i - w)][k] + c[size_t(i + w)][k]) / 4;
    // Grain: what the paper next to it has on top of its own smooth color.
    auto grain = [&](int x, int y, std::array<float, 3>* g) {
        if (x < 1 || y < 1 || x >= w - 1 || y >= h - 1)
            return false;
        std::array<float, 3> m{};
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                if (hole.constScanLine(y + dy)[x + dx])
                    return false;
                for (size_t k = 0; k < 3; ++k)
                    m[k] += c[size_t(y + dy) * w + x + dx][k] / 9;
            }
        for (size_t k = 0; k < 3; ++k)
            (*g)[k] = c[size_t(y) * w + x][k] - m[k];
        return true;
    };
    std::vector<QPoint> steps;
    for (int d = 3; d < std::max(w, h); d = d * 5 / 4 + 2)
        steps.insert(steps.end(), {{0, -d}, {0, d}, {-d, 0}, {d, 0}, {-d, -d}, {d, d}});
    QImage out(w, h, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < h; ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const auto& s = c[size_t(y) * w + x];
            std::array<float, 3> g{};
            if (hole.constScanLine(y)[x])
                for (const QPoint& d : steps)
                    if (grain(x + d.x(), y + d.y(), &g)) {
                        for (float& v : g)
                            v = std::clamp(v, -14.f, 14.f);
                        break;
                    }
            auto b = [](float v) { return std::clamp(int(std::lround(v)), 0, 255); };
            o[x] = qRgb(b(s[0] + g[0]), b(s[1] + g[1]), b(s[2] + g[2]));
        }
    }
    return out;
}

} // namespace

double Line::height() const { return quad.size() < 4 ? 0 : (dist(quad[0], quad[3]) + dist(quad[1], quad[2])) / 2; }

QVector<Line> linesFrom(const QJsonObject& info, const QPointF& origin, double scale)
{
    QVector<Line> out;
    for (const QJsonValue& v : info.value("lines").toArray()) {
        const QJsonArray q = v.toObject().value("quad").toArray();
        Line l;
        l.text = v.toObject().value("text").toString().simplified();
        l.score = v.toObject().value("score").toDouble();
        for (int i = 0; i + 1 < q.size(); i += 2)
            l.quad << QPointF(q[i].toDouble(), q[i + 1].toDouble()) / scale + origin;
        if (l.quad.size() == 4 && !l.text.isEmpty())
            out << l;
    }
    return out;
}

bool lift(const QImage& pictureIn, const Line& line, double dpi, const Options& options, Lifted* out, QString* why, const std::function<bool(int)>& progress)
{
    auto go = [&](int v) {
        if (!progress || progress(v))
            return true;
        *why = "Cancelled.";
        return false;
    };
    if (line.quad.size() != 4 || line.text.isEmpty() || dpi <= 0) {
        *why = "There is no text there.";
        return false;
    }
    const QImage picture = pictureIn.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    Sheet s = takeApart(picture, line);
    if (s.px.empty()) {
        *why = "There is no text there.";
        return false;
    }
    if (!go(5))
        return false;
    // Where the letters can't be told apart from what is behind them, the box around them has to do.
    const double inset = s.core.height() * 0.17;
    const QRectF usual = QRectF(s.core).adjusted(inset, inset, -inset, -inset);
    QRectF inkBox = s.ok ? boundsOf(s.cover, 0.4f) : QRectF();
    const bool seen = inkBox.width() > 3 && inkBox.height() > s.core.height() * 0.3;
    if (!seen)
        inkBox = usual;
    QString family = options.family, style = options.style;
    QPolygonF at = corners(inkBox);
    Map letters;
    double agree = 0;
    auto place = [&] {
        const TextData trial = textLike(line, family, style, 100 * 72 / dpi);
        const QPainterPath p = pathOf(trial, dpi);
        const QRectF box = p.boundingRect();
        if (box.width() < 1 || box.height() < 1)
            return false;
        letters = drawn(p, box, std::clamp(qRound(kLetters * inkBox.width() / inkBox.height()), 8, 3000));
        // From the best place so far, and from the letters' tops and bottoms.
        if (!seen)
            return true;
        double a = 0, b = 0;
        const QPolygonF one = settle(letters, s.cover, at, &a), other = settle(letters, s.cover, leaning(s.cover, inkBox), &b);
        at = a >= b ? one : other;
        agree = std::max(a, b);
        return true;
    };
    auto look = [&](const Map& ink, int from, int to, bool squeezed) {
        const QRectF b = boundsOf(ink, 0.4f);
        if (b.isEmpty())
            return true;
        QImage g = grey(ink).copy(b.toRect());
        for (int y = 0; y < g.height(); ++y) // the same contrast MatchFont gives its own letters
            for (int x = 0; x < g.width(); ++x)
                g.scanLine(y)[x] = uchar(std::clamp((g.constScanLine(y)[x] / 255.0 - 0.2) / 0.6, 0.0, 1.0) * 255);
        bool on = true;
        const auto found = MatchFont::find(g, line.text, 1, [&](int v) { return on = go(from + (to - from) * v / 100); }, squeezed);
        if (!found.isEmpty()) {
            family = found.first().family;
            style = found.first().style;
        }
        return on;
    };
    // Two strong colors: the letters are the one that looks more like these words.
    if (seen && s.second && place()) {
        const double first = agree;
        const Sheet was = s;
        const QRectF wasBox = inkBox;
        const Sheet two = takeApart(picture, line, true);
        const QRectF box = two.ok ? boundsOf(two.cover, 0.4f) : QRectF();
        if (box.width() > 3 && box.height() > s.core.height() * 0.3) {
            s = two;
            inkBox = box;
            at = corners(inkBox);
            if (!place() || agree < first + 0.03) {
                s = was;
                inkBox = wasBox;
            }
        }
        at = corners(inkBox);
        agree = 0;
    }
    if (seen && options.matchFont && !look(s.cover, 5, 50, false))
        return false;
    if (!place()) {
        *why = "No font on this PC has these letters.";
        return false;
    }
    if (seen && options.matchFont) {
        // Seen at an angle, the letters looked different: straighten them (but keep a slant, it can be the font's own) and look again.
        const QPointF lean = (at[0] - at[3] + at[1] - at[2]) / 2;
        const double rise = std::max({std::abs(at[1].y() - at[0].y()), std::abs(at[2].y() - at[3].y()), std::abs((at[1] - at[0]).x() - (at[2] - at[3]).x())});
        if (agree > 0.35 && rise > inkBox.height() * 0.06) {
            const double hh = -lean.y(), ww = (dist(at[0], at[1]) + dist(at[2], at[3])) / 2, pad = 12;
            const double k = 80 / std::max(8.0, hh);
            const QPolygonF to({{pad + lean.x() * k + 40, pad}, {pad + lean.x() * k + 40 + ww * k, pad}, {pad + 40 + ww * k, pad + 80}, {pad + 40, pad + 80}});
            const QSize size(int(ww * k + std::abs(lean.x()) * k + 2 * pad + 80), int(80 + 2 * pad));
            if (size.width() < 4000) {
                const QTransform t = between(to, at);
                Map straight(size.width(), size.height());
                for (int y = 0; y < straight.h; ++y)
                    for (int x = 0; x < straight.w; ++x) {
                        const QPointF p = t.map(QPointF(x + 0.5, y + 0.5));
                        straight.at(x, y) = s.cover.sample(p.x(), p.y());
                    }
                const QString f = family, st = style;
                const QPolygonF was = at;
                const Map wasLetters = letters;
                const double wasAgree = agree;
                if (!look(straight, 50, 92, true))
                    return false;
                if ((f != family || st != style) && (!place() || agree < wasAgree)) {
                    family = f;
                    style = st;
                    at = was;
                    letters = wasLetters;
                    agree = wasAgree;
                }
            }
        }
    }
    if (!go(94))
        return false;
    out->match = agree;
    if (agree < 0.42) {
        // Handwriting, a logo, letters that melt into the picture: upright letters of the right size, in the middle.
        if (options.matchFont && agree < 0.3) {
            family = options.family;
            style = options.style;
        }
        const QRectF box = pathOf(textLike(line, family, style, 100 * 72 / dpi), dpi).boundingRect();
        if (box.width() < 1 || box.height() < 1) {
            *why = "No font on this PC has these letters.";
            return false;
        }
        const double k = std::min(inkBox.height() / box.height(), inkBox.width() / (box.width() * 0.75)), wide = k * std::clamp(inkBox.width() / (box.width() * k), 0.75, 1.33);
        const QSizeF size(box.width() * wide, box.height() * k);
        at = corners(QRectF(inkBox.center() - QPointF(size.width() / 2, size.height() / 2), size));
    }
    const QTransform toSheet = between(corners(QRectF(0, 0, letters.w, letters.h)), at);

    // Color: from the middle of the letters, where photo and font agree.
    std::array<std::vector<float>, 3> deep;
    for (const float least : {0.92f, 0.75f, 0.5f}) {
        for (int y = 0; y < letters.h; ++y)
            for (int x = 0; x < letters.w; ++x) {
                if (letters.at(x, y) < 0.95f)
                    continue;
                const QPointF p = toSheet.map(QPointF(x + 0.5, y + 0.5));
                const int px = int(p.x()), py = int(p.y());
                if (px < 0 || py < 0 || px >= s.w || py >= s.h || s.cover.at(px, py) < least)
                    continue;
                for (size_t c = 0; c < 3; ++c)
                    deep[c].push_back(s.px[size_t(py) * s.w + px][c]);
            }
        if (deep[0].size() > 40)
            break;
    }
    Rgb ink;
    for (size_t c = 0; c < 3; ++c) {
        if (deep[c].empty()) { // the paper's color, and from there to the ink's (or simply light on dark, dark on light)
            const size_t mid = size_t(s.h / 2) * s.w + s.w / 2;
            const Rgb paper{s.px[mid][0] - s.diff[mid][0], s.px[mid][1] - s.diff[mid][1], s.px[mid][2] - s.diff[mid][2]};
            ink[c] = length(s.ink) > 20 ? paper[c] + s.ink[c] : paper[0] * 0.3f + paper[1] * 0.6f + paper[2] * 0.1f > 128 ? 20.f : 240.f;
        } else {
            auto mid = deep[c].begin() + std::ptrdiff_t(deep[c].size() / 2);
            std::nth_element(deep[c].begin(), mid, deep[c].end());
            ink[c] = *mid;
        }
    }

    // The type layer. Its size is what it really measures in the picture, so the Character panel makes sense.
    QPolygonF target;
    for (const QPointF& p : at)
        target << s.toPicture.map(p);
    const double high = (dist(target[0], target[3]) + dist(target[1], target[2])) / 2;
    const double probe = pathOf(textLike(line, family, style, 100 * 72 / dpi), dpi).boundingRect().height();
    const double points = std::clamp(std::round(100 * 72 / dpi * high / std::max(1.0, probe) * 10) / 10, 1.0, 1200.0);
    TextData d = textLike(line, family, style, points);
    const QColor color(std::clamp(int(std::lround(ink[0])), 0, 255), std::clamp(int(std::lround(ink[1])), 0, 255), std::clamp(int(std::lround(ink[2])), 0, 255));
    d.applyChar(0, int(d.text.size()), [&](CharStyle& c) { c.color = color; });
    d.typingStyle.color = color;
    const QRectF box = pathOf(d, dpi).boundingRect();
    if (box.width() < 0.5 || box.height() < 0.5) {
        *why = "No font on this PC has these letters.";
        return false;
    }
    // As simple as it can be without moving a corner noticeably: upright, turned, slanted, or in perspective.
    const double free = std::max(0.6, high * 0.02);
    const QPointF center = (target[0] + target[1] + target[2] + target[3]) / 4, ex = (target[1] - target[0] + target[2] - target[3]) / 2,
                  ey = (target[3] - target[0] + target[2] - target[1]) / 2;
    const double sx = std::hypot(ex.x(), ex.y()) / box.width(), sy = high / box.height(), turn = std::atan2(ex.y(), ex.x()) * 180 / 3.14159265358979323846;
    auto centered = [&](double x, double y, double angle) {
        QTransform t;
        t.translate(center.x(), center.y());
        t.rotate(angle);
        t.scale(x, y);
        t.translate(-box.center().x(), -box.center().y());
        return t;
    };
    const double one = (sx + sy) / 2;
    const QTransform affine(ex.x() / box.width(), ex.y() / box.width(), ey.x() / box.height(), ey.y() / box.height(), 0, 0);
    const QPointF shift = center - affine.map(box.center());
    d.transform = between(corners(box), target);
    for (const QTransform& t : {centered(one, one, 0), centered(sx, sy, 0), centered(one, one, turn), centered(sx, sy, turn), affine * QTransform::fromTranslate(shift.x(), shift.y())}) {
        double most = 0;
        const QPolygonF c = t.map(corners(box));
        for (int i = 0; i < 4; ++i)
            most = std::max(most, dist(c[i], target[i]));
        if (most <= free) {
            d.transform = t;
            break;
        }
    }
    if (options.soften) {
        const double soft = s.ok ? softness(s.cover) * s.scale : 0;
        // Looking at the line made it a little softer itself, and so did the grid of pixels.
        const double own = 0.6 * std::max(1.0, s.scale);
        d.soften = soft > own ? std::round(std::min(std::sqrt(soft * soft - own * own), high * 0.06) * 10) / 10 : 0;
        if (d.soften < 0.3 || agree < 0.42) // (not sure what the edges are)
            d.soften = 0;
    }
    out->text = d;
    if (!go(96))
        return false;

    // The hole, in the picture.
    Map gone = seen ? toRemove(s) : Map(s.w, s.h);
    if (agree < 0.3) // not sure which pixels are letters: all of the line
        for (int y = 0; y < s.h; ++y)
            for (int x = 0; x < s.w; ++x)
                if (s.core.contains(x, y))
                    gone.at(x, y) = 1;
    const QRectF goneBox = boundsOf(gone, 0.5f);
    const int more = std::max(1, int(std::lround(std::max({1.0, s.scale * 1.2, d.soften * 1.2}))));
    const int room = std::max(12, int(line.height() * 0.6)) + more;
    out->area = s.toPicture.mapRect(goneBox).toAlignedRect().adjusted(-room, -room, room, room) & picture.rect();
    const QTransform toLine = s.toPicture.inverted();
    QImage hole(out->area.size(), QImage::Format_Grayscale8);
    hole.fill(0);
    for (int y = 0; y < hole.height(); ++y)
        for (int x = 0; x < hole.width(); ++x) {
            const QPointF p = toLine.map(QPointF(x + out->area.x() + 0.5, y + out->area.y() + 0.5));
            if (gone.sample(p.x(), p.y()) > 0.4f)
                hole.scanLine(y)[x] = 255;
        }
    // A little wider, so no soft edge stays behind.
    const Map wide = blurred(fromGrey(hole), more * 0.8);
    const Map edge = [&] {
        Map m(wide.w, wide.h);
        for (size_t i = 0; i < m.v.size(); ++i)
            m.v[i] = wide.v[i] > 0.06f ? 1.f : 0.f;
        return m;
    }();
    out->hole = grey(edge);
    out->behind = {};
    if (s.plain && agree >= 0.3) {
        const QImage around = closed(picture.copy(out->area), out->hole);
        const Map soft = blurred(edge, 0.7);
        QImage patch(out->area.size(), QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < patch.height(); ++y) {
            const QRgb* c = reinterpret_cast<const QRgb*>(around.constScanLine(y));
            QRgb* o = reinterpret_cast<QRgb*>(patch.scanLine(y));
            for (int x = 0; x < patch.width(); ++x) {
                const int a = edge.at(x, y) > 0 ? 255 : int(soft.at(x, y) * 255);
                o[x] = qPremultiply(qRgba(qRed(c[x]), qGreen(c[x]), qBlue(c[x]), a));
            }
        }
        out->behind = patch;
    }
    return go(100);
}

} // namespace PhotoText
