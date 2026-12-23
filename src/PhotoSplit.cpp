#include "PhotoSplit.h"

#include <QPainter>
#include <QTransform>

#include <algorithm>
#include <array>
#include <cmath>

namespace PhotoSplit {

namespace {
double cross(const QPointF& o, const QPointF& a, const QPointF& b)
{
    return (a.x() - o.x()) * (b.y() - o.y()) - (a.y() - o.y()) * (b.x() - o.x());
}

std::vector<QPointF> hull(std::vector<QPointF> p)
{
    std::sort(p.begin(), p.end(), [](const QPointF& a, const QPointF& b) { return a.x() != b.x() ? a.x() < b.x() : a.y() < b.y(); });
    if (p.size() < 3)
        return p;
    std::vector<QPointF> h;
    for (int pass = 0; pass < 2; ++pass) {
        const size_t base = h.size();
        for (const QPointF& q : p) {
            while (h.size() >= base + 2 && cross(h[h.size() - 2], h.back(), q) <= 0)
                h.pop_back();
            h.push_back(q);
        }
        h.pop_back();
        std::reverse(p.begin(), p.end());
    }
    return h;
}
} // namespace

QPolygonF smallestBox(std::vector<QPointF> points)
{
    const std::vector<QPointF> h = hull(std::move(points));
    if (h.size() < 3)
        return {};
    double best = 1e300;
    QPolygonF out;
    for (size_t i = 0; i < h.size(); ++i) {
        const QPointF d = h[(i + 1) % h.size()] - h[i];
        double a = std::atan2(d.y(), d.x());
        const double quarter = 1.5707963267948966;
        a -= std::round(a / quarter) * quarter; // -45..45 degrees
        const double c = std::cos(a), s = std::sin(a);
        double x0 = 1e300, y0 = 1e300, x1 = -1e300, y1 = -1e300;
        for (const QPointF& p : h) {
            const double x = p.x() * c + p.y() * s, y = -p.x() * s + p.y() * c;
            x0 = std::min(x0, x);
            x1 = std::max(x1, x);
            y0 = std::min(y0, y);
            y1 = std::max(y1, y);
        }
        const double area = (x1 - x0) * (y1 - y0);
        if (area < best) {
            best = area;
            auto back = [&](double x, double y) { return QPointF(x * c - y * s, x * s + y * c); };
            out = QPolygonF({back(x0, y0), back(x1, y0), back(x1, y1), back(x0, y1)});
        }
    }
    return out;
}

std::vector<QPolygonF> find(const QImage& scan)
{
    if (scan.width() < 20 || scan.height() < 20)
        return {};
    // A small copy is enough to find the edges.
    const double k = std::min(1.0, 1400.0 / std::max(scan.width(), scan.height()));
    QImage flat(std::max(1, int(scan.width() * k)), std::max(1, int(scan.height() * k)), QImage::Format_RGB32);
    flat.fill(Qt::white);
    {
        QPainter p(&flat);
        p.drawImage(0, 0, scan.scaled(flat.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    }
    const int w = flat.width(), h = flat.height();
    // The scanner's background: the usual colour along the outside edge.
    std::array<std::vector<int>, 3> edge;
    auto take = [&](int x, int y) {
        const QRgb c = flat.pixel(x, y);
        edge[0].push_back(qRed(c));
        edge[1].push_back(qGreen(c));
        edge[2].push_back(qBlue(c));
    };
    for (int x = 0; x < w; ++x) {
        take(x, 0);
        take(x, h - 1);
    }
    for (int y = 0; y < h; ++y) {
        take(0, y);
        take(w - 1, y);
    }
    std::array<int, 3> bg{};
    for (int i = 0; i < 3; ++i) {
        std::nth_element(edge[size_t(i)].begin(), edge[size_t(i)].begin() + long(edge[size_t(i)].size() / 2), edge[size_t(i)].end());
        bg[size_t(i)] = edge[size_t(i)][edge[size_t(i)].size() / 2];
    }
    std::vector<uchar> on(size_t(w) * size_t(h), 0);
    for (int y = 0; y < h; ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(flat.constScanLine(y));
        for (int x = 0; x < w; ++x)
            on[size_t(y) * size_t(w) + size_t(x)] =
                std::max({std::abs(qRed(s[x]) - bg[0]), std::abs(qGreen(s[x]) - bg[1]), std::abs(qBlue(s[x]) - bg[2])}) > 22;
    }
    // Connected areas; dust is too small to count, and thin bridges (hairs, shadows) are cut by asking for
    // most of the 3x3 neighbourhood.
    std::vector<uchar> solid(on.size(), 0);
    for (int y = 1; y + 1 < h; ++y)
        for (int x = 1; x + 1 < w; ++x) {
            int n = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    n += on[size_t(y + dy) * size_t(w) + size_t(x + dx)];
            solid[size_t(y) * size_t(w) + size_t(x)] = n >= 6;
        }
    std::vector<QPolygonF> out;
    std::vector<int> stack;
    for (int start = 0; start < w * h; ++start) {
        if (!solid[size_t(start)])
            continue;
        std::vector<int> x0(size_t(h), w), x1(size_t(h), -1);
        solid[size_t(start)] = 0;
        stack.assign(1, start);
        size_t count = 0;
        while (!stack.empty()) {
            const int at = stack.back();
            stack.pop_back();
            ++count;
            const int x = at % w, y = at / w;
            x0[size_t(y)] = std::min(x0[size_t(y)], x);
            x1[size_t(y)] = std::max(x1[size_t(y)], x);
            const int next[] = {x > 0 ? at - 1 : -1, x + 1 < w ? at + 1 : -1, y > 0 ? at - w : -1, y + 1 < h ? at + w : -1};
            for (int n : next)
                if (n >= 0 && solid[size_t(n)]) {
                    solid[size_t(n)] = 0;
                    stack.push_back(n);
                }
        }
        if (count < size_t(w) * size_t(h) / 200)
            continue;
        std::vector<QPointF> pts;
        for (int y = 0; y < h; ++y)
            if (x1[size_t(y)] >= 0)
                for (const QPointF& p : {QPointF(x0[size_t(y)], y), QPointF(x0[size_t(y)], y + 1), QPointF(x1[size_t(y)] + 1, y), QPointF(x1[size_t(y)] + 1, y + 1)})
                    pts.push_back(p);
        const QPolygonF box = smallestBox(pts);
        if (box.size() != 4)
            continue;
        const double bw = QLineF(box[0], box[1]).length(), bh = QLineF(box[1], box[2]).length();
        if (std::min(bw, bh) < 0.02 * std::max(w, h))
            continue;
        out.push_back(QTransform::fromScale(1 / k, 1 / k).map(box));
    }
    // A photo inside another one's box (a bright area cut off by its own background) is part of it.
    std::vector<QPolygonF> keep;
    for (size_t i = 0; i < out.size(); ++i) {
        bool inside = false;
        for (size_t j = 0; j < out.size() && !inside; ++j)
            inside = i != j && std::all_of(out[i].begin(), out[i].end(), [&](const QPointF& p) { return out[j].containsPoint(p, Qt::OddEvenFill); });
        if (!inside)
            keep.push_back(out[i]);
    }
    // Reading order: rows first.
    std::sort(keep.begin(), keep.end(), [](const QPolygonF& a, const QPolygonF& b) { return a.boundingRect().top() < b.boundingRect().top(); });
    for (size_t i = 0; i < keep.size();) {
        size_t j = i + 1;
        const QRectF row = keep[i].boundingRect();
        while (j < keep.size() && keep[j].boundingRect().center().y() < row.bottom())
            ++j;
        std::sort(keep.begin() + long(i), keep.begin() + long(j), [](const QPolygonF& a, const QPolygonF& b) { return a.boundingRect().left() < b.boundingRect().left(); });
        i = j;
    }
    return keep;
}

QImage cut(const QImage& scan, const QPolygonF& c)
{
    // A pixel less on each side, so no scanner background is left along the edges.
    const double w = QLineF(c[0], c[1]).length() - 2, h = QLineF(c[1], c[2]).length() - 2;
    const QSize size(std::max(1, int(std::floor(w))), std::max(1, int(std::floor(h))));
    const double a = QLineF(c[0], c[1]).angle(); // counter-clockwise
    QTransform t;
    t.translate(-1, -1);
    t.rotate(a);
    t.translate(-c[0].x(), -c[0].y());
    QImage out(size, scan.format() == QImage::Format_Indexed8 ? QImage::Format_ARGB32_Premultiplied : scan.format());
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHint(QPainter::SmoothPixmapTransform, std::fabs(a) > 1e-6);
    p.setTransform(t);
    p.drawImage(0, 0, scan);
    return out;
}

} // namespace PhotoSplit
