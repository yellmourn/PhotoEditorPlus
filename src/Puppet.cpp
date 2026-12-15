#include "Puppet.h"

#include "FilterUtil.h"

#include <QJsonArray>

#include <algorithm>
#include <cmath>

namespace Puppet {

namespace {
const int kSpacing[3] = {40, 24, 14};
}

Mesh build(const QImage& img, const QPoint& offset, int density, int expansion)
{
    Mesh m;
    m.spacing = kSpacing[std::clamp(density, 0, 2)];
    const int s = m.spacing;
    m.cols = (img.width() + s - 1) / s;
    m.rows = (img.height() + s - 1) / s;
    m.origin = QPointF(offset);
    m.cell.assign(size_t(m.cols) * m.rows, 0);
    // A cell joins the mesh when any visible pixel lies within `expansion` of it.
    std::vector<char> hit(m.cell.size(), 0);
    for (int y = 0; y < img.height(); ++y) {
        const QRgb* l = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < img.width(); ++x)
            if (qAlpha(l[x]) > 8)
                hit[size_t(y / s) * m.cols + x / s] = 1;
    }
    const int grow = (std::max(0, expansion) + s - 1) / s;
    for (int j = 0; j < m.rows; ++j)
        for (int i = 0; i < m.cols; ++i)
            if (hit[size_t(j) * m.cols + i])
                for (int dj = -grow; dj <= grow; ++dj)
                    for (int di = -grow; di <= grow; ++di) {
                        const int a = i + di, b = j + dj;
                        if (a >= 0 && b >= 0 && a < m.cols && b < m.rows)
                            m.cell[size_t(b) * m.cols + a] = 1;
                    }
    m.src.resize(size_t(m.cols + 1) * (m.rows + 1));
    for (int j = 0; j <= m.rows; ++j)
        for (int i = 0; i <= m.cols; ++i)
            m.src[size_t(j) * (m.cols + 1) + i] = m.origin + QPointF(std::min(i * s, img.width()), std::min(j * s, img.height()));
    m.dst = m.src;
    return m;
}

QPointF map(const QPointF& v, const std::vector<Pin>& pins, Mode mode)
{
    if (pins.empty())
        return v;
    if (pins.size() == 1)
        return v + (pins[0].to - pins[0].from);
    // Moving least squares (rigid / similarity / affine), weights 1/d^2.
    double sw = 0;
    QPointF ps, qs;
    std::vector<double> w(pins.size());
    for (size_t i = 0; i < pins.size(); ++i) {
        const QPointF d = pins[i].from - v;
        const double dd = d.x() * d.x() + d.y() * d.y();
        if (dd < 1e-8)
            return pins[i].to;
        w[i] = 1.0 / dd;
        sw += w[i];
        ps += pins[i].from * w[i];
        qs += pins[i].to * w[i];
    }
    ps /= sw;
    qs /= sw;
    const QPointF d = v - ps;
    if (mode == Distort) {
        // Affine: M = (sum w p^T p)^-1 sum w p^T q
        double a = 0, b = 0, c = 0, e = 0, f = 0, g = 0, h = 0;
        for (size_t i = 0; i < pins.size(); ++i) {
            const QPointF p = pins[i].from - ps, q = pins[i].to - qs;
            a += w[i] * p.x() * p.x();
            b += w[i] * p.x() * p.y();
            c += w[i] * p.y() * p.y();
            e += w[i] * p.x() * q.x();
            f += w[i] * p.x() * q.y();
            g += w[i] * p.y() * q.x();
            h += w[i] * p.y() * q.y();
        }
        const double det = a * c - b * b;
        if (std::abs(det) < 1e-9)
            return v + (qs - ps);
        const double i00 = c / det, i01 = -b / det, i11 = a / det;
        const double m00 = i00 * e + i01 * g, m01 = i00 * f + i01 * h;
        const double m10 = i01 * e + i11 * g, m11 = i01 * f + i11 * h;
        return QPointF(d.x() * m00 + d.y() * m10, d.x() * m01 + d.y() * m11) + qs;
    }
    double mu = 0;
    QPointF fr;
    for (size_t i = 0; i < pins.size(); ++i) {
        const QPointF p = pins[i].from - ps, q = pins[i].to - qs;
        const double a00 = p.x() * d.x() + p.y() * d.y();
        const double a01 = p.x() * d.y() - p.y() * d.x();
        const double a10 = -a01, a11 = a00;
        fr += QPointF(q.x() * a00 + q.y() * a10, q.x() * a01 + q.y() * a11) * w[i];
        mu += w[i] * (p.x() * p.x() + p.y() * p.y());
    }
    if (mode == Normal)
        return fr / std::max(1e-12, mu) + qs;
    const double len = std::hypot(fr.x(), fr.y());
    if (len < 1e-12)
        return v + (qs - ps);
    return fr * (std::hypot(d.x(), d.y()) / len) + qs;
}

void deform(Mesh& m, const std::vector<Pin>& pins, Mode mode)
{
    m.dst.resize(m.src.size());
    Filters::util::parallelRows(m.rows + 1, [&](int j) {
        for (int i = 0; i <= m.cols; ++i) {
            const size_t k = size_t(j) * (m.cols + 1) + i;
            m.dst[k] = map(m.src[k], pins, mode);
        }
    });
}

void render(const QImage& img, const QPoint& offset, const Mesh& m, QImage& out)
{
    using namespace Filters::util;
    out = QImage(img.size(), QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    const FImg f = toF(img);
    auto tri = [&](const QPointF& s0, const QPointF& s1, const QPointF& s2, const QPointF& d0, const QPointF& d1, const QPointF& d2) {
        const QPointF a = d0 - QPointF(offset), b = d1 - QPointF(offset), c = d2 - QPointF(offset);
        const double den = (b.y() - c.y()) * (a.x() - c.x()) + (c.x() - b.x()) * (a.y() - c.y());
        if (std::abs(den) < 1e-9)
            return;
        const int x0 = std::max(0, int(std::floor(std::min({a.x(), b.x(), c.x()})))), x1 = std::min(img.width() - 1, int(std::ceil(std::max({a.x(), b.x(), c.x()}))));
        const int y0 = std::max(0, int(std::floor(std::min({a.y(), b.y(), c.y()})))), y1 = std::min(img.height() - 1, int(std::ceil(std::max({a.y(), b.y(), c.y()}))));
        const QPointF t0 = s0 - QPointF(offset), t1 = s1 - QPointF(offset), t2 = s2 - QPointF(offset);
        for (int y = y0; y <= y1; ++y) {
            QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
            for (int x = x0; x <= x1; ++x) {
                const double px = x + 0.5, py = y + 0.5;
                const double l0 = ((b.y() - c.y()) * (px - c.x()) + (c.x() - b.x()) * (py - c.y())) / den;
                const double l1 = ((c.y() - a.y()) * (px - c.x()) + (a.x() - c.x()) * (py - c.y())) / den;
                const double l2 = 1 - l0 - l1;
                const double eps = -1e-4;
                if (l0 < eps || l1 < eps || l2 < eps)
                    continue;
                const QPointF sp = t0 * l0 + t1 * l1 + t2 * l2;
                float v[4];
                sampleF(f, sp.x(), sp.y(), v, 1);
                const int al = to8(v[3]);
                if (al == 0)
                    continue;
                o[x] = qRgba(std::min(to8(v[0]), al), std::min(to8(v[1]), al), std::min(to8(v[2]), al), al);
            }
        }
    };
    for (int j = 0; j < m.rows; ++j)
        for (int i = 0; i < m.cols; ++i) {
            if (!m.cell[size_t(j) * m.cols + i])
                continue;
            const size_t k00 = size_t(j) * (m.cols + 1) + i, k10 = k00 + 1, k01 = k00 + m.cols + 1, k11 = k01 + 1;
            tri(m.src[k00], m.src[k10], m.src[k11], m.dst[k00], m.dst[k10], m.dst[k11]);
            tri(m.src[k00], m.src[k11], m.src[k01], m.dst[k00], m.dst[k11], m.dst[k01]);
        }
}

std::vector<Pin> pinsFromJson(const QJsonObject& params)
{
    std::vector<Pin> pins;
    for (const QJsonValue& v : params.value("pins").toArray()) {
        const QJsonArray a = v.toArray();
        if (a.size() == 4)
            pins.push_back({QPointF(a[0].toDouble(), a[1].toDouble()), QPointF(a[2].toDouble(), a[3].toDouble())});
    }
    return pins;
}

QJsonObject toJson(const std::vector<Pin>& pins, Mode mode, int density, int expansion)
{
    QJsonArray a;
    for (const Pin& p : pins)
        a.append(QJsonArray{p.from.x(), p.from.y(), p.to.x(), p.to.y()});
    return QJsonObject{{"pins", a}, {"mode", int(mode)}, {"density", density}, {"expansion", expansion}};
}

} // namespace Puppet
