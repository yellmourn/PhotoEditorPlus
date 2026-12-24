#include "Panorama360.h"

#include "FilterUtil.h"

#include <algorithm>
#include <cmath>
#include <mutex>

using Filters::util::kPi;
using Filters::util::parallelRows;

namespace Panorama360 {
namespace {

struct Vec {
    double x, y, z; // right, up, ahead
};

struct Turn {
    double m[3][3];
    Turn(double yaw, double pitch, double roll)
    {
        const double a = yaw * kPi / 180, b = pitch * kPi / 180, c = roll * kPi / 180;
        const double ca = std::cos(a), sa = std::sin(a), cb = std::cos(b), sb = std::sin(b), cc = std::cos(c), sc = std::sin(c);
        // roll about the line of sight, then up, then to the side
        const double r[3][3] = {{cc, sc, 0}, {-sc, cc, 0}, {0, 0, 1}};
        const double p[3][3] = {{1, 0, 0}, {0, cb, sb}, {0, -sb, cb}};
        const double y[3][3] = {{ca, 0, sa}, {0, 1, 0}, {-sa, 0, ca}};
        double t[3][3];
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                t[i][j] = p[i][0] * r[0][j] + p[i][1] * r[1][j] + p[i][2] * r[2][j];
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                m[i][j] = y[i][0] * t[0][j] + y[i][1] * t[1][j] + y[i][2] * t[2][j];
    }
    Vec out(const Vec& v) const
    {
        return {m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z, m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z, m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z};
    }
    Vec back(const Vec& v) const
    {
        return {m[0][0] * v.x + m[1][0] * v.y + m[2][0] * v.z, m[0][1] * v.x + m[1][1] * v.y + m[2][1] * v.z, m[0][2] * v.x + m[1][2] * v.y + m[2][2] * v.z};
    }
};

void weights(double t, double* k)
{
    k[0] = ((-0.5 * t + 1) * t - 0.5) * t;
    k[1] = (1.5 * t - 2.5) * t * t + 1;
    k[2] = ((-1.5 * t + 2) * t + 0.5) * t;
    k[3] = (0.5 * t - 0.5) * t * t;
}

QRgb mix(const QImage& img, double fx, double fy, bool fine, bool wrap)
{
    const int w = img.width(), h = img.height();
    const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
    const double tx = fx - x0, ty = fy - y0;
    double kx[4] = {0, 1 - tx, tx, 0}, ky[4] = {0, 1 - ty, ty, 0};
    if (fine) {
        weights(tx, kx);
        weights(ty, ky);
    }
    double s[4] = {};
    for (int j = fine ? 0 : 1; j < (fine ? 4 : 3); ++j) {
        const QRgb* l = reinterpret_cast<const QRgb*>(img.constScanLine(std::clamp(y0 - 1 + j, 0, h - 1)));
        for (int i = fine ? 0 : 1; i < (fine ? 4 : 3); ++i) {
            int x = x0 - 1 + i;
            x = wrap ? ((x % w) + w) % w : std::clamp(x, 0, w - 1);
            const double k = kx[i] * ky[j];
            const QRgb p = l[x];
            s[0] += k * qRed(p);
            s[1] += k * qGreen(p);
            s[2] += k * qBlue(p);
            s[3] += k * qAlpha(p);
        }
    }
    const int a = int(std::clamp(s[3] + 0.5, 0.0, 255.0));
    auto c = [a](double v) { return int(std::clamp(v + 0.5, 0.0, double(a))); };
    return qRgba(c(s[0]), c(s[1]), c(s[2]), a);
}

// Direction <-> place on the unrolled photo (pixel centres at whole numbers).
void place(const Vec& d, int w, int h, double* x, double* y)
{
    const double lon = std::atan2(d.x, d.z), lat = std::asin(std::clamp(d.y / std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z), -1.0, 1.0));
    *x = (lon / (2 * kPi) + 0.5) * w - 0.5;
    *y = (0.5 - lat / kPi) * h - 0.5;
}
Vec direction(double x, double y, int w, int h)
{
    const double lon = ((x + 0.5) / w - 0.5) * 2 * kPi, lat = (0.5 - (y + 0.5) / h) * kPi;
    return {std::cos(lat) * std::sin(lon), std::sin(lat), std::cos(lat) * std::cos(lon)};
}

QImage argb(const QImage& img) { return img.format() == QImage::Format_ARGB32_Premultiplied ? img : img.convertToFormat(QImage::Format_ARGB32_Premultiplied); }

} // namespace

bool looksLikeOne(const QSize& s) { return s.height() >= 256 && std::abs(s.width() - 2 * s.height()) <= std::max(2, s.height() / 100); }

QImage look(const QImage& picture, const View& v, const QSize& size, bool fine)
{
    const QImage src = argb(picture);
    QImage out(size, QImage::Format_ARGB32_Premultiplied);
    if (src.isNull() || out.isNull())
        return out;
    const Turn t(v.yaw, v.pitch, v.roll);
    const double f = size.width() / 2.0 / std::tan(std::clamp(v.fov, 5.0, 160.0) * kPi / 360);
    parallelRows(size.height(), [&](int y) {
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < size.width(); ++x) {
            double sx, sy;
            place(t.out({x + 0.5 - size.width() / 2.0, size.height() / 2.0 - y - 0.5, f}), src.width(), src.height(), &sx, &sy);
            o[x] = mix(src, sx, sy, fine, true);
        }
    });
    return out;
}

QSize fullSize(const QSize& picture, const View& v, double aspect)
{
    const double w = picture.width() * 2 * std::tan(std::clamp(v.fov, 5.0, 160.0) * kPi / 360) / (2 * kPi) * 1.2;
    const int width = std::clamp(int(std::lround(w)), 256, 8000);
    return {width, std::max(1, int(std::lround(width / aspect)))};
}

QImage putBack(const QImage& beforeIn, const QImage& afterIn, const View& v, const QSize& picture, QPoint* at)
{
    const QImage before = argb(beforeIn), after = argb(afterIn);
    if (before.isNull() || before.size() != after.size())
        return {};
    const int w = before.width(), h = before.height();
    // What was retouched, one pixel wider so that soft brush edges come along.
    QImage changed(w, h, QImage::Format_Grayscale8);
    changed.fill(0);
    bool any = false;
    for (int y = 0; y < h; ++y) {
        const QRgb* a = reinterpret_cast<const QRgb*>(before.constScanLine(y));
        const QRgb* b = reinterpret_cast<const QRgb*>(after.constScanLine(y));
        for (int x = 0; x < w; ++x)
            if (a[x] != b[x]) {
                any = true;
                for (int j = std::max(0, y - 1); j <= std::min(h - 1, y + 1); ++j)
                    for (int i = std::max(0, x - 1); i <= std::min(w - 1, x + 1); ++i)
                        changed.scanLine(j)[i] = 255;
            }
    }
    if (!any)
        return {};
    const Turn t(v.yaw, v.pitch, v.roll);
    const double f = w / 2.0 / std::tan(std::clamp(v.fov, 5.0, 160.0) * kPi / 360);
    QImage full(picture, QImage::Format_ARGB32_Premultiplied);
    full.fill(Qt::transparent);
    std::mutex lock;
    int l = picture.width(), r = -1, top = picture.height(), bottom = -1;
    parallelRows(picture.height(), [&](int y) {
        QRgb* o = reinterpret_cast<QRgb*>(full.scanLine(y));
        int rl = picture.width(), rr = -1;
        for (int x = 0; x < picture.width(); ++x) {
            const Vec d = t.back(direction(x, y, picture.width(), picture.height()));
            if (d.z <= 1e-6)
                continue;
            const double sx = d.x / d.z * f + w / 2.0 - 0.5, sy = h / 2.0 - d.y / d.z * f - 0.5;
            if (sx < -0.5 || sy < -0.5 || sx > w - 0.5 || sy > h - 0.5)
                continue;
            const int x0 = std::clamp(int(std::floor(sx)), 0, w - 1), y0 = std::clamp(int(std::floor(sy)), 0, h - 1);
            const int x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
            const double tx = std::clamp(sx - x0, 0.0, 1.0), ty = std::clamp(sy - y0, 0.0, 1.0);
            const double k = (changed.constScanLine(y0)[x0] * (1 - tx) + changed.constScanLine(y0)[x1] * tx) * (1 - ty) +
                             (changed.constScanLine(y1)[x0] * (1 - tx) + changed.constScanLine(y1)[x1] * tx) * ty;
            if (k < 1)
                continue;
            const QRgb p = mix(after, sx, sy, true, false);
            const int a = int(k + 0.5);
            auto m = [a](int c) { return (c * a + 127) / 255; };
            o[x] = qRgba(m(qRed(p)), m(qGreen(p)), m(qBlue(p)), m(qAlpha(p)));
            rl = std::min(rl, x);
            rr = std::max(rr, x);
        }
        if (rr >= 0) {
            std::lock_guard<std::mutex> g(lock);
            l = std::min(l, rl);
            r = std::max(r, rr);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
        }
    });
    if (r < 0)
        return {};
    if (at)
        *at = QPoint(l, top);
    return full.copy(QRect(QPoint(l, top), QPoint(r, bottom)));
}

QImage turn(const QImage& picture, double yaw, double pitch, double roll)
{
    const QImage src = argb(picture);
    QImage out(src.size(), QImage::Format_ARGB32_Premultiplied);
    const Turn t(yaw, pitch, roll);
    parallelRows(src.height(), [&](int y) {
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < src.width(); ++x) {
            double sx, sy;
            place(t.out(direction(x, y, src.width(), src.height())), src.width(), src.height(), &sx, &sy);
            o[x] = mix(src, sx, sy, true, true);
        }
    });
    return out;
}

QImage littlePlanet(const QImage& picture, int size, double zoom, double angle, bool tunnel)
{
    const QImage src = argb(picture);
    // Three samples each way: the far edge squeezes a lot of picture into few pixels.
    const int n = 3;
    QImage out(size, size, QImage::Format_ARGB32_Premultiplied);
    const double f = size / 2.0 * std::clamp(zoom, 0.05, 5.0) * 0.5;
    parallelRows(size, [&](int y) {
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < size; ++x) {
            int s[4] = {};
            for (int j = 0; j < n; ++j)
                for (int i = 0; i < n; ++i) {
                    const double px = x + (i + 0.5) / n - size / 2.0, py = y + (j + 0.5) / n - size / 2.0;
                    const double r = std::hypot(px, py), up = 2 * std::atan(r / (2 * f));  // angle away from straight down
                    const double lat = tunnel ? kPi / 2 - up : up - kPi / 2, lon = std::atan2(px, -py) + angle * kPi / 180;
                    double sx, sy;
                    place({std::cos(lat) * std::sin(lon), std::sin(lat), std::cos(lat) * std::cos(lon)}, src.width(), src.height(), &sx, &sy);
                    const QRgb p = mix(src, sx, sy, false, true);
                    s[0] += qRed(p);
                    s[1] += qGreen(p);
                    s[2] += qBlue(p);
                    s[3] += qAlpha(p);
                }
            const int k = n * n;
            o[x] = qRgba(s[0] / k, s[1] / k, s[2] / k, s[3] / k);
        }
    });
    return out;
}

} // namespace Panorama360
