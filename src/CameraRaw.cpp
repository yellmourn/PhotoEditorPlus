#include "CameraRaw.h"

#include "RawMath.h"
#include "gpu/GpuCompute.h"

#include <QtConcurrent>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

namespace CameraRaw {

namespace {

constexpr double kPi = 3.14159265358979323846;

double num(const QJsonObject& p, const QString& k, double def = 0)
{
    const QJsonValue v = p.value(k);
    return v.isDouble() ? v.toDouble() : def;
}

// Runs fn(y) for every row on all cores.
template <class F> void rows(int h, F fn)
{
    std::vector<int> ys(size_t(std::max(0, h)));
    std::iota(ys.begin(), ys.end(), 0);
    QtConcurrent::blockingMap(ys, [&fn](int y) { fn(y); });
}

// Linear-ish working buffer: un-premultiplied r, g, b plus alpha.
struct Buf {
    int w = 0, h = 0;
    std::vector<float> r, g, b, a;
    void resize(int W, int H)
    {
        w = W;
        h = H;
        const size_t n = size_t(W) * H;
        r.assign(n, 0);
        g.assign(n, 0);
        b.assign(n, 0);
        a.assign(n, 1);
    }
};

Buf load(const QImage& src)
{
    Buf f;
    f.resize(src.width(), src.height());
    const bool deep = src.depth() == 64;
    const QImage img = deep ? src.convertToFormat(QImage::Format_RGBA64_Premultiplied)
                            : src.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    rows(f.h, [&](int y) {
        const size_t o = size_t(y) * f.w;
        if (deep) {
            const QRgba64* s = reinterpret_cast<const QRgba64*>(img.constScanLine(y));
            for (int x = 0; x < f.w; ++x) {
                const float a = s[x].alpha() / 65535.f;
                const float k = a > 0 ? 1.f / (65535.f * a) : 0.f;
                f.r[o + x] = s[x].red() * k;
                f.g[o + x] = s[x].green() * k;
                f.b[o + x] = s[x].blue() * k;
                f.a[o + x] = a;
            }
        } else {
            const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < f.w; ++x) {
                const float a = qAlpha(s[x]) / 255.f;
                const float k = a > 0 ? 1.f / (255.f * a) : 0.f;
                f.r[o + x] = qRed(s[x]) * k;
                f.g[o + x] = qGreen(s[x]) * k;
                f.b[o + x] = qBlue(s[x]) * k;
                f.a[o + x] = a;
            }
        }
    });
    return f;
}

QImage store(const Buf& f, const QImage& like)
{
    const bool deep = like.depth() == 64;
    QImage out(f.w, f.h, deep ? QImage::Format_RGBA64_Premultiplied : QImage::Format_ARGB32_Premultiplied);
    rows(f.h, [&](int y) {
        const size_t o = size_t(y) * f.w;
        if (deep) {
            QRgba64* d = reinterpret_cast<QRgba64*>(out.scanLine(y));
            for (int x = 0; x < f.w; ++x) {
                const float a = std::clamp(f.a[o + x], 0.f, 1.f);
                auto c = [&](float v) { return quint16(std::lround(std::clamp(v, 0.f, 1.f) * a * 65535.f)); };
                d[x] = qRgba64(c(f.r[o + x]), c(f.g[o + x]), c(f.b[o + x]), quint16(std::lround(a * 65535.f)));
            }
        } else {
            QRgb* d = reinterpret_cast<QRgb*>(out.scanLine(y));
            for (int x = 0; x < f.w; ++x) {
                const float a = std::clamp(f.a[o + x], 0.f, 1.f);
                auto c = [&](float v) { return int(std::lround(std::clamp(v, 0.f, 1.f) * a * 255.f)); };
                d[x] = qRgba(c(f.r[o + x]), c(f.g[o + x]), c(f.b[o + x]), int(std::lround(a * 255.f)));
            }
        }
    });
    if (like.format() != out.format() && deep)
        return out.convertToFormat(like.format());
    return out;
}

// Gaussian-like blur of one plane: three box passes each way.
void blurPlane(std::vector<float>& v, int w, int h, double sigma)
{
    if (sigma < 0.3 || w < 2 || h < 2)
        return;
    const int r = std::max(1, int(std::lround(std::sqrt(12.0 * sigma * sigma / 3 + 1) / 2)));
    std::vector<float> tmp(v.size());
    for (int pass = 0; pass < 3; ++pass) {
        rows(h, [&](int y) {
            const float* s = v.data() + size_t(y) * w;
            float* d = tmp.data() + size_t(y) * w;
            double acc = 0;
            for (int i = -r; i <= r; ++i)
                acc += s[std::clamp(i, 0, w - 1)];
            for (int x = 0; x < w; ++x) {
                d[x] = float(acc / (2 * r + 1));
                acc += s[std::min(x + r + 1, w - 1)] - s[std::max(x - r, 0)];
            }
        });
        std::vector<int> cols(static_cast<size_t>(w), 0);
        std::iota(cols.begin(), cols.end(), 0);
        QtConcurrent::blockingMap(cols, [&](int x) {
            double acc = 0;
            for (int i = -r; i <= r; ++i)
                acc += tmp[size_t(std::clamp(i, 0, h - 1)) * w + x];
            for (int y = 0; y < h; ++y) {
                v[size_t(y) * w + x] = float(acc / (2 * r + 1));
                acc += tmp[size_t(std::min(y + r + 1, h - 1)) * w + x] - tmp[size_t(std::max(y - r, 0)) * w + x];
            }
        });
    }
}

void rgbToHsv(float r, float g, float b, float& h, float& s, float& v)
{
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
    v = mx;
    s = mx > 1e-6f ? d / mx : 0.f;
    if (d < 1e-6f)
        h = 0;
    else if (mx == r)
        h = 60.f * std::fmod((g - b) / d + 6.f, 6.f);
    else if (mx == g)
        h = 60.f * ((b - r) / d + 2.f);
    else
        h = 60.f * ((r - g) / d + 4.f);
}

void hsvToRgb(float h, float s, float v, float& r, float& g, float& b)
{
    h = std::fmod(h + 360.f, 360.f);
    const float c = v * s, x = c * (1 - std::fabs(std::fmod(h / 60.f, 2.f) - 1)), m = v - c;
    float rr = 0, gg = 0, bb = 0;
    if (h < 60) rr = c, gg = x;
    else if (h < 120) rr = x, gg = c;
    else if (h < 180) gg = c, bb = x;
    else if (h < 240) gg = x, bb = c;
    else if (h < 300) rr = x, bb = c;
    else rr = c, bb = x;
    r = rr + m;
    g = gg + m;
    b = bb + m;
}

constexpr float kBandHue[8] = {0, 30, 60, 120, 180, 240, 270, 300};

// Weights of the 8 colour bands for a hue (two neighbours share it).
void bandWeights(float hue, float* w)
{
    std::fill(w, w + 8, 0.f);
    for (int i = 0; i < 8; ++i) {
        const float a = kBandHue[i], b = i == 7 ? 360.f : kBandHue[i + 1];
        if (hue >= a && hue < b) {
            const float t = (hue - a) / (b - a);
            w[i] = 1 - t;
            w[(i + 1) % 8] = t;
            return;
        }
    }
    w[0] = 1;
}

// Colour (unit-ish offsets around grey) for a colour-grading hue.
void hueTint(double hueDeg, float& r, float& g, float& b)
{
    hsvToRgb(float(hueDeg), 1.f, 1.f, r, g, b);
    const float L = RawMath::lum(r, g, b);
    r -= L;
    g -= L;
    b -= L;
}


// ---- The same develop on the graphics card (8-bit pictures only). Each step matches the
// processor code above it in develop(); gpucheck compares the two.
struct GpuP {
    qint32 dims[4];
    float params[4];
};

int blurRadius(double sigma) { return std::max(1, int(std::lround(std::sqrt(12.0 * sigma * sigma / 3 + 1) / 2))); }

void gpuBlurPlane(GpuCompute::Job& job, int plane, int tmp, int w, int h, double sigma)
{
    if (sigma < 0.3 || w < 2 || h < 2)
        return;
    const int r = blurRadius(sigma);
    for (int pass = 0; pass < 3; ++pass) {
        GpuP a{{w, h, r, 0}, {}};
        job.run("rawblur", {{plane, 'r'}, {tmp, 'w'}}, &a, sizeof(a), (h + 63) / 64);
        GpuP b{{w, h, r, 1}, {}};
        job.run("rawblur", {{tmp, 'r'}, {plane, 'w'}}, &b, sizeof(b), (w + 63) / 64);
    }
}

void gpuCopyPlane(GpuCompute::Job& job, int from, int to, qint64 n)
{
    // A blur works in place, so planes that are needed both sharp and blurred are copied first.
    GpuP p{{int(n), 1, 0, 0}, {}};
    int gx, gy;
    GpuCompute::Job::groupsFor(n, gx, gy);
    job.run("rawcopy", {{from, 'r'}, {to, 'w'}}, &p, sizeof(p), gx, gy);
}

} // namespace

QImage developOnGpu(const QImage& src, const QJsonObject& p, double scale, QPoint offset, QSize docSize)
{
    if (src.isNull() || src.depth() == 64)
        return {};
    const int W = src.width(), H = src.height();
    const qint64 N = qint64(W) * H;
    const double distortion = num(p, "distortion") / 100.0;
    // Graphics memory: picture (16 bytes a pixel, twice for distortion), five planes, in/out.
    const qint64 bytes = N * (16 + (distortion != 0 ? 16 : 0) + 5 * 4 + 4);
    // Many steps per pixel, so the card pays off from a quarter of the usual size.
    if (bytes > (qint64(1) << 30) || !GpuCompute::usable(N * 4))
        return {};
    if (docSize.isEmpty())
        docSize = src.size();
    scale = std::max(0.02, scale);
    QImage img = src.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (img.bytesPerLine() != W * 4)
        img = img.copy();
    using GpuCompute::Job;
    Job job;
    int gx, gy;
    Job::groupsFor(N, gx, gy);
    const int pix = job.buffer(N * 4, img.constBits());
    int f = job.buffer(N * 16);
    const int P0 = job.buffer(N * 4), P1 = job.buffer(N * 4), P2 = job.buffer(N * 4), P3 = job.buffer(N * 4),
              T = job.buffer(N * 4);
    // Placeholders for unused planes: one per slot, since Direct3D 11 drops a step that has
    // the same buffer in two slots.
    const int dummy = job.buffer(16), dummy2 = job.buffer(16), dummy3 = job.buffer(16);
    GpuP base{{W, H, 0, 0}, {}};
    job.run("rawin", {{pix, 'r'}, {f, 'w'}}, &base, sizeof(base), gx, gy);

    // Noise reduction.
    const double nr = num(p, "noise") / 100.0, cnr = num(p, "colorNoise") / 100.0;
    if (nr > 0 || cnr > 0) {
        GpuP sp{{W, H, 1, 0}, {}};
        job.run("rawsplit", {{f, 'r'}, {P0, 'w'}, {P1, 'w'}, {P2, 'w'}}, &sp, sizeof(sp), gx, gy);
        if (nr > 0) {
            gpuCopyPlane(job, P0, P3, N);
            gpuBlurPlane(job, P3, T, W, H, (0.6 + nr * 2.0) * scale);
        }
        if (cnr > 0) {
            gpuBlurPlane(job, P1, T, W, H, (1 + cnr * 6) * scale);
            gpuBlurPlane(job, P2, T, W, H, (1 + cnr * 6) * scale);
        }
        GpuP np{{W, H, nr > 0 ? 1 : 0, 0}, {float(nr), float(cnr), 0, 0}};
        job.run("rawnoise", {{f, 'b'}, {P0, 'r'}, {nr > 0 ? P3 : dummy, 'r'}, {P1, 'r'}, {P2, 'r'}}, &np, sizeof(np), gx, gy);
    }

    // Lens distortion.
    const double rr = std::hypot(W / 2.0, H / 2.0);
    if (distortion != 0) {
        const int o = job.buffer(N * 16);
        GpuP wp{{W, H, 0, 0}, {float(distortion), float(rr), 0, 0}};
        job.run("rawwarp", {{f, 'r'}, {o, 'w'}}, &wp, sizeof(wp), gx, gy);
        f = o;
    }

    // Clarity / Texture / Dehaze planes.
    const double clarity = num(p, "clarity") / 100.0, texture = num(p, "texture") / 100.0, dehaze = num(p, "dehaze") / 100.0;
    const bool local = clarity != 0 || texture != 0 || dehaze != 0;
    if (local) {
        GpuP sp{{W, H, 0, 0}, {}};
        job.run("rawsplit", {{f, 'r'}, {P0, 'w'}, {dummy, 'w'}, {dummy2, 'w'}}, &sp, sizeof(sp), gx, gy);
        gpuCopyPlane(job, P0, P1, N);
        gpuCopyPlane(job, P0, P2, N);
        gpuBlurPlane(job, P1, T, W, H, RawMath::clarityRadius(int(W / scale), int(H / scale)) * scale);
        gpuBlurPlane(job, P2, T, W, H, 2.0 * scale);
    }

    // Colour and tone.
    struct ToneP {
        qint32 dims[4];
        float a[4], b[4], tn[4], c[4], d[4], e[4];
        float hueS[8], satS[8], lumS[8];
        float gS[4], gM[4], gH[4], gL[4];
    } tp{};
    const double temp = num(p, "temp") / 100.0, tint = num(p, "tint") / 100.0, expo = num(p, "exposure");
    const double lensVig = num(p, "lensVignette") / 100.0;
    int fl = 0;
    if (temp != 0 || tint != 0) fl |= 1;
    if (expo != 0) fl |= 2;
    if (lensVig != 0) fl |= 4;
    if (local) fl |= 8;
    const float contrast = float(num(p, "contrast") / 100.0), highlights = float(num(p, "highlights") / 100.0),
                shadows = float(num(p, "shadows") / 100.0), whites = float(num(p, "whites") / 100.0),
                blacks = float(num(p, "blacks") / 100.0);
    if (contrast != 0 || highlights != 0 || shadows != 0 || whites != 0 || blacks != 0) fl |= 16;
    const float cHi = float(num(p, "curveHighlights") / 100.0), cLi = float(num(p, "curveLights") / 100.0);
    const float cDa = float(num(p, "curveDarks") / 100.0), cSh = float(num(p, "curveShadows") / 100.0);
    if (cHi != 0 || cLi != 0 || cDa != 0 || cSh != 0) fl |= 32;
    for (int i = 0; i < 8; ++i) {
        tp.hueS[i] = float(num(p, "hue_" + bands()[i]) / 100.0);
        tp.satS[i] = float(num(p, "sat_" + bands()[i]) / 100.0);
        tp.lumS[i] = float(num(p, "lum_" + bands()[i]) / 100.0);
        if (tp.hueS[i] != 0 || tp.satS[i] != 0 || tp.lumS[i] != 0) fl |= 64;
    }
    const float vib = float(num(p, "vibrance") / 100.0), sat = float(num(p, "saturation") / 100.0);
    if (vib != 0 || sat != 0) fl |= 128;
    auto grade = [&](const char* hk, const char* sk, float* out) {
        hueTint(num(p, hk), out[0], out[1], out[2]);
        out[3] = float(num(p, sk) / 100.0);
    };
    grade("gradeShadowHue", "gradeShadowSat", tp.gS);
    grade("gradeMidHue", "gradeMidSat", tp.gM);
    grade("gradeHighHue", "gradeHighSat", tp.gH);
    tp.gL[0] = float(num(p, "gradeShadowLum") / 100.0);
    tp.gL[1] = float(num(p, "gradeMidLum") / 100.0);
    tp.gL[2] = float(num(p, "gradeHighLum") / 100.0);
    if (tp.gS[3] || tp.gM[3] || tp.gH[3] || tp.gL[0] || tp.gL[1] || tp.gL[2]) fl |= 256;
    tp.dims[0] = W;
    tp.dims[1] = H;
    tp.dims[2] = fl;
    const float a[4] = {float(temp), float(tint), float(expo), float(lensVig)};
    const float b[4] = {float(clarity), float(texture), float(dehaze), float(rr)};
    const float tn[4] = {contrast, highlights, shadows, whites};
    const float c[4] = {blacks, cHi, cLi, cDa};
    const float d[4] = {cSh, float(num(p, "gradeBalance") / 100.0), float(num(p, "gradeBlending", 50) / 100.0), vib};
    std::copy(a, a + 4, tp.a);
    std::copy(b, b + 4, tp.b);
    std::copy(tn, tn + 4, tp.tn);
    std::copy(c, c + 4, tp.c);
    std::copy(d, d + 4, tp.d);
    tp.e[0] = sat;
    job.run("rawtone", {{f, 'b'}, {local ? P0 : dummy, 'r'}, {local ? P1 : dummy2, 'r'}, {local ? P2 : dummy3, 'r'}}, &tp,
            sizeof(tp), gx, gy);

    // Sharpening.
    const double sharpen = num(p, "sharpen") / 100.0;
    if (sharpen > 0) {
        GpuP sp{{W, H, 0, 0}, {}};
        job.run("rawsplit", {{f, 'r'}, {P0, 'w'}, {dummy, 'w'}, {dummy2, 'w'}}, &sp, sizeof(sp), gx, gy);
        gpuCopyPlane(job, P0, P1, N);
        gpuBlurPlane(job, P1, T, W, H, num(p, "sharpenRadius", 1.0) * scale);
        GpuP shp{{W, H, 0, 0},
                 {float(sharpen), float(num(p, "sharpenDetail", 25) / 100.0), float(num(p, "sharpenMasking") / 100.0), 0}};
        job.run("rawsharp", {{f, 'b'}, {P0, 'r'}, {P1, 'r'}}, &shp, sizeof(shp), gx, gy);
    }

    // Vignette and grain.
    const double vig = num(p, "vignette") / 100.0, grain = num(p, "grain") / 100.0;
    if (vig != 0 || grain > 0) {
        struct FxP {
            qint32 dims[4], opt[4];
            float v[4], g[4];
        } fp{};
        fp.dims[0] = W;
        fp.dims[1] = H;
        fp.dims[2] = offset.x();
        fp.dims[3] = offset.y();
        fp.opt[0] = qint32(uint32_t(num(p, "seed", 7)));
        fp.opt[1] = (vig != 0 ? 1 : 0) | (grain > 0 ? 2 : 0);
        fp.v[0] = float(vig);
        fp.v[1] = float(num(p, "vignetteMidpoint", 50) / 100.0);
        fp.v[2] = float(std::hypot(docSize.width() / 2.0, docSize.height() / 2.0));
        fp.v[3] = float(scale);
        fp.g[0] = float(docSize.width() / 2.0 - offset.x());
        fp.g[1] = float(docSize.height() / 2.0 - offset.y());
        fp.g[2] = float(grain);
        fp.g[3] = float(num(p, "grainSize", 25) / 100.0);
        job.run("rawfx", {{f, 'b'}}, &fp, sizeof(fp), gx, gy);
    }

    job.run("rawout", {{f, 'r'}, {pix, 'w'}}, &base, sizeof(base), gx, gy);
    QImage out(W, H, QImage::Format_ARGB32_Premultiplied);
    if (!job.ok() || !job.read(pix, out.bits(), N * 4))
        return {};
    return out;
}


const QStringList& bands()
{
    static const QStringList b{"red", "orange", "yellow", "green", "aqua", "blue", "purple", "magenta"};
    return b;
}

const std::vector<WbPreset>& wbPresets()
{
    static const std::vector<WbPreset> p{{"As Shot", 0, 0},   {"Daylight", 8, 2},    {"Cloudy", 22, 4}, {"Shade", 35, 6},
                                         {"Tungsten", -55, 8}, {"Fluorescent", -30, 25}, {"Flash", 18, 2}};
    return p;
}

bool isIdentity(const QJsonObject& p)
{
    for (auto it = p.begin(); it != p.end(); ++it) {
        if (it.key() == "seed" || it.key() == "wb" || it.key() == "sharpenRadius" || it.key() == "sharpenDetail"
            || it.key() == "vignetteMidpoint" || it.key() == "grainSize" || it.key() == "gradeBlending")
            continue;
        if (it.value().isDouble() && it.value().toDouble() != 0)
            return false;
    }
    return true;
}

QImage develop(const QImage& src, const QJsonObject& p, double scale, QPoint offset, QSize docSize)
{
    if (src.isNull())
        return src;
    {
        const QImage g = developOnGpu(src, p, scale, offset, docSize);
        if (!g.isNull())
            return g;
    }
    if (docSize.isEmpty())
        docSize = src.size();
    Buf f = load(src);
    const int W = f.w, H = f.h;
    const size_t N = size_t(W) * H;
    scale = std::max(0.02, scale);

    // ---- Detail: noise reduction first, so later steps don't boost the noise.
    const double nr = num(p, "noise") / 100.0, cnr = num(p, "colorNoise") / 100.0;
    if (nr > 0 || cnr > 0) {
        std::vector<float> L(N), cb(N), cr(N);
        for (size_t i = 0; i < N; ++i) {
            L[i] = RawMath::lum(f.r[i], f.g[i], f.b[i]);
            cb[i] = f.b[i] - L[i];
            cr[i] = f.r[i] - L[i];
        }
        if (nr > 0) {
            std::vector<float> bl = L;
            blurPlane(bl, W, H, (0.6 + nr * 2.0) * scale);
            for (size_t i = 0; i < N; ++i) {
                // Edge-aware: keep strong edges, smooth flat areas.
                const float d = std::fabs(L[i] - bl[i]);
                const float k = float(nr) * std::clamp(1.f - d * 8.f, 0.f, 1.f);
                L[i] = L[i] * (1 - k) + bl[i] * k;
            }
        }
        if (cnr > 0) {
            blurPlane(cb, W, H, (1 + cnr * 6) * scale);
            blurPlane(cr, W, H, (1 + cnr * 6) * scale);
        }
        for (size_t i = 0; i < N; ++i) {
            const float b = cb[i] + L[i], r = cr[i] + L[i];
            const float g = (L[i] - 0.299f * r - 0.114f * b) / 0.587f;
            f.r[i] = r;
            f.g[i] = g;
            f.b[i] = b;
        }
    }

    // ---- Optics: lens distortion and lens vignetting.
    const double distortion = num(p, "distortion") / 100.0, lensVig = num(p, "lensVignette") / 100.0;
    const double rr = std::hypot(W / 2.0, H / 2.0);
    if (distortion != 0) {
        Buf o = f;
        rows(H, [&](int y) {
            for (int x = 0; x < W; ++x) {
                const double dx = (x - W / 2.0) / rr, dy = (y - H / 2.0) / rr;
                const double r2 = dx * dx + dy * dy;
                // Positive removes barrel distortion (pulls the middle in), negative removes pincushion.
                const double k = 1 + distortion * 0.25 * r2;
                const double sx = W / 2.0 + dx * k * rr, sy = H / 2.0 + dy * k * rr;
                const size_t i = size_t(y) * W + x;
                if (sx < 0 || sy < 0 || sx > W - 1 || sy > H - 1) {
                    o.a[i] = 0;
                    continue;
                }
                const int x0 = int(sx), y0 = int(sy), x1 = std::min(x0 + 1, W - 1), y1 = std::min(y0 + 1, H - 1);
                const float tx = float(sx - x0), ty = float(sy - y0);
                auto bil = [&](const std::vector<float>& v) {
                    const float a = v[size_t(y0) * W + x0] * (1 - tx) + v[size_t(y0) * W + x1] * tx;
                    const float b = v[size_t(y1) * W + x0] * (1 - tx) + v[size_t(y1) * W + x1] * tx;
                    return a * (1 - ty) + b * ty;
                };
                o.r[i] = bil(f.r);
                o.g[i] = bil(f.g);
                o.b[i] = bil(f.b);
                o.a[i] = bil(f.a);
            }
        });
        f = std::move(o);
    }

    // ---- Local contrast (Clarity / Texture / Dehaze) from blurred copies of the brightness.
    const double clarity = num(p, "clarity") / 100.0, texture = num(p, "texture") / 100.0, dehaze = num(p, "dehaze") / 100.0;
    std::vector<float> base, broad, fine;
    const bool local = clarity != 0 || texture != 0 || dehaze != 0;
    if (local) {
        base.resize(N);
        for (size_t i = 0; i < N; ++i)
            base[i] = RawMath::lum(f.r[i], f.g[i], f.b[i]);
        broad = base;
        fine = base;
        blurPlane(broad, W, H, RawMath::clarityRadius(int(W / scale), int(H / scale)) * scale);
        blurPlane(fine, W, H, 2.0 * scale);
    }

    // ---- Per-pixel colour and tone.
    double temp = num(p, "temp") / 100.0, tint = num(p, "tint") / 100.0;
    const double expo = num(p, "exposure");
    RawMath::Tone tone;
    tone.contrast = float(num(p, "contrast") / 100.0);
    tone.highlights = float(num(p, "highlights") / 100.0);
    tone.shadows = float(num(p, "shadows") / 100.0);
    tone.whites = float(num(p, "whites") / 100.0);
    tone.blacks = float(num(p, "blacks") / 100.0);
    const float cHi = float(num(p, "curveHighlights") / 100.0), cLi = float(num(p, "curveLights") / 100.0);
    const float cDa = float(num(p, "curveDarks") / 100.0), cSh = float(num(p, "curveShadows") / 100.0);
    const bool curve = cHi != 0 || cLi != 0 || cDa != 0 || cSh != 0;
    float hueS[8], satS[8], lumS[8];
    bool mixer = false;
    for (int i = 0; i < 8; ++i) {
        hueS[i] = float(num(p, "hue_" + bands()[i]) / 100.0);
        satS[i] = float(num(p, "sat_" + bands()[i]) / 100.0);
        lumS[i] = float(num(p, "lum_" + bands()[i]) / 100.0);
        mixer = mixer || hueS[i] != 0 || satS[i] != 0 || lumS[i] != 0;
    }
    struct Grade { float r = 0, g = 0, b = 0, sat = 0; float lumAdj = 0; };
    auto grade = [&](const char* hk, const char* sk, const char* lk) {
        Grade gr;
        gr.sat = float(num(p, sk) / 100.0);
        hueTint(num(p, hk), gr.r, gr.g, gr.b);
        gr.lumAdj = float(num(p, lk) / 100.0);
        return gr;
    };
    const Grade gS = grade("gradeShadowHue", "gradeShadowSat", "gradeShadowLum");
    const Grade gM = grade("gradeMidHue", "gradeMidSat", "gradeMidLum");
    const Grade gH = grade("gradeHighHue", "gradeHighSat", "gradeHighLum");
    const bool grading = gS.sat || gM.sat || gH.sat || gS.lumAdj || gM.lumAdj || gH.lumAdj;
    const float balance = float(num(p, "gradeBalance") / 100.0);
    const float blending = float(num(p, "gradeBlending", 50) / 100.0);
    const float vib = float(num(p, "vibrance") / 100.0), sat = float(num(p, "saturation") / 100.0);

    rows(H, [&](int y) {
        for (int x = 0; x < W; ++x) {
            const size_t i = size_t(y) * W + x;
            float r = f.r[i], g = f.g[i], b = f.b[i];
            if (temp != 0 || tint != 0)
                RawMath::whiteBalance(r, g, b, float(temp), float(tint));
            if (expo != 0)
                RawMath::exposure(r, g, b, float(expo));
            if (lensVig != 0) {
                const double d = std::hypot(x - W / 2.0, y - H / 2.0) / rr;
                const float k = float(1 + lensVig * 0.9 * d * d);
                r *= k; g *= k; b *= k;
            }
            if (local) {
                RawMath::clarity(r, g, b, float(clarity), base[i] - broad[i]);
                const float add = float(texture * 1.5) * (base[i] - fine[i]);
                r += add; g += add; b += add;
                RawMath::dehaze(r, g, b, float(dehaze));
            }
            if (tone.active())
                tone.apply(r, g, b);
            if (curve) {
                // Parametric curve: four overlapping regions of the brightness range.
                const float L = std::clamp(RawMath::lum(r, g, b), 0.f, 1.f);
                auto bump = [](float v, float c) { const float d = std::fabs(v - c) / 0.25f; return d < 1 ? 1 - d * d * (3 - 2 * d) : 0.f; };
                const float dl = 0.18f * (cSh * bump(L, 0.125f) + cDa * bump(L, 0.375f) + cLi * bump(L, 0.625f) + cHi * bump(L, 0.875f))
                                 * (L * (1 - L) * 4 * 0.5f + 0.5f);
                r += dl; g += dl; b += dl;
            }
            if (mixer) {
                float h, s, v;
                rgbToHsv(std::max(r, 0.f), std::max(g, 0.f), std::max(b, 0.f), h, s, v);
                if (s > 1e-4f) {
                    float w[8];
                    bandWeights(h, w);
                    float dh = 0, ds = 0, dv = 0;
                    for (int k = 0; k < 8; ++k) {
                        dh += w[k] * hueS[k];
                        ds += w[k] * satS[k];
                        dv += w[k] * lumS[k];
                    }
                    h += dh * 30.f;
                    s = std::clamp(s * (1 + ds), 0.f, 1.f);
                    // Luminance changes fade out for colours close to grey.
                    v = std::max(0.f, v * (1 + dv * 0.6f * std::min(1.f, s * 2)));
                    hsvToRgb(h, s, v, r, g, b);
                }
            }
            if (vib != 0 || sat != 0)
                RawMath::vibranceSaturation(r, g, b, vib, sat);
            if (grading) {
                const float L = std::clamp(RawMath::lum(r, g, b), 0.f, 1.f);
                const float pivot = 0.5f + balance * 0.3f;
                const float width = 0.3f + blending * 0.5f;
                const float ws = std::clamp((pivot - L) / width + 0.5f, 0.f, 1.f);
                const float wh = std::clamp((L - pivot) / width + 0.5f, 0.f, 1.f);
                const float wsS = ws * ws, whS = wh * wh, wm = std::max(0.f, 1 - wsS - whS);
                const float k = 0.6f;
                r += k * (gS.r * gS.sat * wsS + gM.r * gM.sat * wm + gH.r * gH.sat * whS);
                g += k * (gS.g * gS.sat * wsS + gM.g * gM.sat * wm + gH.g * gH.sat * whS);
                b += k * (gS.b * gS.sat * wsS + gM.b * gM.sat * wm + gH.b * gH.sat * whS);
                const float dl = 0.25f * (gS.lumAdj * wsS + gM.lumAdj * wm + gH.lumAdj * whS);
                r += dl; g += dl; b += dl;
            }
            f.r[i] = std::clamp(r, 0.f, 1.f);
            f.g[i] = std::clamp(g, 0.f, 1.f);
            f.b[i] = std::clamp(b, 0.f, 1.f);
        }
    });

    // ---- Detail: sharpening on brightness only, with radius, detail and edge masking.
    const double sharpen = num(p, "sharpen") / 100.0;
    if (sharpen > 0) {
        std::vector<float> L(N);
        for (size_t i = 0; i < N; ++i)
            L[i] = RawMath::lum(f.r[i], f.g[i], f.b[i]);
        std::vector<float> bl = L;
        blurPlane(bl, W, H, num(p, "sharpenRadius", 1.0) * scale);
        const float detail = float(num(p, "sharpenDetail", 25) / 100.0);
        const float masking = float(num(p, "sharpenMasking") / 100.0);
        rows(H, [&](int y) {
            for (int x = 0; x < W; ++x) {
                const size_t i = size_t(y) * W + x;
                float d = L[i] - bl[i];
                // Detail: low values damp small (noisy) differences.
                const float thr = (1 - detail) * 0.02f;
                d = std::fabs(d) < thr ? d * std::fabs(d) / std::max(thr, 1e-6f) : d;
                float m = 1;
                if (masking > 0) {
                    const int xl = std::max(0, x - 1), xr = std::min(W - 1, x + 1), yu = std::max(0, y - 1), yd = std::min(H - 1, y + 1);
                    const float gx = L[size_t(y) * W + xr] - L[size_t(y) * W + xl], gy = L[size_t(yd) * W + x] - L[size_t(yu) * W + x];
                    const float edge = std::min(1.f, std::hypot(gx, gy) * 6);
                    m = std::clamp((edge - masking * 0.8f) / 0.2f + 0.5f, 0.f, 1.f);
                }
                const float add = float(sharpen) * 1.5f * d * m;
                f.r[i] = std::clamp(f.r[i] + add, 0.f, 1.f);
                f.g[i] = std::clamp(f.g[i] + add, 0.f, 1.f);
                f.b[i] = std::clamp(f.b[i] + add, 0.f, 1.f);
            }
        });
    }

    // ---- Effects: post-crop vignette (centred on the canvas) and film grain.
    const double vig = num(p, "vignette") / 100.0, grain = num(p, "grain") / 100.0;
    if (vig != 0 || grain > 0) {
        const double mid = num(p, "vignetteMidpoint", 50) / 100.0;
        const double R = std::hypot(docSize.width() / 2.0, docSize.height() / 2.0);
        const double vcx = docSize.width() / 2.0 - offset.x(), vcy = docSize.height() / 2.0 - offset.y();
        const uint32_t seed = uint32_t(num(p, "seed", 7));
        const float gsize = float(num(p, "grainSize", 25) / 100.0);
        rows(H, [&](int y) {
            for (int x = 0; x < W; ++x) {
                const size_t i = size_t(y) * W + x;
                float r = f.r[i], g = f.g[i], b = f.b[i];
                if (vig != 0) {
                    const double d = std::hypot(x / scale - vcx, y / scale - vcy) / R;
                    const double t = std::clamp((d - (mid * 0.7)) / (1.0 - mid * 0.7 + 1e-6), 0.0, 1.0);
                    const double s = t * t * (3 - 2 * t);
                    if (vig < 0) {
                        const float k = float(1 + vig * 0.85 * s);
                        r *= k; g *= k; b *= k;
                    } else {
                        const float k = float(vig * 0.85 * s);
                        r += (1 - r) * k; g += (1 - g) * k; b += (1 - b) * k;
                    }
                }
                if (grain > 0) {
                    const float n = RawMath::grainNoise(int(x / scale) + offset.x(), int(y / scale) + offset.y(), gsize, 0.5f, seed);
                    RawMath::grain(r, g, b, float(grain), n);
                }
                f.r[i] = std::clamp(r, 0.f, 1.f);
                f.g[i] = std::clamp(g, 0.f, 1.f);
                f.b[i] = std::clamp(b, 0.f, 1.f);
            }
        });
    }
    return store(f, src);
}

void autoWhiteBalance(const QImage& img, double* temp, double* tint)
{
    const QImage s = img.scaled(256, 256, Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32);
    double sr = 0, sg = 0, sb = 0, n = 0;
    for (int y = 0; y < s.height(); ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(s.constScanLine(y));
        for (int x = 0; x < s.width(); ++x) {
            const int r = qRed(row[x]), g = qGreen(row[x]), b = qBlue(row[x]);
            const int mx = std::max({r, g, b});
            if (qAlpha(row[x]) < 128 || mx > 245 || mx < 10)
                continue; // skip clipped and black pixels
            sr += r;
            sg += g;
            sb += b;
            n += 1;
        }
    }
    *temp = *tint = 0;
    if (n < 1)
        return;
    sr /= n;
    sg /= n;
    sb /= n;
    // whiteBalance(): r *= 1 + .25t + .08n, g *= 1 - .18n, b *= 1 - .25t + .08n. Solve for neutral.
    const double m = (sr + sg + sb) / 3;
    const double tn = std::clamp((1 - m / sg) / 0.18, -1.0, 1.0);
    const double kr = m / sr, kb = m / sb;
    const double tt = std::clamp(((kr - 1) - (kb - 1)) / 0.5, -1.0, 1.0);
    *temp = std::round(tt * 100);
    *tint = std::round(tn * 100);
}

QJsonObject autoTone(const QImage& img)
{
    const QImage s = img.scaled(400, 400, Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32);
    std::vector<int> hist(256, 0);
    int n = 0;
    for (int y = 0; y < s.height(); ++y) {
        const QRgb* row = reinterpret_cast<const QRgb*>(s.constScanLine(y));
        for (int x = 0; x < s.width(); ++x) {
            hist[size_t(qGray(row[x]))]++;
            ++n;
        }
    }
    auto pct = [&](double q) {
        int acc = 0;
        for (int i = 0; i < 256; ++i) {
            acc += hist[size_t(i)];
            if (acc >= q * n)
                return i / 255.0;
        }
        return 1.0;
    };
    const double lo = pct(0.005), mid = pct(0.5), hi = pct(0.995);
    QJsonObject o;
    o["exposure"] = std::round(std::clamp(std::log2(0.40 / std::max(0.02, mid)), -1.5, 1.5) * 100) / 100;
    o["whites"] = std::round(std::clamp((0.97 - hi) * 300, -60.0, 60.0));
    o["blacks"] = std::round(std::clamp((lo - 0.02) * -300, -60.0, 60.0));
    o["highlights"] = hi > 0.97 ? -30.0 : 0.0;
    o["shadows"] = mid < 0.35 ? 25.0 : 0.0;
    o["contrast"] = std::round(std::clamp((0.75 - (hi - lo)) * 60, -30.0, 30.0));
    o["vibrance"] = 15.0;
    return o;
}

} // namespace CameraRaw
