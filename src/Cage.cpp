#include "Cage.h"

#include <QJsonArray>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <vector>

namespace Cage {

void weights(const QPolygonF& cage, const QPointF& p, std::vector<double>& w)
{
    const int n = int(cage.size());
    w.assign(size_t(n), 0.0);
    if (n < 3)
        return;
    std::vector<double> r(static_cast<size_t>(n)), tanHalf(static_cast<size_t>(n));
    std::vector<QPointF> d(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        d[size_t(i)] = cage[i] - p;
        r[size_t(i)] = std::hypot(d[size_t(i)].x(), d[size_t(i)].y());
        if (r[size_t(i)] < 1e-9) {
            w[size_t(i)] = 1.0; // on a corner
            return;
        }
    }
    for (int i = 0; i < n; ++i) {
        const int j = (i + 1) % n;
        const QPointF a = d[size_t(i)], b = d[size_t(j)];
        const double cross = a.x() * b.y() - a.y() * b.x();
        const double dot = a.x() * b.x() + a.y() * b.y();
        const double denom = r[size_t(i)] * r[size_t(j)] + dot;
        if (std::abs(cross) < 1e-12 && dot < 0) {
            // On the edge between i and j: plain linear blend of the two corners.
            const double t = r[size_t(i)] / (r[size_t(i)] + r[size_t(j)]);
            w.assign(size_t(n), 0.0);
            w[size_t(i)] = 1 - t;
            w[size_t(j)] = t;
            return;
        }
        tanHalf[size_t(i)] = denom > 1e-12 ? cross / denom : 0.0; // tan(angle/2), signed
    }
    double sum = 0;
    for (int i = 0; i < n; ++i) {
        const int prev = (i + n - 1) % n;
        w[size_t(i)] = (tanHalf[size_t(prev)] + tanHalf[size_t(i)]) / r[size_t(i)];
        sum += w[size_t(i)];
    }
    if (std::abs(sum) < 1e-12) {
        w.assign(size_t(n), 1.0 / n);
        return;
    }
    for (double& x : w)
        x /= sum;
}

namespace {

QRgb sample(const QImage& img, double x, double y)
{
    // Bilinear, transparent outside.
    x -= 0.5;
    y -= 0.5;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
    const double fx = x - x0, fy = y - y0;
    double acc[4] = {0, 0, 0, 0};
    const double wts[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
    const int xs[4] = {x0, x0 + 1, x0, x0 + 1}, ys[4] = {y0, y0, y0 + 1, y0 + 1};
    for (int k = 0; k < 4; ++k) {
        if (xs[k] < 0 || ys[k] < 0 || xs[k] >= img.width() || ys[k] >= img.height() || wts[k] <= 0)
            continue;
        const QRgb c = reinterpret_cast<const QRgb*>(img.constScanLine(ys[k]))[xs[k]];
        acc[0] += qRed(c) * wts[k];
        acc[1] += qGreen(c) * wts[k];
        acc[2] += qBlue(c) * wts[k];
        acc[3] += qAlpha(c) * wts[k];
    }
    auto b = [](double v) { return std::clamp(int(v + 0.5), 0, 255); };
    const int a = b(acc[3]);
    return qRgba(std::min(b(acc[0]), a), std::min(b(acc[1]), a), std::min(b(acc[2]), a), a);
}

QImage polygonMask(const QSize& size, const QPolygonF& poly, const QPoint& offset)
{
    QImage m(size, QImage::Format_Grayscale8);
    m.fill(0);
    QPainter p(&m);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(-offset);
    p.setPen(Qt::NoPen);
    p.setBrush(Qt::white);
    p.drawPolygon(poly, Qt::WindingFill);
    return m;
}

} // namespace

QImage render(const QImage& srcIn, const QPoint& offset, const QPolygonF& cage, const QPolygonF& moved,
              bool clearOriginal, int step)
{
    const QImage src = srcIn.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (cage.size() < 3 || moved.size() != cage.size())
        return src;
    QImage out = src;
    if (clearOriginal) {
        QPainter p(&out);
        p.setRenderHint(QPainter::Antialiasing);
        p.setCompositionMode(QPainter::CompositionMode_Clear);
        p.translate(-offset);
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::black);
        p.drawPolygon(cage, Qt::WindingFill);
    }
    // Output pixels inside the moved cage, in layer coordinates.
    const QRect area = moved.boundingRect().toAlignedRect().translated(-offset).adjusted(-1, -1, 1, 1)
                           .intersected(out.rect());
    if (area.isEmpty())
        return out;
    const QImage inside = polygonMask(out.size(), moved, offset);
    step = std::max(1, step);
    // Exact map (moved -> original, document coordinates) on a grid, interpolated in between.
    const int gw = area.width() / step + 2, gh = area.height() / step + 2;
    std::vector<QPointF> grid(size_t(gw) * size_t(gh));
    std::vector<double> w;
    for (int j = 0; j < gh; ++j)
        for (int i = 0; i < gw; ++i) {
            const QPointF dp(offset.x() + area.x() + i * step + 0.5, offset.y() + area.y() + j * step + 0.5);
            weights(moved, dp, w);
            QPointF sp(0, 0);
            for (int k = 0; k < cage.size(); ++k)
                sp += cage[k] * w[size_t(k)];
            grid[size_t(j) * size_t(gw) + size_t(i)] = sp;
        }
    for (int y = area.top(); y <= area.bottom(); ++y) {
        const uchar* mrow = inside.constScanLine(y);
        QRgb* orow = reinterpret_cast<QRgb*>(out.scanLine(y));
        const double gy = double(y - area.y()) / step;
        const int j = std::min(int(gy), gh - 2);
        const double fy = gy - j;
        for (int x = area.left(); x <= area.right(); ++x) {
            const int m = mrow[x];
            if (!m)
                continue;
            const double gx = double(x - area.x()) / step;
            const int i = std::min(int(gx), gw - 2);
            const double fx = gx - i;
            const QPointF& a = grid[size_t(j) * size_t(gw) + size_t(i)];
            const QPointF& b = grid[size_t(j) * size_t(gw) + size_t(i + 1)];
            const QPointF& c = grid[size_t(j + 1) * size_t(gw) + size_t(i)];
            const QPointF& e = grid[size_t(j + 1) * size_t(gw) + size_t(i + 1)];
            const QPointF sp = (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + e * fx) * fy;
            const QRgb s = sample(src, sp.x() - offset.x(), sp.y() - offset.y());
            if (m == 255) {
                orow[x] = s;
            } else {
                // Soft edge: the bent pixels over what is already there.
                const int sa = qAlpha(s) * m / 255;
                const QRgb d = orow[x];
                const int inv = 255 - sa;
                auto mix = [&](int sc, int dc) { return std::min(255, sc * m / 255 + dc * inv / 255); };
                orow[x] = qRgba(mix(qRed(s), qRed(d)), mix(qGreen(s), qGreen(d)), mix(qBlue(s), qBlue(d)),
                                std::min(255, sa + qAlpha(d) * inv / 255));
            }
        }
    }
    return out;
}

QJsonObject toJson(const QPolygonF& cage, const QPolygonF& moved, bool clearOriginal)
{
    QJsonArray a, b;
    for (const QPointF& p : cage) {
        a.append(p.x());
        a.append(p.y());
    }
    for (const QPointF& p : moved) {
        b.append(p.x());
        b.append(p.y());
    }
    return QJsonObject{{"cage", a}, {"moved", b}, {"clear", clearOriginal}};
}

void fromJson(const QJsonObject& o, QPolygonF* cage, QPolygonF* moved, bool* clearOriginal)
{
    cage->clear();
    moved->clear();
    const QJsonArray a = o.value("cage").toArray(), b = o.value("moved").toArray();
    for (int i = 0; i + 1 < a.size(); i += 2)
        *cage << QPointF(a[i].toDouble(), a[i + 1].toDouble());
    for (int i = 0; i + 1 < b.size(); i += 2)
        *moved << QPointF(b[i].toDouble(), b[i + 1].toDouble());
    if (moved->size() != cage->size())
        *moved = *cage;
    *clearOriginal = o.value("clear").toBool(false);
}

} // namespace Cage
