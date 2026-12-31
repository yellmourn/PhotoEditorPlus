#include "Sticker.h"

#include "ExportFiles.h"
#include "ImageTrace.h"
#include "SelectOps.h"

#include <QPainter>

#include <algorithm>
#include <cmath>
#include <utility>

namespace Sticker {

namespace {

constexpr double in = 25.4;

QRectF exactBounds(const VectorPath& path)
{
    QRectF r;
    for (int i = 0; i < int(path.subs.size()); ++i)
        r |= path.outline(i).boundingRect();
    return r;
}

// Every connected area of a mask gets a number from 1 on (0 = not selected); its sizes in pixels go to `sizes`.
std::vector<int> label(const QImage& m, std::vector<int>* sizes, int from = 128)
{
    const int w = m.width(), h = m.height();
    std::vector<int> out(size_t(w) * size_t(h), 0), stack;
    sizes->assign(1, 0);
    for (int start = 0; start < w * h; ++start) {
        if (out[size_t(start)] || m.constScanLine(start / w)[start % w] < from)
            continue;
        const int id = int(sizes->size());
        int count = 0;
        stack.assign(1, start);
        out[size_t(start)] = id;
        while (!stack.empty()) {
            const int i = stack.back();
            stack.pop_back();
            ++count;
            const int x = i % w, y = i / w;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int a = x + dx, b = y + dy;
                    if (a < 0 || b < 0 || a >= w || b >= h || out[size_t(b * w + a)] || m.constScanLine(b)[a] < from)
                        continue;
                    out[size_t(b * w + a)] = id;
                    stack.push_back(b * w + a);
                }
        }
        sizes->push_back(count);
    }
    return out;
}

// How far every pixel is from the edge of a mask (0 = right on it), seen from outside, or from inside (`inner`). It reads
// soft edges as parts of a pixel. Counting whole pixels only leaves flat spots in every bend.
std::vector<float> edgeDistance(const QImage& m, bool inner)
{
    const int w = m.width(), h = m.height(), n = std::max(w, h);
    auto cover = [&](int x, int y) { return inner ? 255 - m.constScanLine(y)[x] : int(m.constScanLine(y)[x]); };
    // The nearest covered pixel in the same column, then the best of those along each row (lower envelope of parabolas).
    std::vector<int> up(size_t(w) * size_t(h), -1);
    for (int x = 0; x < w; ++x) {
        int last = -1;
        for (int y = 0; y < h; ++y) {
            if (cover(x, y) > 0)
                last = y;
            up[size_t(y * w + x)] = last;
        }
        last = -1;
        for (int y = h - 1; y >= 0; --y) {
            if (cover(x, y) > 0)
                last = y;
            int& u = up[size_t(y * w + x)];
            if (last >= 0 && (u < 0 || last - y < y - u))
                u = last;
        }
    }
    std::vector<float> out(size_t(w) * size_t(h), 1e6f);
    std::vector<int> v(size_t(n) + 1);
    std::vector<double> z(size_t(n) + 2);
    for (int y = 0; y < h; ++y) {
        auto f = [&](int x) {
            const double d = up[size_t(y * w + x)] - y;
            return d * d;
        };
        int k = -1;
        for (int q = 0; q < w; ++q) {
            if (up[size_t(y * w + q)] < 0)
                continue;
            double s = -1e18;
            while (k >= 0) {
                const int p = v[size_t(k)];
                s = ((f(q) + double(q) * q) - (f(p) + double(p) * p)) / (2.0 * (q - p));
                if (s > z[size_t(k)])
                    break;
                --k;
                s = -1e18;
            }
            v[size_t(++k)] = q;
            z[size_t(k)] = s;
        }
        if (k < 0)
            continue;
        const int last = k;
        k = 0;
        for (int x = 0; x < w; ++x) {
            while (k < last && z[size_t(k) + 1] < x)
                ++k;
            const int sx = v[size_t(k)], sy = up[size_t(y * w + sx)];
            out[size_t(y * w + x)] = float(std::hypot(x - sx, y - sy) + 0.5 - cover(sx, sy) / 255.0);
        }
    }
    return out;
}

// Larger by `r` pixels all around.
QImage grown(const QImage& m, double r)
{
    const std::vector<float> d = edgeDistance(m, false);
    QImage out(m.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < m.height(); ++y) {
        uchar* o = out.scanLine(y);
        for (int x = 0; x < m.width(); ++x)
            o[x] = uchar(std::lround(255 * std::clamp(r + 0.5 - double(d[size_t(y) * size_t(m.width()) + size_t(x)]), 0.0, 1.0)));
    }
    return out;
}

QImage shrunk(const QImage& m, double r)
{
    if (r <= 0)
        return m;
    const std::vector<float> d = edgeDistance(m, true);
    QImage out(m.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < m.height(); ++y) {
        uchar* o = out.scanLine(y);
        for (int x = 0; x < m.width(); ++x)
            o[x] = uchar(std::lround(255 * std::clamp(double(d[size_t(y) * size_t(m.width()) + size_t(x)]) - r + 0.5, 0.0, 1.0)));
    }
    return out;
}

// Bars between the parts of a mask, always to the nearest one that isn't joined yet.
void joinParts(QImage& m, double thick)
{
    const int step = 3;
    QImage coarse(m.width() / step, m.height() / step, QImage::Format_Grayscale8);
    for (int y = 0; y < coarse.height(); ++y)
        for (int x = 0; x < coarse.width(); ++x)
            coarse.scanLine(y)[x] = m.constScanLine(y * step + 1)[x * step + 1];
    std::vector<int> sizes;
    std::vector<int> part = label(coarse, &sizes);
    const int w = coarse.width(), n = int(sizes.size()) - 1;
    if (n < 2)
        return;
    QPainter p(&m);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(Qt::white, thick, Qt::SolidLine, Qt::RoundCap));
    const int first = int(std::max_element(sizes.begin(), sizes.end()) - sizes.begin());
    std::vector<char> joined(sizes.size(), 0);
    joined[size_t(first)] = 1;
    for (int round = 1; round < std::min(n, 60); ++round) {
        QImage done(coarse.size(), QImage::Format_Grayscale8);
        for (int y = 0; y < coarse.height(); ++y)
            for (int x = 0; x < w; ++x)
                done.scanLine(y)[x] = joined[size_t(part[size_t(y * w + x)])] ? 255 : 0;
        const std::vector<float> d = SelectOps::distanceTo(done, true);
        int at = -1;
        for (int i = 0; i < int(part.size()); ++i)
            if (part[size_t(i)] && !joined[size_t(part[size_t(i)])] && (at < 0 || d[size_t(i)] < d[size_t(at)]))
                at = i;
        if (at < 0)
            return;
        const int ax = at % w, ay = at / w;
        int to = -1;
        double best = 1e18;
        for (int i = 0; i < int(part.size()); ++i)
            if (joined[size_t(part[size_t(i)])]) {
                const double dx = i % w - ax, dy = i / w - ay;
                if (dx * dx + dy * dy < best) {
                    best = dx * dx + dy * dy;
                    to = i;
                }
            }
        // A little into both parts, so that the bar's round ends don't show.
        const QPointF a((ax + 0.5) * step, (ay + 0.5) * step), b((to % w + 0.5) * step, (to / w + 0.5) * step);
        const double len = std::max(1e-6, std::hypot(b.x() - a.x(), b.y() - a.y()));
        const QPointF more = (b - a) * (thick * 0.3 / len);
        p.drawLine(a - more, b + more);
        joined[size_t(part[size_t(at)])] = 1;
    }
}

void fillHoles(QImage& m)
{
    const int w = m.width(), h = m.height();
    std::vector<char> outside(size_t(w) * size_t(h), 0);
    std::vector<int> stack{0};
    outside[0] = 1;
    while (!stack.empty()) {
        const int i = stack.back(), x = i % w, y = i / w;
        stack.pop_back();
        const int next[4][2] = {{x - 1, y}, {x + 1, y}, {x, y - 1}, {x, y + 1}};
        for (const auto& q : next)
            if (q[0] >= 0 && q[1] >= 0 && q[0] < w && q[1] < h && !outside[size_t(q[1] * w + q[0])] && m.constScanLine(q[1])[q[0]] < 255) {
                outside[size_t(q[1] * w + q[0])] = 1;
                stack.push_back(q[1] * w + q[0]);
            }
    }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (!outside[size_t(y * w + x)])
                m.scanLine(y)[x] = 255;
}

// The part of the picture that counts: not the faint rest of a shadow, and no single specks of dust.
QImage solid(const QImage& art, const QSize& size, int pad)
{
    const QImage a = art.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage m(size + QSize(2 * pad, 2 * pad), QImage::Format_Grayscale8);
    m.fill(0);
    for (int y = 0; y < a.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(a.constScanLine(y));
        uchar* o = m.scanLine(y + pad) + pad;
        for (int x = 0; x < a.width(); ++x)
            o[x] = uchar(std::clamp((qAlpha(s[x]) - 40) * 2, 0, 255));
    }
    std::vector<int> sizes;
    const std::vector<int> part = label(m, &sizes, 1);
    double all = 0;
    for (int s : sizes)
        all += s;
    for (int y = 0; y < m.height(); ++y)
        for (int x = 0; x < m.width(); ++x)
            if (const int id = part[size_t(y) * size_t(m.width()) + size_t(x)]; id && sizes[size_t(id)] < all * 0.0004)
                m.scanLine(y)[x] = 0;
    return m;
}

// Evens out the steps that whole pixels leave in a mask. Without it the curves follow every one of them, and the blade
// has to go along hundreds of tiny pieces.
QImage evened(const QImage& m)
{
    constexpr int r = 3;
    const int w = m.width(), h = m.height();
    std::vector<int> a(size_t(w) * size_t(h)), b(a.size());
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            a[size_t(y * w + x)] = m.constScanLine(y)[x] * 64;
    auto pass = [](const std::vector<int>& from, std::vector<int>& to, int lines, int n, int line, int step) {
        for (int l = 0; l < lines; ++l) {
            const int* s = from.data() + l * line;
            int* o = to.data() + l * line;
            auto at = [&](int i) { return s[std::clamp(i, 0, n - 1) * step]; };
            int sum = 0;
            for (int i = -r; i <= r; ++i)
                sum += at(i);
            for (int i = 0; i < n; ++i) {
                o[i * step] = sum / (2 * r + 1);
                sum += at(i + r + 1) - at(i - r);
            }
        }
    };
    for (int twice = 0; twice < 2; ++twice) {
        pass(a, b, h, w, w, 1);
        pass(b, a, w, h, 1, w);
    }
    QImage out(m.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            out.scanLine(y)[x] = uchar(std::min(255, (a[size_t(y * w + x)] + 32) / 64));
    return out;
}

// The outline of a mask as curves (mask pixels).
VectorPath outlineOf(const QImage& mask, double least)
{
    const QImage m = evened(mask);
    QImage pic(m.size(), QImage::Format_RGB32);
    for (int y = 0; y < m.height(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(pic.scanLine(y));
        const uchar* s = m.constScanLine(y);
        for (int x = 0; x < m.width(); ++x)
            o[x] = qRgb(255 - s[x], 255 - s[x], 255 - s[x]);
    }
    ImageTrace::Options o;
    o.mode = ImageTrace::Options::BlackWhite;
    o.background = ImageTrace::Options::LeaveOutEverywhere;
    o.overlap = false;
    o.corners = 40;
    o.detail = 65;
    o.regular = false; // (it turns flat bends into short straight pieces with a corner at each end)
    o.noise = std::max(4, int(least));
    VectorPath out;
    for (const ImageTrace::Shape& s : ImageTrace::trace(pic, o).shapes)
        if (qGray(s.color.rgb()) < 128)
            out.subs.insert(out.subs.end(), s.path.subs.begin(), s.path.subs.end());
    return out;
}

bool isFull(const QImage& art, const QRect& r)
{
    qint64 n = 0;
    for (int y = r.top(); y <= r.bottom(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(art.constScanLine(y));
        for (int x = r.left(); x <= r.right(); ++x)
            n += qAlpha(s[x]) > 250;
    }
    return double(n) > 0.995 * r.width() * r.height();
}

} // namespace

QPainterPath Cut::area() const
{
    QPainterPath p;
    p.setFillRule(Qt::OddEvenFill);
    for (int i = 0; i < int(path.subs.size()); ++i)
        p.addPath(path.outline(i));
    p.setFillRule(Qt::OddEvenFill);
    return p;
}

Cut cut(const QImage& art, const Look& look, double longest)
{
    Cut c;
    const QRect box = ExportFiles::visibleRect(art);
    if (box.isEmpty() || longest <= 0)
        return c;
    const double border = std::clamp(look.border, 0.0, longest * 0.4);
    const double W = box.width(), H = box.height();
    double k = 1; // millimeters per pixel of the picture
    if (look.shape == Look::Around) {
        k = (longest - 2 * border) / std::max(W, H);
        const double s = 900 / longest; // working pixels per millimeter
        const QSize size(std::max(1, int(std::lround(W * k * s))), std::max(1, int(std::lround(H * k * s))));
        const double close = std::max(0.0, look.smooth);
        const int pad = int((border + close + longest * 0.04) * s) + 16;
        QImage m = solid(art.copy(box), size, pad);
        m = shrunk(grown(m, (border + close) * s), close * s);
        std::vector<int> sizes;
        if (look.onePiece && (label(m, &sizes), sizes.size() > 2)) {
            joinParts(m, std::max(2 * border, longest * 0.06) * s);
            const double soft = std::min(std::max(close, 1.5), longest * 0.03);
            m = shrunk(grown(m, soft * s), soft * s);
        }
        if (!look.holes)
            fillHoles(m);
        c.path = outlineOf(m, look.holes ? 3 * s * s : 4);
        c.path.translate(QPointF(-pad, -pad));
        QTransform t;
        t.scale(1 / s, 1 / s);
        c.path.transform(t);
        c.art = QRectF(0, 0, W * k, H * k);
    } else {
        // Photos fill a circle or an oval, everything else gets one that goes around it.
        const bool photo = isFull(art, box);
        const bool round = look.shape == Look::Oval || look.shape == Look::Circle;
        double w = W, h = H;
        if (look.shape == Look::Circle)
            w = h = std::min(W, H);
        if (round && !photo) {
            double reach = 0;
            const double rx = look.shape == Look::Circle ? 1 : W / 2, ry = look.shape == Look::Circle ? 1 : H / 2;
            for (int y = box.top(); y <= box.bottom(); ++y) {
                const QRgb* s = reinterpret_cast<const QRgb*>(art.constScanLine(y));
                int a = box.left(), b = box.right();
                while (a < b && qAlpha(s[a]) < 48)
                    ++a;
                while (b > a && qAlpha(s[b]) < 48)
                    --b;
                for (const int x : {a, b + 1})
                    if (qAlpha(s[std::min(x, b)]) >= 48)
                        reach = std::max(reach, std::hypot((x - box.left() - W / 2) / rx, (y + 0.5 - box.top() - H / 2) / ry));
            }
            w = look.shape == Look::Circle ? 2 * reach : W * reach;
            h = look.shape == Look::Circle ? 2 * reach : H * reach;
        }
        if (w <= 0 || h <= 0)
            return c;
        k = (longest - 2 * border) / std::max(w, h);
        const QRectF inside(-w * k / 2, -h * k / 2, w * k, h * k), all = inside.adjusted(-border, -border, border, border);
        const double r = look.shape == Look::Rounded ? std::min({look.radius, all.width() / 2, all.height() / 2}) : 0;
        c.path = round ? Shapes::ellipse(all) : Shapes::rectangle(all, r);
        c.art = QRectF(-W * k / 2, -H * k / 2, W * k, H * k);
        if (round && photo)
            c.clip.addEllipse(inside);
        else if (r > border)
            c.clip.addRoundedRect(inside, r - border, r - border);
    }
    QRectF b = exactBounds(c.path);
    if (b.isEmpty())
        return Cut();
    // Exactly the size that was asked for: outlines from pixels are off by a hair.
    const double fit = longest / std::max(b.width(), b.height());
    QTransform t;
    t.scale(fit, fit);
    t.translate(-b.x(), -b.y());
    c.path.transform(t);
    c.clip = t.map(c.clip);
    c.art = t.mapRect(c.art);
    c.size = b.size() * fit;
    // The whole picture, not only its visible part.
    const double q = c.art.width() / W;
    c.art = QRectF(c.art.x() - box.x() * q, c.art.y() - box.y() * q, art.width() * q, art.height() * q);
    return c;
}

QImage draw(const QImage& art, const Cut& c, const Look& look, double k, double bleed)
{
    const QSize size(std::max(1, int(std::ceil((c.size.width() + 2 * bleed) * k - 1e-6))), std::max(1, int(std::ceil((c.size.height() + 2 * bleed) * k - 1e-6))));
    QImage out(size, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    if (c.isEmpty())
        return out;
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.scale(k, k);
    p.translate(bleed, bleed);
    const QPainterPath area = c.area();
    p.setBrush(look.color);
    p.setPen(bleed > 0 ? QPen(look.color, 2 * bleed, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin) : QPen(Qt::NoPen));
    p.drawPath(area);
    if (!c.clip.isEmpty())
        p.setClipPath(c.clip);
    // Made smaller first: drawing it small in one go would leave out pixels.
    const QSize want = (c.art.size() * k).toSize();
    p.drawImage(c.art, want.width() > 0 && want.height() > 0 && want.width() < art.width() ? art.scaled(want, Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : art);
    return out;
}

QImage withoutPlainBackground(const QImage& picture)
{
    QImage img = picture.convertToFormat(QImage::Format_ARGB32);
    const int w = img.width(), h = img.height();
    if (w < 8 || h < 8)
        return {};
    std::vector<QRgb*> rows;
    for (int y = 0; y < h; ++y)
        rows.push_back(reinterpret_cast<QRgb*>(img.scanLine(y)));
    auto at = [&](int i) -> QRgb& { return rows[size_t(i / w)][i % w]; };
    std::vector<int> edge;
    for (int x = 0; x < w; ++x) {
        edge.push_back(x);
        edge.push_back((h - 1) * w + x);
    }
    for (int y = 1; y < h - 1; ++y) {
        edge.push_back(y * w);
        edge.push_back(y * w + w - 1);
    }
    std::vector<int> r, g, b;
    for (int i : edge) {
        if (qAlpha(at(i)) < 250)
            return {}; // has see-through parts already
        r.push_back(qRed(at(i)));
        g.push_back(qGreen(at(i)));
        b.push_back(qBlue(at(i)));
    }
    auto middle = [](std::vector<int>& v) {
        std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
        return v[v.size() / 2];
    };
    const int R = middle(r), G = middle(g), B = middle(b);
    auto off = [&](QRgb c) { return std::max({std::abs(qRed(c) - R), std::abs(qGreen(c) - G), std::abs(qBlue(c) - B)}); };
    constexpr int kNear = 26;
    size_t same = 0;
    for (int i : edge)
        same += off(at(i)) <= kNear;
    if (same < edge.size() * 85 / 100)
        return {};
    std::vector<char> gone(size_t(w) * size_t(h), 0);
    std::vector<int> stack;
    auto take = [&](int i) {
        if (!gone[size_t(i)] && off(at(i)) <= kNear) {
            gone[size_t(i)] = 1;
            stack.push_back(i);
        }
    };
    for (int i : edge)
        take(i);
    size_t count = 0;
    while (!stack.empty()) {
        const int i = stack.back(), x = i % w, y = i / w;
        stack.pop_back();
        ++count;
        if (x > 0)
            take(i - 1);
        if (x < w - 1)
            take(i + 1);
        if (y > 0)
            take(i - w);
        if (y < h - 1)
            take(i + w);
    }
    if (count > size_t(w) * size_t(h) * 998 / 1000)
        return {}; // nothing else in it
    // Pixels along the edge are a mix of the background and what stands on it.
    const QImage was = img;
    for (int i = 0; i < w * h; ++i) {
        if (gone[size_t(i)]) {
            at(i) = 0;
            continue;
        }
        const int x = i % w, y = i / w;
        if (!((x > 0 && gone[size_t(i - 1)]) || (x < w - 1 && gone[size_t(i + 1)]) || (y > 0 && gone[size_t(i - w)]) || (y < h - 1 && gone[size_t(i + w)])))
            continue;
        int most = 1;
        for (int b2 = std::max(0, y - 2); b2 <= std::min(h - 1, y + 2); ++b2)
            for (int a = std::max(0, x - 2); a <= std::min(w - 1, x + 2); ++a)
                most = std::max(most, off(reinterpret_cast<const QRgb*>(was.constScanLine(b2))[a]));
        const QRgb c = at(i);
        const double a = std::clamp(double(off(c)) / most, 0.05, 1.0);
        auto back = [a](int v, int bg) { return std::clamp(int(std::lround((v - (1 - a) * bg) / a)), 0, 255); };
        at(i) = qRgba(back(qRed(c), R), back(qGreen(c), G), back(qBlue(c), B), int(std::lround(a * 255)));
    }
    return img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

const std::vector<Paper>& papers()
{
    // Cricut: help.cricut.com, "How large can I Print Then Cut?" (August 2026).
    static const std::vector<Paper> list{
        {"Letter", {8.5 * in, 11 * in}, {7.44 * in, 9.94 * in}, {3.19 * in, 9.94 * in}},
        {"A4", {210, 297}, {7.2 * in, 10.62 * in}, {3.07 * in, 10.62 * in}},
        {"Legal", {8.5 * in, 14 * in}, {7.44 * in, 12.94 * in}, {}},
        {"Tabloid 11 x 17 in", {11 * in, 17 * in}, {9.94 * in, 15.94 * in}, {}},
        {"A3", {297, 420}, {10.64 * in, 15.44 * in}, {}},
        {"Square 12 x 12 in", {12 * in, 12 * in}, {}, {}},
        {"13 x 19 in", {13 * in, 19 * in}, {}, {}},
        {"A5", {148, 210}, {}, {}},
        {"Photo paper 4 x 6 in", {4 * in, 6 * in}, {}, {}},
        {"Photo paper 5 x 7 in", {5 * in, 7 * in}, {}, {}}};
    return list;
}

const std::vector<Machine>& machines()
{
    static const QString cricut =
        "1. In Cricut Design Space, choose <b>Upload</b> and take the .png file. Its image type is Print Then Cut.<br>"
        "2. Put it on the canvas and check the size: it should be <b>%1</b>. If it isn't, type that in.<br>"
        "3. Press Make It. Design Space adds its own marks, prints the sheet and cuts along the edge of every border.";
    static const std::vector<Machine> list{
        {"Cricut Explore, Maker, Joy Xtra, Venture", 0, true, false, false, false, cricut, true},
        {"Cricut Joy 2", 0, true, false, false, false, cricut, true},
        {"Silhouette", 20, true, false, true, false,
         "1. In Silhouette Studio, set the page to your paper and switch the registration marks on.<br>"
         "2. Open the .png file and use <b>Trace, Trace Outer Edge</b> for the cut lines. Its size is <b>%1</b>.<br>"
         "3. Or put the .dxf file with the finished cut lines on top. Studio may change its size when it opens: make it as large as the picture's stickers. "
         "With the Designer Edition you can use the .svg file.",
         false},
        {"Brother ScanNCut", 20, true, true, false, false,
         "1. Open the .svg file in CanvasWorkspace for the cut lines, and the .png file for the picture. The sheet is <b>%1</b>.<br>"
         "2. Or print the sheet and let the machine find the borders with its Direct Cut.",
         false},
        {"Another cutting machine", 15, true, true, true, true,
         "Print the .pdf file at 100 %. The .svg and .dxf files have the cut lines at the same places. The sheet is <b>%1</b>.", false},
        {"None, I cut by hand", 6, false, false, false, true,
         "Print the .pdf file at 100 %, not \"fit to page\", and cut along the thin lines. The sheet is <b>%1</b>.", false}};
    return list;
}

Sheets arrange(const QSizeF& area, double margin, double gap, const std::vector<Want>& wants)
{
    std::vector<Collage::Print> fixed;
    std::vector<int> fill;
    int most = 0;
    for (int i = 0; i < int(wants.size()); ++i) {
        const Want& w = wants[size_t(i)];
        const int fits = w.size.isEmpty() ? 0 : Collage::fits(area, margin, gap, w.size);
        if (w.copies <= 0 && fits > 0) {
            fill.push_back(i);
            most = std::max(most, fits);
        } else if (!w.size.isEmpty()) {
            for (int n = 0; n < std::max(1, w.copies); ++n)
                fixed.push_back({i, w.size});
        }
    }
    const Sheets start = Collage::pack(area, margin, gap, fixed);
    if (fill.empty())
        return start;
    const size_t sheets = std::max<size_t>(1, start.size());
    auto with = [&](const std::vector<int>& counts, Sheets* out) {
        std::vector<Collage::Print> all = fixed;
        for (size_t f = 0; f < fill.size(); ++f)
            for (int n = 0; n < counts[f]; ++n)
                all.push_back({fill[f], wants[size_t(fill[f])].size});
        *out = Collage::pack(area, margin, gap, all);
        return out->size() <= sheets;
    };
    Sheets best, now;
    std::vector<int> counts(fill.size(), 1);
    if (!with(counts, &best))
        return best; // one of each doesn't fit on these sheets: then they need more
    // The same number of each, as many as possible...
    int low = 1, high = std::min(500, (most + 1) * int(sheets) * 2);
    while (low < high) {
        const int mid = (low + high + 1) / 2;
        if (with(std::vector<int>(fill.size(), mid), &now)) {
            low = mid;
            best = now;
        } else {
            high = mid - 1;
        }
    }
    counts.assign(fill.size(), low);
    // ... then single ones where there is still room.
    std::vector<char> full(fill.size(), 0);
    for (bool more = true; more;) {
        more = false;
        for (size_t f = 0; f < fill.size(); ++f) {
            if (full[f] || counts[f] >= 500)
                continue;
            ++counts[f];
            if (with(counts, &now)) {
                best = now;
                more = true;
            } else {
                --counts[f];
                full[f] = 1;
            }
        }
    }
    return best;
}

QTransform placed(const Collage::Placed& p, const QSizeF& sticker)
{
    QTransform t;
    if (p.turned) {
        t.translate(p.rect.x() + sticker.height(), p.rect.y());
        t.rotate(90);
    } else {
        t.translate(p.rect.x(), p.rect.y());
    }
    return t;
}

namespace {
QByteArray num(double v, int digits)
{
    QByteArray s = QByteArray::number(v, 'f', digits);
    while (s.endsWith('0'))
        s.chop(1);
    if (s.endsWith('.'))
        s.chop(1);
    return s == "-0" ? QByteArray("0") : s;
}
} // namespace

QByteArray svg(const std::vector<VectorPath>& lines, const QRectF& frame, const std::vector<QLineF>& folds)
{
    // 72 units are one inch. Programs that read the size and those that only count units then agree about it.
    const double k = 72 / in;
    const QByteArray w = num(frame.width() / in, 4), h = num(frame.height() / in, 4);
    QByteArray out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<svg xmlns=\"http://www.w3.org/2000/svg\" version=\"1.1\" width=\"" + w + "in\" height=\"" + h +
                     "in\" viewBox=\"0 0 " + num(frame.width() * k, 3) + " " + num(frame.height() * k, 3) + "\">\n";
    auto pt = [&](const QPointF& p) { return num((p.x() - frame.x()) * k, 3) + " " + num((p.y() - frame.y()) * k, 3); };
    int number = 0;
    for (const VectorPath& path : lines) {
        out += "<path id=\"cut-" + QByteArray::number(++number) + "\" fill=\"none\" stroke=\"#ff0000\" stroke-width=\"0.5\" d=\"";
        for (const SubPath& sub : path.subs) {
            const size_t n = sub.pts.size();
            if (n < 2)
                continue;
            out += "M" + pt(sub.pts.front().p);
            for (size_t i = 0; i < n; ++i) {
                const PathPoint &a = sub.pts[i], &b = sub.pts[(i + 1) % n];
                if (a.out == a.p && b.in == b.p)
                    out += i + 1 == n ? QByteArray() : "L" + pt(b.p);
                else
                    out += "C" + pt(a.out) + " " + pt(b.in) + " " + pt(b.p);
            }
            out += "Z";
        }
        out += "\"/>\n";
    }
    if (!folds.empty()) {
        out += "<path id=\"folds\" fill=\"none\" stroke=\"#0000ff\" stroke-width=\"0.5\" d=\"";
        for (const QLineF& f : folds)
            out += "M" + pt(f.p1()) + "L" + pt(f.p2());
        out += "\"/>\n";
    }
    return out + "</svg>\n";
}

QByteArray dxf(const std::vector<VectorPath>& lines, const QRectF& frame, const std::vector<QLineF>& folds)
{
    // AutoCAD 2000, the oldest version with light polylines, which every cutting program reads. Millimeters, y goes up.
    QByteArray out;
    int next = 0x20;
    auto put = [&](int code, const QByteArray& value) { out += QByteArray::number(code) + "\r\n" + value + "\r\n"; };
    auto hex = [](int v) { return QByteArray::number(v, 16).toUpper(); };
    auto start = [&](const char* name) {
        put(0, "SECTION");
        put(2, name);
    };
    auto table = [&](const char* name, const char* handle, int count) {
        put(0, "TABLE");
        put(2, name);
        put(5, handle);
        put(330, "0");
        put(100, "AcDbSymbolTable");
        put(70, QByteArray::number(count));
    };
    auto record = [&](const char* type, const char* owner, const char* kind, const QByteArray& name, const QByteArray& handle = {}) {
        put(0, type);
        put(5, handle.isEmpty() ? hex(next++) : handle);
        put(330, owner);
        put(100, "AcDbSymbolTableRecord");
        put(100, kind);
        put(2, name);
    };
    start("TABLES");
    table("VPORT", "8", 0);
    put(0, "ENDTAB");
    table("LTYPE", "5", 3);
    for (const char* n : {"ByBlock", "ByLayer", "Continuous"}) {
        record("LTYPE", "5", "AcDbLinetypeTableRecord", n);
        put(70, "0");
        put(3, "");
        put(72, "65");
        put(73, "0");
        put(40, "0.0");
    }
    put(0, "ENDTAB");
    table("LAYER", "2", folds.empty() ? 2 : 3);
    for (const char* n : {"0", "Cut", "Fold"}) {
        if (n[0] == 'F' && folds.empty())
            break;
        record("LAYER", "2", "AcDbLayerTableRecord", n);
        put(70, "0");
        put(62, n[0] == '0' ? "7" : n[0] == 'C' ? "1" : "5");
        put(6, "Continuous");
    }
    put(0, "ENDTAB");
    table("STYLE", "3", 1);
    record("STYLE", "3", "AcDbTextStyleTableRecord", "Standard");
    put(70, "0");
    put(40, "0.0");
    put(41, "1.0");
    put(50, "0.0");
    put(71, "0");
    put(42, "2.5");
    put(3, "txt");
    put(4, "");
    put(0, "ENDTAB");
    table("VIEW", "6", 0);
    put(0, "ENDTAB");
    table("UCS", "7", 0);
    put(0, "ENDTAB");
    table("APPID", "9", 1);
    record("APPID", "9", "AcDbRegAppTableRecord", "ACAD");
    put(70, "0");
    put(0, "ENDTAB");
    table("DIMSTYLE", "A", 0);
    put(100, "AcDbDimStyleTable");
    put(0, "ENDTAB");
    table("BLOCK_RECORD", "1", 2);
    record("BLOCK_RECORD", "1", "AcDbBlockTableRecord", "*Model_Space", "1F");
    put(340, "0");
    record("BLOCK_RECORD", "1", "AcDbBlockTableRecord", "*Paper_Space", "1B");
    put(340, "0");
    put(0, "ENDTAB");
    put(0, "ENDSEC");
    start("BLOCKS");
    for (const bool model : {true, false}) {
        const char* owner = model ? "1F" : "1B";
        const char* name = model ? "*Model_Space" : "*Paper_Space";
        put(0, "BLOCK");
        put(5, hex(next++));
        put(330, owner);
        put(100, "AcDbEntity");
        if (!model)
            put(67, "1");
        put(8, "0");
        put(100, "AcDbBlockBegin");
        put(2, name);
        put(70, "0");
        put(10, "0.0");
        put(20, "0.0");
        put(30, "0.0");
        put(3, name);
        put(1, "");
        put(0, "ENDBLK");
        put(5, hex(next++));
        put(330, owner);
        put(100, "AcDbEntity");
        if (!model)
            put(67, "1");
        put(8, "0");
        put(100, "AcDbBlockEnd");
    }
    put(0, "ENDSEC");
    start("ENTITIES");
    for (const VectorPath& path : lines)
        for (const SubPath& sub : path.subs) {
            std::vector<QPointF> pts;
            const size_t n = sub.pts.size();
            for (size_t i = 0; i < n; ++i) {
                const PathPoint &a = sub.pts[i], &b = sub.pts[(i + 1) % n];
                pts.push_back(a.p);
                // As many steps as it takes to stay within 0.02 mm of the curve.
                auto bend = [](const QPointF& u, const QPointF& v, const QPointF& w) { return std::hypot(u.x() - 2 * v.x() + w.x(), u.y() - 2 * v.y() + w.y()); };
                const double off = std::max(bend(a.p, a.out, b.in), bend(a.out, b.in, b.p));
                const int steps = a.out == a.p && b.in == b.p ? 1 : std::clamp(int(std::ceil(std::sqrt(0.75 * off / 0.02))), 1, 200);
                for (int s = 1; s < steps; ++s) {
                    const double t = double(s) / steps, u = 1 - t;
                    pts.push_back(a.p * (u * u * u) + a.out * (3 * u * u * t) + b.in * (3 * u * t * t) + b.p * (t * t * t));
                }
            }
            if (pts.size() < 3)
                continue;
            put(0, "LWPOLYLINE");
            put(5, hex(next++));
            put(330, "1F");
            put(100, "AcDbEntity");
            put(8, "Cut");
            put(100, "AcDbPolyline");
            put(90, QByteArray::number(pts.size()));
            put(70, "1");
            put(43, "0.0");
            for (const QPointF& p : pts) {
                put(10, QByteArray::number(p.x() - frame.x(), 'f', 4));
                put(20, QByteArray::number(frame.bottom() - p.y(), 'f', 4));
            }
        }
    for (const QLineF& f : folds) {
        put(0, "LINE");
        put(5, hex(next++));
        put(330, "1F");
        put(100, "AcDbEntity");
        put(8, "Fold");
        put(100, "AcDbLine");
        put(10, QByteArray::number(f.x1() - frame.x(), 'f', 4));
        put(20, QByteArray::number(frame.bottom() - f.y1(), 'f', 4));
        put(30, "0.0");
        put(11, QByteArray::number(f.x2() - frame.x(), 'f', 4));
        put(21, QByteArray::number(frame.bottom() - f.y2(), 'f', 4));
        put(31, "0.0");
    }
    put(0, "ENDSEC");
    start("OBJECTS");
    put(0, "DICTIONARY");
    put(5, "C");
    put(330, "0");
    put(100, "AcDbDictionary");
    put(281, "1");
    put(3, "ACAD_GROUP");
    put(350, "D");
    put(0, "DICTIONARY");
    put(5, "D");
    put(330, "C");
    put(100, "AcDbDictionary");
    put(281, "1");
    put(0, "ENDSEC");
    put(0, "EOF");
    const QByteArray rest = std::exchange(out, {});
    start("HEADER");
    auto var = [&](const char* name, int code, const QByteArray& v) {
        put(9, name);
        put(code, v);
    };
    var("$ACADVER", 1, "AC1015");
    var("$DWGCODEPAGE", 3, "ANSI_1252");
    var("$HANDSEED", 5, hex(next));
    var("$INSUNITS", 70, "4");
    var("$MEASUREMENT", 70, "1");
    var("$EXTMIN", 10, "0.0");
    put(20, "0.0");
    put(30, "0.0");
    var("$EXTMAX", 10, QByteArray::number(frame.width(), 'f', 4));
    put(20, QByteArray::number(frame.height(), 'f', 4));
    put(30, "0.0");
    put(0, "ENDSEC");
    return out + rest;
}

} // namespace Sticker
