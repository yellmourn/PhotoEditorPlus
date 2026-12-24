#include "Collage.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <random>

namespace Collage {
namespace {

using Cells = std::vector<QRectF>;

// `n` cells in `rows` rows inside r; rows with fewer cells come first, so their photos are larger.
Cells inRows(int n, int rows, const QRectF& r)
{
    Cells out;
    const int base = n / rows, more = n % rows;
    for (int y = 0; y < rows; ++y) {
        const int k = base + (y >= rows - more ? 1 : 0);
        for (int x = 0; x < k; ++x)
            out.push_back(QRectF(r.x() + r.width() * x / k, r.y() + r.height() * y / rows, r.width() / k, r.height() / rows));
    }
    return out;
}

Cells turned(const Cells& c)
{
    Cells out;
    for (const QRectF& r : c)
        out.push_back(QRectF(r.y(), r.x(), r.height(), r.width()));
    return out;
}

Cells mirrored(const Cells& c, bool x)
{
    Cells out;
    for (const QRectF& r : c)
        out.push_back(x ? QRectF(1 - r.right(), r.y(), r.width(), r.height()) : QRectF(r.x(), 1 - r.bottom(), r.width(), r.height()));
    return out;
}

// Photos in rows without cropping: every row as wide as the page, each photo in its own shape.
Cells uncropped(const std::vector<double>& shapes, double page)
{
    const int n = int(shapes.size());
    Cells best;
    double bestOff = 1e9;
    for (int rows = 1; rows <= n; ++rows) {
        const double total = std::accumulate(shapes.begin(), shapes.end(), 0.0), aim = total / rows;
        std::vector<std::vector<int>> in(1);
        double sum = 0;
        for (int i = 0; i < n; ++i) {
            if (!in.back().empty() && int(in.size()) < rows && sum + shapes[size_t(i)] / 2 > aim * double(in.size()))
                in.emplace_back();
            in.back().push_back(i);
            sum += shapes[size_t(i)];
        }
        double height = 0; // for a width of 1
        for (const auto& row : in) {
            double w = 0;
            for (int i : row)
                w += shapes[size_t(i)];
            height += 1 / w;
        }
        const double off = std::abs(std::log(height * page));
        if (off >= bestOff)
            continue;
        bestOff = off;
        // Fitted into the page, in the middle.
        const double k = std::min(1.0, 1 / (height * page));
        best.assign(size_t(n), QRectF());
        double y = (1 - height * page * k) / 2;
        for (const auto& row : in) {
            double w = 0, x = (1 - k) / 2;
            for (int i : row)
                w += shapes[size_t(i)];
            const double h = k / w * page;
            for (int i : row) {
                best[size_t(i)] = QRectF(x, y, k * shapes[size_t(i)] / w, h);
                x += k * shapes[size_t(i)] / w;
            }
            y += h;
        }
    }
    return best;
}

} // namespace

std::vector<Layout> layouts(int n, const std::vector<double>& shapes, double page, unsigned seed)
{
    std::vector<Layout> out;
    if (n < 1)
        return out;
    const QRectF all(0, 0, 1, 1);
    auto add = [&](const QString& name, const Cells& c) {
        const bool known = std::any_of(out.begin(), out.end(), [&](const Layout& l) { return l.cells == c; });
        if (!known)
            out.push_back({name, c, {}});
    };
    // The most even grid first.
    std::vector<int> rows(size_t(std::min(n, 8)));
    std::iota(rows.begin(), rows.end(), 1);
    std::stable_sort(rows.begin(), rows.end(), [&](int a, int b) {
        auto off = [&](int r) { return std::abs(std::log(page * r / (double(n) / r) / 1.2)); };
        return off(a) < off(b);
    });
    for (int k = 0; k < std::min<int>(3, int(rows.size())); ++k)
        add(QString("%1 rows").arg(rows[size_t(k)]), inRows(n, rows[size_t(k)], all));
    for (int k = 0; k < std::min<int>(3, int(rows.size())); ++k)
        add(QString("%1 columns").arg(rows[size_t(k)]), turned(inRows(n, rows[size_t(k)], all)));
    if (n >= 3) {
        const int rest = n - 1;
        const int lines = rest <= 4 ? 1 : 2;
        const double big = lines == 1 ? 0.66 : 0.55;
        Cells c{QRectF(0, 0, 1, big)};
        for (const QRectF& r : inRows(rest, lines, QRectF(0, big, 1, 1 - big)))
            c.push_back(r);
        add("Large on top", c);
        add("Large below", mirrored(c, false));
        add("Large on the left", turned(c));
        add("Large on the right", mirrored(turned(c), true));
    }
    if (n >= 5) { // one in the middle, the others around it
        const int around = n - 1;
        const int side = around / 4, extra = around % 4;
        const double e = 0.24;
        Cells c{QRectF(e, e, 1 - 2 * e, 1 - 2 * e)};
        const QRectF strips[4] = {{0, 0, 1 - e, e}, {1 - e, 0, e, 1 - e}, {e, 1 - e, 1 - e, e}, {0, e, e, 1 - e}};
        for (int s = 0; s < 4; ++s) {
            const int k = side + (s < extra ? 1 : 0);
            for (int i = 0; i < k; ++i)
                c.push_back(s % 2 ? QRectF(strips[s].x(), strips[s].y() + strips[s].height() * i / k, strips[s].width(), strips[s].height() / k)
                                  : QRectF(strips[s].x() + strips[s].width() * i / k, strips[s].y(), strips[s].width() / k, strips[s].height()));
        }
        add("Around the middle", c);
    }
    if (int(shapes.size()) == n)
        add("Uncropped", uncropped(shapes, page));
    // Like prints thrown on a table.
    Layout loose;
    loose.name = "Scattered";
    std::mt19937 rnd(seed);
    auto r = [&](double a, double b) { return a + (b - a) * double(rnd() % 10000) / 10000; };
    const int cols = std::max(1, int(std::lround(std::sqrt(n * page))));
    const Cells grid = inRows(n, std::max(1, (n + cols - 1) / cols), QRectF(0.06, 0.06, 0.88, 0.88));
    for (int i = 0; i < n; ++i) {
        const QRectF g = grid[size_t(i)];
        const double shape = int(shapes.size()) == n ? shapes[size_t(i)] : 1.4;
        const double area = std::min(0.5, 1.25 / n);
        // In fractions of the page, whose own shape matters here.
        const double h = std::sqrt(area * page / shape), w = h * shape / page;
        const double k = std::min({1.0, 0.8 / w, 0.8 / h});
        const QPointF c = g.center() + QPointF(r(-0.03, 0.03), r(-0.03, 0.03));
        loose.cells.push_back(QRectF(c.x() - w * k / 2, c.y() - h * k / 2, w * k, h * k));
        loose.angles.push_back(r(-11, 11));
    }
    out.push_back(loose);
    return out;
}

namespace {
struct Try {
    std::vector<std::vector<Placed>> sheets;
    size_t left = 0;
};

// Rows of prints, tallest first; what fits into the space beside and below a row's shorter prints goes there.
Try shelves(const QSizeF& paper, double margin, double gap, std::vector<Print> list, int turn)
{
    const double W = paper.width() - 2 * margin, H = paper.height() - 2 * margin;
    struct Item {
        int item;
        double w, h;
        bool turned;
    };
    std::vector<Item> items;
    Try out;
    for (const Print& p : list) {
        double w = p.size.width(), h = p.size.height();
        bool t = turn == 1 || (turn == 2 && h > w) || (turn == 3 && w > h);
        auto ok = [&](bool side) { return (side ? h : w) <= W + 1e-6 && (side ? w : h) <= H + 1e-6; };
        if (!ok(t))
            t = !t;
        if (!ok(t)) {
            ++out.left;
            continue;
        }
        items.push_back({p.item, t ? h : w, t ? w : h, t});
    }
    std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.h > b.h + 1e-9 || (std::abs(a.h - b.h) < 1e-9 && a.w > b.w); });
    struct Space {
        QRectF r;
    };
    std::vector<std::vector<Space>> free;
    for (const Item& i : items) {
        bool done = false;
        for (size_t s = 0; !done; ++s) {
            if (s == free.size()) {
                free.push_back({{QRectF(0, 0, W, H)}});
                out.sheets.emplace_back();
            }
            // The tightest free space that is large enough.
            int at = -1;
            double best = 1e18;
            for (int k = 0; k < int(free[s].size()); ++k) {
                const QRectF& r = free[s][size_t(k)].r;
                if (i.w <= r.width() + 1e-6 && i.h <= r.height() + 1e-6 && (r.y() * 1e4 + r.x()) < best) {
                    best = r.y() * 1e4 + r.x();
                    at = k;
                }
            }
            if (at < 0)
                continue;
            const QRectF r = free[s][size_t(at)].r;
            free[s].erase(free[s].begin() + at);
            out.sheets[s].push_back({i.item, QRectF(margin + r.x(), margin + r.y(), i.w, i.h), i.turned});
            const double rw = r.width() - i.w - gap, rh = r.height() - i.h - gap;
            if (rw > 0)
                free[s].push_back({QRectF(r.x() + i.w + gap, r.y(), rw, i.h)});
            if (rh > 0)
                free[s].push_back({QRectF(r.x(), r.y() + i.h + gap, r.width(), rh)});
            done = true;
        }
    }
    return out;
}
} // namespace

std::vector<std::vector<Placed>> pack(const QSizeF& paper, double margin, double gap, const std::vector<Print>& prints)
{
    Try best;
    double least = 1e18;
    for (int turn = 0; turn < 4; ++turn) {
        Try t = shelves(paper, margin, gap, prints, turn);
        // Fewest sheets; then the least of the last one.
        double low = 0;
        if (!t.sheets.empty())
            for (const Placed& p : t.sheets.back())
                low = std::max(low, p.rect.bottom());
        const double cost = double(t.left) * 1e6 + double(t.sheets.size()) * 1e3 + low / std::max(1.0, paper.height());
        if (cost < least - 1e-9) {
            least = cost;
            best = std::move(t);
        }
    }
    // Every sheet's prints in the middle of the paper.
    for (auto& s : best.sheets) {
        QRectF r;
        for (const Placed& p : s)
            r |= p.rect;
        const QPointF by((paper.width() - r.width()) / 2 - r.x(), (paper.height() - r.height()) / 2 - r.y());
        for (Placed& p : s)
            p.rect.translate(by);
    }
    return best.sheets;
}

int fits(const QSizeF& paper, double margin, double gap, const QSizeF& size)
{
    const double W = paper.width() - 2 * margin + gap + 1e-6, H = paper.height() - 2 * margin + gap + 1e-6;
    auto n = [&](double w, double h) { return std::max(0, int(W / (w + gap))) * std::max(0, int(H / (h + gap))); };
    return std::max(n(size.width(), size.height()), n(size.height(), size.width()));
}

} // namespace Collage
