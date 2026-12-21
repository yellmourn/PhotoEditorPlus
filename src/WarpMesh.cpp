#include "WarpMesh.h"

#include "gpu/GpuCompute.h"

#include "TextEngine.h"

#include <QTransform>

#include <algorithm>
#include <cmath>
#include <vector>

namespace WarpMesh {

namespace {

QPointF bilinear(const QPolygonF& q, double u, double v)
{
    const QPointF top = q[0] * (1 - u) + q[1] * u;
    const QPointF bottom = q[3] * (1 - u) + q[2] * u;
    return top * (1 - v) + bottom * v;
}

// Bilinear sample of a premultiplied ARGB32 image at pixel-centre coordinates.
inline QRgb sample(const QImage& img, double x, double y)
{
    x -= 0.5;
    y -= 0.5;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const double fx = x - x0, fy = y - y0;
    const int w = img.width(), h = img.height();
    double a = 0, r = 0, g = 0, b = 0;
    for (int j = 0; j < 2; ++j) {
        const int sy = y0 + j;
        if (sy < 0 || sy >= h)
            continue;
        const QRgb* line = reinterpret_cast<const QRgb*>(img.constScanLine(sy));
        const double wy = j ? fy : 1 - fy;
        for (int i = 0; i < 2; ++i) {
            const int sx = x0 + i;
            if (sx < 0 || sx >= w)
                continue;
            const double wt = (i ? fx : 1 - fx) * wy;
            const QRgb c = line[sx];
            a += qAlpha(c) * wt;
            r += qRed(c) * wt;
            g += qGreen(c) * wt;
            b += qBlue(c) * wt;
        }
    }
    const int ai = std::clamp(int(a + 0.5), 0, 255);
    return qRgba(std::min(std::clamp(int(r + 0.5), 0, 255), ai), std::min(std::clamp(int(g + 0.5), 0, 255), ai),
                 std::min(std::clamp(int(b + 0.5), 0, 255), ai), ai);
}

// Solves A x = b (n x n, row-major) by Gaussian elimination with partial pivoting.
bool solve(std::vector<double>& A, std::vector<double>& b, int n)
{
    for (int c = 0; c < n; ++c) {
        int piv = c;
        for (int r = c + 1; r < n; ++r)
            if (std::abs(A[size_t(r * n + c)]) > std::abs(A[size_t(piv * n + c)]))
                piv = r;
        if (std::abs(A[size_t(piv * n + c)]) < 1e-12)
            return false;
        if (piv != c) {
            for (int k = 0; k < n; ++k)
                std::swap(A[size_t(c * n + k)], A[size_t(piv * n + k)]);
            std::swap(b[size_t(c)], b[size_t(piv)]);
        }
        for (int r = c + 1; r < n; ++r) {
            const double f = A[size_t(r * n + c)] / A[size_t(c * n + c)];
            if (f == 0)
                continue;
            for (int k = c; k < n; ++k)
                A[size_t(r * n + k)] -= f * A[size_t(c * n + k)];
            b[size_t(r)] -= f * b[size_t(c)];
        }
    }
    for (int r = n - 1; r >= 0; --r) {
        double s = b[size_t(r)];
        for (int k = r + 1; k < n; ++k)
            s -= A[size_t(r * n + k)] * b[size_t(k)];
        b[size_t(r)] = s / A[size_t(r * n + r)];
    }
    return true;
}

} // namespace

void basis(double t, double out[4])
{
    const double s = 1 - t;
    out[0] = s * s * s;
    out[1] = 3 * s * s * t;
    out[2] = 3 * s * t * t;
    out[3] = t * t * t;
}

Grid fromQuad(const QPolygonF& quad)
{
    Grid g;
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i)
            g[size_t(j * 4 + i)] = bilinear(quad, i / 3.0, j / 3.0);
    return g;
}

QPointF eval(const Grid& g, double u, double v)
{
    double bu[4], bv[4];
    basis(u, bu);
    basis(v, bv);
    QPointF p(0, 0);
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i)
            p += g[size_t(j * 4 + i)] * (bu[i] * bv[j]);
    return p;
}

QPolygonF corners(const Grid& g) { return QPolygonF({g[0], g[3], g[15], g[12]}); }

Grid mapped(const Grid& g, const QTransform& t)
{
    Grid out;
    for (size_t i = 0; i < 16; ++i)
        out[i] = t.map(g[i]);
    return out;
}

Grid fromPreset(const TextWarp& warp, const QPolygonF& quad)
{
    if (warp.style == WarpStyle::None && warp.hDistort == 0 && warp.vDistort == 0)
        return fromQuad(quad);
    // Work in a box with the quad's proportions so arcs look round.
    const double W = std::max(1.0, (QLineF(quad[0], quad[1]).length() + QLineF(quad[3], quad[2]).length()) / 2);
    const double H = std::max(1.0, (QLineF(quad[0], quad[3]).length() + QLineF(quad[1], quad[2]).length()) / 2);
    // Least squares fit of the 16 control points to samples of the warp.
    constexpr int S = 13;
    std::vector<double> A(16 * 16, 0.0), bx(16, 0.0), by(16, 0.0);
    for (int sj = 0; sj < S; ++sj)
        for (int si = 0; si < S; ++si) {
            const double u = si / double(S - 1), v = sj / double(S - 1);
            const QPointF w = TextEngine::warpPoint(warp, W, H, u * W, v * H);
            const QPointF target = bilinear(quad, w.x() / W, w.y() / H);
            double bu[4], bv[4];
            basis(u, bu);
            basis(v, bv);
            double row[16];
            for (int j = 0; j < 4; ++j)
                for (int i = 0; i < 4; ++i)
                    row[j * 4 + i] = bu[i] * bv[j];
            for (int r = 0; r < 16; ++r) {
                for (int c = 0; c < 16; ++c)
                    A[size_t(r * 16 + c)] += row[r] * row[c];
                bx[size_t(r)] += row[r] * target.x();
                by[size_t(r)] += row[r] * target.y();
            }
        }
    std::vector<double> A2 = A;
    if (!solve(A, bx, 16) || !solve(A2, by, 16))
        return fromQuad(quad);
    Grid g;
    for (size_t i = 0; i < 16; ++i)
        g[i] = QPointF(bx[i], by[i]);
    return g;
}

bool hit(const Grid& g, const QPointF& p, double tolerance, double* u, double* v)
{
    constexpr int N = 40;
    double best = 1e300, bu = 0, bv = 0;
    for (int j = 0; j <= N; ++j)
        for (int i = 0; i <= N; ++i) {
            const QPointF q = eval(g, i / double(N), j / double(N));
            const double d = (q.x() - p.x()) * (q.x() - p.x()) + (q.y() - p.y()) * (q.y() - p.y());
            if (d < best) {
                best = d;
                bu = i / double(N);
                bv = j / double(N);
            }
        }
    // Refine with a few Newton-free local steps.
    double step = 0.5 / N;
    for (int it = 0; it < 12; ++it) {
        bool moved = false;
        for (int k = 0; k < 4; ++k) {
            const double nu = std::clamp(bu + (k == 0 ? step : k == 1 ? -step : 0), 0.0, 1.0);
            const double nv = std::clamp(bv + (k == 2 ? step : k == 3 ? -step : 0), 0.0, 1.0);
            const QPointF q = eval(g, nu, nv);
            const double d = (q.x() - p.x()) * (q.x() - p.x()) + (q.y() - p.y()) * (q.y() - p.y());
            if (d < best) {
                best = d;
                bu = nu;
                bv = nv;
                moved = true;
            }
        }
        if (!moved)
            step /= 2;
    }
    *u = bu;
    *v = bv;
    return std::sqrt(best) <= tolerance;
}

void dragSurface(Grid& g, const Grid& start, double u, double v, const QPointF& delta)
{
    double bu[4], bv[4];
    basis(u, bu);
    basis(v, bv);
    double w[16], sum = 0;
    for (int j = 0; j < 4; ++j)
        for (int i = 0; i < 4; ++i) {
            w[j * 4 + i] = bu[i] * bv[j];
            sum += w[j * 4 + i] * w[j * 4 + i];
        }
    if (sum < 1e-12)
        return;
    // The smallest change of the control points that moves the surface point by exactly delta.
    for (size_t k = 0; k < 16; ++k)
        g[k] = start[k] + delta * (w[k] / sum);
}

QPolygonF isoLine(const Grid& g, bool alongU, double t, int steps)
{
    QPolygonF line;
    for (int s = 0; s <= steps; ++s) {
        const double a = s / double(steps);
        line << (alongU ? eval(g, a, t) : eval(g, t, a));
    }
    return line;
}

QImage warpImage(const QImage& srcIn, const std::function<QPointF(double, double)>& fwd, int N, const QRect& limit,
                 QPoint* offset)
{
    if (srcIn.isNull())
        return {};
    const QImage src = srcIn.format() == QImage::Format_ARGB32_Premultiplied
                           ? srcIn
                           : srcIn.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const double W = src.width(), H = src.height();
    N = std::max(2, N);
    std::vector<QPointF> grid(size_t((N + 1) * (N + 1)));
    double minX = 1e300, minY = 1e300, maxX = -1e300, maxY = -1e300;
    for (int j = 0; j <= N; ++j)
        for (int i = 0; i <= N; ++i) {
            const QPointF q = fwd(W * i / N, H * j / N);
            grid[size_t(j * (N + 1) + i)] = q;
            minX = std::min(minX, q.x());
            minY = std::min(minY, q.y());
            maxX = std::max(maxX, q.x());
            maxY = std::max(maxY, q.y());
        }
    QRect ir = QRect(QPoint(int(std::floor(minX)) - 1, int(std::floor(minY)) - 1),
                     QPoint(int(std::ceil(maxX)) + 1, int(std::ceil(maxY)) + 1));
    if (!limit.isEmpty())
        ir = ir.intersected(limit);
    if (offset)
        *offset = ir.topLeft();
    if (ir.isEmpty())
        return {};
    QImage out(ir.size(), QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    const QPointF o = ir.topLeft();
    if (GpuCompute::usable(qint64(out.width()) * out.height())) {
        // On the graphics card: the same triangles, worked out there.
        std::vector<float> tris;
        tris.reserve(size_t(N) * N * 24);
        auto add = [&](QPointF d0, QPointF d1, QPointF d2, QPointF s0, QPointF s1, QPointF s2) {
            for (const QPointF& q : {d0 - o, d1 - o, d2 - o, s0, s1, s2}) {
                tris.push_back(float(q.x()));
                tris.push_back(float(q.y()));
            }
        };
        for (int j = 0; j < N; ++j)
            for (int i = 0; i < N; ++i) {
                const QPointF s00(W * i / N, H * j / N), s10(W * (i + 1) / N, H * j / N);
                const QPointF s01(W * i / N, H * (j + 1) / N), s11(W * (i + 1) / N, H * (j + 1) / N);
                const QPointF d00 = grid[size_t(j * (N + 1) + i)], d10 = grid[size_t(j * (N + 1) + i + 1)];
                const QPointF d01 = grid[size_t((j + 1) * (N + 1) + i)], d11 = grid[size_t((j + 1) * (N + 1) + i + 1)];
                add(d00, d10, d11, s00, s10, s11);
                add(d00, d11, d01, s00, s11, s01);
            }
        // The triangle order is the same as below, so the two give the same picture.
        if (GpuCompute::meshWarp(src, tris, out))
            return out;
        out.fill(Qt::transparent);
    }

    auto tri = [&](QPointF d0, QPointF d1, QPointF d2, const QPointF& s0, const QPointF& s1, const QPointF& s2) {
        d0 -= o;
        d1 -= o;
        d2 -= o;
        const double den = (d1.y() - d2.y()) * (d0.x() - d2.x()) + (d2.x() - d1.x()) * (d0.y() - d2.y());
        if (std::abs(den) < 1e-9)
            return;
        const int x0 = std::max(0, int(std::floor(std::min({d0.x(), d1.x(), d2.x()}))));
        const int x1 = std::min(out.width() - 1, int(std::ceil(std::max({d0.x(), d1.x(), d2.x()}))));
        const int y0 = std::max(0, int(std::floor(std::min({d0.y(), d1.y(), d2.y()}))));
        const int y1 = std::min(out.height() - 1, int(std::ceil(std::max({d0.y(), d1.y(), d2.y()}))));
        for (int y = y0; y <= y1; ++y) {
            QRgb* row = reinterpret_cast<QRgb*>(out.scanLine(y));
            const double py = y + 0.5;
            for (int x = x0; x <= x1; ++x) {
                const double px = x + 0.5;
                const double l0 = ((d1.y() - d2.y()) * (px - d2.x()) + (d2.x() - d1.x()) * (py - d2.y())) / den;
                const double l1 = ((d2.y() - d0.y()) * (px - d2.x()) + (d0.x() - d2.x()) * (py - d2.y())) / den;
                const double l2 = 1 - l0 - l1;
                if (l0 < -1e-6 || l1 < -1e-6 || l2 < -1e-6)
                    continue;
                const QPointF s = s0 * l0 + s1 * l1 + s2 * l2;
                const QRgb c = sample(src, s.x(), s.y());
                if (qAlpha(c) > qAlpha(row[x]))
                    row[x] = c;
            }
        }
    };
    for (int j = 0; j < N; ++j)
        for (int i = 0; i < N; ++i) {
            const QPointF s00(W * i / N, H * j / N), s10(W * (i + 1) / N, H * j / N);
            const QPointF s01(W * i / N, H * (j + 1) / N), s11(W * (i + 1) / N, H * (j + 1) / N);
            const QPointF d00 = grid[size_t(j * (N + 1) + i)], d10 = grid[size_t(j * (N + 1) + i + 1)];
            const QPointF d01 = grid[size_t((j + 1) * (N + 1) + i)], d11 = grid[size_t((j + 1) * (N + 1) + i + 1)];
            tri(d00, d10, d11, s00, s10, s11);
            tri(d00, d11, d01, s00, s11, s01);
        }
    return out;
}

QImage render(const QImage& src, const Grid& g, const QRect& limit, QPoint* offset, bool fast)
{
    const double W = std::max(1, src.width()), H = std::max(1, src.height());
    const int full = std::clamp(int(std::max(W, H) / 6), 12, 128);
    const int N = fast ? std::min(full, 40) : full;
    auto fwd = [&g, W, H](double x, double y) { return eval(g, x / W, y / H); };
    return warpImage(src, fwd, N, limit, offset);
}

QImage renderMask(const QImage& mask, const QRect& srcRect, const Grid& g, const QSize& docSize)
{
    QImage src(srcRect.size(), QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < srcRect.height(); ++y) {
        const uchar* s = mask.constScanLine(y + srcRect.top()) + srcRect.left();
        QRgb* o = reinterpret_cast<QRgb*>(src.scanLine(y));
        for (int x = 0; x < srcRect.width(); ++x)
            o[x] = qRgba(s[x], s[x], s[x], s[x]);
    }
    QPoint off;
    const QImage warped = render(src, g, QRect(QPoint(0, 0), docSize), &off);
    QImage out(docSize, QImage::Format_Grayscale8);
    out.fill(0);
    for (int y = 0; y < warped.height(); ++y) {
        const QRgb* a = reinterpret_cast<const QRgb*>(warped.constScanLine(y));
        uchar* o = out.scanLine(y + off.y()) + off.x();
        for (int x = 0; x < warped.width(); ++x)
            o[x] = uchar(qAlpha(a[x]));
    }
    return out;
}

} // namespace WarpMesh
