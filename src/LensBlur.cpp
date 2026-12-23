#include "LensBlur.h"

#include "FilterUtil.h"
#include "Matting.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QMutex>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

namespace LensBlur {

namespace {

using Filters::util::FImg;
using Filters::util::kPi;

double num(const QJsonObject& p, const char* k, double def) { return p.value(k).toDouble(def); }

template <class F> void rows(int h, F fn)
{
    std::vector<int> ys(static_cast<size_t>(std::max(0, h)));
    std::iota(ys.begin(), ys.end(), 0);
    QtConcurrent::blockingMap(ys, [&fn](int y) { fn(y); });
}

// r, g, b, a, how much of the pixel is in this layer, how much is nearer.
constexpr int kCh = 6;
struct Plane {
    int w = 0, h = 0;
    std::vector<float> d;
    Plane(int W, int H) : w(W), h(H), d(size_t(W) * H * kCh, 0.f) {}
    float* row(int y) { return d.data() + size_t(y) * w * kCh; }
    const float* row(int y) const { return d.data() + size_t(y) * w * kCh; }
};

// The iris: for each row j, how far it reaches left and right (in units of the radius).
struct Iris {
    int blades = 0;
    double curve = 0, angle = 0;
    void span(double y, double* l, double* r) const
    {
        const double c = std::sqrt(std::max(0.0, 1 - y * y));
        *l = -c;
        *r = c;
        if (blades < 3)
            return;
        // A polygon in the circle: cut the row with every side.
        double a = -2, b = 2;
        const double in = std::cos(kPi / blades);
        for (int i = 0; i < blades; ++i) {
            const double t = angle + 2 * kPi * (i + 0.5) / blades, nx = std::cos(t), ny = std::sin(t);
            const double rest = in - ny * y; // nx * x <= rest
            if (std::fabs(nx) < 1e-9) {
                if (rest < 0)
                    a = 1, b = -1;
            } else if (nx > 0) {
                b = std::min(b, rest / nx);
            } else {
                a = std::max(a, rest / nx);
            }
        }
        // Rounded blades: part way back to the circle.
        if (a > b)
            a = b = 0;
        *l += (a - *l) * (1 - curve);
        *r += (b - *r) * (1 - curve);
    }
};

// Average over the iris of radius r (pixels). Rows outside the picture repeat its border.
Plane irisBlur(const Plane& in, double r, const Iris& iris)
{
    if (r < 0.5)
        return in;
    Plane out(in.w, in.h);
    const int R = int(std::ceil(r)), W = in.w;
    std::vector<double> L(static_cast<size_t>(2 * R + 1)), H(L.size());
    double area = 0;
    for (int j = -R; j <= R; ++j) {
        const double y = std::clamp(j / r, -1.0, 1.0);
        double a = 0, b = 0;
        iris.span(y, &a, &b);
        a *= r;
        b *= r;
        // Every row counts at least a pixel in the middle rows; the rim fades.
        const double k = std::clamp(r + 0.5 - std::abs(j), 0.0, 1.0);
        L[size_t(j + R)] = a - 0.5 * k;
        H[size_t(j + R)] = b + 0.5 * k;
        area += H[size_t(j + R)] - L[size_t(j + R)];
    }
    const float inv = float(1 / std::max(area, 1e-6));
    const int band = 48, bands = (in.h + band - 1) / band;
    rows(bands, [&](int bi) {
        const int y0 = bi * band, y1 = std::min(in.h, y0 + band), top = y0 - R, n = y1 - y0 + 2 * R;
        const int pad = R + 2, stride = W + 2 * pad + 1;
        // Running sums along each row, with the border repeated on both sides.
        std::vector<float> sum(size_t(n) * stride * kCh);
        for (int i = 0; i < n; ++i) {
            const float* s = in.row(std::clamp(top + i, 0, in.h - 1));
            float* o = sum.data() + size_t(i) * stride * kCh;
            double acc[kCh] = {};
            for (int c = 0; c < kCh; ++c)
                o[c] = 0;
            for (int x = 0; x < stride - 1; ++x) {
                const float* q = s + size_t(std::clamp(x - pad, 0, W - 1)) * kCh;
                for (int c = 0; c < kCh; ++c)
                    o[size_t(x + 1) * kCh + c] = float(acc[c] += q[c]);
            }
        }
        for (int y = y0; y < y1; ++y) {
            float* o = out.row(y);
            for (int j = -R; j <= R; ++j) {
                const double lo = L[size_t(j + R)] + 0.5 + pad, hi = H[size_t(j + R)] + 0.5 + pad;
                if (hi - lo <= 0)
                    continue;
                const int il = int(lo), ih = int(hi);
                const float fl = float(lo - il), fh = float(hi - ih);
                const float* s = sum.data() + size_t(y + j - top) * stride * kCh;
                const float *a = s + size_t(il) * kCh, *b = s + size_t(ih) * kCh;
                for (int i = 0; i < W * kCh; ++i)
                    o[i] += (b[i] + (b[i + kCh] - b[i]) * fh) - (a[i] + (a[i + kCh] - a[i]) * fl);
            }
            for (int i = 0; i < W * kCh; ++i)
                o[i] *= inv;
        }
    });
    return out;
}

Plane halve(const Plane& in)
{
    Plane o((in.w + 1) / 2, (in.h + 1) / 2);
    rows(o.h, [&](int y) {
        const float *a = in.row(y * 2), *b = in.row(std::min(y * 2 + 1, in.h - 1));
        float* d = o.row(y);
        for (int x = 0; x < o.w; ++x) {
            const int x0 = x * 2, x1 = std::min(x0 + 1, in.w - 1);
            for (int c = 0; c < kCh; ++c)
                d[x * kCh + c] = 0.25f * (a[x0 * kCh + c] + a[x1 * kCh + c] + b[x0 * kCh + c] + b[x1 * kCh + c]);
        }
    });
    return o;
}

// Guesses what is hidden behind the near things: the colours around them, spread inward. `known` 1 = keep.
void spreadInto(std::vector<float>& px, const std::vector<float>& known, int W, int H)
{
    struct Level { int w, h; std::vector<float> d; }; // colour * weight, weight
    std::vector<Level> lv;
    lv.push_back({W, H, std::vector<float>(size_t(W) * H * 5)});
    for (size_t i = 0; i < size_t(W) * H; ++i) {
        for (int c = 0; c < 4; ++c)
            lv[0].d[i * 5 + c] = px[i * 4 + c] * known[i];
        lv[0].d[i * 5 + 4] = known[i];
    }
    while (lv.back().w > 1 || lv.back().h > 1) {
        const int pw = lv.back().w, ph = lv.back().h;
        Level n{(pw + 1) / 2, (ph + 1) / 2, {}};
        n.d.assign(size_t(n.w) * n.h * 5, 0.f);
        const std::vector<float>& u = lv.back().d;
        rows(n.h, [&](int y) {
            for (int x = 0; x < n.w; ++x) {
                float* o = n.d.data() + (size_t(y) * n.w + x) * 5;
                for (int j = 0; j < 2; ++j)
                    for (int i = 0; i < 2; ++i) {
                        if (y * 2 + j >= ph || x * 2 + i >= pw)
                            continue;
                        const float* s = u.data() + (size_t(y * 2 + j) * pw + x * 2 + i) * 5;
                        for (int c = 0; c < 5; ++c)
                            o[c] += s[c];
                    }
                if (o[4] > 1) {
                    const float k = 1 / o[4];
                    for (int c = 0; c < 5; ++c)
                        o[c] *= k;
                }
            }
        });
        lv.push_back(std::move(n));
    }
    for (size_t l = lv.size() - 1; l-- > 0;) {
        Level& a = lv[l];
        const Level& b = lv[l + 1];
        rows(a.h, [&](int y) {
            const float fy = std::clamp((y + 0.5f) / 2 - 0.5f, 0.f, float(b.h - 1));
            const int y0 = int(fy), y1 = std::min(y0 + 1, b.h - 1);
            const float ty = fy - y0;
            for (int x = 0; x < a.w; ++x) {
                float* o = a.d.data() + (size_t(y) * a.w + x) * 5;
                if (o[4] >= 1)
                    continue;
                const float fx = std::clamp((x + 0.5f) / 2 - 0.5f, 0.f, float(b.w - 1));
                const int x0 = int(fx), x1 = std::min(x0 + 1, b.w - 1);
                const float tx = fx - x0, rest = 1 - o[4];
                for (int c = 0; c < 5; ++c) {
                    auto at = [&](int X, int Y) { return b.d[(size_t(Y) * b.w + X) * 5 + c]; };
                    o[c] += rest * ((at(x0, y0) * (1 - tx) + at(x1, y0) * tx) * (1 - ty) + (at(x0, y1) * (1 - tx) + at(x1, y1) * tx) * ty);
                }
            }
        });
    }
    for (size_t i = 0; i < size_t(W) * H; ++i)
        if (known[i] < 1 && lv[0].d[i * 5 + 4] > 1e-4f)
            for (int c = 0; c < 4; ++c)
                px[i * 4 + c] = lv[0].d[i * 5 + c] / lv[0].d[i * 5 + 4];
}

} // namespace

QString encodeDepth(const QImage& depth)
{
    QByteArray png;
    QBuffer b(&png);
    b.open(QIODevice::WriteOnly);
    depth.convertToFormat(QImage::Format_Grayscale8).save(&b, "PNG");
    return QString::fromLatin1(png.toBase64());
}

QImage decodeDepth(const QJsonObject& p)
{
    static QMutex mutex;
    static QByteArray lastKey;
    static QImage last;
    const QByteArray raw = p.value("depthPng").toString().toLatin1();
    if (raw.isEmpty())
        return {};
    const QByteArray key = QCryptographicHash::hash(raw, QCryptographicHash::Md5);
    QMutexLocker lock(&mutex);
    if (key != lastKey) {
        last = QImage::fromData(QByteArray::fromBase64(raw)).convertToFormat(QImage::Format_Grayscale8);
        lastKey = key;
    }
    return last;
}

QImage refineDepth(const QImage& depth, const QImage& picture)
{
    const QSize s = std::max(picture.width(), picture.height()) > 1600 ? picture.size().scaled(1600, 1600, Qt::KeepAspectRatio) : picture.size();
    const QImage pic = picture.size() == s ? picture : picture.scaled(s, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const QImage d = depth.scaled(s, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
    return Matting::guided(pic, d, std::max(3, std::max(s.width(), s.height()) / 100), 1e-4);
}

static void runPart(FImg& img, const QJsonObject& p, QPoint offset, QSize docSize, double scale);

void run(FImg& img, const QJsonObject& p, QPoint offset, QSize docSize, double scale)
{
    if (docSize.isEmpty())
        docSize = QSize(img.w, img.h);
    // Large pictures go in strips: the slices need a lot of memory.
    const int pad = int(std::ceil(2.2 * num(p, "radius", 15) * scale)) + 4;
    const int strip = std::max(256, int(5000000 / std::max(1, img.w)));
    if (img.h <= strip + 2 * pad) {
        runPart(img, p, offset, docSize, scale);
        return;
    }
    const FImg src = img;
    const size_t row = size_t(img.w) * 4;
    for (int y = 0; y < src.h; y += strip) {
        const int y1 = std::min(src.h, y + strip), top = std::max(0, y - pad), bottom = std::min(src.h, y1 + pad);
        FImg part;
        part.w = src.w;
        part.h = bottom - top;
        part.d.assign(src.d.begin() + std::ptrdiff_t(row * size_t(top)), src.d.begin() + std::ptrdiff_t(row * size_t(bottom)));
        runPart(part, p, QPoint(offset.x(), offset.y() + int(std::lround(top / scale))), docSize, scale);
        std::copy(part.d.begin() + std::ptrdiff_t(row * size_t(y - top)), part.d.begin() + std::ptrdiff_t(row * size_t(y1 - top)),
                  img.d.begin() + std::ptrdiff_t(row * size_t(y)));
    }
}

static void runPart(FImg& img, const QJsonObject& p, QPoint offset, QSize docSize, double scale)
{
    const int W = img.w, H = img.h;
    const double R = num(p, "radius", 15) * scale;
    if (W < 1 || H < 1 || R <= 0)
        return;
    const size_t N = size_t(W) * H;
    // ---- How far out of focus each pixel is: negative = behind the focus, positive = in front.
    std::vector<float> coc(N, float(-R));
    const QImage depth = p.value("source").toString() == "none" ? QImage() : decodeDepth(p);
    if (!depth.isNull()) {
        const double focus = num(p, "focus", 50) / 100, range = num(p, "range", 5) / 100 / 2;
        const bool invert = p.value("invert").toBool();
        const double most = std::max({focus - range, 1 - focus - range, 0.05});
        const int dw = depth.width(), dh = depth.height();
        rows(H, [&](int y) {
            const double fy = std::clamp(((y + 0.5) / scale + offset.y()) / docSize.height() * dh - 0.5, 0.0, dh - 1.0);
            const int y0 = int(fy), y1 = std::min(y0 + 1, dh - 1);
            const uchar *a = depth.constScanLine(y0), *b = depth.constScanLine(y1);
            for (int x = 0; x < W; ++x) {
                const double fx = std::clamp(((x + 0.5) / scale + offset.x()) / docSize.width() * dw - 0.5, 0.0, dw - 1.0);
                const int x0 = int(fx), x1 = std::min(x0 + 1, dw - 1);
                const double tx = fx - x0, ty = fy - y0;
                double d = ((a[x0] * (1 - tx) + a[x1] * tx) * (1 - ty) + (b[x0] * (1 - tx) + b[x1] * tx) * ty) / 255.0;
                if (invert)
                    d = 1 - d;
                const double off = d - focus, far = std::max(0.0, std::fabs(off) - range);
                coc[size_t(y) * W + x] = float((off < 0 ? -1 : 1) * std::min(1.0, far / most) * R);
            }
        });
    }
    // ---- Light adds up in linear light; that is what makes blurred lamps glow.
    const float bright = float(num(p, "brightness", 0) / 100 * 6), thr = float(num(p, "threshold", 255) / 255);
    std::vector<float> lin(N * 4);
    rows(H, [&](int y) {
        const float* s = img.px(0, y);
        float* o = lin.data() + size_t(y) * W * 4;
        for (int x = 0; x < W; ++x, s += 4, o += 4) {
            const float a = s[3], ia = a > 1e-5f ? 1 / a : 0;
            const float l = (0.299f * s[0] + 0.587f * s[1] + 0.114f * s[2]) * ia;
            // Bright spots gain strength gradually from the threshold up.
            // Only what is out of focus glows.
            const float out = bright > 0 ? std::clamp((std::fabs(coc[size_t(y) * W + x]) - 0.7f) / 3, 0.f, 1.f) : 0;
            const float gain = out > 0 && l >= thr ? 1 + out * bright * std::min(1.f, (l - thr) * 10 + 0.3f) : 1;
            for (int c = 0; c < 3; ++c)
                o[c] = std::pow(std::max(0.f, s[c] * ia), 2.2f) * gain * a;
            o[3] = a;
        }
    });
    Iris iris;
    iris.blades = int(num(p, "blades", 0));
    iris.curve = num(p, "curve", 0) / 100;
    iris.angle = num(p, "angle", 0) * kPi / 180;

    // ---- Slices of the scene from far to near. Each is blurred on its own and laid over the ones behind.
    std::vector<float> centre;
    const int side = std::clamp(int(std::ceil(R / 1.5)), 2, 9);
    if (depth.isNull()) {
        centre = {float(-R)};
    } else {
        for (int k = side; k > 0; --k)
            centre.push_back(float(-R * std::pow(double(k) / side, 1.5)));
        centre.push_back(0);
        for (int k = 1; k <= side; ++k)
            centre.push_back(float(R * std::pow(double(k) / side, 1.5)));
    }
    const int n = int(centre.size());
    std::vector<char> used(static_cast<size_t>(n), 0);
    for (float c : coc) {
        const int i = int(std::upper_bound(centre.begin(), centre.end(), c) - centre.begin());
        used[size_t(std::clamp(i, 0, n - 1))] = 1;
        used[size_t(std::clamp(i - 1, 0, n - 1))] = 1;
    }
    std::vector<float> res(N * 4, 0.f);
    std::vector<char> filled(N, 0);
    if (!depth.isNull() && *std::max_element(coc.begin(), coc.end()) > 0.5f) {
        // Something is out of focus in front: its soft outline lets a little of what's behind show through.
        std::vector<float> known(N);
        bool any = false;
        for (size_t i = 0; i < N; ++i) {
            known[i] = coc[i] <= 0.5f ? 1.f : 0.f;
            any = any || known[i] > 0;
        }
        if (any) {
            res = lin;
            spreadInto(res, known, W, H);
            for (size_t i = 0; i < N; ++i)
                filled[i] = known[i] < 1;
        }
    }
    for (int i = 0; i < n; ++i) {
        if (!used[size_t(i)])
            continue;
        const float c0 = centre[size_t(i)];
        const float before = i > 0 ? centre[size_t(i - 1)] : c0 - 1, after = i + 1 < n ? centre[size_t(i + 1)] : c0 + 1;
        Plane pl(W, H);
        rows(H, [&](int y) {
            const float* s = lin.data() + size_t(y) * W * 4;
            const float* z = coc.data() + size_t(y) * W;
            float* o = pl.row(y);
            for (int x = 0; x < W; ++x, s += 4, o += kCh) {
                const float v = z[x];
                const float m = v <= c0 ? (i == 0 ? 1.f : std::clamp((v - before) / (c0 - before), 0.f, 1.f))
                                        : (i == n - 1 ? 1.f : std::clamp((after - v) / (after - c0), 0.f, 1.f));
                for (int c = 0; c < 4; ++c)
                    o[c] = s[c] * m;
                o[4] = m;
                o[5] = v > c0 ? 1 - m : 0.f;
            }
        });
        // Wide blurs hide fine detail anyway, so they are made at a smaller size.
        double r = std::fabs(c0);
        int shift = 0;
        while (r > 12 && std::min(pl.w, pl.h) > 16) {
            pl = halve(pl);
            r /= 2;
            ++shift;
        }
        const Plane b = irisBlur(pl, r, iris);
        const double k = 1.0 / (1 << shift);
        rows(H, [&](int y) {
            float* o = res.data() + size_t(y) * W * 4;
            char* f = filled.data() + size_t(y) * W;
            const double by = std::clamp((y + 0.5) * k - 0.5, 0.0, b.h - 1.0);
            const int y0 = int(by), y1 = std::min(y0 + 1, b.h - 1);
            const float ty = float(by - y0);
            const float *p0 = b.row(y0), *p1 = b.row(y1);
            for (int x = 0; x < W; ++x, o += 4) {
                float q[kCh];
                if (shift) {
                    const double bx = std::clamp((x + 0.5) * k - 0.5, 0.0, b.w - 1.0);
                    const int x0 = int(bx), x1 = std::min(x0 + 1, b.w - 1);
                    const float tx = float(bx - x0);
                    for (int c = 0; c < kCh; ++c)
                        q[c] = (p0[x0 * kCh + c] * (1 - tx) + p0[x1 * kCh + c] * tx) * (1 - ty) + (p1[x0 * kCh + c] * (1 - tx) + p1[x1 * kCh + c] * tx) * ty;
                } else {
                    std::copy(p0 + x * kCh, p0 + (x + 1) * kCh, q);
                }
                if (q[4] < 1e-4f)
                    continue;
                // What nearer things hide here doesn't count as a hole: the slice goes on behind them.
                const float cover = f[x] ? std::clamp(q[4] / std::max(1e-3f, 1 - q[5]), 0.f, 1.f) : 1.f;
                for (int c = 0; c < 4; ++c)
                    o[c] += (q[c] / q[4] - o[c]) * cover;
                f[x] = 1;
            }
        });
    }
    // ---- Back to the picture; grain where it is blurred, so that it matches the sharp part.
    const float noise = float(num(p, "noise", 0) / 100 * 0.25);
    rows(H, [&](int y) {
        const float* s = res.data() + size_t(y) * W * 4;
        float* o = img.px(0, y);
        for (int x = 0; x < W; ++x, s += 4, o += 4) {
            const float z = std::fabs(coc[size_t(y) * W + x]);
            if (z < 0.05f)
                if (!filled[size_t(y) * W + x] || depth.isNull())
                    continue;
            const float a = std::clamp(s[3], 0.f, 1.f), ia = a > 1e-5f ? 1 / a : 0;
            float g = 0;
            if (noise > 0)
                g = Filters::util::Rng(7, x + offset.x(), y + offset.y()).gauss() * noise * std::min(1.f, z / 3);
            for (int c = 0; c < 3; ++c)
                o[c] = std::clamp(std::pow(std::max(0.f, s[c] * ia), 1 / 2.2f) + g, 0.f, 1.f) * a;
            o[3] = a;
        }
    });
}

} // namespace LensBlur
