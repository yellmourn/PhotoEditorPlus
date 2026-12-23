#include "CameraRawPrep.h"

#include "CameraRaw.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QtConcurrent>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace CameraRaw {

namespace {

constexpr double kPi = 3.14159265358979323846;

double num(const QJsonObject& p, const QString& k, double def = 0)
{
    const QJsonValue v = p.value(k);
    return v.isDouble() ? v.toDouble() : def;
}

template <class F> void rows(int h, F fn)
{
    std::vector<int> ys(static_cast<size_t>(std::max(0, h)));
    std::iota(ys.begin(), ys.end(), 0);
    QtConcurrent::blockingMap(ys, [&fn](int y) { fn(y); });
}

quint16 c16(double v) { return quint16(std::lround(std::clamp(v, 0.0, 65535.0))); }

// Keys that belong to the steps here.
bool lensKey(const QString& k) { return k.startsWith("lens") || k == "removeCA" || k == "distortion"; }
bool transformKey(const QString& k)
{
    return k == "upright" || k == "tVertical" || k == "tHorizontal" || k == "tRotate" || k == "tAspect" || k == "tScale" || k == "tOffsetX"
           || k == "tOffsetY";
}
bool prepKey(const QString& k)
{
    return lensKey(k) || transformKey(k) || k == "tFill" || k == "denoise" || k == "spots" || k.startsWith("fringe");
}

bool hasLens(const QJsonObject& p)
{
    return num(p, "lensProfile") != 0 || num(p, "removeCA") != 0 || num(p, "distortion") != 0;
}
bool hasTransform(const QJsonObject& p)
{
    if (!p.value("upright").toArray().isEmpty())
        return true;
    for (const char* k : {"tVertical", "tHorizontal", "tRotate", "tAspect", "tOffsetX", "tOffsetY"})
        if (num(p, k) != 0)
            return true;
    return num(p, "tScale", 100) != 100;
}
bool hasFringe(const QJsonObject& p) { return num(p, "fringePurple") > 0 || num(p, "fringeGreen") > 0; }

QByteArray keyOf(const QJsonObject& p)
{
    QJsonObject k;
    for (auto it = p.begin(); it != p.end(); ++it)
        if (prepKey(it.key()))
            k.insert(it.key(), it.value());
    return QJsonDocument(k).toJson(QJsonDocument::Compact);
}

// ---------------------------------------------------------------- spots
// Fills a round spot of `img` (premultiplied 16-bit) from another place. Healing keeps the texture of
// the source and the colours around the spot: the difference along the rim is carried smoothly inside
// (the exact solution for a disc, Poisson's integral).
void healSpot(QImage& img, QPointF c, QPointF s, double r, bool heal, double feather, double opacity)
{
    const int W = img.width(), H = img.height();
    if (r < 0.6 || W < 3 || H < 3)
        return;
    auto at = [&](const QImage& im, double x, double y, float* o) {
        x = std::clamp(x, 0.0, W - 1.0);
        y = std::clamp(y, 0.0, H - 1.0);
        const int x0 = int(x), y0 = int(y), x1 = std::min(x0 + 1, W - 1), y1 = std::min(y0 + 1, H - 1);
        const float tx = float(x - x0), ty = float(y - y0);
        const QRgba64* a = reinterpret_cast<const QRgba64*>(im.constScanLine(y0));
        const QRgba64* b = reinterpret_cast<const QRgba64*>(im.constScanLine(y1));
        auto mix = [&](quint16 p, quint16 q, quint16 u, quint16 v) {
            return (p * (1 - tx) + q * tx) * (1 - ty) + (u * (1 - tx) + v * tx) * ty;
        };
        o[0] = mix(a[x0].red(), a[x1].red(), b[x0].red(), b[x1].red());
        o[1] = mix(a[x0].green(), a[x1].green(), b[x0].green(), b[x1].green());
        o[2] = mix(a[x0].blue(), a[x1].blue(), b[x0].blue(), b[x1].blue());
        o[3] = mix(a[x0].alpha(), a[x1].alpha(), b[x0].alpha(), b[x1].alpha());
    };
    const QPointF d = s - c;
    const int n = heal ? std::clamp(int(2 * kPi * r / 2), 24, 180) : 0;
    std::vector<std::array<float, 4>> rim(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        const double a = 2 * kPi * i / n;
        std::array<float, 4> sum{};
        int cnt = 0;
        // A small neighbourhood per rim point, so noise in single pixels doesn't streak inward.
        const double sp = std::max(1.0, r * 0.04);
        for (int j = -1; j <= 1; ++j)
            for (int k = 0; k <= 2; ++k) {
                const double rr = r + k * sp, aa = a + j * 2 * kPi / n * 0.7;
                const double x = c.x() + rr * std::cos(aa), y = c.y() + rr * std::sin(aa);
                if (x < 0 || y < 0 || x > W - 1 || y > H - 1)
                    continue;
                float t[4], q[4];
                at(img, x, y, t);
                at(img, x + d.x(), y + d.y(), q);
                for (int m = 0; m < 4; ++m)
                    sum[size_t(m)] += t[m] - q[m];
                ++cnt;
            }
        if (cnt)
            for (float& v : sum)
                v /= float(cnt);
        rim[size_t(i)] = sum;
    }
    const QRect box = QRectF(c.x() - r - 1, c.y() - r - 1, 2 * r + 2, 2 * r + 2).toAlignedRect() & img.rect();
    if (box.isEmpty())
        return;
    const QImage before = img.copy();
    const double inner = r * (1 - std::clamp(feather, 0.0, 1.0) * 0.8);
    img.bits(); // detach before the threads write
    rows(box.height(), [&](int yy) {
        const int y = box.top() + yy;
        QRgba64* o = reinterpret_cast<QRgba64*>(img.scanLine(y));
        for (int x = box.left(); x <= box.right(); ++x) {
            const double dx = x - c.x(), dy = y - c.y(), dist = std::hypot(dx, dy);
            if (dist >= r + 0.5)
                continue;
            double w = dist <= inner ? 1.0 : std::clamp((r + 0.5 - dist) / std::max(0.5, r + 0.5 - inner), 0.0, 1.0);
            w = w * w * (3 - 2 * w) * opacity;
            float q[4];
            at(before, x + d.x(), y + d.y(), q);
            if (heal && n) {
                const double rho = std::min(dist / r, 0.985), ang = std::atan2(dy, dx);
                double sw = 0, acc[4] = {};
                for (int i = 0; i < n; ++i) {
                    const double k = (1 - rho * rho) / (1 - 2 * rho * std::cos(ang - 2 * kPi * i / n) + rho * rho);
                    sw += k;
                    for (int m = 0; m < 4; ++m)
                        acc[m] += k * rim[size_t(i)][size_t(m)];
                }
                for (int m = 0; m < 4; ++m)
                    q[m] += float(acc[m] / sw);
            }
            const QRgba64 p = o[x];
            const double al = p.alpha() + (q[3] - p.alpha()) * w;
            auto mx = [&](quint16 a, float b) { return c16(std::min(a + (b - a) * w, al)); };
            o[x] = qRgba64(mx(p.red(), q[0]), mx(p.green(), q[1]), mx(p.blue(), q[2]), c16(al));
        }
    });
}

// ---------------------------------------------------------------- fringes
void defringe(QImage& img, const QJsonObject& p, double scale)
{
    const int W = img.width(), H = img.height();
    const float ap = float(num(p, "fringePurple") / 20.0), ag = float(num(p, "fringeGreen") / 20.0);
    const float pl = float(num(p, "fringePurpleFrom", 250)), ph = float(num(p, "fringePurpleTo", 325));
    const float gl = float(num(p, "fringeGreenFrom", 90)), gh = float(num(p, "fringeGreenTo", 170));
    // How strong the brightness edge near each pixel is: brightest minus darkest in a small window.
    std::vector<float> L(size_t(W) * H);
    rows(H, [&](int y) {
        const QRgba64* s = reinterpret_cast<const QRgba64*>(img.constScanLine(y));
        for (int x = 0; x < W; ++x)
            // Green alone: fringes hardly touch it, so the edge itself is what is measured.
            L[size_t(y) * W + x] = s[x].green() / 65535.f;
    });
    const int r = std::max(1, int(std::lround(4 * scale)));
    std::vector<float> hi(L.size()), lo(L.size());
    rows(H, [&](int y) {
        for (int x = 0; x < W; ++x) {
            float mx = 0, mn = 1;
            for (int k = std::max(0, x - r); k <= std::min(W - 1, x + r); ++k) {
                mx = std::max(mx, L[size_t(y) * W + k]);
                mn = std::min(mn, L[size_t(y) * W + k]);
            }
            hi[size_t(y) * W + x] = mx;
            lo[size_t(y) * W + x] = mn;
        }
    });
    auto band = [](float h, float a, float b) {
        // 1 inside a..b (degrees), fading over 15 degrees outside.
        auto wrap = [](float d) { return d < -180 ? d + 360 : d > 180 ? d - 360 : d; };
        const float mid = (a + b) / 2, half = std::max(1.f, (b - a) / 2);
        const float d = std::fabs(wrap(h - mid)) - half;
        return std::clamp(1 - d / 15.f, 0.f, 1.f);
    };
    img.bits();
    rows(H, [&](int y) {
        QRgba64* o = reinterpret_cast<QRgba64*>(img.scanLine(y));
        for (int x = 0; x < W; ++x) {
            const float R = o[x].red(), G = o[x].green(), B = o[x].blue();
            const float mx = std::max({R, G, B}), mn = std::min({R, G, B});
            if (mx - mn < 400)
                continue;
            float h = mx == R ? 60 * (G - B) / (mx - mn) : mx == G ? 120 + 60 * (B - R) / (mx - mn) : 240 + 60 * (R - G) / (mx - mn);
            if (h < 0)
                h += 360;
            const float w = std::max(ap > 0 ? ap * band(h, pl, ph) : 0.f, ag > 0 ? ag * band(h, gl, gh) : 0.f);
            if (w <= 0)
                continue;
            float a = 0, b = 1;
            for (int k = std::max(0, y - r); k <= std::min(H - 1, y + r); ++k) {
                a = std::max(a, hi[size_t(k) * W + x]);
                b = std::min(b, lo[size_t(k) * W + x]);
            }
            float e = std::clamp((a - b - 0.12f) / 0.28f, 0.f, 1.f);
            e = std::min(1.f, w * 1.6f) * e;
            // Purple fringes are bright in red and blue; pull those down to the green edge they sit on.
            const float grey = 0.299f * R + 0.587f * G + 0.114f * B;
            const float to = ap > 0 && G <= mn + 1 ? 0.6f * G + 0.4f * grey : grey;
            o[x] = qRgba64(c16(R + (to - R) * e), c16(G + (to - G) * e), c16(B + (to - B) * e), o[x].alpha());
        }
    });
}

// ---------------------------------------------------------------- transform
QImage warp(const QImage& img, const QTransform& toOut)
{
    // toOut: picture pixels -> output pixels (pixel centres at .5).
    bool ok = false;
    const QTransform inv = toOut.inverted(&ok);
    if (!ok)
        return img;
    const int W = img.width(), H = img.height();
    QImage out(W, H, QImage::Format_RGBA64_Premultiplied);
    rows(H, [&](int y) {
        QRgba64* o = reinterpret_cast<QRgba64*>(out.scanLine(y));
        for (int x = 0; x < W; ++x) {
            const double X = x + 0.5, Y = y + 0.5;
            const double w = inv.m13() * X + inv.m23() * Y + inv.m33();
            if (w <= 1e-9) {
                o[x] = qRgba64(0, 0, 0, 0);
                continue;
            }
            const double sx = (inv.m11() * X + inv.m21() * Y + inv.m31()) / w - 0.5;
            const double sy = (inv.m12() * X + inv.m22() * Y + inv.m32()) / w - 0.5;
            if (sx < -1 || sy < -1 || sx > W || sy > H) {
                o[x] = qRgba64(0, 0, 0, 0);
                continue;
            }
            // Catmull-Rom keeps the picture crisp; the outermost pixel fades out.
            const int ix = int(std::floor(sx)), iy = int(std::floor(sy));
            const double tx = sx - ix, ty = sy - iy;
            auto cr = [](double t, double* k) {
                k[0] = ((-t + 2) * t - 1) * t / 2;
                k[1] = ((3 * t - 5) * t * t + 2) / 2;
                k[2] = ((-3 * t + 4) * t + 1) * t / 2;
                k[3] = (t - 1) * t * t / 2;
            };
            double kx[4], ky[4], acc[4] = {};
            cr(tx, kx);
            cr(ty, ky);
            for (int j = 0; j < 4; ++j) {
                const QRgba64* s = reinterpret_cast<const QRgba64*>(img.constScanLine(std::clamp(iy - 1 + j, 0, H - 1)));
                for (int i = 0; i < 4; ++i) {
                    const QRgba64 q = s[std::clamp(ix - 1 + i, 0, W - 1)];
                    const double k = kx[i] * ky[j];
                    acc[0] += k * q.red();
                    acc[1] += k * q.green();
                    acc[2] += k * q.blue();
                    acc[3] += k * q.alpha();
                }
            }
            const double edge = std::clamp(std::min({sx + 1, sy + 1, W - sx, H - sy}), 0.0, 1.0);
            const double a = std::clamp(acc[3], 0.0, 65535.0) * edge;
            auto c = [&](double v) { return c16(std::clamp(v * edge, 0.0, a)); };
            o[x] = qRgba64(c(acc[0]), c(acc[1]), c(acc[2]), c16(a));
        }
    });
    return out;
}

// ---------------------------------------------------------------- a small cache
struct Entry {
    qint64 src;
    QByteArray key;
    QImage out;
};
QMutex s_mutex;
std::vector<Entry> s_entries;

quint64 fingerprint(const QImage& img)
{
    quint64 h = 1469598103934665603ull;
    auto add = [&h](quint64 v) { h = (h ^ v) * 1099511628211ull; };
    add(quint64(img.width()));
    add(quint64(img.height()));
    add(quint64(img.depth()));
    const qsizetype n = qsizetype(img.width()) * img.depth() / 8;
    const int step = std::max(1, img.height() / 97);
    for (int y = 0; y < img.height(); y += step) {
        const uchar* s = img.constScanLine(y);
        for (qsizetype x = (y * 7) % 13; x < n; x += 53)
            add(s[x]);
    }
    return h;
}
struct Clean {
    quint64 key;
    QImage img;
};
std::vector<Clean> s_clean;

QImage cleanFor(const QImage& src)
{
    const quint64 k = fingerprint(src);
    QMutexLocker lock(&s_mutex);
    for (const Clean& c : s_clean)
        if (c.key == k)
            return c.img;
    return {};
}

QImage toDeep(const QImage& img) { return img.convertToFormat(QImage::Format_RGBA64_Premultiplied); }

} // namespace

bool needsPrep(const QJsonObject& p)
{
    return num(p, "denoise") > 0 || !p.value("spots").toArray().isEmpty() || hasFringe(p) || hasTransform(p);
}

QJsonObject afterPrep(const QJsonObject& p)
{
    if (!needsPrep(p))
        return p;
    QJsonObject o;
    for (auto it = p.begin(); it != p.end(); ++it)
        if (!prepKey(it.key()))
            o.insert(it.key(), it.value());
    return o;
}

void clearPrepCache()
{
    QMutexLocker lock(&s_mutex);
    s_entries.clear();
    s_clean.clear();
}

void setDenoised(const QImage& src, const QImage& clean)
{
    const quint64 k = fingerprint(src);
    QMutexLocker lock(&s_mutex);
    s_entries.clear();
    s_clean.erase(std::remove_if(s_clean.begin(), s_clean.end(), [k](const Clean& c) { return c.key == k; }), s_clean.end());
    if (s_clean.size() >= 6)
        s_clean.erase(s_clean.begin());
    if (!clean.isNull())
        s_clean.push_back({k, clean});
}

bool hasDenoised(const QImage& src) { return !cleanFor(src).isNull(); }

QImage prepare(const QImage& src, const QJsonObject& p, double scale, QPoint offset, QSize docSize)
{
    if (src.isNull() || !needsPrep(p))
        return src;
    if (docSize.isEmpty())
        docSize = src.size();
    const QByteArray key = keyOf(p) + QByteArray::number(scale) + ',' + QByteArray::number(offset.x()) + ',' + QByteArray::number(offset.y());
    {
        QMutexLocker lock(&s_mutex);
        for (const Entry& e : s_entries)
            if (e.src == src.cacheKey() && e.key == key)
                return e.out;
    }
    QImage img = toDeep(src);
    // 1. Noise, before anything moves or copies it.
    const double dn = num(p, "denoise") / 100.0;
    if (dn > 0) {
        QImage clean = cleanFor(src);
        if (!clean.isNull() && clean.size() == img.size()) {
            clean = toDeep(clean);
            img.bits();
            rows(img.height(), [&](int y) {
                QRgba64* o = reinterpret_cast<QRgba64*>(img.scanLine(y));
                const QRgba64* c = reinterpret_cast<const QRgba64*>(clean.constScanLine(y));
                for (int x = 0; x < img.width(); ++x) {
                    auto m = [&](quint16 a, quint16 b) { return c16(a + (double(b) - a) * dn); };
                    o[x] = qRgba64(m(o[x].red(), c[x].red()), m(o[x].green(), c[x].green()), m(o[x].blue(), c[x].blue()), o[x].alpha());
                }
            });
        } else {
            img = denoiseClassic(img, dn, scale);
        }
    }
    // 2. The lens.
    if (hasLens(p)) {
        QJsonObject lens;
        for (auto it = p.begin(); it != p.end(); ++it)
            if (lensKey(it.key()) && it.key() != "lensVignette")
                lens.insert(it.key(), it.value());
        img = toDeep(develop(img, lens, scale, offset, docSize));
    }
    if (hasFringe(p))
        defringe(img, p, scale);
    // 3. Spots, one after another so that a later one may copy from a repaired place.
    for (const QJsonValue& v : p.value("spots").toArray()) {
        const QJsonObject s = v.toObject();
        auto pt = [&](const char* kx, const char* ky) {
            return QPointF((num(s, kx) * docSize.width() - offset.x()) * scale - 0.5, (num(s, ky) * docSize.height() - offset.y()) * scale - 0.5);
        };
        healSpot(img, pt("x", "y"), pt("sx", "sy"), num(s, "r") * docSize.width() * scale, s.value("type").toString() != "clone",
                 num(s, "feather", 50) / 100.0, num(s, "opacity", 100) / 100.0);
    }
    // 4. Straightening.
    if (hasTransform(p)) {
        const QTransform t = transformFor(p, docSize);
        QTransform toDoc; // buffer pixels -> document pixels
        toDoc.scale(1 / scale, 1 / scale);
        toDoc *= QTransform::fromTranslate(offset.x(), offset.y());
        img = warp(img, toDoc * t * toDoc.inverted());
    }
    if (num(p, "lensVignette") != 0)
        img = develop(img, QJsonObject{{"lensVignette", num(p, "lensVignette")}}, scale, offset, docSize);
    const QImage out = img.convertToFormat(src.format());
    QMutexLocker lock(&s_mutex);
    if (s_entries.size() >= 3)
        s_entries.erase(s_entries.begin());
    s_entries.push_back({src.cacheKey(), key, out});
    return out;
}

// ---------------------------------------------------------------- spot helpers
QPointF findSpotSource(const QImage& picture, QPointF spot, double r, const QJsonArray& spots)
{
    const int W = picture.width(), H = picture.height();
    // Work at a size where the spot is small: the search looks at the rim, not at fine detail.
    const double R0 = r * W, k = std::min(1.0, 14.0 / std::max(1.0, R0));
    const QImage im = (k < 1 ? picture.scaled(std::max(8, int(W * k)), std::max(8, int(H * k)), Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : picture)
                          .convertToFormat(QImage::Format_RGB32);
    const int w = im.width(), h = im.height();
    const double R = std::max(1.5, r * w);
    const QPointF c(spot.x() * w, spot.y() * h);
    auto px = [&](double x, double y) {
        return reinterpret_cast<const QRgb*>(im.constScanLine(std::clamp(int(y), 0, h - 1)))[std::clamp(int(x), 0, w - 1)];
    };
    const int n = 40;
    auto ring = [&](QPointF o, double rr, std::vector<std::array<double, 3>>& v) {
        v.clear();
        for (int i = 0; i < n; ++i) {
            const double a = 2 * kPi * i / n;
            const QRgb q = px(o.x() + rr * std::cos(a), o.y() + rr * std::sin(a));
            v.push_back({double(qRed(q)), double(qGreen(q)), double(qBlue(q))});
        }
    };
    std::vector<std::array<double, 3>> t1, t2, a, b, in;
    ring(c, R * 1.12, t1);
    ring(c, R * 1.5, t2);
    double best = 1e18;
    QPointF out(std::clamp(spot.x() + 2.5 * r, 0.0, 1.0), spot.y());
    for (double dist = 2.1; dist <= 9; dist *= 1.25)
        for (int i = 0; i < 24; ++i) {
            const double ang = 2 * kPi * i / 24;
            const QPointF q(c.x() + dist * R * std::cos(ang), c.y() + dist * R * std::sin(ang));
            if (q.x() < R * 1.2 || q.y() < R * 1.2 || q.x() > w - R * 1.2 || q.y() > h - R * 1.2)
                continue;
            bool clash = false;
            for (const QJsonValue& sv : spots) {
                const QJsonObject s = sv.toObject();
                const QPointF o(num(s, "x") * w, num(s, "y") * h);
                clash = clash || std::hypot(o.x() - q.x(), o.y() - q.y()) < R + num(s, "r") * w;
            }
            if (clash)
                continue;
            ring(q, R * 1.12, a);
            ring(q, R * 1.5, b);
            double e = 0, sum[3] = {};
            for (int j = 0; j < n; ++j)
                for (int m = 0; m < 3; ++m) {
                    const double d1 = a[size_t(j)][size_t(m)] - t1[size_t(j)][size_t(m)], d2 = b[size_t(j)][size_t(m)] - t2[size_t(j)][size_t(m)];
                    e += d1 * d1 + d2 * d2;
                    sum[m] += d1 + d2;
                }
            // A plain colour difference is healed away, so it counts for little.
            for (double s : sum)
                e -= 0.8 * s * s / (2 * n);
            // Something odd in the middle of the source (another spot) shows against its own rim.
            ring(q, R * 0.5, in);
            double mi[3] = {}, mo[3] = {};
            for (int j = 0; j < n; ++j)
                for (int m = 0; m < 3; ++m) {
                    mi[m] += in[size_t(j)][size_t(m)] / n;
                    mo[m] += a[size_t(j)][size_t(m)] / n;
                }
            for (int m = 0; m < 3; ++m)
                e += n * (mi[m] - mo[m]) * (mi[m] - mo[m]);
            e *= 1 + dist * 0.03;
            if (e < best) {
                best = e;
                out = QPointF(q.x() / w, q.y() / h);
            }
        }
    return out;
}

QImage visualizeSpots(const QImage& picture, double threshold)
{
    const QImage g = picture.convertToFormat(QImage::Format_Grayscale8);
    const int W = g.width(), H = g.height();
    if (W < 3 || H < 3)
        return g;
    // Difference from a wide average: a summed-area table gives any window in constant time.
    std::vector<double> sat(size_t(W + 1) * (H + 1), 0);
    for (int y = 0; y < H; ++y) {
        const uchar* s = g.constScanLine(y);
        double run = 0;
        for (int x = 0; x < W; ++x) {
            run += s[x];
            sat[size_t(y + 1) * (W + 1) + x + 1] = sat[size_t(y) * (W + 1) + x + 1] + run;
        }
    }
    const int r = std::max(8, std::max(W, H) / 60);
    const double gain = 8 + (1 - std::clamp(threshold, 0.0, 1.0)) * 40;
    QImage out(W, H, QImage::Format_Grayscale8);
    rows(H, [&](int y) {
        const uchar* s = g.constScanLine(y);
        uchar* o = out.scanLine(y);
        const int y0 = std::max(0, y - r), y1 = std::min(H, y + r + 1);
        for (int x = 0; x < W; ++x) {
            const int x0 = std::max(0, x - r), x1 = std::min(W, x + r + 1);
            const double m = (sat[size_t(y1) * (W + 1) + x1] - sat[size_t(y0) * (W + 1) + x1] - sat[size_t(y1) * (W + 1) + x0]
                              + sat[size_t(y0) * (W + 1) + x0]) / (double(x1 - x0) * (y1 - y0));
            o[x] = uchar(std::clamp(std::fabs(s[x] - m) * gain, 0.0, 255.0));
        }
    });
    return out;
}

// ---------------------------------------------------------------- noise
QImage denoiseClassic(const QImage& srcIn, double amount, double scale)
{
    if (amount <= 0 || srcIn.isNull())
        return srcIn;
    const QImage src = toDeep(srcIn);
    const int W = src.width(), H = src.height();
    const size_t N = size_t(W) * H;
    std::vector<float> pl[3];
    for (auto& v : pl)
        v.resize(N);
    rows(H, [&](int y) {
        const QRgba64* s = reinterpret_cast<const QRgba64*>(src.constScanLine(y));
        for (int x = 0; x < W; ++x) {
            const size_t i = size_t(y) * W + x;
            const float r = s[x].red() / 65535.f, g = s[x].green() / 65535.f, b = s[x].blue() / 65535.f;
            pl[0][i] = 0.299f * r + 0.587f * g + 0.114f * b;
            pl[1][i] = b - pl[0][i];
            pl[2][i] = r - pl[0][i];
        }
    });
    // Wavelet shrinkage: split each plane into detail sizes, drop detail no stronger than the noise.
    static const float share[5] = {0.889f, 0.2f, 0.086f, 0.041f, 0.02f};
    // In a preview the finest details are already averaged away.
    const double shrink = std::clamp(scale, 0.05, 1.0);
    for (int c = 0; c < 3; ++c) {
        std::vector<float> cur = pl[c], out(N, 0.f), low(N), tmp(N);
        float sigma = 0;
        const int levels = c == 0 ? 4 : 5;
        for (int l = 0; l < levels; ++l) {
            const int st = 1 << l;
            static const float k[5] = {1 / 16.f, 4 / 16.f, 6 / 16.f, 4 / 16.f, 1 / 16.f};
            auto mirror = [](int v, int n) {
                if (n == 1)
                    return 0;
                while (v < 0 || v >= n)
                    v = v < 0 ? -v : 2 * n - 2 - v;
                return v;
            };
            rows(H, [&](int y) {
                const float* s = cur.data() + size_t(y) * W;
                float* d = tmp.data() + size_t(y) * W;
                for (int x = 0; x < W; ++x) {
                    float a = 0;
                    for (int j = -2; j <= 2; ++j)
                        a += k[j + 2] * s[mirror(x + j * st, W)];
                    d[x] = a;
                }
            });
            rows(H, [&](int y) {
                const float* q[5];
                for (int j = -2; j <= 2; ++j)
                    q[j + 2] = tmp.data() + size_t(mirror(y + j * st, H)) * W;
                float* d = low.data() + size_t(y) * W;
                for (int x = 0; x < W; ++x)
                    d[x] = k[0] * q[0][x] + k[1] * q[1][x] + k[2] * q[2][x] + k[3] * q[3][x] + k[4] * q[4][x];
            });
            if (l == 0) {
                // The noise level: the typical size of the finest detail, which is mostly noise.
                std::vector<float> smp;
                const size_t step = std::max<size_t>(1, N / 40000);
                for (size_t i = 0; i < N; i += step)
                    smp.push_back(std::fabs(cur[i] - low[i]));
                std::nth_element(smp.begin(), smp.begin() + long(smp.size() / 2), smp.end());
                sigma = smp[smp.size() / 2] / 0.6745f / share[0];
            }
            const float thr = float(amount * (c == 0 ? 2.6 : 4.5) * sigma * share[l] * (0.5 + 0.5 * shrink));
            rows(H, [&](int y) {
                for (size_t i = size_t(y) * W, e = i + W; i < e; ++i) {
                    const float d = cur[i] - low[i], a = std::fabs(d);
                    // Garrote shrinkage: small detail goes, strong detail stays untouched.
                    out[i] += a <= thr ? 0.f : d - thr * thr / d;
                }
            });
            cur.swap(low);
        }
        rows(H, [&](int y) {
            for (size_t i = size_t(y) * W, e = i + W; i < e; ++i)
                pl[c][i] = out[i] + cur[i];
        });
    }
    QImage res(W, H, QImage::Format_RGBA64_Premultiplied);
    rows(H, [&](int y) {
        const QRgba64* s = reinterpret_cast<const QRgba64*>(src.constScanLine(y));
        QRgba64* o = reinterpret_cast<QRgba64*>(res.scanLine(y));
        for (int x = 0; x < W; ++x) {
            const size_t i = size_t(y) * W + x;
            const float L = pl[0][i], b = pl[1][i] + L, r = pl[2][i] + L, g = (L - 0.299f * r - 0.114f * b) / 0.587f;
            const double a = s[x].alpha();
            auto q = [&](float v) { return c16(std::clamp(double(v) * 65535.0, 0.0, a)); };
            o[x] = qRgba64(q(r), q(g), q(b), s[x].alpha());
        }
    });
    return res.convertToFormat(srcIn.format());
}

// ---------------------------------------------------------------- straight lines
std::vector<QLineF> findLines(const QImage& picture)
{
    std::vector<QLineF> out;
    if (picture.width() < 16 || picture.height() < 16)
        return out;
    const double k = std::min(1.0, 1200.0 / std::max(picture.width(), picture.height()));
    const QImage g = (k < 1 ? picture.scaled(int(picture.width() * k), int(picture.height() * k), Qt::KeepAspectRatio, Qt::SmoothTransformation) : picture)
                         .convertToFormat(QImage::Format_Grayscale8);
    const int W = g.width(), H = g.height();
    std::vector<float> mag(size_t(W) * H, 0.f), ang(size_t(W) * H, 0.f);
    rows(H, [&](int y) {
        if (y < 1 || y >= H - 1)
            return;
        const uchar *a = g.constScanLine(y - 1), *b = g.constScanLine(y), *c = g.constScanLine(y + 1);
        for (int x = 1; x < W - 1; ++x) {
            const float gx = (a[x + 1] + 2 * b[x + 1] + c[x + 1] - a[x - 1] - 2 * b[x - 1] - c[x - 1]) / 8.f;
            const float gy = (c[x - 1] + 2 * c[x] + c[x + 1] - a[x - 1] - 2 * a[x] - a[x + 1]) / 8.f;
            mag[size_t(y) * W + x] = std::hypot(gx, gy);
            ang[size_t(y) * W + x] = std::atan2(gy, gx);
        }
    });
    const float thr = 5.f;
    std::vector<int> order;
    for (int i = 0; i < W * H; ++i)
        if (mag[size_t(i)] > thr)
            order.push_back(i);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return mag[size_t(a)] > mag[size_t(b)]; });
    std::vector<uchar> used(size_t(W) * H, 0);
    std::vector<int> reg;
    const double minLen = std::max(W, H) * 0.035;
    for (int seed : order) {
        if (used[size_t(seed)])
            continue;
        // Grow a region of neighbouring pixels whose edges point the same way.
        reg.assign(1, seed);
        used[size_t(seed)] = 1;
        double sx = std::cos(ang[size_t(seed)]), sy = std::sin(ang[size_t(seed)]);
        for (size_t q = 0; q < reg.size(); ++q) {
            const int px = reg[q] % W, py = reg[q] / W;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = px + dx, ny = py + dy;
                    if (nx < 1 || ny < 1 || nx >= W - 1 || ny >= H - 1)
                        continue;
                    const size_t i = size_t(ny) * W + nx;
                    if (used[i] || mag[i] <= thr)
                        continue;
                    const double cx = std::cos(ang[i]), cy = std::sin(ang[i]), len = std::hypot(sx, sy);
                    if ((cx * sx + cy * sy) / len < 0.94)
                        continue;
                    used[i] = 1;
                    sx += cx;
                    sy += cy;
                    reg.push_back(int(i));
                }
        }
        if (reg.size() < 20)
            continue;
        double m = 0, mx = 0, my = 0, xx = 0, yy = 0, xy = 0;
        for (int i : reg) {
            const double w = mag[size_t(i)];
            m += w;
            mx += w * (i % W);
            my += w * (i / W);
        }
        mx /= m;
        my /= m;
        for (int i : reg) {
            const double w = mag[size_t(i)], dx = i % W - mx, dy = i / W - my;
            xx += w * dx * dx;
            yy += w * dy * dy;
            xy += w * dx * dy;
        }
        const double th = 0.5 * std::atan2(2 * xy, xx - yy), ux = std::cos(th), uy = std::sin(th);
        double lo = 0, hi = 0, side = 0;
        for (int i : reg) {
            const double dx = i % W - mx, dy = i / W - my, t = dx * ux + dy * uy, s = -dx * uy + dy * ux;
            lo = std::min(lo, t);
            hi = std::max(hi, t);
            side += mag[size_t(i)] * s * s;
        }
        side = std::sqrt(side / m);
        const double len = hi - lo;
        if (len < minLen || side > 1.6 || side > len * 0.05 || double(reg.size()) < len * 0.7)
            continue;
        out.push_back(QLineF((mx + lo * ux + 0.5) / k, (my + lo * uy + 0.5) / k, (mx + hi * ux + 0.5) / k, (my + hi * uy + 0.5) / k));
    }
    return out;
}

namespace {

using M3 = std::array<double, 9>; // row major, column vectors
M3 mul(const M3& a, const M3& b)
{
    M3 o{};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            for (int k = 0; k < 3; ++k)
                o[size_t(r * 3 + c)] += a[size_t(r * 3 + k)] * b[size_t(k * 3 + c)];
    return o;
}
bool map(const M3& m, double x, double y, double* X, double* Y)
{
    const double w = m[6] * x + m[7] * y + m[8];
    if (w < 1e-4)
        return false;
    *X = (m[0] * x + m[1] * y + m[2]) / w;
    *Y = (m[3] * x + m[4] * y + m[5]) / w;
    return true;
}
// The view of a camera with focal length f that is turned by these angles.
M3 turned(double roll, double pitch, double yaw, double f)
{
    const double cr = std::cos(roll), sr = std::sin(roll), cp = std::cos(pitch), sp = std::sin(pitch), cy = std::cos(yaw), sy = std::sin(yaw);
    const M3 Rz{cr, -sr, 0, sr, cr, 0, 0, 0, 1}, Rx{1, 0, 0, 0, cp, -sp, 0, sp, cp}, Ry{cy, 0, sy, 0, 1, 0, -sy, 0, cy};
    const M3 K{f, 0, 0, 0, f, 0, 0, 0, 1}, Ki{1 / f, 0, 0, 0, 1 / f, 0, 0, 0, 1};
    return mul(K, mul(mul(Ry, mul(Rx, Rz)), Ki));
}
// Keeps the middle of the picture in the middle and about as large as it was.
M3 centred(const M3& h)
{
    double x = 0, y = 0;
    if (!map(h, 0, 0, &x, &y))
        return h;
    const double e = 1e-3;
    double ax = 0, ay = 0, bx = 0, by = 0;
    map(h, e, 0, &ax, &ay);
    map(h, 0, e, &bx, &by);
    const double det = std::fabs(((ax - x) * (by - y) - (ay - y) * (bx - x)) / (e * e));
    const double s = det > 1e-9 ? 1 / std::sqrt(det) : 1;
    return mul(M3{s, 0, -s * x, 0, s, -s * y, 0, 0, 1}, h);
}

} // namespace

QJsonArray solveUpright(const QString& mode, const std::vector<QLineF>& lines, QSize size, double focal)
{
    const double cx = size.width() / 2.0, cy = size.height() / 2.0, U = std::hypot(cx, cy);
    struct Seg { double x0, y0, x1, y1, w; bool vertical; };
    std::vector<Seg> segs;
    const bool guided = mode == "guided";
    for (const QLineF& l : lines) {
        const double dx = l.dx() / U, dy = l.dy() / U, len = std::hypot(dx, dy);
        if (len < 1e-3)
            continue;
        const double a = std::atan2(std::fabs(dy), std::fabs(dx)) * 180 / kPi; // 90 = upright
        // Neither upright nor level: a roof, a road... of no use.
        if (!guided && a > 35 && a < 55)
            continue;
        segs.push_back({(l.x1() - cx) / U, (l.y1() - cy) / U, (l.x2() - cx) / U, (l.y2() - cy) / U, guided ? 1.0 : len, a >= 45});
    }
    double wv = 0, wh = 0;
    for (const Seg& s : segs)
        (s.vertical ? wv : wh) += s.w;
    const double need = guided ? 0.5 : 0.25;
    const bool wantV = mode != "level" && wv >= need;
    const bool wantH = (mode == "full" || mode == "auto" || guided) && wh >= need && (!guided || wh > 1.5);
    if (wv + wh < need)
        return {};
    double tol = guided ? 0.2 : 0.012; // radians: lines further off than a few of these hardly count
    const double f = focal > 0.2 ? std::clamp(focal, 0.5, 6.0) : 1.4;
    // skew levels what a turn alone can't: pictures that were cropped, or taken with an unknown lens.
    struct Sol { double roll = 0, pitch = 0, yaw = 0, skew = 0; };
    auto view = [f](const Sol& s) { return mul(M3{1, 0, 0, s.skew, 1, 0, 0, 0, 1}, turned(s.roll, s.pitch, s.yaw, f)); };
    auto cost = [&](const Sol& s, bool useV, bool useH, bool* bad = nullptr) {
        const M3 h = view(s);
        double c = 0;
        for (const Seg& g : segs) {
            if (g.vertical ? !useV : !useH)
                continue;
            double a, b, p, q;
            if (!map(h, g.x0, g.y0, &a, &b) || !map(h, g.x1, g.y1, &p, &q)) {
                if (bad)
                    *bad = true;
                c += g.w * 2;
                continue;
            }
            double e = g.vertical ? std::atan2(p - a, q - b) : std::atan2(q - b, p - a);
            if (e > kPi / 2) e -= kPi;
            if (e < -kPi / 2) e += kPi;
            c += g.w * e * e / (e * e + tol * tol);
        }
        // A light pull toward small turns, so that a few stray lines don't tip the picture over.
        return c + (guided ? 1e-5 : 0.004) * (wv + wh) * (s.pitch * s.pitch + s.yaw * s.yaw + s.roll * s.roll) * 10
               + (guided ? 1e-5 : 0.02) * (wv + wh) * s.skew * s.skew;
    };
    // Pattern search over the chosen angles, from several starts: small, robust, no derivatives needed.
    auto fit = [&](Sol s, std::vector<double Sol::*> vars, bool useV, bool useH) {
        double best = cost(s, useV, useH);
        for (double step = 0.06; step > 2e-5;) {
            bool better = false;
            for (auto v : vars)
                for (int sg : {-1, 1}) {
                    Sol t = s;
                    t.*v += sg * step;
                    const double c = cost(t, useV, useH);
                    if (c < best - 1e-12) {
                        best = c;
                        s = t;
                        better = true;
                    }
                }
            if (!better)
                step *= 0.5;
        }
        return std::pair<Sol, double>(s, best);
    };
    const double d = kPi / 180;
    Sol sol;
    if (!wantV) {
        // Level: turn only. Uses both kinds of lines.
        double best = 1e18;
        Sol b = sol;
        for (double r = -14; r <= 14; r += 1) {
            Sol s = sol;
            s.roll = r * d;
            const auto [t, c] = fit(s, {&Sol::roll}, wv >= need / 2, wh >= need / 2);
            if (c < best) {
                best = c;
                b = t;
            }
        }
        sol = b;
    } else {
        double best = 1e18;
        Sol b = sol;
        for (double p = -32; p <= 32; p += 8)
            for (double r = -12; r <= 12; r += 4) {
                Sol s = sol;
                s.pitch = p * d;
                s.roll = r * d;
                // Quick look first; only promising starts are refined.
                const auto [t, c] = fit(s, {&Sol::roll, &Sol::pitch}, true, false);
                if (c < best) {
                    best = c;
                    b = t;
                }
            }
        sol = b;
    }
    if (wantH) {
        double best = 1e18;
        Sol b = sol;
        for (double y = -36; y <= 36; y += 6) {
            Sol s = sol;
            s.yaw = y * d;
            // First let lines count that are still well off (the focal length is only a guess here).
            tol = guided ? 0.2 : 0.07;
            const auto [t, c] = fit(s, {&Sol::yaw, &Sol::skew}, false, true);
            if (c < best) {
                best = c;
                b = t;
            }
        }
        const std::vector<double Sol::*> turns{&Sol::roll, &Sol::pitch, &Sol::yaw, &Sol::skew};
        // Then together, asking for more precision each round.
        for (double t : {0.07, 0.03, 0.012}) {
            tol = guided ? 0.2 : t;
            b = fit(b, turns, wantV, true).first;
        }
        if (mode == "auto") {
            // Auto turns a wall to face you only when most level lines agree and the turn is modest.
            double agree = 0;
            const M3 h = view(b);
            for (const Seg& g : segs) {
                double a1, b1, p1, q1;
                if (!g.vertical && map(h, g.x0, g.y0, &a1, &b1) && map(h, g.x1, g.y1, &p1, &q1)
                    && std::fabs(std::atan2(q1 - b1, std::fabs(p1 - a1))) < 0.02)
                    agree += g.w;
            }
            if (agree > 0.55 * wh && std::fabs(b.yaw) < 18 * d)
                sol = b;
        } else {
            sol = b;
        }
    }
    if (mode == "auto") {
        // A fully corrected building looks top-heavy; Auto stops a little short of that.
        sol.pitch *= 0.85;
        sol.yaw *= 0.85;
        sol.skew *= 0.85;
    }
    const M3 h = centred(view(sol));
    QJsonArray a;
    for (double v : h)
        a.append(v);
    return a;
}

QTransform transformFor(const QJsonObject& p, QSize docSize)
{
    const double cx = docSize.width() / 2.0, cy = docSize.height() / 2.0, U = std::max(1.0, std::hypot(cx, cy));
    M3 h{1, 0, 0, 0, 1, 0, 0, 0, 1};
    const QJsonArray up = p.value("upright").toArray();
    if (up.size() == 9)
        for (int i = 0; i < 9; ++i)
            h[size_t(i)] = up.at(i).toDouble();
    const double d = kPi / 180;
    const double tv = num(p, "tVertical") / 100.0 * 35 * d, th = num(p, "tHorizontal") / 100.0 * 35 * d;
    if (tv != 0 || th != 0)
        h = mul(centred(turned(0, tv, th, 1.4)), h);
    const double ro = num(p, "tRotate") * d;
    const double asp = std::pow(2.0, num(p, "tAspect") / 100.0), sc = num(p, "tScale", 100) / 100.0;
    const M3 A{sc * std::sqrt(asp), 0, num(p, "tOffsetX") / 100.0 * docSize.width() / U, 0, sc / std::sqrt(asp),
               num(p, "tOffsetY") / 100.0 * docSize.height() / U, 0, 0, 1};
    h = mul(A, mul(M3{std::cos(ro), -std::sin(ro), 0, std::sin(ro), std::cos(ro), 0, 0, 0, 1}, h));
    // Fill the frame: zoom in just enough that no empty corner shows.
    auto toQt = [&](double z) {
        // QTransform uses row vectors: its rows are our columns.
        const M3 T{1 / U, 0, -cx / U, 0, 1 / U, -cy / U, 0, 0, 1}, Ti{U, 0, cx, 0, U, cy, 0, 0, 1};
        const M3 m = mul(Ti, mul(M3{z, 0, 0, 0, z, 0, 0, 0, 1}, mul(h, T)));
        return QTransform(m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8]);
    };
    if (p.value("tFill").toDouble(1) == 0)
        return toQt(1);
    auto covers = [&](double z) {
        bool ok = false;
        const QTransform inv = toQt(z).inverted(&ok);
        if (!ok)
            return false;
        const double W = docSize.width(), H = docSize.height();
        for (const QPointF& c : {QPointF(0, 0), QPointF(W, 0), QPointF(W, H), QPointF(0, H)}) {
            if (inv.m13() * c.x() + inv.m23() * c.y() + inv.m33() <= 1e-9)
                return false;
            const QPointF q = inv.map(c);
            if (q.x() < 0.5 || q.y() < 0.5 || q.x() > W - 0.5 || q.y() > H - 0.5)
                return false;
        }
        return true;
    };
    if (covers(1))
        return toQt(1);
    double lo = 1, hi = 1.1;
    while (hi < 8 && !covers(hi))
        hi *= 1.3;
    if (hi >= 8)
        return toQt(1); // the picture's middle itself is outside the frame
    for (int i = 0; i < 24; ++i) {
        const double m = (lo + hi) / 2;
        (covers(m) ? hi : lo) = m;
    }
    return toQt(hi);
}

} // namespace CameraRaw
