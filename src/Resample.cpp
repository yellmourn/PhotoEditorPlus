#include "Resample.h"

#include <QtConcurrent>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <vector>

namespace Resample {

namespace {

// The source pixels that make up one output pixel, with their weights.
struct Taps {
    int first = 0;
    std::vector<float> w;
};

double cubic(double x, double b, double c)
{
    x = std::fabs(x);
    if (x < 1)
        return ((12 - 9 * b - 6 * c) * x * x * x + (-18 + 12 * b + 6 * c) * x * x + (6 - 2 * b)) / 6;
    if (x < 2)
        return ((-b - 6 * c) * x * x * x + (6 * b + 30 * c) * x * x + (-12 * b - 48 * c) * x + (8 * b + 24 * c)) / 6;
    return 0;
}

double lanczos3(double x)
{
    x = std::fabs(x);
    if (x < 1e-9)
        return 1;
    if (x >= 3)
        return 0;
    const double p = 3.14159265358979323846 * x;
    return 3 * std::sin(p) * std::sin(p / 3) / (p * p);
}

std::vector<Taps> makeTaps(int from, int to, Method m)
{
    double radius = 2;
    std::function<double(double)> f;
    switch (m) {
    case PreserveDetails: radius = 3; f = lanczos3; break;
    case BicubicSmoother: f = [](double x) { return cubic(x, 1.0 / 3, 1.0 / 3); }; break;
    case BicubicSharper: f = [](double x) { return cubic(x, 0, 0.75); }; break;
    case Bilinear: radius = 1; f = [](double x) { return std::max(0.0, 1 - std::fabs(x)); }; break;
    default: f = [](double x) { return cubic(x, 0, 0.5); }; break;
    }
    const double ratio = double(from) / to;
    const double widen = std::max(1.0, ratio); // reducing: every source pixel counts
    std::vector<Taps> out(static_cast<size_t>(to));
    for (int i = 0; i < to; ++i) {
        const double c = (i + 0.5) * ratio - 0.5;
        const int a = int(std::ceil(c - radius * widen)), b = int(std::floor(c + radius * widen));
        Taps& t = out[size_t(i)];
        t.first = std::clamp(a, 0, from - 1);
        const int last = std::clamp(b, 0, from - 1);
        t.w.assign(size_t(last - t.first + 1), 0.f);
        double sum = 0;
        std::vector<double> w(t.w.size(), 0.0);
        for (int s = a; s <= b; ++s) {
            const double v = f((s - c) / widen);
            w[size_t(std::clamp(s, t.first, last) - t.first)] += v; // past the border: the border pixel again
            sum += v;
        }
        if (std::fabs(sum) < 1e-9) {
            w.assign(w.size(), 0.0);
            w[size_t(std::clamp(int(std::lround(c)), t.first, last) - t.first)] = 1;
            sum = 1;
        }
        for (size_t k = 0; k < w.size(); ++k)
            t.w[k] = float(w[k] / sum);
    }
    return out;
}

// Rows are worked on as floats: one value a pixel for grey pictures, four (0..1, premultiplied) for the others.
void readRow(const QImage& img, int y, float* out)
{
    const int w = img.width();
    switch (img.format()) {
    case QImage::Format_Grayscale8: {
        const uchar* s = img.constScanLine(y);
        for (int x = 0; x < w; ++x)
            out[x] = s[x] / 255.f;
        break;
    }
    case QImage::Format_RGBA64_Premultiplied: {
        const quint16* s = reinterpret_cast<const quint16*>(img.constScanLine(y));
        for (int x = 0; x < w * 4; ++x)
            out[x] = s[x] / 65535.f;
        break;
    }
    case QImage::Format_RGBA32FPx4_Premultiplied:
        std::memcpy(out, img.constScanLine(y), size_t(w) * 16);
        break;
    default: {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < w; ++x) {
            out[x * 4] = qRed(s[x]) / 255.f;
            out[x * 4 + 1] = qGreen(s[x]) / 255.f;
            out[x * 4 + 2] = qBlue(s[x]) / 255.f;
            out[x * 4 + 3] = qAlpha(s[x]) / 255.f;
        }
    }
    }
}

void writeRow(uchar* line, QImage::Format format, int w, const float* in)
{
    switch (format) {
    case QImage::Format_Grayscale8:
        for (int x = 0; x < w; ++x)
            line[x] = uchar(std::clamp(in[x], 0.f, 1.f) * 255.f + 0.5f);
        break;
    case QImage::Format_RGBA64_Premultiplied: {
        quint16* o = reinterpret_cast<quint16*>(line);
        for (int x = 0; x < w; ++x, in += 4, o += 4) {
            const float a = std::clamp(in[3], 0.f, 1.f);
            for (int c = 0; c < 3; ++c)
                o[c] = quint16(std::clamp(in[c], 0.f, a) * 65535.f + 0.5f);
            o[3] = quint16(a * 65535.f + 0.5f);
        }
        break;
    }
    case QImage::Format_RGBA32FPx4_Premultiplied: {
        float* o = reinterpret_cast<float*>(line);
        for (int x = 0; x < w; ++x, in += 4, o += 4) {
            for (int c = 0; c < 3; ++c)
                o[c] = std::max(0.f, in[c]); // may be brighter than white
            o[3] = std::clamp(in[3], 0.f, 1.f);
        }
        break;
    }
    default: {
        QRgb* o = reinterpret_cast<QRgb*>(line);
        for (int x = 0; x < w; ++x, in += 4) {
            const float a = std::clamp(in[3], 0.f, 1.f);
            auto c8 = [a](float v) { return int(std::clamp(v, 0.f, a) * 255.f + 0.5f); };
            o[x] = qRgba(c8(in[0]), c8(in[1]), c8(in[2]), int(a * 255.f + 0.5f));
        }
    }
    }
}

// One source row prepared for Preserve Details: small noise smoothed away (edges stay), then fine detail
// lifted so that enlarging doesn't wash it out.
void detailRow(const std::vector<const float*>& rows, float* out, int w, int ch, float noise)
{
    // rows = the row itself with two neighbours on each side.
    std::vector<float> clean[3];
    const float range = 0.02f + noise * 0.10f;
    for (int k = 0; k < 3; ++k) {
        const float* mid = rows[size_t(k + 1)];
        clean[k].assign(mid, mid + size_t(w) * ch);
        if (noise <= 0)
            continue;
        for (int x = 0; x < w; ++x) {
            const float* c = mid + size_t(x) * ch;
            float sum[4] = {}, weight = 0;
            for (int j = -1; j <= 1; ++j) {
                const float* r = rows[size_t(k + 1 + j)];
                for (int i = -1; i <= 1; ++i) {
                    const float* s = r + size_t(std::clamp(x + i, 0, w - 1)) * ch;
                    float d = 0;
                    for (int v = 0; v < ch; ++v)
                        d = std::max(d, std::fabs(s[v] - c[v]));
                    const float g = std::exp(-d * d / (range * range)) * (i || j ? 0.8f : 1.f);
                    weight += g;
                    for (int v = 0; v < ch; ++v)
                        sum[v] += s[v] * g;
                }
            }
            for (int v = 0; v < ch; ++v)
                clean[k][size_t(x) * ch + v] = c[v] + (sum[v] / weight - c[v]) * std::min(1.f, noise * 1.5f);
        }
    }
    const float lift = 0.55f * (1.f - noise * 0.4f);
    for (int x = 0; x < w; ++x) {
        const size_t l = size_t(std::max(0, x - 1)) * ch, m = size_t(x) * ch, r = size_t(std::min(w - 1, x + 1)) * ch;
        for (int v = 0; v < ch; ++v) {
            const size_t a = l + v, b = m + v, c = r + v;
            const float soft = (clean[0][a] + clean[0][c] + clean[2][a] + clean[2][c] +
                                2 * (clean[0][b] + clean[2][b] + clean[1][a] + clean[1][c]) + 4 * clean[1][b]) / 16.f;
            out[b] = clean[1][b] + (clean[1][b] - soft) * lift;
        }
    }
}

} // namespace

QStringList methodNames()
{
    return {"Automatic", "Preserve Details (enlargement)", "Bicubic Smoother (enlargement)", "Bicubic Sharper (reduction)",
            "Bicubic (smooth gradients)", "Nearest Neighbor (hard edges)", "Bilinear"};
}

Method resolve(Method m, bool enlarging)
{
    if (m != Automatic)
        return m;
    return enlarging ? BicubicSmoother : BicubicSharper;
}

QImage scale(const QImage& source, const QSize& size, Method m, int noiseReduction)
{
    if (source.isNull() || size.isEmpty())
        return QImage();
    if (source.size() == size)
        return source;
    const bool enlarging = qint64(size.width()) * size.height() > qint64(source.width()) * source.height();
    m = resolve(m, enlarging);
    if (m == Nearest) {
        QImage n = source.scaled(size, Qt::IgnoreAspectRatio, Qt::FastTransformation);
        return n.format() == source.format() ? n : n.convertToFormat(source.format());
    }
    if (m == PreserveDetails && !enlarging)
        m = BicubicSharper;
    QImage src = source;
    switch (src.format()) {
    case QImage::Format_Grayscale8:
    case QImage::Format_ARGB32_Premultiplied:
    case QImage::Format_RGBA64_Premultiplied:
    case QImage::Format_RGBA32FPx4_Premultiplied:
        break;
    default:
        src = src.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    }
    QImage out(size, src.format());
    if (out.isNull())
        return QImage();
    const int ch = src.format() == QImage::Format_Grayscale8 ? 1 : 4;
    const int sw = src.width(), sh = src.height(), W = size.width(), H = size.height();
    const std::vector<Taps> tx = makeTaps(sw, W, m), ty = makeTaps(sh, H, m);
    const bool detail = m == PreserveDetails;
    const float noise = std::clamp(noiseReduction, 0, 100) / 100.f;
    uchar* bits = out.bits(); // (detach once, before the threads start)
    const qsizetype stride = out.bytesPerLine();
    const QImage::Format format = out.format();

    // Bands of output rows, each with the source rows it needs, so big pictures don't need much memory.
    const int band = 64;
    std::vector<int> starts;
    for (int y = 0; y < H; y += band)
        starts.push_back(y);
    QtConcurrent::blockingMap(starts, [&](const int& y0) {
        const int y1 = std::min(H, y0 + band) - 1;
        int first = sh, last = -1;
        for (int y = y0; y <= y1; ++y) {
            first = std::min(first, ty[size_t(y)].first);
            last = std::max(last, ty[size_t(y)].first + int(ty[size_t(y)].w.size()) - 1);
        }
        const size_t inLen = size_t(sw) * ch, outLen = size_t(W) * ch;
        std::vector<float> across(size_t(last - first + 1) * outLen);
        std::vector<float> lo, hi; // the darkest and brightest neighbours, so sharpened edges don't get halos
        if (detail) {
            lo.resize(across.size());
            hi.resize(across.size());
        }
        std::vector<float> row(inLen), prepared(inLen);
        std::vector<float> fiveRows[5];
        int rowAt[5] = {-1, -1, -1, -1, -1};
        for (int sy = first; sy <= last; ++sy) {
            const float* in = row.data();
            const float* plain = row.data();
            if (detail) {
                std::vector<const float*> rows;
                for (int k = -2; k <= 2; ++k) {
                    const int ry = std::clamp(sy + k, 0, sh - 1), slot = ry % 5;
                    if (rowAt[slot] != ry) {
                        fiveRows[slot].resize(inLen);
                        readRow(src, ry, fiveRows[slot].data());
                        rowAt[slot] = ry;
                    }
                    rows.push_back(fiveRows[slot].data());
                }
                detailRow(rows, prepared.data(), sw, ch, noise);
                in = prepared.data();
                plain = rows[2];
            } else {
                readRow(src, sy, row.data());
            }
            float* o = &across[size_t(sy - first) * outLen];
            for (int x = 0; x < W; ++x) {
                const Taps& t = tx[size_t(x)];
                float v[4] = {};
                const float* s = in + size_t(t.first) * ch;
                for (float w : t.w)
                    for (int c = 0; c < ch; ++c)
                        v[c] += *s++ * w;
                for (int c = 0; c < ch; ++c)
                    o[size_t(x) * ch + c] = v[c];
                if (detail) {
                    const double at = (x + 0.5) * sw / W - 0.5;
                    const int a = std::clamp(int(std::floor(at)), 0, sw - 1), b = std::min(sw - 1, a + 1);
                    for (int c = 0; c < ch; ++c) {
                        const float p = plain[size_t(a) * ch + c], q = plain[size_t(b) * ch + c];
                        const size_t i = size_t(sy - first) * outLen + size_t(x) * ch + c;
                        lo[i] = std::min(p, q);
                        hi[i] = std::max(p, q);
                    }
                }
            }
        }
        std::vector<float> sum(outLen);
        for (int y = y0; y <= y1; ++y) {
            const Taps& t = ty[size_t(y)];
            std::fill(sum.begin(), sum.end(), 0.f);
            for (size_t k = 0; k < t.w.size(); ++k) {
                const float w = t.w[k];
                const float* s = &across[(size_t(t.first - first) + k) * outLen];
                for (size_t x = 0; x < outLen; ++x)
                    sum[x] += s[x] * w;
            }
            if (detail) {
                const double at = (y + 0.5) * sh / H - 0.5;
                const int a = std::clamp(int(std::floor(at)), 0, sh - 1), b = std::min(sh - 1, a + 1);
                const float *l0 = &lo[size_t(a - first) * outLen], *l1 = &lo[size_t(b - first) * outLen];
                const float *h0 = &hi[size_t(a - first) * outLen], *h1 = &hi[size_t(b - first) * outLen];
                for (size_t x = 0; x < outLen; ++x) {
                    const float mn = std::min(l0[x], l1[x]), mx = std::max(h0[x], h1[x]);
                    const float slack = (mx - mn) * 0.12f; // a touch of overshoot keeps edges crisp
                    sum[x] = std::clamp(sum[x], mn - slack, mx + slack);
                }
            }
            writeRow(bits + qsizetype(y) * stride, format, W, sum.data());
        }
    });
    return out;
}

} // namespace Resample
