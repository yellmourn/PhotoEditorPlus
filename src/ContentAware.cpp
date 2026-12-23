#include "ContentAware.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

namespace ContentAware {

namespace {

struct Level {
    int w = 0, h = 0;
    std::vector<float> c;        // 4 floats per pixel (premultiplied a, r, g, b)
    std::vector<uint8_t> hole;   // 1 = unknown
    std::vector<uint8_t> allow;  // 1 = may be copied from
};

Level downsample(const Level& s)
{
    Level d;
    d.w = std::max(1, s.w / 2);
    d.h = std::max(1, s.h / 2);
    d.c.assign(size_t(d.w) * d.h * 4, 0.f);
    d.hole.assign(size_t(d.w) * d.h, 0);
    d.allow.assign(size_t(d.w) * d.h, 1);
    for (int y = 0; y < d.h; ++y)
        for (int x = 0; x < d.w; ++x) {
            float acc[4] = {0, 0, 0, 0};
            int n = 0;
            bool hole = false, allow = true;
            for (int j = 0; j < 2; ++j)
                for (int i = 0; i < 2; ++i) {
                    const int sx = std::min(s.w - 1, x * 2 + i), sy = std::min(s.h - 1, y * 2 + j);
                    const size_t si = size_t(sy) * s.w + sx;
                    if (s.hole[si]) {
                        hole = true;
                        continue;
                    }
                    if (!s.allow[si])
                        allow = false;
                    for (int k = 0; k < 4; ++k)
                        acc[k] += s.c[si * 4 + k];
                    ++n;
                }
            const size_t di = size_t(y) * d.w + x;
            d.hole[di] = hole;
            d.allow[di] = allow && !hole;
            if (n)
                for (int k = 0; k < 4; ++k)
                    d.c[di * 4 + k] = acc[k] / n;
        }
    return d;
}

// Fills unknown pixels from their known neighbours, layer by layer from the edge inwards.
void diffuse(Level& L)
{
    std::vector<uint8_t> known(L.hole.size());
    for (size_t i = 0; i < known.size(); ++i)
        known[i] = !L.hole[i];
    bool any = true;
    while (any) {
        any = false;
        std::vector<uint8_t> next = known;
        for (int y = 0; y < L.h; ++y)
            for (int x = 0; x < L.w; ++x) {
                const size_t i = size_t(y) * L.w + x;
                if (known[i])
                    continue;
                float acc[4] = {0, 0, 0, 0};
                int n = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = x + dx, ny = y + dy;
                        if (nx < 0 || ny < 0 || nx >= L.w || ny >= L.h)
                            continue;
                        const size_t ni = size_t(ny) * L.w + nx;
                        if (!known[ni])
                            continue;
                        for (int k = 0; k < 4; ++k)
                            acc[k] += L.c[ni * 4 + k];
                        ++n;
                    }
                if (n) {
                    for (int k = 0; k < 4; ++k)
                        L.c[i * 4 + k] = acc[k] / n;
                    next[i] = 1;
                    any = true;
                }
            }
        known.swap(next);
    }
}

class Matcher
{
public:
    Matcher(Level& L, int r, std::mt19937& rng) : m_L(L), m_r(r), m_rng(rng)
    {
        const int w = L.w, h = L.h;
        // Valid source centres: the whole patch inside, known and allowed.
        std::vector<int> bad(size_t(w + 1) * (h + 1), 0); // integral image of "not usable"
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y) * w + x;
                const int b = (L.hole[i] || !L.allow[i]) ? 1 : 0;
                bad[size_t(y + 1) * (w + 1) + x + 1] = b + bad[size_t(y) * (w + 1) + x + 1] +
                                                       bad[size_t(y + 1) * (w + 1) + x] - bad[size_t(y) * (w + 1) + x];
            }
        m_valid.assign(size_t(w) * h, 0);
        for (int y = r; y < h - r; ++y)
            for (int x = r; x < w - r; ++x) {
                const int x0 = x - r, y0 = y - r, x1 = x + r + 1, y1 = y + r + 1;
                const int s = bad[size_t(y1) * (w + 1) + x1] - bad[size_t(y0) * (w + 1) + x1] -
                              bad[size_t(y1) * (w + 1) + x0] + bad[size_t(y0) * (w + 1) + x0];
                if (s == 0) {
                    m_valid[size_t(y) * w + x] = 1;
                    m_sources.push_back(int(size_t(y) * w + x));
                }
            }
        // Targets: every pixel whose patch touches the hole.
        m_target.assign(size_t(w) * h, 0);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                if (!L.hole[size_t(y) * w + x])
                    continue;
                for (int dy = -r; dy <= r; ++dy) {
                    const int ny = y + dy;
                    if (ny < 0 || ny >= h)
                        continue;
                    for (int dx = -r; dx <= r; ++dx) {
                        const int nx = x + dx;
                        if (nx >= 0 && nx < w)
                            m_target[size_t(ny) * w + nx] = 1;
                    }
                }
            }
        for (int i = 0; i < w * h; ++i)
            if (m_target[size_t(i)])
                m_targets.push_back(i);
        nnf.assign(size_t(w) * h, -1);
        dist.assign(size_t(w) * h, 1e30f);
    }

    bool usable() const { return !m_sources.empty(); }
    bool valid(int i) const { return i >= 0 && m_valid[size_t(i)]; }
    int randomSource() { return m_sources[std::uniform_int_distribution<size_t>(0, m_sources.size() - 1)(m_rng)]; }

    float distance(int p, int q, float limit) const
    {
        const int w = m_L.w, h = m_L.h;
        const int px = p % w, py = p / w, qx = q % w, qy = q / w;
        const int rows = std::min(py + m_r, h - 1) - std::max(py - m_r, 0) + 1;
        const int cols = std::min(px + m_r, w - 1) - std::max(px - m_r, 0) + 1;
        const float stop = limit * float(rows * cols);
        float d = 0;
        int n = 0;
        for (int dy = -m_r; dy <= m_r; ++dy) {
            const int ty = py + dy;
            if (ty < 0 || ty >= h)
                continue;
            const float* trow = &m_L.c[(size_t(ty) * w) * 4];
            const float* srow = &m_L.c[(size_t(qy + dy) * w) * 4];
            for (int dx = -m_r; dx <= m_r; ++dx) {
                const int tx = px + dx;
                if (tx < 0 || tx >= w)
                    continue;
                const float* a = trow + size_t(tx) * 4;
                const float* b = srow + size_t(qx + dx) * 4;
                const float d0 = a[0] - b[0], d1 = a[1] - b[1], d2 = a[2] - b[2], d3 = a[3] - b[3];
                d += d0 * d0 + d1 * d1 + d2 * d2 + d3 * d3;
                ++n;
            }
            if (d > stop) // already worse than the best so far
                return 1e30f;
        }
        return n ? d / n : 1e30f;
    }

    // Distance that only looks at pixels already known.
    float maskedDistance(int p, int q, const std::vector<uint8_t>& known) const
    {
        const int w = m_L.w, h = m_L.h;
        const int px = p % w, py = p / w, qx = q % w, qy = q / w;
        float d = 0;
        int n = 0;
        for (int dy = -m_r; dy <= m_r; ++dy) {
            const int ty = py + dy;
            if (ty < 0 || ty >= h)
                continue;
            for (int dx = -m_r; dx <= m_r; ++dx) {
                const int tx = px + dx;
                if (tx < 0 || tx >= w || !known[size_t(ty) * w + tx])
                    continue;
                const float* a = &m_L.c[(size_t(ty) * w + tx) * 4];
                const float* b = &m_L.c[(size_t(qy + dy) * w + (qx + dx)) * 4];
                const float d0 = a[0] - b[0], d1 = a[1] - b[1], d2 = a[2] - b[2], d3 = a[3] - b[3];
                d += d0 * d0 + d1 * d1 + d2 * d2 + d3 * d3;
                ++n;
            }
        }
        return n ? d / n : 1e30f;
    }

    // First guess at the coarsest scale: fill the hole ring by ring from the edge inwards,
    // each pixel copied from the best match of what is already around it.
    void onionInit()
    {
        const int w = m_L.w, h = m_L.h;
        std::vector<uint8_t> known(m_L.hole.size());
        for (size_t i = 0; i < known.size(); ++i)
            known[i] = !m_L.hole[i];
        for (int i = 0; i < w * h; ++i)
            if (known[size_t(i)] && valid(i))
                nnf[size_t(i)] = i;
        for (;;) {
            std::vector<int> ring;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    if (known[size_t(y) * w + x])
                        continue;
                    bool edge = false;
                    for (int dy = -1; dy <= 1 && !edge; ++dy)
                        for (int dx = -1; dx <= 1 && !edge; ++dx) {
                            const int nx = x + dx, ny = y + dy;
                            edge = nx >= 0 && ny >= 0 && nx < w && ny < h && known[size_t(ny) * w + nx];
                        }
                    if (edge)
                        ring.push_back(y * w + x);
                }
            if (ring.empty())
                break;
            std::vector<std::pair<int, int>> picks;
            for (int p : ring) {
                const int x = p % w, y = p / w;
                int best = -1;
                float bestD = 1e30f;
                auto consider = [&](int q) {
                    if (!valid(q))
                        return;
                    const float d = maskedDistance(p, q, known);
                    if (d < bestD) {
                        bestD = d;
                        best = q;
                    }
                };
                // Neighbours' matches, shifted.
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = x + dx, ny = y + dy;
                        if (nx < 0 || ny < 0 || nx >= w || ny >= h)
                            continue;
                        const int nq = nnf[size_t(ny) * w + nx];
                        if (nq < 0 || !known[size_t(ny) * w + nx])
                            continue;
                        const int qx = nq % w - dx, qy = nq / w - dy;
                        if (qx >= 0 && qy >= 0 && qx < w && qy < h)
                            consider(qy * w + qx);
                    }
                for (int k = 0; k < 64; ++k)
                    consider(randomSource());
                // Local refinement around the best.
                for (int R = std::max(w, h) / 4; R >= 1 && best >= 0; R /= 2) {
                    const int bx = best % w, by = best / w;
                    std::uniform_int_distribution<int> dd(-R, R);
                    for (int k = 0; k < 4; ++k)
                        consider(std::clamp(by + dd(m_rng), 0, h - 1) * w + std::clamp(bx + dd(m_rng), 0, w - 1));
                }
                picks.push_back({p, best});
            }
            for (const auto& [p, q] : picks) {
                if (q >= 0) {
                    for (int k = 0; k < 4; ++k)
                        m_L.c[size_t(p) * 4 + k] = m_L.c[size_t(q) * 4 + k];
                    nnf[size_t(p)] = q;
                }
                known[size_t(p)] = 1;
            }
        }
    }

    void initRandom()
    {
        for (int p : m_targets) {
            if (!valid(nnf[size_t(p)]))
                nnf[size_t(p)] = randomSource();
            dist[size_t(p)] = distance(p, nnf[size_t(p)], 1e30f);
        }
    }

    void refreshDistances()
    {
        for (int p : m_targets) {
            if (!valid(nnf[size_t(p)]))
                nnf[size_t(p)] = randomSource();
            dist[size_t(p)] = distance(p, nnf[size_t(p)], 1e30f);
        }
    }

    void tryCandidate(int p, int q)
    {
        if (!valid(q) || q == nnf[size_t(p)])
            return;
        const float d = distance(p, q, dist[size_t(p)]);
        if (d < dist[size_t(p)]) {
            dist[size_t(p)] = d;
            nnf[size_t(p)] = q;
        }
    }

    void pass(bool forward)
    {
        const int w = m_L.w, h = m_L.h;
        const int n = int(m_targets.size());
        const int step = forward ? 1 : -1;
        for (int k = forward ? 0 : n - 1; forward ? k < n : k >= 0; k += step) {
            const int p = m_targets[size_t(k)];
            const int x = p % w, y = p / w;
            // Propagation from the neighbours already visited.
            const int nx = x - step, ny = y - step;
            if (nx >= 0 && nx < w && m_target[size_t(y) * w + nx]) {
                const int q = nnf[size_t(y) * w + nx];
                if (q >= 0) {
                    const int qx = q % w + step;
                    if (qx >= 0 && qx < w)
                        tryCandidate(p, q + step);
                }
            }
            if (ny >= 0 && ny < h && m_target[size_t(ny) * w + x]) {
                const int q = nnf[size_t(ny) * w + x];
                if (q >= 0) {
                    const int qy = q / w + step;
                    if (qy >= 0 && qy < h)
                        tryCandidate(p, q + step * w);
                }
            }
            // Random search around the current best, shrinking.
            int R = std::max(w, h);
            const int bx = nnf[size_t(p)] % w, by = nnf[size_t(p)] / w;
            while (R >= 1) {
                std::uniform_int_distribution<int> dx(-R, R);
                const int cx = std::clamp(bx + dx(m_rng), 0, w - 1), cy = std::clamp(by + dx(m_rng), 0, h - 1);
                tryCandidate(p, cy * w + cx);
                R /= 2;
            }
        }
    }

    // Each unknown pixel becomes the weighted average of what the overlapping patches say.
    void vote()
    {
        const int w = m_L.w, h = m_L.h;
        std::vector<float> ds;
        ds.reserve(m_targets.size());
        for (int p : m_targets)
            if (dist[size_t(p)] < 1e29f)
                ds.push_back(dist[size_t(p)]);
        float sigma2 = 1.f;
        if (!ds.empty()) {
            const size_t k = ds.size() * 3 / 4;
            std::nth_element(ds.begin(), ds.begin() + long(k), ds.end());
            sigma2 = std::max(1e-6f, ds[k]);
        }
        std::vector<float> acc(size_t(w) * h * 5, 0.f);
        for (int p : m_targets) {
            const int q = nnf[size_t(p)];
            if (q < 0)
                continue;
            const float wt = std::exp(-dist[size_t(p)] / (2 * sigma2)) + 1e-6f;
            const int px = p % w, py = p / w, qx = q % w, qy = q / w;
            for (int dy = -m_r; dy <= m_r; ++dy) {
                const int ty = py + dy;
                if (ty < 0 || ty >= h)
                    continue;
                for (int dx = -m_r; dx <= m_r; ++dx) {
                    const int tx = px + dx;
                    if (tx < 0 || tx >= w)
                        continue;
                    const size_t ti = size_t(ty) * w + tx;
                    if (!m_L.hole[ti])
                        continue;
                    const size_t si = size_t(qy + dy) * w + (qx + dx);
                    float* a = &acc[ti * 5];
                    for (int k = 0; k < 4; ++k)
                        a[k] += m_L.c[si * 4 + k] * wt;
                    a[4] += wt;
                }
            }
        }
        for (size_t i = 0; i < m_L.hole.size(); ++i)
            if (m_L.hole[i] && acc[i * 5 + 4] > 0)
                for (int k = 0; k < 4; ++k)
                    m_L.c[i * 4 + k] = acc[i * 5 + k] / acc[i * 5 + 4];
    }

    std::vector<int> nnf;
    std::vector<float> dist;

private:
    Level& m_L;
    int m_r;
    std::mt19937& m_rng;
    std::vector<uint8_t> m_valid, m_target;
    std::vector<int> m_sources, m_targets;
};

} // namespace

QImage maskForLayer(const QImage& sel, const QRect& layerRect)
{
    QImage m(layerRect.size(), QImage::Format_Grayscale8);
    m.fill(0);
    if (sel.isNull())
        return m;
    const QRect r = layerRect.intersected(sel.rect());
    for (int y = r.top(); y <= r.bottom(); ++y) {
        const uchar* s = sel.constScanLine(y);
        uchar* o = m.scanLine(y - layerRect.top());
        for (int x = r.left(); x <= r.right(); ++x)
            o[x - layerRect.left()] = s[x];
    }
    return m;
}

QImage fill(const QImage& imgIn, const QImage& holeMask, const QImage& allowed, const FillOptions& o)
{
    const QImage img = imgIn.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    // Bounds of the hole.
    QRect hb;
    for (int y = 0; y < holeMask.height() && y < img.height(); ++y) {
        const uchar* m = holeMask.constScanLine(y);
        for (int x = 0; x < holeMask.width() && x < img.width(); ++x)
            if (m[x])
                hb |= QRect(x, y, 1, 1);
    }
    if (hb.isEmpty())
        return img;
    const int r = std::max(1, o.patch / 2);
    QRect crop = img.rect();
    if (!o.everywhere && (!o.wholeLayer || qint64(img.width()) * img.height() > 2600LL * 2600)) {
        const int m = std::max(48, std::max(hb.width(), hb.height()));
        crop = hb.adjusted(-m, -m, m, m).intersected(img.rect());
    }
    Level L0;
    L0.w = crop.width();
    L0.h = crop.height();
    L0.c.resize(size_t(L0.w) * L0.h * 4);
    L0.hole.resize(size_t(L0.w) * L0.h);
    L0.allow.resize(size_t(L0.w) * L0.h);
    for (int y = 0; y < L0.h; ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y + crop.top())) + crop.left();
        const uchar* hm = holeMask.constScanLine(y + crop.top()) + crop.left();
        const uchar* am = allowed.isNull() ? nullptr : allowed.constScanLine(y + crop.top()) + crop.left();
        for (int x = 0; x < L0.w; ++x) {
            const size_t i = size_t(y) * L0.w + x;
            L0.c[i * 4 + 0] = qAlpha(s[x]);
            L0.c[i * 4 + 1] = qRed(s[x]);
            L0.c[i * 4 + 2] = qGreen(s[x]);
            L0.c[i * 4 + 3] = qBlue(s[x]);
            L0.hole[i] = hm[x] ? 1 : 0;
            L0.allow[i] = (!hm[x] && (!am || am[x] > 127)) ? 1 : 0;
        }
    }
    std::vector<Level> levels;
    levels.push_back(std::move(L0));
    int extent = std::max(hb.width(), hb.height());
    while (extent > 2 * o.patch && std::min(levels.back().w, levels.back().h) / 2 > 4 * o.patch) {
        levels.push_back(downsample(levels.back()));
        extent /= 2;
    }

    std::mt19937 rng(o.seed);
    std::vector<int> prevNnf;
    int prevW = 0;
    bool any = false;
    for (int li = int(levels.size()) - 1; li >= 0; --li) {
        Level& L = levels[size_t(li)];
        Matcher M(L, r, rng);
        if (!M.usable()) {
            prevNnf.clear();
            continue;
        }
        any = true;
        if (prevNnf.empty()) {
            diffuse(L);
            M.onionInit();
            M.initRandom();
        } else {
            // Start from the coarser match, doubled.
            for (int y = 0; y < L.h; ++y)
                for (int x = 0; x < L.w; ++x) {
                    const int cx = std::min(x / 2, prevW - 1), cy = y / 2;
                    const size_t ci = size_t(cy) * prevW + cx;
                    if (ci >= prevNnf.size() || prevNnf[ci] < 0)
                        continue;
                    const int q = prevNnf[ci];
                    const int qx = std::clamp((q % prevW) * 2 + (x & 1), 0, L.w - 1);
                    const int qy = std::clamp((q / prevW) * 2 + (y & 1), 0, L.h - 1);
                    M.nnf[size_t(y) * L.w + x] = qy * L.w + qx;
                }
            diffuse(L); // a start for pixels no match reaches
            M.refreshDistances();
            M.vote();
        }
        const int iters = li == int(levels.size()) - 1 ? 8 : (li == 0 ? 4 : 6);
        for (int it = 0; it < iters; ++it) {
            M.refreshDistances();
            M.pass(it % 2 == 0);
            M.vote();
        }
        prevNnf = M.nnf;
        prevW = L.w;
    }
    if (!any)
        return QImage();

    const Level& F = levels.front();
    // Colour adaptation: a smooth correction (zero far inside, matching at the edge) so the fill
    // takes on the brightness and colour of what surrounds it, even across gradients.
    std::vector<float> corr;
    if (o.colorAdapt) {
        corr.assign(size_t(F.w) * F.h * 4, 0.f);
        std::vector<uint8_t> fixedPx(size_t(F.w) * F.h, 0);
        // Edge pixels of the hole: known neighbour average minus our value.
        for (int y = 0; y < F.h; ++y)
            for (int x = 0; x < F.w; ++x) {
                const size_t i = size_t(y) * F.w + x;
                if (!F.hole[i]) {
                    fixedPx[i] = 1; // zero correction outside
                    continue;
                }
                float acc[4] = {0, 0, 0, 0};
                int n = 0;
                for (int k = 0; k < 4; ++k) {
                    const int nx = x + (k == 0 ? -1 : k == 1 ? 1 : 0), ny = y + (k == 2 ? -1 : k == 3 ? 1 : 0);
                    if (nx < 0 || ny < 0 || nx >= F.w || ny >= F.h)
                        continue;
                    const size_t j = size_t(ny) * F.w + nx;
                    if (F.hole[j])
                        continue;
                    for (int c = 0; c < 4; ++c)
                        acc[c] += F.c[j * 4 + c] - F.c[i * 4 + c];
                    ++n;
                }
                // Big differences are real edges (structure), not lighting: leave those out.
                if (n && std::max({std::abs(acc[1]), std::abs(acc[2]), std::abs(acc[3])}) / n < 40.f) {
                    for (int c = 1; c < 4; ++c)
                        corr[i * 4 + c] = acc[c] / n;
                    fixedPx[i] = 2;
                }
            }
        // Spread inwards: smooth membrane (Jacobi steps on a few scales would be faster; this is small).
        std::vector<float> next = corr;
        const int steps = std::clamp(std::max(hb.width(), hb.height()) * 2, 40, 600);
        for (int it = 0; it < steps; ++it) {
            for (int y = 0; y < F.h; ++y)
                for (int x = 0; x < F.w; ++x) {
                    const size_t i = size_t(y) * F.w + x;
                    if (fixedPx[i])
                        continue;
                    float acc[4] = {0, 0, 0, 0};
                    int n = 0;
                    for (int k = 0; k < 4; ++k) {
                        const int nx = x + (k == 0 ? -1 : k == 1 ? 1 : 0), ny = y + (k == 2 ? -1 : k == 3 ? 1 : 0);
                        if (nx < 0 || ny < 0 || nx >= F.w || ny >= F.h)
                            continue;
                        const size_t j = size_t(ny) * F.w + nx;
                        if (!F.hole[j])
                            continue; // outside: free edge (no pull to zero)
                        for (int c = 1; c < 4; ++c)
                            acc[c] += corr[j * 4 + c];
                        ++n;
                    }
                    if (n)
                        for (int c = 1; c < 4; ++c)
                            next[i * 4 + c] = acc[c] / n;
                }
            corr.swap(next);
        }
    }

    QImage out = img.copy();
    for (int y = 0; y < F.h; ++y) {
        QRgb* d = reinterpret_cast<QRgb*>(out.scanLine(y + crop.top())) + crop.left();
        const uchar* hm = holeMask.constScanLine(y + crop.top()) + crop.left();
        for (int x = 0; x < F.w; ++x) {
            if (!hm[x])
                continue;
            const size_t i = size_t(y) * F.w + x;
            const float m = hm[x] / 255.f;
            auto mix = [&](int k, int orig) {
                const float v = F.c[i * 4 + k] + (corr.empty() ? 0.f : corr[i * 4 + k]);
                return std::clamp(int(std::lround(orig * (1 - m) + v * m)), 0, 255);
            };
            const int a = mix(0, qAlpha(d[x]));
            d[x] = qRgba(std::min(mix(1, qRed(d[x])), a), std::min(mix(2, qGreen(d[x])), a),
                         std::min(mix(3, qBlue(d[x])), a), a);
        }
    }
    return out;
}

// ------------------------------------------------------------------ seam carving

namespace {

struct Carver {
    int w = 0, h = 0;
    std::vector<QRgb> px;
    std::vector<float> bias; // extra importance (protect / skin)
    std::vector<int> origX;  // original column of each pixel (for enlarging)

    float lum(int x, int y) const
    {
        const QRgb c = px[size_t(y) * w + std::clamp(x, 0, w - 1)];
        return 0.299f * qRed(c) + 0.587f * qGreen(c) + 0.114f * qBlue(c) + qAlpha(c) * 0.5f;
    }

    std::vector<float> energy() const
    {
        std::vector<float> e(size_t(w) * h);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const float gx = lum(x + 1, y) - lum(x - 1, y);
                const float gy = (y + 1 < h ? lum(x, y + 1) : lum(x, y)) - (y > 0 ? lum(x, y - 1) : lum(x, y));
                e[size_t(y) * w + x] = std::abs(gx) + std::abs(gy) + bias[size_t(y) * w + x];
            }
        return e;
    }

    // Finds up to k seams that don't touch each other; returns per row the columns to take.
    std::vector<std::vector<int>> seams(int k) const
    {
        const std::vector<float> e = energy();
        std::vector<float> M(e);
        for (int y = 1; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                float best = M[size_t(y - 1) * w + x];
                if (x > 0)
                    best = std::min(best, M[size_t(y - 1) * w + x - 1]);
                if (x + 1 < w)
                    best = std::min(best, M[size_t(y - 1) * w + x + 1]);
                M[size_t(y) * w + x] += best;
            }
        std::vector<int> order(static_cast<size_t>(w));
        for (int x = 0; x < w; ++x)
            order[size_t(x)] = x;
        std::sort(order.begin(), order.end(),
                  [&M, this](int a, int b) { return M[size_t(h - 1) * w + a] < M[size_t(h - 1) * w + b]; });
        std::vector<uint8_t> used(size_t(w) * h, 0);
        std::vector<std::vector<int>> rows(static_cast<size_t>(h));
        int found = 0;
        std::vector<int> path(static_cast<size_t>(h));
        for (int start : order) {
            if (found >= k)
                break;
            if (used[size_t(h - 1) * w + start])
                continue;
            int x = start;
            bool ok = true;
            path[size_t(h - 1)] = x;
            for (int y = h - 2; y >= 0; --y) {
                int bx = -1;
                float best = 1e30f;
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = x + dx;
                    if (nx < 0 || nx >= w || used[size_t(y) * w + nx])
                        continue;
                    if (M[size_t(y) * w + nx] < best) {
                        best = M[size_t(y) * w + nx];
                        bx = nx;
                    }
                }
                if (bx < 0) {
                    ok = false;
                    break;
                }
                x = bx;
                path[size_t(y)] = x;
            }
            if (!ok)
                continue;
            for (int y = 0; y < h; ++y) {
                used[size_t(y) * w + path[size_t(y)]] = 1;
                rows[size_t(y)].push_back(path[size_t(y)]);
            }
            ++found;
        }
        for (auto& r : rows)
            std::sort(r.begin(), r.end());
        return rows;
    }

    void remove(const std::vector<std::vector<int>>& rows)
    {
        const int k = rows.empty() ? 0 : int(rows[0].size());
        if (!k)
            return;
        const int nw = w - k;
        std::vector<QRgb> np(size_t(nw) * h);
        std::vector<float> nb(size_t(nw) * h);
        std::vector<int> no(size_t(nw) * h);
        for (int y = 0; y < h; ++y) {
            const auto& r = rows[size_t(y)];
            size_t ri = 0;
            int o = 0;
            for (int x = 0; x < w; ++x) {
                if (ri < r.size() && r[ri] == x) {
                    ++ri;
                    continue;
                }
                np[size_t(y) * nw + o] = px[size_t(y) * w + x];
                nb[size_t(y) * nw + o] = bias[size_t(y) * w + x];
                no[size_t(y) * nw + o] = origX[size_t(y) * w + x];
                ++o;
            }
        }
        w = nw;
        px.swap(np);
        bias.swap(nb);
        origX.swap(no);
    }
};

QImage transposed(const QImage& img)
{
    QImage t(img.height(), img.width(), img.format());
    for (int y = 0; y < img.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < img.width(); ++x)
            reinterpret_cast<QRgb*>(t.scanLine(x))[y] = s[x];
    }
    return t;
}

QImage transposedGray(const QImage& img)
{
    if (img.isNull())
        return img;
    QImage t(img.height(), img.width(), QImage::Format_Grayscale8);
    for (int y = 0; y < img.height(); ++y) {
        const uchar* s = img.constScanLine(y);
        for (int x = 0; x < img.width(); ++x)
            t.scanLine(x)[y] = s[x];
    }
    return t;
}

bool isSkin(QRgb c)
{
    const int r = qRed(c), g = qGreen(c), b = qBlue(c);
    const double cb = 128 - 0.168736 * r - 0.331264 * g + 0.5 * b;
    const double cr = 128 + 0.5 * r - 0.418688 * g - 0.081312 * b;
    return qAlpha(c) > 128 && cb >= 77 && cb <= 127 && cr >= 133 && cr <= 173;
}

// Changes only the width.
QImage carveWidth(const QImage& img, int newW, const QImage& protect, bool skin)
{
    const int W = img.width(), H = img.height();
    if (newW == W || W < 2 || newW < 1)
        return img;
    Carver c;
    c.w = W;
    c.h = H;
    c.px.resize(size_t(W) * H);
    c.bias.assign(size_t(W) * H, 0.f);
    c.origX.resize(size_t(W) * H);
    for (int y = 0; y < H; ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        const uchar* pm = protect.isNull() ? nullptr : protect.constScanLine(y);
        for (int x = 0; x < W; ++x) {
            const size_t i = size_t(y) * W + x;
            c.px[i] = s[x];
            c.origX[i] = x;
            if ((pm && pm[x] > 127) || (skin && isSkin(s[x])))
                c.bias[i] = 1e5f;
        }
    }
    if (newW < W) {
        int remaining = W - newW;
        const bool big = double(W) * H * remaining > 1.5e8;
        while (remaining > 0) {
            const int k = big ? std::max(1, std::min(remaining, std::max(remaining / 12, c.w / 40))) : 1;
            const auto rows = c.seams(std::min(k, remaining));
            if (rows.empty() || rows[0].empty())
                break;
            remaining -= int(rows[0].size());
            c.remove(rows);
        }
        QImage out(c.w, H, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < H; ++y)
            std::copy(c.px.begin() + long(size_t(y) * c.w), c.px.begin() + long(size_t(y + 1) * c.w),
                      reinterpret_cast<QRgb*>(out.scanLine(y)));
        return out;
    }
    // Enlarge: find the seams that would be removed first and double them (at most half the width per step).
    QImage cur = img;
    int remaining = newW - W;
    while (remaining > 0) {
        const int step = std::min(remaining, std::max(1, cur.width() / 2));
        const QImage curProtect = protect.isNull() || protect.width() != cur.width() ? QImage() : protect;
        Carver f;
        f.w = cur.width();
        f.h = H;
        f.px.resize(size_t(f.w) * H);
        f.bias.assign(size_t(f.w) * H, 0.f);
        f.origX.resize(size_t(f.w) * H);
        for (int y = 0; y < H; ++y) {
            const QRgb* s = reinterpret_cast<const QRgb*>(cur.constScanLine(y));
            const uchar* pm = curProtect.isNull() ? nullptr : curProtect.constScanLine(y);
            for (int x = 0; x < f.w; ++x) {
                const size_t i = size_t(y) * f.w + x;
                f.px[i] = s[x];
                f.origX[i] = x;
                if ((pm && pm[x] > 127) || (skin && isSkin(s[x])))
                    f.bias[i] = 1e5f;
            }
        }
        std::vector<std::vector<int>> dup(static_cast<size_t>(H));
        int left = step;
        while (left > 0) {
            const auto rows = f.seams(std::min(left, std::max(1, left / 8)));
            if (rows.empty() || rows[0].empty())
                break;
            for (int y = 0; y < H; ++y)
                for (int x : rows[size_t(y)])
                    dup[size_t(y)].push_back(f.origX[size_t(y) * f.w + x]);
            left -= int(rows[0].size());
            f.remove(rows);
        }
        const int added = step - left;
        if (added <= 0)
            break;
        QImage next(cur.width() + added, H, QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < H; ++y) {
            auto& d = dup[size_t(y)];
            std::sort(d.begin(), d.end());
            const QRgb* s = reinterpret_cast<const QRgb*>(cur.constScanLine(y));
            QRgb* o = reinterpret_cast<QRgb*>(next.scanLine(y));
            size_t di = 0;
            int ox = 0;
            for (int x = 0; x < cur.width(); ++x) {
                o[ox++] = s[x];
                while (di < d.size() && d[di] == x) {
                    const QRgb a = s[x], b = s[std::min(x + 1, cur.width() - 1)];
                    o[ox++] = qRgba((qRed(a) + qRed(b)) / 2, (qGreen(a) + qGreen(b)) / 2, (qBlue(a) + qBlue(b)) / 2,
                                    (qAlpha(a) + qAlpha(b)) / 2);
                    ++di;
                }
            }
        }
        cur = next;
        remaining -= added;
    }
    return cur;
}

} // namespace

QImage scale(const QImage& imgIn, const QSize& newSize, const QImage& protect, bool protectSkin)
{
    QImage img = imgIn.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (newSize.isEmpty())
        return img;
    if (newSize.width() != img.width())
        img = carveWidth(img, newSize.width(), protect, protectSkin);
    if (newSize.height() != img.height()) {
        QImage p = protect;
        if (!p.isNull() && p.width() != img.width())
            p = p.scaled(img.width(), p.height());
        img = transposed(carveWidth(transposed(img), newSize.height(), transposedGray(p), protectSkin));
    }
    return img;
}

} // namespace ContentAware
