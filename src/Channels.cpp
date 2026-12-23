#include "Channels.h"
#include "ColorProfiles.h"
#include "HighBit.h"
#include <QJsonArray>

#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"

#include <QColorSpace>
#include <QColorTransform>
#include <QHash>
#include <QMessageBox>
#include <QSettings>

#include <algorithm>
#include <array>
#include <cmath>

namespace Channels {

const ChannelList& list(const Document* doc)
{
    static const ChannelList empty;
    const Layer* root = doc ? doc->root() : nullptr;
    return root && root->channels ? *root->channels : empty;
}

void setList(Document* doc, const ChannelList& l)
{
    doc->root()->channels = l.list.empty() ? nullptr : std::make_shared<const ChannelList>(l);
    doc->notifyChannelsChanged();
}

const ColorSetup& setup(const Document* doc)
{
    static const ColorSetup rgb;
    const Layer* root = doc ? doc->root() : nullptr;
    return root && root->colorSetup ? *root->colorSetup : rgb;
}

void setSetup(Document* doc, const ColorSetup& s)
{
    doc->root()->colorSetup = std::make_shared<const ColorSetup>(s);
    doc->notifyChannelsChanged();
}

QString modeName(ColorMode m)
{
    switch (m) {
    case ColorMode::Bitmap: return "Bitmap";
    case ColorMode::Grayscale: return "Grayscale";
    case ColorMode::Indexed: return "Index";
    case ColorMode::CMYK: return "CMYK";
    case ColorMode::Lab: return "Lab";
    case ColorMode::Duotone: return "Duotone";
    case ColorMode::Multichannel: return "Multichannel";
    default: return "RGB";
    }
}

QStringList colorChannelNames(ColorMode m)
{
    switch (m) {
    case ColorMode::Bitmap: return {"Bitmap"};
    case ColorMode::Grayscale: return {"Gray"};
    case ColorMode::Indexed: return {"Index"};
    case ColorMode::Duotone: return {"Duotone"};
    case ColorMode::CMYK: return {"Cyan", "Magenta", "Yellow", "Black"};
    case ColorMode::Lab: return {"Lightness", "a", "b"};
    default: return {"Red", "Green", "Blue"};
    }
}

QString compositeName(ColorMode m)
{
    switch (m) {
    case ColorMode::CMYK: return "CMYK";
    case ColorMode::Lab: return "Lab";
    case ColorMode::RGB: return "RGB";
    default: return QString();
    }
}

int luminance(QRgb px)
{
    return std::clamp((qRed(px) * 299 + qGreen(px) * 587 + qBlue(px) * 114 + 500) / 1000, 0, 255);
}

// Printing model: inks are not perfect (cyan absorbs some green, magenta some blue) and paper isn't pure white.
void simpleInkToRgb(double C, double M, double Y, double K, double& R, double& G, double& B)
{
    R = (1 - C) * (1 - 0.06 * M) * (1 - K);
    G = (1 - M) * (1 - 0.10 * C) * (1 - 0.04 * Y) * (1 - K);
    B = (1 - Y) * (1 - 0.12 * M) * (1 - 0.04 * C) * (1 - K);
    R = 0.035 + R * 0.955;
    G = 0.035 + G * 0.955;
    B = 0.04 + B * 0.94;
}

void simpleRgbToInk(double R, double G, double B, double& C, double& M, double& Y, double& K)
{
    // Black generation "medium": black only replaces part of the darkness.
    const double K0 = 1.0 - std::max({R, G, B});
    K = std::clamp(K0 * K0 * 0.85 + K0 * K0 * 0.15 * K0, 0.0, 1.0);
    C = 1 - R;
    M = 1 - G;
    Y = 1 - B;
    // Solve the printing model for C, M, Y with K fixed (a few correction steps).
    for (int it = 0; it < 12; ++it) {
        double r1, g1, b1;
        simpleInkToRgb(C, M, Y, K, r1, g1, b1);
        const double er = r1 - R, eg = g1 - G, eb = b1 - B;
        if (std::abs(er) + std::abs(eg) + std::abs(eb) < 0.0005)
            break;
        const double gain = 1.0 / std::max(0.05, 1 - K);
        C = std::clamp(C + er * gain, 0.0, 1.0);
        M = std::clamp(M + eg * gain, 0.0, 1.0);
        Y = std::clamp(Y + eb * gain, 0.0, 1.0);
    }
}

void rgbToCmyk(int r, int g, int b, int& c, int& m, int& y, int& k)
{
    ColorProfiles::workingCmykRef().toCmyk(r, g, b, c, m, y, k);
}

QRgb cmykToRgb(int c, int m, int y, int k)
{
    return ColorProfiles::workingCmykRef().toRgb(c, m, y, k);
}

namespace {
double toLinear(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }
double fromLinear(double v) { return v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1 / 2.4) - 0.055; }
double labF(double t) { return t > 0.008856 ? std::cbrt(t) : 7.787 * t + 16.0 / 116.0; }
double labFi(double t) { return t > 0.206893 ? t * t * t : (t - 16.0 / 116.0) / 7.787; }
constexpr double kXn = 0.96422, kYn = 1.0, kZn = 0.82521; // D50 (Photoshop Lab)
} // namespace

void rgbToLab(int r, int g, int b, double& L, double& A, double& B)
{
    const double R = toLinear(r / 255.0), G = toLinear(g / 255.0), Bl = toLinear(b / 255.0);
    // sRGB -> XYZ (D50, Bradford adapted)
    const double X = 0.4360747 * R + 0.3850649 * G + 0.1430804 * Bl;
    const double Y = 0.2225045 * R + 0.7168786 * G + 0.0606169 * Bl;
    const double Z = 0.0139322 * R + 0.0971045 * G + 0.7141733 * Bl;
    const double fx = labF(X / kXn), fy = labF(Y / kYn), fz = labF(Z / kZn);
    L = 116 * fy - 16;
    A = 500 * (fx - fy);
    B = 200 * (fy - fz);
}

QRgb labToRgb(double L, double A, double B)
{
    const double fy = (L + 16) / 116, fx = fy + A / 500, fz = fy - B / 200;
    const double X = labFi(fx) * kXn, Y = labFi(fy) * kYn, Z = labFi(fz) * kZn;
    const double R = 3.1338561 * X - 1.6168667 * Y - 0.4906146 * Z;
    const double G = -0.9787684 * X + 1.9161415 * Y + 0.0334540 * Z;
    const double Bl = 0.0719453 * X - 0.2289914 * Y + 1.4052427 * Z;
    auto out = [](double v) { return std::clamp(int(std::lround(fromLinear(std::clamp(v, 0.0, 1.0)) * 255)), 0, 255); };
    return qRgb(out(R), out(G), out(Bl));
}

QColor photoshopColor(int space, int c1, int c2, int c3, int c4)
{
    auto ink = [](int v) { return 255 - v / 257; }; // 0 = full ink
    switch (space) {
    case 0: return QColor(c1 >> 8, c2 >> 8, c3 >> 8);
    case 1: return QColor::fromHsvF(float(c1 / 65536.0), float(c2 / 65535.0), float(c3 / 65535.0)).toRgb();
    case 2: return QColor(cmykToRgb(ink(c1), ink(c2), ink(c3), ink(c4)));
    case 7: return QColor(labToRgb(c1 / 100.0, qint16(c2) / 100.0, qint16(c3) / 100.0));
    case 8: { const int g = 255 - int(std::lround(std::min(c1, 10000) / 10000.0 * 255)); return QColor(g, g, g); }
    default: return QColor();
    }
}

int channelValue(ColorMode m, QRgb px, int c)
{
    switch (m) {
    case ColorMode::Grayscale:
    case ColorMode::Bitmap:
    case ColorMode::Duotone:
    case ColorMode::Indexed:
        return luminance(px);
    case ColorMode::CMYK: {
        int cc, mm, yy, kk;
        rgbToCmyk(qRed(px), qGreen(px), qBlue(px), cc, mm, yy, kk);
        const int v = c == 0 ? cc : c == 1 ? mm : c == 2 ? yy : kk;
        return 255 - v; // shown like Photoshop: ink is dark
    }
    case ColorMode::Lab: {
        double L, A, B;
        rgbToLab(qRed(px), qGreen(px), qBlue(px), L, A, B);
        const double v = c == 0 ? L * 2.55 : (c == 1 ? A : B) + 128;
        return std::clamp(int(std::lround(v)), 0, 255);
    }
    default:
        return c == 0 ? qRed(px) : c == 1 ? qGreen(px) : qBlue(px);
    }
}

// ------------------------------------------------------------------ palettes

std::vector<QRgb> buildPalette(const QImage& src, int kind, int colors)
{
    colors = std::clamp(colors, 2, 256);
    const QImage img = src.convertToFormat(QImage::Format_ARGB32);
    if (kind == 0) {
        // Exact: only possible with 256 colours or fewer.
        QHash<QRgb, int> seen;
        for (int y = 0; y < img.height(); ++y) {
            const QRgb* l = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < img.width(); ++x) {
                seen.insert(l[x] | 0xff000000u, 0);
                if (seen.size() > 256)
                    return buildPalette(src, 2, colors);
            }
        }
        std::vector<QRgb> pal(seen.keyBegin(), seen.keyEnd());
        std::sort(pal.begin(), pal.end());
        return pal;
    }
    if (kind == 1) {
        std::vector<QRgb> pal;
        for (int r = 0; r < 6; ++r)
            for (int g = 0; g < 6; ++g)
                for (int b = 0; b < 6; ++b)
                    pal.push_back(qRgb(r * 51, g * 51, b * 51));
        return pal;
    }
    // Adaptive: median cut on a sample of pixels.
    struct Box { std::vector<QRgb> px; };
    std::vector<QRgb> sample;
    const int step = std::max(1, int(std::sqrt(double(img.width()) * img.height() / 250000.0)));
    for (int y = 0; y < img.height(); y += step) {
        const QRgb* l = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < img.width(); x += step)
            sample.push_back(l[x]);
    }
    std::vector<Box> boxes(1);
    boxes[0].px = std::move(sample);
    auto range = [](const Box& b, int ch) {
        int lo = 255, hi = 0;
        for (QRgb p : b.px) {
            const int v = ch == 0 ? qRed(p) : ch == 1 ? qGreen(p) : qBlue(p);
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        return hi - lo;
    };
    while (int(boxes.size()) < colors) {
        int best = -1, bestScore = 0, bestCh = 0;
        for (int i = 0; i < int(boxes.size()); ++i) {
            if (boxes[size_t(i)].px.size() < 2)
                continue;
            for (int ch = 0; ch < 3; ++ch) {
                const int s = range(boxes[size_t(i)], ch) * int(std::sqrt(double(boxes[size_t(i)].px.size())));
                if (s > bestScore) {
                    bestScore = s;
                    best = i;
                    bestCh = ch;
                }
            }
        }
        if (best < 0)
            break;
        auto& px = boxes[size_t(best)].px;
        auto key = [bestCh](QRgb p) { return bestCh == 0 ? qRed(p) : bestCh == 1 ? qGreen(p) : qBlue(p); };
        std::nth_element(px.begin(), px.begin() + px.size() / 2, px.end(), [&](QRgb a, QRgb b) { return key(a) < key(b); });
        Box other;
        other.px.assign(px.begin() + px.size() / 2, px.end());
        px.resize(px.size() / 2);
        boxes.push_back(std::move(other));
    }
    std::vector<QRgb> pal;
    for (const Box& b : boxes) {
        if (b.px.empty())
            continue;
        qint64 r = 0, g = 0, bl = 0;
        for (QRgb p : b.px) {
            r += qRed(p);
            g += qGreen(p);
            bl += qBlue(p);
        }
        const qint64 n = qint64(b.px.size());
        pal.push_back(qRgb(int(r / n), int(g / n), int(bl / n)));
    }
    return pal;
}

namespace {
int nearest(const std::vector<QRgb>& pal, int r, int g, int b)
{
    int best = 0, bestD = INT32_MAX;
    for (int i = 0; i < int(pal.size()); ++i) {
        const int dr = qRed(pal[size_t(i)]) - r, dg = qGreen(pal[size_t(i)]) - g, db = qBlue(pal[size_t(i)]) - b;
        const int d = dr * dr * 3 + dg * dg * 4 + db * db * 2;
        if (d < bestD) {
            bestD = d;
            best = i;
        }
    }
    return best;
}
} // namespace

QImage mapToPalette(const QImage& src, const std::vector<QRgb>& pal, bool dither)
{
    QImage img = src.convertToFormat(QImage::Format_ARGB32);
    if (pal.empty())
        return img;
    const int w = img.width();
    std::vector<float> err((size_t(w) + 2) * 3 * 2, 0.f);
    QHash<QRgb, int> cache;
    for (int y = 0; y < img.height(); ++y) {
        QRgb* l = reinterpret_cast<QRgb*>(img.scanLine(y));
        float* cur = err.data() + size_t(y % 2) * (size_t(w) + 2) * 3;
        float* nxt = err.data() + size_t((y + 1) % 2) * (size_t(w) + 2) * 3;
        std::fill(nxt, nxt + (size_t(w) + 2) * 3, 0.f);
        for (int x = 0; x < w; ++x) {
            float* e = cur + size_t(x + 1) * 3;
            const int r = std::clamp(int(qRed(l[x]) + (dither ? e[0] : 0)), 0, 255);
            const int g = std::clamp(int(qGreen(l[x]) + (dither ? e[1] : 0)), 0, 255);
            const int b = std::clamp(int(qBlue(l[x]) + (dither ? e[2] : 0)), 0, 255);
            const QRgb key = qRgb(r, g, b);
            auto it = cache.find(key);
            const int idx = it != cache.end() ? it.value() : *cache.insert(key, nearest(pal, r, g, b));
            const QRgb p = pal[size_t(idx)];
            if (dither) {
                const float er[3] = {float(r - qRed(p)), float(g - qGreen(p)), float(b - qBlue(p))};
                for (int c = 0; c < 3; ++c) {
                    cur[size_t(x + 2) * 3 + c] += er[c] * 7 / 16;
                    nxt[size_t(x) * 3 + c] += er[c] * 3 / 16;
                    nxt[size_t(x + 1) * 3 + c] += er[c] * 5 / 16;
                    nxt[size_t(x + 2) * 3 + c] += er[c] * 1 / 16;
                }
            }
            l[x] = qRgba(qRed(p), qGreen(p), qBlue(p), qAlpha(l[x]));
        }
        if (cache.size() > 200000)
            cache.clear();
    }
    return img;
}

void applyModeLook(const ColorSetup& s, QImage& img, const QRect& rect)
{
    const QRect r = rect & img.rect();
    switch (s.mode) {
    case ColorMode::Grayscale:
    case ColorMode::Bitmap:
        for (int y = r.top(); y <= r.bottom(); ++y) {
            QRgb* l = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = r.left(); x <= r.right(); ++x) {
                const QRgb p = l[x];
                const int a = qAlpha(p);
                if (!a)
                    continue;
                // Premultiplied: grey of premultiplied values stays premultiplied.
                int v = luminance(p);
                if (s.mode == ColorMode::Bitmap)
                    v = (a == 0 || v * 255 / a >= 128) ? a : 0;
                l[x] = qRgba(v, v, v, a);
            }
        }
        break;
    case ColorMode::Duotone: {
        const std::vector<DuotoneInk> inks = duotoneInks(s);
        QRgb lut[256];
        for (int g = 0; g < 256; ++g)
            lut[g] = duotoneColor(inks, g);
        for (int y = r.top(); y <= r.bottom(); ++y) {
            QRgb* l = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = r.left(); x <= r.right(); ++x) {
                const int a = qAlpha(l[x]);
                if (!a)
                    continue;
                const QRgb c = lut[luminance(qUnpremultiply(l[x]))];
                l[x] = qPremultiply(qRgba(qRed(c), qGreen(c), qBlue(c), a));
            }
        }
        break;
    }
    case ColorMode::Indexed: {
        if (s.palette.empty())
            break;
        QHash<QRgb, QRgb> cache;
        for (int y = r.top(); y <= r.bottom(); ++y) {
            QRgb* l = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = r.left(); x <= r.right(); ++x) {
                const int a = qAlpha(l[x]);
                if (!a)
                    continue;
                const QRgb u = qUnpremultiply(l[x]) | 0xff000000u;
                auto it = cache.find(u);
                QRgb p;
                if (it != cache.end()) {
                    p = it.value();
                } else {
                    p = s.palette[size_t(nearest(s.palette, qRed(u), qGreen(u), qBlue(u)))];
                    cache.insert(u, p);
                }
                l[x] = qPremultiply(qRgba(qRed(p), qGreen(p), qBlue(p), a));
            }
        }
        break;
    }
    default:
        break;
    }
}

QImage channelImage(const Document* doc, int channel)
{
    const ColorMode m = setup(doc).mode;
    const QImage& comp = doc->image();
    QImage out(comp.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < comp.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(comp.constScanLine(y));
        uchar* o = out.scanLine(y);
        for (int x = 0; x < comp.width(); ++x) {
            // Flattened onto white, like Photoshop's channels.
            const QRgb p = s[x];
            const int a = qAlpha(p);
            const QRgb flat = qRgb(qRed(p) + 255 - a, qGreen(p) + 255 - a, qBlue(p) + 255 - a);
            o[x] = uchar(channelValue(m, flat, channel));
        }
    }
    return out;
}

void remap(Document* doc, const std::function<QImage(const QImage&)>& fn)
{
    if (!doc->root()->channels)
        return;
    ChannelList l = *doc->root()->channels;
    for (AlphaChannel& c : l.list)
        c.image = fn(c.image).convertToFormat(QImage::Format_Grayscale8);
    doc->root()->channels = std::make_shared<const ChannelList>(l);
}

namespace {
// A spot ink on top of the picture. The working spot profile (Dot Gain) says how much of the paper the
// ink covers; solidity 0 = a clear ink that lets the picture through, 100 = it hides what is below.
struct SpotInk {
    std::array<float, 256> cover{};
    std::array<float, 256> lin{};
    std::array<uchar, 4097> enc{};
    explicit SpotInk(bool on)
    {
        if (!on)
            return;
        cover = ColorProfiles::spotCoverage();
        for (int i = 0; i < 256; ++i)
            lin[size_t(i)] = float(toLinear(i / 255.0));
        for (int i = 0; i <= 4096; ++i) // finer steps in the dark: indexed by the square root
            enc[size_t(i)] = uchar(std::clamp(int(std::lround(fromLinear(i / 4096.0 * i / 4096.0) * 255)), 0, 255));
    }
    QRgb print(QRgb under, QRgb inkColor, int amount, int solidity) const
    {
        const float a = cover[size_t(amount)], s = solidity / 100.f;
        const int paper = 255 - qAlpha(under); // premultiplied: on white
        auto one = [&](int u, int i) {
            const float below = lin[size_t(std::min(255, u + paper))], in = lin[size_t(i)];
            const float full = in * (s + (1 - s) * below);
            const float v = below * (1 - a) + full * a;
            return int(enc[size_t(std::clamp(int(std::sqrt(v) * 4096.f + 0.5f), 0, 4096))]);
        };
        return qRgb(one(qRed(under), qRed(inkColor)), one(qGreen(under), qGreen(inkColor)), one(qBlue(under), qBlue(inkColor)));
    }
};
} // namespace

bool needsDisplayPass(const Document* doc, const DisplayOptions& o)
{
    if (!doc)
        return false;
    if (o.proof || o.gamutWarning || doc->showsSingleChannels())
        return true;
    const ColorSetup& s = setup(doc);
    return !ColorProfiles::isSrgb(s.icc) || !ColorProfiles::monitorProfile().isEmpty();
}

QImage displayImage(const Document* doc, const QRect& srcRect, const QSize& outSize, const DisplayOptions& o)
{
    const QImage& comp = doc->image();
    const QRect sr = srcRect & comp.rect();
    if (sr.isEmpty() || outSize.isEmpty())
        return QImage();
    const bool scale = outSize != sr.size();
    QImage base = comp.copy(sr);
    if (scale)
        base = base.scaled(outSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    base = base.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const ColorSetup& cs = setup(doc);
    const ColorMode mode = cs.mode;
    const int nc = colorChannelNames(mode).size();
    std::vector<int> shown;
    for (int i = 0; i < nc; ++i)
        if (doc->channelVisible(i))
            shown.push_back(i);
    const auto& alphas = list(doc).list;
    std::vector<int> overlays;
    for (int i = 0; i < int(alphas.size()); ++i)
        if (doc->channelVisible(kAlphaBase + i))
            overlays.push_back(i);
    std::vector<QImage> alphaParts;
    for (int i : overlays) {
        QImage a = alphas[size_t(i)].image.copy(sr);
        if (scale)
            a = a.scaled(outSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        alphaParts.push_back(a.convertToFormat(QImage::Format_Grayscale8));
    }
    // Profile: show the document's colours through the monitor's profile (sRGB when unknown).
    const ColorProfiles::Settings cms = ColorProfiles::settings();
    const auto toScreen = ColorProfiles::transform(cs.icc, ColorProfiles::monitorProfile(), cms.intent, cms.blackPoint);
    // Proofing: the document's RGB -> proof CMYK profile -> back.
    std::shared_ptr<const ColorProfiles::Cmyk> proofInk;
    if (o.proof || o.gamutWarning)
        proofInk = ColorProfiles::cmyk(o.proofIcc, cs.icc);
    const bool allColor = int(shown.size()) == nc;
    const bool anySpot = std::any_of(overlays.begin(), overlays.end(), [&](int i) { return alphas[size_t(i)].spot; });
    const SpotInk ink(anySpot);
    const bool alphaAlone = shown.empty() && !overlays.empty();
    QImage out(base.size(), QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < base.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(base.constScanLine(y));
        QRgb* d = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < base.width(); ++x) {
            QRgb p = s[x];
            if (allColor) {
                if (o.proof || o.gamutWarning) {
                    const QRgb u = qUnpremultiply(p);
                    int c, m, yy, k;
                    proofInk->toCmyk(qRed(u), qGreen(u), qBlue(u), c, m, yy, k);
                    const QRgb q = proofInk->toRgb(c, m, yy, k);
                    const int diff = std::abs(qRed(q) - qRed(u)) + std::abs(qGreen(q) - qGreen(u)) + std::abs(qBlue(q) - qBlue(u));
                    QRgb res = o.proof ? q : u;
                    if (o.gamutWarning && diff > 60)
                        res = qRgb(128, 128, 128);
                    p = qPremultiply(qRgba(qRed(res), qGreen(res), qBlue(res), qAlpha(u)));
                }
                if (toScreen && qAlpha(p))
                    p = qPremultiply(toScreen->map(qUnpremultiply(p)));
            } else if (alphaAlone) {
                const AlphaChannel& ac = alphas[size_t(overlays.front())];
                int v = alphaParts.front().constScanLine(y)[x];
                if (!ac.colorMasked)
                    v = 255 - v;
                p = qRgb(v, v, v);
            } else {
                // Flatten on white, then show the visible channels.
                const int a = qAlpha(p);
                const QRgb flat = qRgb(qRed(p) + 255 - a, qGreen(p) + 255 - a, qBlue(p) + 255 - a);
                if (shown.size() == 1 || mode != ColorMode::RGB) {
                    const int v = channelValue(mode, flat, shown.front());
                    p = qRgb(v, v, v);
                } else {
                    auto keep = [&shown](int c, int v) { return std::find(shown.begin(), shown.end(), c) != shown.end() ? v : 0; };
                    p = qRgb(keep(0, qRed(flat)), keep(1, qGreen(flat)), keep(2, qBlue(flat)));
                }
            }
            // Alpha channel overlays (in their colour), like Quick Mask.
            for (size_t k = alphaAlone ? 1 : 0; k < overlays.size(); ++k) {
                const AlphaChannel& ac = alphas[size_t(overlays[k])];
                int v = alphaParts[k].constScanLine(y)[x];
                if (ac.spot) {
                    if (v)
                        p = ink.print(p, ac.color.rgb(), v, ac.opacity);
                    continue;
                }
                const int amount = (ac.colorMasked ? 255 - v : v) * ac.opacity / 100;
                if (!amount)
                    continue;
                const int ia = 255 - amount;
                auto mix = [&](int c, int t) { return (c * ia + t * amount) / 255; };
                const int a = qAlpha(p);
                const QRgb flat = qRgb(qRed(p) + 255 - a, qGreen(p) + 255 - a, qBlue(p) + 255 - a);
                p = qRgb(mix(qRed(flat), ac.color.red()), mix(qGreen(flat), ac.color.green()), mix(qBlue(flat), ac.color.blue()));
            }
            d[x] = p;
        }
    }
    return out;
}

QString profileName(const QByteArray& icc)
{
    const QString d = ColorProfiles::describe(icc);
    return d.isEmpty() ? QString("Unknown profile") : d;
}

void convertPixels(Document* doc, const QByteArray& fromIcc, const QByteArray& toIcc, int intent, int blackPoint)
{
    const ColorProfiles::Settings st = ColorProfiles::settings();
    const auto t = ColorProfiles::transform(fromIcc, toIcc, intent < 0 ? st.intent : intent,
                                            blackPoint < 0 ? st.blackPoint : blackPoint != 0);
    if (!t)
        return;
    ImageOps::forEachLayer(doc->root(), [&](Layer* l) {
        if (l->isGroup || l->image.isNull() || l->isSpecial())
            return;
        if (HighBit::has(*l)) {
            QImage hi = HighBit::merged16(*l);
            ColorProfiles::convertImage(hi, *t);
            HighBit::set16(l, hi);
        } else {
            ColorProfiles::convertImage(l->image, *t);
        }
    });
}

void applyOpenPolicy(Document* doc, const QByteArray& embeddedIn)
{
    const ColorProfiles::Settings st = ColorProfiles::settings();
    const QByteArray embedded = ColorProfiles::spaceOf(embeddedIn) == ColorProfiles::Space::Rgb ? embeddedIn : QByteArray();
    const QByteArray working = ColorProfiles::workingRgb();
    if (embeddedIn.isEmpty()) {
        // Untagged: shown as sRGB (or the working space when that is what Color Settings says).
        if (st.rgbPolicy != 0 && st.askMissing && !ColorProfiles::isSrgb(working))
            doc->setProperty("pepProfileQuestion", 2);
        return;
    }
    if (ColorProfiles::sameColors(embedded, working) || (embedded.isEmpty() && working.isEmpty())) {
        ColorSetup s = setup(doc);
        s.icc = working;
        doc->root()->colorSetup = std::make_shared<const ColorSetup>(s);
        return;
    }
    ColorSetup s = setup(doc);
    switch (st.rgbPolicy) {
    case 0: // off: ignore the profile
        return;
    case 2: { // convert to the working space
        convertPixels(doc, embedded, working);
        s.icc = working;
        doc->loadWarnings() << QString("The image's color profile (%1) was converted to the working space (%2).")
                                   .arg(profileName(embedded), profileName(working));
        break;
    }
    default:
        s.icc = embedded;
        if (st.askMismatchOpen)
            doc->setProperty("pepProfileQuestion", 1);
        break;
    }
    doc->root()->colorSetup = std::make_shared<const ColorSetup>(s);
    doc->refresh();
}

void applyOpenPolicyCmyk(Document* doc, const QByteArray& embedded)
{
    const ColorProfiles::Settings st = ColorProfiles::settings();
    if (ColorProfiles::spaceOf(embedded) != ColorProfiles::Space::Cmyk || st.cmykPolicy == 0)
        return;
    ColorSetup s = setup(doc);
    // The pixels were already decoded with the file's profile; "convert" just retags to the working CMYK.
    if (st.cmykPolicy == 2 || ColorProfiles::sameColors(embedded, ColorProfiles::workingCmyk()))
        s.cmykIcc.clear();
    else
        s.cmykIcc = embedded;
    doc->root()->colorSetup = std::make_shared<const ColorSetup>(s);
}

QImage selectionOrAll(const Document* doc)
{
    if (doc->hasSelection())
        return doc->selection();
    QImage all(doc->size(), QImage::Format_Grayscale8);
    all.fill(255);
    return all;
}

// ------------------------------------------------------------------ gray profiles

void mapGray(Document* doc, const QByteArray& grayIcc, bool toDisplay)
{
    const auto lut = ColorProfiles::grayLut(grayIcc);
    if (!lut)
        return;
    const uchar* t8 = toDisplay ? lut->toDisplay : lut->toDevice;
    const std::vector<quint16>& t16 = toDisplay ? lut->toDisplay16 : lut->toDevice16;
    ImageOps::forEachLayer(doc->root(), [&](Layer* l) {
        if (l->isGroup || l->image.isNull() || l->isSpecial())
            return;
        if (HighBit::has(*l) && !HighBit::isFloatImage(l->hi)) {
            QImage hi = HighBit::merged16(*l).convertToFormat(QImage::Format_RGBA64);
            for (int y = 0; y < hi.height(); ++y) {
                QRgba64* line = reinterpret_cast<QRgba64*>(hi.scanLine(y));
                for (int x = 0; x < hi.width(); ++x) {
                    const quint16 v = t16[line[x].green()];
                    line[x] = qRgba64(v, v, v, line[x].alpha());
                }
            }
            HighBit::set16(l, hi.convertToFormat(QImage::Format_RGBA64_Premultiplied));
            return;
        }
        QImage& img = l->image;
        for (int y = 0; y < img.height(); ++y) {
            QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = 0; x < img.width(); ++x) {
                if (!qAlpha(line[x]))
                    continue;
                const QRgb u = qUnpremultiply(line[x]);
                const int v = t8[luminance(u)];
                line[x] = qPremultiply(qRgba(v, v, v, qAlpha(u)));
            }
        }
        if (HighBit::has(*l))
            l->hi = QImage(); // 32-bit grey: the mapped 8-bit values are used
    });
    doc->refresh();
}

void applyGrayOpen(Document* doc, const QByteArray& grayIcc)
{
    ColorSetup s = setup(doc);
    if (s.mode != ColorMode::Grayscale || ColorProfiles::spaceOf(grayIcc) != ColorProfiles::Space::Gray
        || ColorProfiles::sameColors(grayIcc, ColorProfiles::builtinGray(0))) // (our own: the numbers as they are)
        return;
    mapGray(doc, grayIcc, true);
    s.grayIcc = grayIcc;
    doc->root()->colorSetup = std::make_shared<const ColorSetup>(s);
    doc->refresh();
}

// ------------------------------------------------------------------ mode conversion

void reprint(Document* doc, const QByteArray& fromCmyk, const QByteArray& toCmyk)
{
    const auto from = ColorProfiles::cmyk(fromCmyk), to = ColorProfiles::cmyk(toCmyk);
    if (!from || !to)
        return;
    ImageOps::forEachLayer(doc->root(), [&](Layer* l) {
        if (l->isGroup || l->image.isNull() || l->isSpecial())
            return;
        for (int y = 0; y < l->image.height(); ++y) {
            QRgb* line = reinterpret_cast<QRgb*>(l->image.scanLine(y));
            for (int x = 0; x < l->image.width(); ++x) {
                if (!qAlpha(line[x]))
                    continue;
                const QRgb u = qUnpremultiply(line[x]);
                int c, m, yy, k;
                from->toCmyk(qRed(u), qGreen(u), qBlue(u), c, m, yy, k);
                const QRgb q = to->toRgb(c, m, yy, k);
                line[x] = qPremultiply(qRgba(qRed(q), qGreen(q), qBlue(q), qAlpha(u)));
            }
        }
    });
}

bool convertMode(Document* doc, ColorMode to, QWidget* parent, QString* why, const QByteArray& cmykIcc)
{
    Q_UNUSED(parent);
    ColorSetup s = setup(doc);
    const ColorMode from = s.mode;
    if (from == to)
        return true;
    auto eachPixelLayer = [doc](const std::function<void(QRgb&)>& fn) {
        ImageOps::forEachLayer(doc->root(), [&](Layer* l) {
            if (l->isGroup || l->image.isNull() || l->isSpecial())
                return;
            QImage& img = l->image;
            for (int y = 0; y < img.height(); ++y) {
                QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
                for (int x = 0; x < img.width(); ++x) {
                    if (!qAlpha(line[x]))
                        continue;
                    QRgb u = qUnpremultiply(line[x]);
                    fn(u);
                    line[x] = qPremultiply(u);
                }
            }
        });
    };
    QString history = "Convert to " + modeName(to);
    switch (to) {
    case ColorMode::Grayscale:
        if (from != ColorMode::Bitmap && from != ColorMode::Duotone)
            eachPixelLayer([](QRgb& p) {
                const int v = luminance(p);
                p = qRgba(v, v, v, qAlpha(p));
            });
        if (from == ColorMode::Bitmap)
            history = "Grayscale";
        if (from != ColorMode::Bitmap && from != ColorMode::Duotone) {
            // The working gray profile says how the greys are saved (Gray Gamma 2.2 = as they are).
            const QByteArray wg = ColorProfiles::workingGray();
            s.grayIcc = ColorProfiles::sameColors(wg, ColorProfiles::builtinGray(2.2)) ? QByteArray() : wg;
        }
        break;
    case ColorMode::CMYK: {
        // CMYK documents keep sRGB pixels that show the printed result: convert from the document's
        // RGB profile, then bring colours into the printable range of the CMYK profile.
        if (!s.icc.isEmpty()) {
            convertPixels(doc, s.icc, QByteArray());
            s.icc.clear();
        }
        const QByteArray dest = cmykIcc.isEmpty() ? ColorProfiles::workingCmyk() : cmykIcc;
        const auto ink = ColorProfiles::cmyk(dest);
        eachPixelLayer([&ink](QRgb& p) {
            int c, m, y, k;
            ink->toCmyk(qRed(p), qGreen(p), qBlue(p), c, m, y, k);
            const QRgb q = ink->toRgb(c, m, y, k);
            p = qRgba(qRed(q), qGreen(q), qBlue(q), qAlpha(p));
        });
        s.cmykIcc = dest == ColorProfiles::workingCmyk() && dest == ColorProfiles::builtinCmyk() ? QByteArray() : dest;
        break;
    }
    case ColorMode::Bitmap:
    case ColorMode::Duotone:
        if (from != ColorMode::Grayscale) {
            if (why)
                *why = QString("Only Grayscale images can be converted to %1. Convert to Grayscale first.").arg(modeName(to));
            return false;
        }
        break;
    case ColorMode::Indexed:
    case ColorMode::RGB:
    case ColorMode::Lab:
    case ColorMode::Multichannel:
        break;
    }
    if (from == ColorMode::Indexed || from == ColorMode::Bitmap || from == ColorMode::Duotone) {
        // Bake the look of the old mode into the pixels.
        ImageOps::forEachLayer(doc->root(), [&s](Layer* l) {
            if (!l->isGroup && !l->image.isNull() && !l->isSpecial())
                applyModeLook(s, l->image, l->image.rect());
        });
    }
    if (from == ColorMode::CMYK && to != ColorMode::CMYK)
        s.cmykIcc.clear();
    if (to != ColorMode::Grayscale && to != ColorMode::Duotone && to != ColorMode::Bitmap)
        s.grayIcc.clear();
    if (from == ColorMode::CMYK && to == ColorMode::RGB) {
        // Into the working RGB space, like the reference app.
        const QByteArray working = ColorProfiles::workingRgb();
        if (!ColorProfiles::isSrgb(working)) {
            convertPixels(doc, QByteArray(), working);
            s.icc = working;
        }
    }
    s.mode = to;
    if (to != ColorMode::Indexed)
        s.palette.clear();
    doc->root()->colorSetup = std::make_shared<const ColorSetup>(s);
    doc->commit(history);
    doc->notifyChannelsChanged();
    return true;
}

const std::vector<double>& duotoneInputs()
{
    static const std::vector<double> in = {0, 5, 10, 20, 30, 40, 50, 60, 70, 80, 90, 95, 100};
    return in;
}

double inkAmount(const DuotoneInk& ink, double t)
{
    t = std::clamp(t, 0.0, 1.0);
    const auto& in = duotoneInputs();
    // Points that are set (0 and 100 always count, as straight-line ends if unset).
    std::vector<std::pair<double, double>> pts;
    for (size_t i = 0; i < in.size(); ++i) {
        double v = i < ink.curve.size() ? ink.curve[i] : -1;
        if (v < 0 && (i == 0 || i + 1 == in.size()))
            v = in[i];
        if (v >= 0)
            pts.push_back({in[i] / 100.0, std::clamp(v, 0.0, 100.0) / 100.0});
    }
    if (pts.size() < 2)
        return t;
    for (size_t i = 1; i < pts.size(); ++i)
        if (t <= pts[i].first) {
            const double span = pts[i].first - pts[i - 1].first;
            const double f = span > 0 ? (t - pts[i - 1].first) / span : 0;
            return pts[i - 1].second + (pts[i].second - pts[i - 1].second) * f;
        }
    return pts.back().second;
}

std::vector<DuotoneInk> duotoneInks(const ColorSetup& s)
{
    if (!s.inks.empty())
        return s.inks;
    DuotoneInk ink;
    ink.name = "Ink 1";
    ink.color = s.duotone;
    return {ink};
}

QRgb duotoneColor(const std::vector<DuotoneInk>& inks, int grey)
{
    // Inks print on top of each other: each one multiplies the paper colour.
    const double t = 1.0 - grey / 255.0;
    double r = 1, g = 1, b = 1;
    for (const DuotoneInk& ink : inks) {
        const double a = inkAmount(ink, t);
        r *= 1 - a * (1 - ink.color.redF());
        g *= 1 - a * (1 - ink.color.greenF());
        b *= 1 - a * (1 - ink.color.blueF());
    }
    auto c8 = [](double v) { return std::clamp(int(std::lround(v * 255)), 0, 255); };
    return qRgb(c8(r), c8(g), c8(b));
}

QJsonObject duotoneToJson(const ColorSetup& s)
{
    QJsonArray arr;
    for (const DuotoneInk& ink : duotoneInks(s)) {
        QJsonObject o;
        o["name"] = ink.name;
        o["color"] = ink.color.name();
        QJsonArray c;
        for (double v : ink.curve)
            c.append(v);
        o["curve"] = c;
        arr.append(o);
    }
    QJsonObject o;
    o["inks"] = arr;
    return o;
}

void duotoneFromJson(ColorSetup& s, const QJsonObject& o)
{
    s.inks.clear();
    for (const QJsonValue& v : o["inks"].toArray()) {
        const QJsonObject io = v.toObject();
        DuotoneInk ink;
        ink.name = io["name"].toString();
        ink.color = QColor(io["color"].toString());
        for (const QJsonValue& c : io["curve"].toArray())
            ink.curve.push_back(c.toDouble());
        s.inks.push_back(ink);
        if (s.inks.size() == 4)
            break;
    }
    if (!s.inks.empty())
        s.duotone = s.inks.front().color;
}

} // namespace Channels
