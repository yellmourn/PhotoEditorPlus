#include "LineArt.h"

#include "FilterUtil.h"
#include "SelectOps.h"

#include <QHash>

#include <algorithm>
#include <cmath>
#include <climits>
#include <functional>

using Filters::util::parallelRows;

namespace LineArt {
namespace {

int find(std::vector<int>& up, int i)
{
    while (up[size_t(i)] != i) {
        up[size_t(i)] = up[size_t(up[size_t(i)])];
        i = up[size_t(i)];
    }
    return i;
}

// How far every open pixel is from the nearest line (1/16 px steps).
std::vector<quint16> room(const std::vector<uchar>& open, int w, int h)
{
    QImage m(w, h, QImage::Format_Grayscale8);
    for (int y = 0; y < h; ++y) {
        uchar* l = m.scanLine(y);
        for (int x = 0; x < w; ++x)
            l[x] = open[size_t(y) * w + x] ? 0 : 255;
    }
    const std::vector<float> d = SelectOps::distanceTo(m, true);
    std::vector<quint16> out(d.size());
    for (size_t i = 0; i < d.size(); ++i)
        out[i] = quint16(std::min(d[i], 500.f) * 16.f);
    return out;
}

} // namespace

// Like water rising in a landscape whose valleys are the middles of the areas: starting from the widest places,
// neighbours join. Where two pools meet in a place narrower than the gap, they stay apart, unless one of them is
// itself not wider than that (then it's a thin part of the same shape, not an opening).
Areas areas(const std::vector<uchar>& open, int w, int h, double gap)
{
    Areas a;
    a.w = w;
    a.h = h;
    const size_t n = size_t(w) * h;
    const std::vector<quint16> d = room(open, w, h);
    std::vector<quint32> start(500 * 16 + 2, 0);
    for (size_t i = 0; i < n; ++i)
        if (open[i])
            ++start[d[i]];
    quint32 at = 0;
    for (size_t v = start.size(); v-- > 0;) { // widest first
        const quint32 c = start[v];
        start[v] = at;
        at += c;
    }
    std::vector<quint32> order(at);
    for (size_t i = 0; i < n; ++i)
        if (open[i])
            order[start[d[i]]++] = quint32(i);
    std::vector<int> pool(n, -1), up;
    std::vector<quint16> peak;
    const double narrow = gap / 2 * 16 + 8;
    for (quint32 i : order) {
        const int x = int(i % quint32(w)), y = int(i / quint32(w));
        int mine = -1;
        const double here = d[i];
        for (int k = 0; k < 8; ++k) {
            static const int dx[8] = {-1, 1, 0, 0, -1, 1, -1, 1}, dy[8] = {0, 0, -1, 1, -1, -1, 1, 1};
            const int nx = x + dx[k], ny = y + dy[k];
            if (nx < 0 || ny < 0 || nx >= w || ny >= h)
                continue;
            const size_t j = size_t(ny) * w + nx;
            if (pool[j] < 0)
                continue;
            // Across a corner only where a line doesn't pass between.
            if (k > 3 && !open[size_t(y) * w + nx] && !open[size_t(ny) * w + x])
                continue;
            const int other = find(up, pool[j]);
            if (mine < 0) {
                mine = other;
                continue;
            }
            if (other == mine)
                continue;
            const double low = std::min(peak[size_t(mine)], peak[size_t(other)]);
            const bool opening = here <= narrow && low > here * 1.6 + 16;
            if (opening) {
                if (peak[size_t(other)] > peak[size_t(mine)] && k < 4)
                    mine = other;
                continue;
            }
            const int keep = peak[size_t(mine)] >= peak[size_t(other)] ? mine : other, gone = keep == mine ? other : mine;
            up[size_t(gone)] = keep;
            mine = keep;
        }
        if (mine < 0) {
            mine = int(up.size());
            up.push_back(mine);
            peak.push_back(d[i]);
        }
        pool[i] = mine;
    }
    std::vector<int> name(up.size(), 0);
    a.label.assign(n, 0);
    a.size.assign(1, 0);
    for (size_t i = 0; i < n; ++i) {
        if (pool[i] < 0)
            continue;
        const int r = find(up, pool[i]);
        if (!name[size_t(r)]) {
            name[size_t(r)] = ++a.count;
            a.size.push_back(0);
        }
        a.label[i] = name[size_t(r)];
        ++a.size[size_t(a.label[i])];
    }
    return a;
}

QImage floodMask(const QImage& in, const QPoint& p, int tol, double gap)
{
    if (gap <= 0)
        return SelectOps::floodMask(in, p, tol, true);
    const QImage src = in.format() == QImage::Format_ARGB32_Premultiplied ? in : in.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int w = src.width(), h = src.height();
    QImage mask(w, h, QImage::Format_Grayscale8);
    mask.fill(0);
    if (!src.rect().contains(p))
        return mask;
    const QRgb seed = src.pixel(p);
    std::vector<uchar> open(size_t(w) * h);
    parallelRows(h, [&](int y) {
        const QRgb* l = reinterpret_cast<const QRgb*>(src.constScanLine(y));
        for (int x = 0; x < w; ++x)
            open[size_t(y) * w + x] = std::abs(qRed(l[x]) - qRed(seed)) <= tol && std::abs(qGreen(l[x]) - qGreen(seed)) <= tol &&
                                      std::abs(qBlue(l[x]) - qBlue(seed)) <= tol && std::abs(qAlpha(l[x]) - qAlpha(seed)) <= tol;
    });
    const Areas a = areas(open, w, h, gap);
    const int want = a.label[size_t(p.y()) * w + p.x()];
    for (int y = 0; y < h; ++y) {
        uchar* m = mask.scanLine(y);
        for (int x = 0; x < w; ++x)
            m[x] = want && a.label[size_t(y) * w + x] == want ? 255 : 0;
    }
    return mask;
}

std::vector<uchar> openParts(const QImage& in, int strength)
{
    const QImage img = in.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int w = img.width(), h = img.height();
    std::vector<uchar> open(size_t(w) * h);
    // The paper is what most of the picture is; lines are clearly darker (or lighter, on black paper).
    std::vector<int> hist(256, 0);
    auto light = [](QRgb p) { return qGray(p) + 255 - qAlpha(p); }; // see-through counts as white paper
    for (int y = 0; y < h; y += 2) {
        const QRgb* l = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < w; x += 2)
            ++hist[size_t(std::clamp(light(l[x]), 0, 255))];
    }
    const int paper = int(std::max_element(hist.begin(), hist.end()) - hist.begin());
    const int far = std::clamp(150 - strength * 135 / 100, 10, 200);
    parallelRows(h, [&](int y) {
        const QRgb* l = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < w; ++x)
            open[size_t(y) * w + x] = paper >= 128 ? light(l[x]) > paper - far : light(l[x]) < paper + far;
    });
    return open;
}

QImage colored(const Areas& a, const QImage& in)
{
    constexpr QRgb kKeep = 0x01000000; // "keep empty"
    const int w = a.w, h = a.h;
    QImage out(w, h, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    if (in.size() != out.size())
        return out;
    const QImage strokes = in.convertToFormat(QImage::Format_ARGB32);
    const size_t n = size_t(w) * h;
    std::vector<QRgb> pen(n, 0);
    for (int y = 0; y < h; ++y) {
        const QRgb* l = reinterpret_cast<const QRgb*>(strokes.constScanLine(y));
        for (int x = 0; x < w; ++x)
            if (qAlpha(l[x]) > 250)
                pen[size_t(y) * w + x] = l[x];
            else if (qAlpha(l[x]) > 127)
                pen[size_t(y) * w + x] = kKeep;
    }
    // Every stroke by itself (touching pixels of one color).
    std::vector<int> stroke(n, -1), length;
    std::vector<size_t> todo;
    for (size_t i = 0; i < n; ++i) {
        if (!pen[i] || stroke[i] >= 0)
            continue;
        const int id = int(length.size());
        length.push_back(0);
        stroke[i] = id;
        todo.assign(1, i);
        while (!todo.empty()) {
            const size_t k = todo.back();
            todo.pop_back();
            ++length[size_t(id)];
            const int x = int(k % size_t(w)), y = int(k / size_t(w));
            auto go = [&](int nx, int ny) {
                if (nx < 0 || ny < 0 || nx >= w || ny >= h)
                    return;
                const size_t j = size_t(ny) * w + nx;
                if (pen[j] == pen[k] && stroke[j] < 0) {
                    stroke[j] = id;
                    todo.push_back(j);
                }
            };
            go(x - 1, y), go(x + 1, y), go(x, y - 1), go(x, y + 1);
        }
    }
    QHash<quint64, int> inArea; // area and stroke -> pixels
    for (size_t i = 0; i < n; ++i)
        if (stroke[i] >= 0 && a.label[i])
            ++inArea[(quint64(a.label[i]) << 32) | quint32(stroke[i])];
    auto counts = [&](int area, int s) {
        const int c = inArea.value((quint64(area) << 32) | quint32(s));
        // A slip over the line: a small part of the stroke in a small part of the area.
        return c > 0 && !(c < length[size_t(s)] * 0.18 && c < a.size[size_t(area)] * 0.25);
    };
    QHash<quint64, bool> good;
    for (auto it = inArea.constBegin(); it != inArea.constEnd(); ++it)
        good.insert(it.key(), counts(int(it.key() >> 32), int(it.key() & 0xffffffff)));
    // From the strokes outwards, 5 for a step and 7 across a corner, never over a line or into another area.
    std::vector<QRgb> color(n, 0);
    std::vector<int> cost(n, INT_MAX);
    std::vector<std::vector<quint32>> ring(8);
    size_t waiting = 0;
    for (size_t i = 0; i < n; ++i)
        if (stroke[i] >= 0 && a.label[i] && good.value((quint64(a.label[i]) << 32) | quint32(stroke[i]))) {
            color[i] = pen[i];
            cost[i] = 0;
            ring[0].push_back(quint32(i));
            ++waiting;
        }
    static const int dx[8] = {-1, 1, 0, 0, -1, 1, -1, 1}, dy[8] = {0, 0, -1, 1, -1, -1, 1, 1};
    std::vector<quint32> now;
    for (int c = 0; waiting > 0; ++c) {
        now.clear();
        now.swap(ring[size_t(c & 7)]);
        waiting -= now.size();
        for (quint32 i : now) {
            if (cost[i] != c)
                continue;
            const int x = int(i % quint32(w)), y = int(i / quint32(w));
            for (int k = 0; k < 8; ++k) {
                const int nx = x + dx[k], ny = y + dy[k];
                if (nx < 0 || ny < 0 || nx >= w || ny >= h)
                    continue;
                const size_t j = size_t(ny) * w + nx;
                const int nc = c + (k < 4 ? 5 : 7);
                if (a.label[j] != a.label[i] || cost[j] <= nc)
                    continue;
                cost[j] = nc;
                color[j] = color[i];
                ring[size_t(nc & 7)].push_back(quint32(j));
                ++waiting;
            }
        }
    }
    // Under the lines, from all sides at once. Empty areas hold their place too, so a color never comes out
    // on the other side of a line.
    std::vector<quint32> edge, next;
    std::vector<uchar> done(n, 0);
    for (size_t i = 0; i < n; ++i)
        if (a.label[i]) {
            done[i] = 1;
            const int x = int(i % size_t(w)), y = int(i / size_t(w));
            if ((x > 0 && !a.label[i - 1]) || (x + 1 < w && !a.label[i + 1]) || (y > 0 && !a.label[i - size_t(w)]) || (y + 1 < h && !a.label[i + size_t(w)]))
                edge.push_back(quint32(i));
        }
    for (int step = 0; step < 40 && !edge.empty(); ++step) {
        next.clear();
        for (quint32 i : edge) {
            const int x = int(i % quint32(w)), y = int(i / quint32(w));
            for (int k = 0; k < (step % 2 ? 8 : 4); ++k) {
                const int nx = x + dx[k], ny = y + dy[k];
                if (nx < 0 || ny < 0 || nx >= w || ny >= h)
                    continue;
                const size_t j = size_t(ny) * w + nx;
                if (done[j])
                    continue;
                done[j] = 1;
                color[j] = color[i];
                next.push_back(quint32(j));
            }
        }
        edge.swap(next);
    }
    for (int y = 0; y < h; ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const QRgb c = color[size_t(y) * w + x];
            o[x] = c == kKeep ? 0 : c;
        }
    }
    return out;
}

} // namespace LineArt
