#include "Adjustments.h"
#include "GradientDef.h"
#include "Channels.h"
#include "ColorProfiles.h"
#include "HighBit.h"

#include "Document.h"
#include "Layer.h"
#include "PsdDescriptor.h"
#include "RawMath.h"

#include <QJsonArray>
#include <QPainter>
#include <QPainterPath>
#include <functional>
#include <QtEndian>

#include <algorithm>
#include <cmath>

namespace {

constexpr int kLut = 1024;

inline float clamp01(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }
inline float lum(float r, float g, float b) { return 0.3f * r + 0.59f * g + 0.11f * b; }

void setLum(float& r, float& g, float& b, float l)
{
    const float d = l - lum(r, g, b);
    r += d;
    g += d;
    b += d;
    const float L = lum(r, g, b);
    const float n = std::min({r, g, b}), x = std::max({r, g, b});
    if (n < 0.f && L - n > 1e-6f) {
        r = L + (r - L) * L / (L - n);
        g = L + (g - L) * L / (L - n);
        b = L + (b - L) * L / (L - n);
    }
    if (x > 1.f && x - L > 1e-6f) {
        r = L + (r - L) * (1.f - L) / (x - L);
        g = L + (g - L) * (1.f - L) / (x - L);
        b = L + (b - L) * (1.f - L) / (x - L);
    }
}

void rgbToHsl(float r, float g, float b, float& h, float& s, float& l)
{
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b});
    l = (mx + mn) / 2.f;
    if (mx - mn < 1e-6f) {
        h = s = 0.f;
        return;
    }
    const float d = mx - mn;
    s = l > 0.5f ? d / (2.f - mx - mn) : d / (mx + mn);
    if (mx == r)
        h = (g - b) / d + (g < b ? 6.f : 0.f);
    else if (mx == g)
        h = (b - r) / d + 2.f;
    else
        h = (r - g) / d + 4.f;
    h /= 6.f;
}

float hue2rgb(float p, float q, float t)
{
    if (t < 0.f) t += 1.f;
    if (t > 1.f) t -= 1.f;
    if (t < 1.f / 6.f) return p + (q - p) * 6.f * t;
    if (t < 0.5f) return q;
    if (t < 2.f / 3.f) return p + (q - p) * (2.f / 3.f - t) * 6.f;
    return p;
}

void hslToRgb(float h, float s, float l, float& r, float& g, float& b)
{
    if (s <= 0.f) {
        r = g = b = l;
        return;
    }
    const float q = l < 0.5f ? l * (1.f + s) : l + s - l * s;
    const float p = 2.f * l - q;
    r = hue2rgb(p, q, h + 1.f / 3.f);
    g = hue2rgb(p, q, h);
    b = hue2rgb(p, q, h - 1.f / 3.f);
}

QJsonArray arr(std::initializer_list<double> v)
{
    QJsonArray a;
    for (double d : v)
        a.append(d);
    return a;
}

double num(const QJsonObject& o, const char* k, double def = 0)
{
    return o.contains(k) ? o.value(k).toDouble(def) : def;
}

QColor color(const QJsonObject& o, const char* k, const QColor& def)
{
    const QColor c(o.value(k).toString());
    return c.isValid() ? c : def;
}

// Monotone cubic through the points (0..255 space).
std::vector<float> curve(const QJsonArray& flat)
{
    std::vector<double> xs, ys;
    for (int i = 0; i + 1 < flat.size(); i += 2) {
        xs.push_back(flat[i].toDouble());
        ys.push_back(flat[i + 1].toDouble());
    }
    std::vector<float> out(kLut);
    const size_t n = xs.size();
    if (n < 2) {
        for (int i = 0; i < kLut; ++i)
            out[size_t(i)] = i / float(kLut - 1);
        return out;
    }
    std::vector<double> m(n), d(n - 1);
    for (size_t i = 0; i + 1 < n; ++i)
        d[i] = (ys[i + 1] - ys[i]) / std::max(1e-6, xs[i + 1] - xs[i]);
    m[0] = d[0];
    m[n - 1] = d[n - 2];
    for (size_t i = 1; i + 1 < n; ++i)
        m[i] = (d[i - 1] * d[i] <= 0) ? 0 : (d[i - 1] + d[i]) / 2;
    for (size_t i = 0; i + 1 < n; ++i) {
        if (d[i] == 0) {
            m[i] = m[i + 1] = 0;
            continue;
        }
        const double a = m[i] / d[i], b = m[i + 1] / d[i];
        const double s = a * a + b * b;
        if (s > 9) {
            const double t = 3 / std::sqrt(s);
            m[i] = t * a * d[i];
            m[i + 1] = t * b * d[i];
        }
    }
    for (int i = 0; i < kLut; ++i) {
        const double x = i * 255.0 / (kLut - 1);
        double y;
        if (x <= xs[0])
            y = ys[0];
        else if (x >= xs[n - 1])
            y = ys[n - 1];
        else {
            size_t k = 0;
            while (k + 1 < n && xs[k + 1] < x)
                ++k;
            const double h = xs[k + 1] - xs[k];
            const double t = (x - xs[k]) / h;
            const double t2 = t * t, t3 = t2 * t;
            y = (2 * t3 - 3 * t2 + 1) * ys[k] + (t3 - 2 * t2 + t) * h * m[k] + (-2 * t3 + 3 * t2) * ys[k + 1] +
                (t3 - t2) * h * m[k + 1];
        }
        out[size_t(i)] = float(std::clamp(y / 255.0, 0.0, 1.0));
    }
    return out;
}

// v to the power g. Brightening curves (g below 1) would start straight up from black: Photoshop limits the slope there.
double gammaCurve(double v, double g)
{
    if (v <= 0.0)
        return 0.0;
    const double y = std::pow(v, g);
    if (g >= 1.0)
        return y;
    const double line = std::max(1.0, 6.1 - 4.83 * g) * v;
    return std::pow(std::pow(line, -8.0) + std::pow(y, -8.0), -1.0 / 8.0);
}

// A curve through values at 0, 15, 30 ... 255.
double through(const std::array<double, 18>& y, double x)
{
    const double f = std::clamp(x, 0.0, 255.0) / 15.0;
    const int i = std::min(int(f), 16);
    const double t = f - i, a = y[size_t(i)], b = y[size_t(i) + 1];
    const double before = i > 0 ? y[size_t(i) - 1] : 2 * a - b, after = i < 16 ? y[size_t(i) + 2] : 2 * b - a;
    const double m1 = (b - before) / 2, m2 = (after - a) / 2;
    return ((2 * t - 3) * t * t + 1) * a + ((t - 2) * t + 1) * t * m1 + (3 - 2 * t) * t * t * b + (t - 1) * t * t * m2;
}

// Brightness and Contrast (not the legacy kind): the curves Photoshop draws, measured at some amounts and blended
// for the ones between.
double measured(const std::vector<std::pair<double, std::array<double, 18>>>& t, double amount, double x)
{
    amount = std::clamp(amount, t.front().first, t.back().first);
    size_t i = 0;
    while (i + 2 < t.size() && amount > t[i + 1].first)
        ++i;
    // A parabola through three neighbouring curves.
    const size_t k = std::min(i, t.size() - 3);
    const double x0 = t[k].first, x1 = t[k + 1].first, x2 = t[k + 2].first;
    const double y0 = through(t[k].second, x), y1 = through(t[k + 1].second, x), y2 = through(t[k + 2].second, x);
    return std::clamp(y0 * (amount - x1) * (amount - x2) / ((x0 - x1) * (x0 - x2)) +
                          y1 * (amount - x0) * (amount - x2) / ((x1 - x0) * (x1 - x2)) +
                          y2 * (amount - x0) * (amount - x1) / ((x2 - x0) * (x2 - x1)),
                      0.0, 255.0);
}

double brightnessContrast(double v, double brightness, double contrast)
{
    static const std::vector<std::pair<double, std::array<double, 18>>> bright = {
        {-150, {0, 6, 12, 17, 23, 29, 35, 41, 47, 53, 59, 65, 73, 81, 92, 107, 131, 255}},
        {-100, {0, 8, 16, 24, 32, 40, 48, 56, 64, 72, 81, 90, 101, 114, 129, 148, 177, 255}},
        {-50, {0, 11, 22, 33, 44, 55, 66, 77, 88, 99, 110, 123, 136, 151, 168, 187, 212, 255}},
        {-20, {0, 13, 26, 40, 53, 66, 79, 93, 106, 119, 132, 146, 159, 174, 189, 206, 227, 255}},
        {0, {0, 15, 30, 45, 60, 75, 90, 105, 120, 135, 150, 165, 180, 195, 210, 225, 240, 255}},
        {20, {0, 17, 34, 51, 68, 85, 102, 119, 136, 153, 170, 186, 201, 215, 228, 239, 248, 255}},
        {50, {0, 21, 41, 62, 82, 103, 123, 143, 162, 179, 194, 208, 220, 230, 239, 246, 251, 255}},
        {100, {0, 28, 56, 85, 113, 140, 164, 185, 202, 215, 226, 235, 241, 246, 249, 252, 253, 255}},
        {150, {0, 39, 77, 116, 153, 184, 207, 223, 234, 242, 247, 250, 252, 253, 254, 254, 255, 255}}};
    static const std::vector<std::pair<double, std::array<double, 18>>> contra = {
        {-50, {0, 20, 39, 56, 72, 87, 100, 112, 123, 132, 143, 155, 168, 183, 199, 216, 235, 255}},
        {-25, {0, 18, 34, 51, 66, 81, 95, 109, 121, 134, 146, 160, 174, 189, 204, 221, 237, 255}},
        {0, {0, 15, 30, 45, 60, 75, 90, 105, 120, 135, 150, 165, 180, 195, 210, 225, 240, 255}},
        {20, {0, 13, 27, 41, 55, 70, 86, 102, 119, 136, 153, 169, 185, 200, 214, 228, 242, 255}},
        {50, {0, 10, 21, 34, 48, 63, 80, 98, 117, 138, 157, 175, 192, 207, 221, 234, 245, 255}},
        {75, {0, 7, 17, 28, 42, 57, 75, 94, 116, 139, 161, 180, 198, 213, 227, 238, 248, 255}},
        {100, {0, 5, 13, 23, 36, 52, 70, 91, 115, 140, 164, 185, 203, 219, 232, 242, 250, 255}}};
    double x = v * 255.0;
    if (brightness != 0)
        x = measured(bright, brightness, x);
    if (contrast != 0)
        x = measured(contra, contrast, x);
    return x / 255.0;
}

// sRGB values 0..1 to linear light and back, from tables.
float toLinear(float v)
{
    static const std::vector<float> t = [] {
        std::vector<float> l(2050);
        for (size_t i = 0; i < l.size(); ++i) {
            const double x = std::min(1.0, i / 2048.0);
            l[i] = float(x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4));
        }
        return l;
    }();
    const float f = clamp01(v) * 2048.f;
    const int i = int(f);
    return t[size_t(i)] + (t[size_t(i) + 1] - t[size_t(i)]) * (f - i);
}

float fromLinear(float v)
{
    static const std::vector<float> t = [] { // (by square root, for fine steps in the darks)
        std::vector<float> l(4098);
        for (size_t i = 0; i < l.size(); ++i) {
            const double r = std::min(1.0, i / 4096.0), x = r * r;
            l[i] = float(x <= 0.0031308 ? x * 12.92 : 1.055 * std::pow(x, 1 / 2.4) - 0.055);
        }
        return l;
    }();
    const float f = std::sqrt(clamp01(v)) * 4096.f;
    const int i = int(f);
    return t[size_t(i)] + (t[size_t(i) + 1] - t[size_t(i)]) * (f - i);
}

std::vector<float> levels(const QJsonArray& a)
{
    const double inB = a.size() > 0 ? a[0].toDouble() : 0, inW = a.size() > 1 ? a[1].toDouble() : 255;
    const double gamma = a.size() > 2 ? a[2].toDouble() : 1.0;
    const double outB = a.size() > 3 ? a[3].toDouble() : 0, outW = a.size() > 4 ? a[4].toDouble() : 255;
    std::vector<float> out(kLut);
    for (int i = 0; i < kLut; ++i) {
        const double x = i * 255.0 / (kLut - 1);
        double v = std::clamp((x - inB) / std::max(1.0, inW - inB), 0.0, 1.0);
        v = gammaCurve(v, 1.0 / std::max(0.01, gamma));
        out[size_t(i)] = float(std::clamp((outB + v * (outW - outB)) / 255.0, 0.0, 1.0));
    }
    return out;
}

inline float lut(const std::vector<float>& l, float v)
{
    const float f = clamp01(v) * (kLut - 1);
    const int i = int(f);
    if (i >= kLut - 1)
        return l[kLut - 1];
    const float t = f - i;
    return l[size_t(i)] * (1.f - t) + l[size_t(i) + 1] * t;
}

// Box blur of a float plane (3 passes approximate a Gaussian).
void blurPlane(std::vector<float>& p, int w, int h, int radius)
{
    if (radius < 1 || w < 1 || h < 1)
        return;
    std::vector<float> tmp(p.size());
    for (int pass = 0; pass < 3; ++pass) {
        for (int y = 0; y < h; ++y) {
            const float* s = &p[size_t(y) * w];
            float* o = &tmp[size_t(y) * w];
            double acc = 0;
            for (int x = -radius; x <= radius; ++x)
                acc += s[std::clamp(x, 0, w - 1)];
            for (int x = 0; x < w; ++x) {
                o[x] = float(acc / (2 * radius + 1));
                acc += s[std::min(x + radius + 1, w - 1)] - s[std::max(x - radius, 0)];
            }
        }
        for (int x = 0; x < w; ++x) {
            double acc = 0;
            for (int y = -radius; y <= radius; ++y)
                acc += tmp[size_t(std::clamp(y, 0, h - 1)) * w + x];
            for (int y = 0; y < h; ++y) {
                p[size_t(y) * w + x] = float(acc / (2 * radius + 1));
                acc += tmp[size_t(std::min(y + radius + 1, h - 1)) * w + x] - tmp[size_t(std::max(y - radius, 0)) * w + x];
            }
        }
    }
}

float selectionWeight(const Document* doc, int x, int y)
{
    if (!doc || !doc->hasSelection())
        return 1.f;
    if (x < 0 || y < 0 || x >= doc->width() || y >= doc->height())
        return 0.f;
    return doc->selectionAt(x, y) / 255.f;
}

} // namespace

namespace Adjustments {

QString name(AdjKind k)
{
    switch (k) {
    case AdjKind::BrightnessContrast: return "Brightness/Contrast";
    case AdjKind::Levels: return "Levels";
    case AdjKind::Curves: return "Curves";
    case AdjKind::Exposure: return "Exposure";
    case AdjKind::Vibrance: return "Vibrance";
    case AdjKind::HueSaturation: return "Hue/Saturation";
    case AdjKind::ColorBalance: return "Color Balance";
    case AdjKind::BlackWhite: return "Black & White";
    case AdjKind::PhotoFilter: return "Photo Filter";
    case AdjKind::ChannelMixer: return "Channel Mixer";
    case AdjKind::Invert: return "Invert";
    case AdjKind::Posterize: return "Posterize";
    case AdjKind::Threshold: return "Threshold";
    case AdjKind::GradientMap: return "Gradient Map";
    case AdjKind::SelectiveColor: return "Selective Color";
    case AdjKind::ShadowsHighlights: return "Shadows/Highlights";
    case AdjKind::Desaturate: return "Desaturate";
    case AdjKind::Equalize: return "Equalize";
    case AdjKind::ReplaceColor: return "Replace Color";
    case AdjKind::ColorLookup: return "Color Lookup";
    case AdjKind::HDRToning: return "HDR Toning";
    case AdjKind::ClarityDehaze: return "Clarity & Dehaze";
    case AdjKind::Grain: return "Grain";
    case AdjKind::ColorVibrance: return "Color & Vibrance";
    case AdjKind::Light: return "Light";
    case AdjKind::LiveFilter: return "Live Filter";
    default: return {};
    }
}

QString psdKey(AdjKind k)
{
    switch (k) {
    case AdjKind::BrightnessContrast: return "brit";
    case AdjKind::Levels: return "levl";
    case AdjKind::Curves: return "curv";
    case AdjKind::Exposure: return "expA";
    case AdjKind::Vibrance: return "vibA";
    case AdjKind::HueSaturation: return "hue2";
    case AdjKind::ColorBalance: return "blnc";
    case AdjKind::BlackWhite: return "blwh";
    case AdjKind::PhotoFilter: return "phfl";
    case AdjKind::ChannelMixer: return "mixr";
    case AdjKind::Invert: return "nvrt";
    case AdjKind::Posterize: return "post";
    case AdjKind::Threshold: return "thrs";
    case AdjKind::GradientMap: return "grdm";
    case AdjKind::SelectiveColor: return "selc";
    case AdjKind::ColorLookup: return "clrL";
    default: return {};
    }
}

bool canBeLayer(AdjKind k)
{
    return int(k) < int(AdjKind::ShadowsHighlights) || k == AdjKind::ColorLookup || int(k) >= int(AdjKind::ClarityDehaze);
}

bool hasDialog(AdjKind k)
{
    return k != AdjKind::Invert && k != AdjKind::Desaturate && k != AdjKind::Equalize;
}

QString shortcut(AdjKind k)
{
    switch (k) {
    case AdjKind::Levels: return "Ctrl+L";
    case AdjKind::Curves: return "Ctrl+M";
    case AdjKind::HueSaturation: return "Ctrl+U";
    case AdjKind::ColorBalance: return "Ctrl+B";
    case AdjKind::BlackWhite: return "Alt+Shift+Ctrl+B";
    case AdjKind::Invert: return "Ctrl+I";
    case AdjKind::Desaturate: return "Shift+Ctrl+U";
    default: return {};
    }
}

const QStringList& hueRangeKeys()
{
    static const QStringList keys = {"reds", "yellows", "greens", "cyans", "blues", "magentas"};
    return keys;
}

QJsonArray hueRangeDefault(int index)
{
    const double c = index * 60;
    auto deg = [](double v) { return std::fmod(v + 360.0, 360.0); };
    return arr({0, 0, 0, deg(c - 45), deg(c - 15), deg(c + 15), deg(c + 45)});
}

float hueRangeWeight(float hue, float a, float b, float c, float d)
{
    auto from = [a](float v) {
        const float r = std::fmod(v - a, 360.f);
        return r < 0 ? r + 360.f : r;
    };
    const float x = from(hue), lb = from(b), lc = from(c), ld = from(d);
    if (x < lb)
        return x / std::max(1e-3f, lb);
    if (x <= lc)
        return 1.f;
    if (x < ld)
        return (ld - x) / std::max(1e-3f, ld - lc);
    return 0.f;
}

QJsonObject defaults(AdjKind k)
{
    QJsonObject o;
    switch (k) {
    case AdjKind::BrightnessContrast:
        o["brightness"] = 0;
        o["contrast"] = 0;
        o["legacy"] = false;
        break;
    case AdjKind::Levels:
        for (const char* c : {"rgb", "r", "g", "b"})
            o[c] = arr({0, 255, 1.0, 0, 255});
        break;
    case AdjKind::Curves:
        for (const char* c : {"rgb", "r", "g", "b"})
            o[c] = arr({0, 0, 255, 255});
        break;
    case AdjKind::Exposure:
        o["exposure"] = 0.0;
        o["offset"] = 0.0;
        o["gamma"] = 1.0;
        break;
    case AdjKind::Vibrance:
        o["vibrance"] = 0;
        o["saturation"] = 0;
        break;
    case AdjKind::HueSaturation:
        o["hue"] = 0;
        o["saturation"] = 0;
        o["lightness"] = 0;
        o["colorize"] = false;
        for (int i = 0; i < 6; ++i)
            o[hueRangeKeys()[i]] = hueRangeDefault(i);
        break;
    case AdjKind::ColorBalance:
        o["shadows"] = arr({0, 0, 0});
        o["midtones"] = arr({0, 0, 0});
        o["highlights"] = arr({0, 0, 0});
        o["preserveLuminosity"] = true;
        break;
    case AdjKind::BlackWhite:
        o["reds"] = 40;
        o["yellows"] = 60;
        o["greens"] = 40;
        o["cyans"] = 60;
        o["blues"] = 20;
        o["magentas"] = 80;
        o["tint"] = false;
        o["tintColor"] = "#e1d3b3";
        break;
    case AdjKind::PhotoFilter:
        o["color"] = "#ec8a00";
        o["density"] = 25;
        o["preserveLuminosity"] = true;
        break;
    case AdjKind::ChannelMixer:
        o["red"] = arr({100, 0, 0, 0});
        o["green"] = arr({0, 100, 0, 0});
        o["blue"] = arr({0, 0, 100, 0});
        o["monochrome"] = false;
        break;
    case AdjKind::Posterize:
        o["levels"] = 4;
        break;
    case AdjKind::Threshold:
        o["level"] = 128;
        break;
    case AdjKind::GradientMap:
        o["color1"] = "#000000";
        o["color2"] = "#ffffff";
        o["reverse"] = false;
        break;
    case AdjKind::SelectiveColor:
        for (const char* c : {"reds", "yellows", "greens", "cyans", "blues", "magentas", "whites", "neutrals", "blacks"})
            o[c] = arr({0, 0, 0, 0});
        o["absolute"] = false;
        break;
    case AdjKind::ShadowsHighlights:
        o["shadows"] = 35;
        o["highlights"] = 0;
        o["radius"] = 30;
        break;
    case AdjKind::ReplaceColor:
        o["color"] = "#ff0000";
        o["fuzziness"] = 40;
        o["hue"] = 0;
        o["saturation"] = 0;
        o["lightness"] = 0;
        break;
    case AdjKind::ColorLookup:
        o["look"] = "Warm";
        o["cube"] = "";      // qCompress'd, base64 text of a loaded .cube / .3dl file
        o["cubeName"] = "";
        break;
    case AdjKind::HDRToning:
        o["radius"] = 60;
        o["strength"] = 0.6;
        o["gamma"] = 1.0;
        o["exposure"] = 0.0;
        o["detail"] = 30;
        o["vibrance"] = 0;
        o["saturation"] = 20;
        break;
    case AdjKind::ClarityDehaze:
        o["clarity"] = 0;
        o["dehaze"] = 0;
        break;
    case AdjKind::Grain:
        o["amount"] = 25;
        o["size"] = 25;
        o["roughness"] = 50;
        o["seed"] = 1;
        break;
    case AdjKind::ColorVibrance:
        o["temperature"] = 0;
        o["tint"] = 0;
        o["vibrance"] = 0;
        o["saturation"] = 0;
        break;
    case AdjKind::LiveFilter:
        o["filter"] = "gaussianBlur";
        o["params"] = QJsonObject{{"radius", 4.0}};
        break;
    case AdjKind::Light:
        o["exposure"] = 0.0;
        for (const char* c : {"contrast", "highlights", "shadows", "whites", "blacks"})
            o[c] = 0;
        break;
    default:
        break;
    }
    return o;
}

QStringList lookNames()
{
    return {"Warm", "Cool", "Teal & Orange", "Faded Film", "Bleach Bypass", "Day for Night", "Sepia", "Crisp",
            "Soft Pastel", "Moonlight"};
}

namespace {
void lookColor(const QString& look, float& r, float& g, float& b)
{
    const float l = lum(r, g, b);
    auto mixTo = [&](float tr, float tg, float tb, float t) {
        r = r + (tr - r) * t;
        g = g + (tg - g) * t;
        b = b + (tb - b) * t;
    };
    auto sat = [&](float k) {
        const float L = lum(r, g, b);
        r = L + (r - L) * k;
        g = L + (g - L) * k;
        b = L + (b - L) * k;
    };
    auto contrast = [&](float k) {
        r = 0.5f + (r - 0.5f) * k;
        g = 0.5f + (g - 0.5f) * k;
        b = 0.5f + (b - 0.5f) * k;
    };
    if (look == "Warm") {
        r = r * 1.06f + 0.02f;
        g = g * 1.01f;
        b = b * 0.90f;
    } else if (look == "Cool") {
        r = r * 0.92f;
        g = g * 0.99f;
        b = b * 1.07f + 0.02f;
    } else if (look == "Teal & Orange") {
        // Shadows towards teal, highlights and skin towards orange.
        const float t = std::clamp((l - 0.15f) / 0.7f, 0.f, 1.f);
        mixTo(r * (0.75f + 0.45f * t), g * (0.95f + 0.05f * t), b * (1.18f - 0.45f * t), 0.6f);
        contrast(1.08f);
    } else if (look == "Faded Film") {
        contrast(0.82f);
        r = r * 0.95f + 0.06f;
        g = g * 0.93f + 0.05f;
        b = b * 0.88f + 0.08f;
        sat(0.8f);
    } else if (look == "Bleach Bypass") {
        sat(0.45f);
        contrast(1.3f);
    } else if (look == "Day for Night") {
        sat(0.35f);
        r = r * 0.45f;
        g = g * 0.55f;
        b = b * 0.85f + 0.03f;
        contrast(1.1f);
    } else if (look == "Sepia") {
        mixTo(l * 1.07f + 0.04f, l * 0.87f + 0.03f, l * 0.62f, 0.9f);
    } else if (look == "Crisp") {
        contrast(1.18f);
        sat(1.15f);
    } else if (look == "Soft Pastel") {
        contrast(0.85f);
        sat(0.75f);
        mixTo(1.f, 0.96f, 0.98f, 0.12f);
    } else if (look == "Moonlight") {
        sat(0.2f);
        r *= 0.8f;
        g *= 0.9f;
        b = b * 1.05f + 0.05f;
    }
    r = clamp01(r);
    g = clamp01(g);
    b = clamp01(b);
}
} // namespace

bool parseLut(const QByteArray& text, std::vector<float>& table, int& size)
{
    size = 0;
    table.clear();
    const QList<QByteArray> lines = text.split('\n');
    std::vector<float> values;
    bool cube = false;
    std::vector<int> ints;
    int meshCount = 0;
    float dmin[3] = {0, 0, 0}, dmax[3] = {1, 1, 1};
    for (QByteArray line : lines) {
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        if (line.startsWith("LUT_3D_SIZE")) {
            size = line.mid(11).trimmed().toInt();
            cube = true;
            continue;
        }
        if (line.startsWith("DOMAIN_MIN") || line.startsWith("DOMAIN_MAX")) {
            const QList<QByteArray> p = line.mid(10).simplified().split(' ');
            float* d = line.startsWith("DOMAIN_MIN") ? dmin : dmax;
            for (int i = 0; i < 3 && i < p.size(); ++i)
                d[i] = p[i].toFloat();
            continue;
        }
        if (line.startsWith("TITLE") || line.startsWith("LUT_1D") || line.startsWith("LUT_3D_INPUT"))
            continue;
        const QList<QByteArray> parts = line.simplified().split(' ');
        if (!cube && meshCount == 0 && parts.size() > 3) {
            // .3dl: the first line lists the input mesh points.
            meshCount = int(parts.size());
            continue;
        }
        if (parts.size() != 3)
            continue;
        bool ok1, ok2, ok3;
        const float a = parts[0].toFloat(&ok1), b = parts[1].toFloat(&ok2), c = parts[2].toFloat(&ok3);
        if (!ok1 || !ok2 || !ok3)
            continue;
        values.push_back(a);
        values.push_back(b);
        values.push_back(c);
    }
    if (cube) {
        if (size < 2 || size > 256 || values.size() != size_t(size) * size * size * 3)
            return false;
        for (size_t i = 0; i < values.size(); ++i) {
            const int c = int(i % 3);
            values[i] = (values[i] - dmin[c]) / std::max(1e-6f, dmax[c] - dmin[c]);
        }
        table = std::move(values);
        return true;
    }
    // .3dl: integer values, blue fastest; work out the scale from the largest value.
    const size_t n = values.size() / 3;
    int s = int(std::lround(std::cbrt(double(n))));
    if (s < 2 || size_t(s) * s * s != n)
        return false;
    float maxv = 1.f;
    for (float v : values)
        maxv = std::max(maxv, v);
    const float scale = maxv > 4095.f ? 65535.f : maxv > 1023.f ? 4095.f : maxv > 255.f ? 1023.f : maxv > 1.f ? 255.f : 1.f;
    table.assign(n * 3, 0.f);
    for (int ri = 0; ri < s; ++ri)
        for (int gi = 0; gi < s; ++gi)
            for (int bi = 0; bi < s; ++bi) {
                const size_t src = (size_t(ri) * s * s + size_t(gi) * s + bi) * 3;
                const size_t dst = (size_t(bi) * s * s + size_t(gi) * s + ri) * 3;
                for (int c = 0; c < 3; ++c)
                    table[dst + c] = values[src + c] / scale;
            }
    size = s;
    return true;
}

// ------------------------------------------------------------------ processor

Processor::Processor(const AdjustmentData& d) : m_kind(d.kind), m_p(defaults(d.kind))
{
    for (auto it = d.params.begin(); it != d.params.end(); ++it)
        m_p[it.key()] = it.value();
    for (const QJsonValue& v : d.params.value("stack").toArray()) {
        const QJsonObject o = v.toObject();
        const AdjKind k = AdjKind(o.value("kind").toInt());
        if (o.value("on").toBool(true) && canNest(k))
            m_stack.push_back(std::make_shared<Processor>(AdjustmentData{k, o.value("params").toObject()}));
    }
    const QJsonObject& p = m_p;
    auto setLuts = [this](const std::vector<float>& a, const std::vector<float>& b, const std::vector<float>& c) {
        m_lut[0] = a;
        m_lut[1] = b;
        m_lut[2] = c;
        m_useLut = true;
    };
    auto fromFn = [](const std::function<float(float)>& f) {
        std::vector<float> l(kLut);
        for (int i = 0; i < kLut; ++i)
            l[size_t(i)] = clamp01(f(i / float(kLut - 1)));
        return l;
    };
    switch (m_kind) {
    case AdjKind::BrightnessContrast: {
        const double br = num(p, "brightness"), ct = num(p, "contrast");
        const bool legacy = p.value("legacy").toBool();
        const auto l = fromFn([br, ct, legacy](float v) {
            double x = v;
            if (legacy) {
                x += br / 255.0;
                const double c = ct <= 0 ? 1.0 + ct / 100.0 : 1.0 / std::max(0.004, 1.0 - ct / 100.0);
                x = (x - 0.5) * c + 0.5;
            } else {
                x = brightnessContrast(x, br, ct);
            }
            return float(x);
        });
        setLuts(l, l, l);
        break;
    }
    case AdjKind::Levels: {
        const auto m = levels(p.value("rgb").toArray());
        std::vector<float> ch[3] = {levels(p.value("r").toArray()), levels(p.value("g").toArray()),
                                    levels(p.value("b").toArray())};
        for (auto& c : ch)
            for (float& v : c)
                v = lut(m, v);
        setLuts(ch[0], ch[1], ch[2]);
        break;
    }
    case AdjKind::Curves: {
        const auto m = curve(p.value("rgb").toArray());
        std::vector<float> ch[3] = {curve(p.value("r").toArray()), curve(p.value("g").toArray()),
                                    curve(p.value("b").toArray())};
        for (auto& c : ch)
            for (float& v : c)
                v = lut(m, v);
        setLuts(ch[0], ch[1], ch[2]);
        break;
    }
    case AdjKind::Exposure: {
        const double ex = num(p, "exposure"), off = num(p, "offset"), ga = std::max(0.01, num(p, "gamma", 1));
        const auto l = fromFn([ex, off, ga](float v) {
            // In linear light (gamma 2.2), like a camera exposure change.
            const double lin = std::max(0.0, std::pow(std::max(0.f, v), 2.2) * std::pow(2.0, ex) + off);
            return float(std::pow(lin, 1.0 / ga / 2.2));
        });
        setLuts(l, l, l);
        break;
    }
    case AdjKind::Invert: {
        const auto l = fromFn([](float v) { return 1.f - v; });
        setLuts(l, l, l);
        break;
    }
    case AdjKind::Posterize: {
        const int n = std::clamp(int(num(p, "levels", 4)), 2, 255);
        const auto l = fromFn([n](float v) {
            const int bin = std::min(n - 1, int(std::floor(v * 255.f + 0.5f) * n / 256.f));
            return float(std::floor(255.0 * bin / (n - 1)) / 255.0);
        });
        setLuts(l, l, l);
        break;
    }
    case AdjKind::GradientMap: {
        QColor a = color(p, "color1", Qt::black), b = color(p, "color2", Qt::white);
        if (p.value("reverse").toBool())
            std::swap(a, b);
        // Colours between the two ends (gradients with more than two colours): [position 0..1, colour].
        std::vector<std::pair<double, QColor>> st = {{0.0, a}};
        for (const QJsonValue& v : p.value("stops").toArray()) {
            const double at = v.toArray().at(0).toDouble();
            st.push_back({p.value("reverse").toBool() ? 1.0 - at : at, QColor(v.toArray().at(1).toString())});
        }
        st.push_back({1.0, b});
        std::stable_sort(st.begin(), st.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
        m_gradient.resize(256);
        for (int i = 0; i < 256; ++i) {
            const double t = i / 255.0;
            size_t k = 1;
            while (k + 1 < st.size() && t > st[k].first)
                ++k;
            const QColor &c1 = st[k - 1].second, &c2 = st[k].second, &c0 = st[k > 1 ? k - 2 : 0].second,
                         &c3 = st[std::min(k + 1, st.size() - 1)].second;
            const double u = std::clamp((t - st[k - 1].first) / std::max(1e-6, st[k].first - st[k - 1].first), 0.0, 1.0);
            auto mix = [u](int a, int b, int c, int d) { return std::clamp(int(std::lround(GradientDef::curve(a, b, c, d, u))), 0, 255); };
            m_gradient[size_t(i)] = qRgb(mix(c0.red(), c1.red(), c2.red(), c3.red()), mix(c0.green(), c1.green(), c2.green(), c3.green()),
                                         mix(c0.blue(), c1.blue(), c2.blue(), c3.blue()));
        }
        break;
    }
    case AdjKind::HueSaturation:
        for (int i = 0; i < 6; ++i) {
            const QJsonArray a = p.value(hueRangeKeys()[i]).toArray();
            for (int c = 0; c < 7 && c < a.size(); ++c)
                m_hue[size_t(i)][size_t(c)] = float(a[c].toDouble());
            m_hueRanges |= m_hue[size_t(i)][0] != 0 || m_hue[size_t(i)][1] != 0 || m_hue[size_t(i)][2] != 0;
        }
        break;
    case AdjKind::BlackWhite:
        m_a[0] = num(p, "reds", 40) / 100.0;
        m_a[1] = num(p, "yellows", 60) / 100.0;
        m_a[2] = num(p, "greens", 40) / 100.0;
        m_a[3] = num(p, "cyans", 60) / 100.0;
        m_a[4] = num(p, "blues", 20) / 100.0;
        m_a[5] = num(p, "magentas", 80) / 100.0;
        m_c1 = color(p, "tintColor", QColor(225, 211, 179));
        break;
    case AdjKind::Vibrance:
        m_a[0] = num(p, "vibrance") / 100.0;
        m_a[1] = num(p, "saturation") / 100.0;
        break;
    case AdjKind::PhotoFilter:
        m_c1 = color(p, "color", QColor(236, 138, 0));
        {
            // The light passes a colored glass: a product in CIE XYZ (D50), written out as one matrix for linear RGB.
            static const double m[3][3] = {{0.4360747, 0.3850649, 0.1430804}, {0.2225045, 0.7168786, 0.0606169}, {0.0139322, 0.0971045, 0.7141733}};
            static const double inv[3][3] = {{3.1338561, -1.6168667, -0.4906146}, {-0.9787684, 1.9161415, 0.0334540}, {0.0719453, -0.2289914, 1.4052427}};
            const double c[3] = {toLinear(m_c1.redF()), toLinear(m_c1.greenF()), toLinear(m_c1.blueF())}, d = num(p, "density", 25) / 100.0;
            double pass[3];
            for (int k = 0; k < 3; ++k)
                pass[k] = 1 - d + d * (m[k][0] * c[0] + m[k][1] * c[1] + m[k][2] * c[2]) / (m[k][0] + m[k][1] + m[k][2]);
            for (int o = 0; o < 3; ++o)
                for (int i = 0; i < 3; ++i) {
                    m_a[o * 3 + i] = 0;
                    for (int k = 0; k < 3; ++k)
                        m_a[o * 3 + i] += inv[o][k] * pass[k] * m[k][i];
                }
        }
        break;
    case AdjKind::ChannelMixer: {
        const char* rows[3] = {"red", "green", "blue"};
        for (int r = 0; r < 3; ++r) {
            const QJsonArray a = p.value(rows[r]).toArray();
            for (int c = 0; c < 4; ++c)
                m_a[r * 4 + c] = (c < a.size() ? a[c].toDouble() : 0) / 100.0;
        }
        break;
    }
    case AdjKind::ColorBalance: {
        // Every channel gets its own curve: the shadows move the black point, the highlights the white point and the
        // midtones bend it. "Preserve Luminosity" spreads the change so the colors move against each other instead.
        const char* ranges[3] = {"shadows", "midtones", "highlights"};
        double v[3][3];
        for (int r = 0; r < 3; ++r) {
            const QJsonArray a = p.value(ranges[r]).toArray();
            for (int c = 0; c < 3; ++c)
                v[r][c] = c < a.size() ? std::clamp(a[c].toDouble(), -100.0, 100.0) : 0;
        }
        const bool keep = p.value("preserveLuminosity").toBool(true);
        if (keep) {
            const double top = std::max({v[0][0], v[0][1], v[0][2]}), low = std::min({v[2][0], v[2][1], v[2][2]});
            const double mid = (std::max({v[1][0], v[1][1], v[1][2]}) + std::min({v[1][0], v[1][1], v[1][2]})) / 2;
            for (int c = 0; c < 3; ++c) {
                v[0][c] -= top;
                v[1][c] -= mid;
                v[2][c] -= low;
            }
        }
        std::vector<float> ch[3];
        for (int c = 0; c < 3; ++c) {
            const double black = std::max(0.0, -v[0][c]), white = std::max(black + 1, 255 - std::max(0.0, v[2][c]));
            const double g = std::pow(2.0, -(v[1][c] + (keep ? 0.0 : (v[0][c] + v[2][c]) / 2)) / 100.0);
            ch[c] = fromFn([=](float x) { return float(gammaCurve(std::clamp((x * 255.0 - black) / (white - black), 0.0, 1.0), g)); });
        }
        setLuts(ch[0], ch[1], ch[2]);
        break;
    }
    case AdjKind::ColorLookup: {
        bool loaded = false;
        const QString cube = p.value("cube").toString();
        if (!cube.isEmpty()) {
            const QByteArray text = qUncompress(QByteArray::fromBase64(cube.toLatin1()));
            loaded = parseLut(text, m_lut3, m_lut3Size);
        }
        if (!loaded) {
            // Built-in look sampled into a 17-point table.
            const QString look = p.value("look").toString();
            m_lut3Size = 17;
            m_lut3.resize(size_t(17) * 17 * 17 * 3);
            for (int bi = 0; bi < 17; ++bi)
                for (int gi = 0; gi < 17; ++gi)
                    for (int ri = 0; ri < 17; ++ri) {
                        float r = ri / 16.f, g = gi / 16.f, b = bi / 16.f;
                        lookColor(look, r, g, b);
                        const size_t i = (size_t(bi) * 17 * 17 + size_t(gi) * 17 + ri) * 3;
                        m_lut3[i] = r;
                        m_lut3[i + 1] = g;
                        m_lut3[i + 2] = b;
                    }
        }
        break;
    }
    case AdjKind::SelectiveColor: {
        const char* ranges[9] = {"reds", "yellows", "greens", "cyans", "blues", "magentas", "whites", "neutrals", "blacks"};
        for (int r = 0; r < 9; ++r) {
            const QJsonArray a = p.value(ranges[r]).toArray();
            for (int c = 0; c < 4; ++c)
                m_a[r * 4 + c] = (c < a.size() ? a[c].toDouble() : 0) / 100.0;
        }
        break;
    }
    case AdjKind::ReplaceColor:
        m_c1 = color(p, "color", Qt::red);
        break;
    case AdjKind::ShadowsHighlights:
    case AdjKind::Equalize:
        m_perPixel = false;
        break;
    case AdjKind::ClarityDehaze:
        m_a[0] = num(p, "clarity") / 100.0;
        m_a[1] = num(p, "dehaze") / 100.0;
        break;
    case AdjKind::Grain:
        m_a[0] = num(p, "amount", 25) / 100.0;
        m_a[1] = num(p, "size", 25) / 100.0;
        m_a[2] = num(p, "roughness", 50) / 100.0;
        m_a[3] = std::max(0.0, num(p, "seed", 1));
        break;
    case AdjKind::ColorVibrance:
        m_a[0] = num(p, "temperature") / 100.0;
        m_a[1] = num(p, "tint") / 100.0;
        m_a[2] = num(p, "vibrance") / 100.0;
        m_a[3] = num(p, "saturation") / 100.0;
        break;
    case AdjKind::Light:
        m_a[0] = std::pow(2.0, num(p, "exposure"));
        m_a[1] = num(p, "contrast") / 100.0;
        m_a[2] = num(p, "highlights") / 100.0;
        m_a[3] = num(p, "shadows") / 100.0;
        m_a[4] = num(p, "whites") / 100.0;
        m_a[5] = num(p, "blacks") / 100.0;
        break;
    default:
        break;
    }
}

void Processor::applyAt(float& r, float& g, float& b, int x, int y, float local) const
{
    if (m_kind == AdjKind::Grain) {
        if (m_a[0] <= 0)
            return;
        const float n = RawMath::grainNoise(x, y, float(m_a[1]), float(m_a[2]), unsigned(m_a[3]));
        RawMath::grain(r, g, b, float(m_a[0]), n);
        r = clamp01(r);
        g = clamp01(g);
        b = clamp01(b);
        for (const auto& s : m_stack)
            s->apply(r, g, b);
        return;
    }
    if (m_kind == AdjKind::ClarityDehaze && m_a[0] != 0)
        RawMath::clarity(r, g, b, float(m_a[0]), local);
    apply(r, g, b);
}

bool Processor::canNest(AdjKind k)
{
    // Adjustments that only look at the pixel's own colour.
    return canBeLayer(k) && k != AdjKind::ClarityDehaze && k != AdjKind::Grain && k != AdjKind::LiveFilter;
}

bool Processor::needsPosition() const
{
    if (m_kind == AdjKind::Grain || m_kind == AdjKind::ClarityDehaze)
        return true;
    for (const auto& s : m_stack)
        if (s->needsPosition())
            return true;
    return false;
}

void Processor::apply(float& r, float& g, float& b) const
{
    applyOwn(r, g, b);
    for (const auto& s : m_stack)
        s->apply(r, g, b);
}

void Processor::applyOwn(float& r, float& g, float& b) const
{
    if (m_useLut) {
        r = lut(m_lut[0], r);
        g = lut(m_lut[1], g);
        b = lut(m_lut[2], b);
        return;
    }
    const QJsonObject& p = m_p;
    switch (m_kind) {
    case AdjKind::ClarityDehaze:
        // Clarity needs the neighbourhood (the caller adds it); dehaze is per pixel.
        RawMath::dehaze(r, g, b, float(m_a[1]));
        r = clamp01(r);
        g = clamp01(g);
        b = clamp01(b);
        return;
    case AdjKind::Grain:
        return; // placed by position: see grainAt()
    case AdjKind::LiveFilter:
        return; // the compositor puts the filtered pixels in
    case AdjKind::ColorVibrance:
        RawMath::whiteBalance(r, g, b, float(m_a[0]), float(m_a[1]));
        RawMath::vibranceSaturation(r, g, b, float(m_a[2]), float(m_a[3]));
        r = clamp01(r);
        g = clamp01(g);
        b = clamp01(b);
        return;
    case AdjKind::Light: {
        const float k = float(m_a[0]);
        r *= k;
        g *= k;
        b *= k;
        RawMath::Tone t;
        t.contrast = float(m_a[1]);
        t.highlights = float(m_a[2]);
        t.shadows = float(m_a[3]);
        t.whites = float(m_a[4]);
        t.blacks = float(m_a[5]);
        if (t.active())
            t.apply(r, g, b);
        r = clamp01(r);
        g = clamp01(g);
        b = clamp01(b);
        return;
    }
    case AdjKind::Vibrance: {
        const float vib = float(m_a[0]), sa = float(m_a[1]);
        float v[3] = {toLinear(r), toLinear(g), toLinear(b)};
        const float mx = std::max({v[0], v[1], v[2]}), mn = std::min({v[0], v[1], v[2]});
        if (mx - mn < 1e-7f)
            break; // greys stay
        if (vib != 0) {
            // Dull colors change more than strong ones, dark ones more than light ones.
            const float s = (mx - mn) / mx, q = 1.f - s, top = std::max({r, g, b});
            float s2, top2;
            if (vib < 0) {
                s2 = s * (1.f + vib * (1.f - s * (0.40f + 0.35f * s)));
                top2 = top * (1.f + 1.49f * vib * (1.f - top) * q * s);
            } else {
                s2 = s * (1.f + vib * q * (0.39f + 0.45f * s) * (1.f + 0.19f * (1.f - top)));
                top2 = top * (1.f + 0.335f * vib * (1.f - top) * q * s);
            }
            const float hi = toLinear(top2), lo = hi * (1.f - std::min(1.f, s2));
            for (float& c : v)
                c = lo + (c - mn) / (mx - mn) * (hi - lo);
        }
        if (sa != 0) {
            const float gray = 0.2880f * v[0] + 0.7119f * v[1] + 0.0001f * v[2];
            for (float& c : v)
                c = gray + (c - gray) * (1.f + sa);
        }
        r = fromLinear(v[0]);
        g = fromLinear(v[1]);
        b = fromLinear(v[2]);
        break;
    }
    case AdjKind::HueSaturation: {
        float hue = float(num(p, "hue")), sat = float(num(p, "saturation")), light = float(num(p, "lightness"));
        float h, s, l;
        rgbToHsl(r, g, b, h, s, l);
        if (m_hueRanges && s > 0.f && !p.value("colorize").toBool()) {
            // Colour ranges: only colours of that hue change; greys have none.
            const float chroma = std::max({r, g, b}) - std::min({r, g, b});
            for (const auto& m : m_hue) {
                if (m[0] == 0 && m[1] == 0 && m[2] == 0)
                    continue;
                const float w = hueRangeWeight(h * 360.f, m[3], m[4], m[5], m[6]);
                hue += m[0] * w;
                sat += m[1] * w;
                light += m[2] * w * chroma / std::max(1e-6f, m[2] > 0 ? 1.f - std::min({r, g, b}) : std::max({r, g, b}));
            }
            sat = std::clamp(sat, -100.f, 100.f);
            light = std::clamp(light, -100.f, 100.f);
        }
        if (p.value("colorize").toBool()) {
            h = std::fmod((hue < 0 ? hue + 360.f : hue), 360.f) / 360.f;
            s = std::clamp(sat, 0.f, 100.f) / 100.f;
        } else {
            h = std::fmod(h + hue / 360.f + 4.f, 1.f);
            const float sf = sat / 100.f;
            // More: distances from the middle grey grow by the same factor for all three (until the color is full).
            s = clamp01(sf >= 0 ? s / std::max({1e-6f, 1.f - sf, s}) : s * (1 + sf));
        }
        hslToRgb(h, s, l, r, g, b);
        // Lighter and darker: mixed with white or black.
        const float lf = light / 100.f;
        for (float* c : {&r, &g, &b})
            *c = lf >= 0 ? *c + (1 - *c) * lf : *c * (1 + lf);
        break;
    }
    case AdjKind::BlackWhite: {
        // Grey from the hue: the strongest channel picks a primary weight (R/G/B), the top two a
        // secondary weight (Y/C/M).
        const float v[3] = {r, g, b};
        int mx = 0, mn = 0;
        for (int i = 1; i < 3; ++i) {
            if (v[i] > v[mx]) mx = i;
            if (v[i] <= v[mn]) mn = i; // (<=: for greys the three must still be different channels)
        }
        const int md = 3 - mx - mn;
        static const int primary[3] = {0, 2, 4};  // reds, greens, blues
        // secondary for the pair (mx, md): R+G yellow(1), G+B cyan(3), R+B magenta(5)
        const int pair = (mx == 0 && md == 1) || (mx == 1 && md == 0) ? 1 : (mx == 1 && md == 2) || (mx == 2 && md == 1) ? 3 : 5;
        float gray = v[mn] + (v[md] - v[mn]) * float(m_a[pair]) + (v[mx] - v[md]) * float(m_a[primary[mx]]);
        gray = clamp01(gray);
        if (p.value("tint").toBool()) {
            float tr = m_c1.redF(), tg = m_c1.greenF(), tb = m_c1.blueF();
            setLum(tr, tg, tb, gray);
            r = clamp01(tr);
            g = clamp01(tg);
            b = clamp01(tb);
        } else {
            r = g = b = gray;
        }
        break;
    }
    case AdjKind::PhotoFilter: {
        const float l0 = lum(r, g, b);
        const double v[3] = {toLinear(r), toLinear(g), toLinear(b)};
        r = fromLinear(float(m_a[0] * v[0] + m_a[1] * v[1] + m_a[2] * v[2]));
        g = fromLinear(float(m_a[3] * v[0] + m_a[4] * v[1] + m_a[5] * v[2]));
        b = fromLinear(float(m_a[6] * v[0] + m_a[7] * v[1] + m_a[8] * v[2]));
        if (p.value("preserveLuminosity").toBool(true))
            setLum(r, g, b, l0);
        r = clamp01(r);
        g = clamp01(g);
        b = clamp01(b);
        break;
    }
    case AdjKind::ChannelMixer: {
        const float in[3] = {r, g, b};
        float out[3];
        const bool mono = p.value("monochrome").toBool();
        for (int o = 0; o < 3; ++o) {
            const int row = mono ? 0 : o;
            out[o] = clamp01(float(in[0] * m_a[row * 4] + in[1] * m_a[row * 4 + 1] + in[2] * m_a[row * 4 + 2] +
                                   m_a[row * 4 + 3]));
        }
        r = out[0];
        g = out[1];
        b = out[2];
        break;
    }
    case AdjKind::Threshold: {
        const float t = float(num(p, "level", 128) / 255.0);
        r = g = b = lum(r, g, b) + 0.5f / 255.f > t ? 1.f : 0.f; // (compares whole 8-bit steps)
        break;
    }
    case AdjKind::GradientMap: {
        const QRgb c = m_gradient[size_t(std::clamp(int(lum(r, g, b) * 255.f + 0.5f), 0, 255))];
        r = qRed(c) / 255.f;
        g = qGreen(c) / 255.f;
        b = qBlue(c) / 255.f;
        break;
    }
    case AdjKind::ColorLookup: {
        const int n = m_lut3Size;
        if (n < 2)
            break;
        const float fr = clamp01(r) * (n - 1), fg = clamp01(g) * (n - 1), fb = clamp01(b) * (n - 1);
        const int r0 = std::min(int(fr), n - 2), g0 = std::min(int(fg), n - 2), b0 = std::min(int(fb), n - 2);
        const float tr = fr - r0, tg = fg - g0, tb = fb - b0;
        float out[3] = {0, 0, 0};
        for (int dz = 0; dz < 2; ++dz)
            for (int dy = 0; dy < 2; ++dy)
                for (int dx = 0; dx < 2; ++dx) {
                    const float w = (dx ? tr : 1 - tr) * (dy ? tg : 1 - tg) * (dz ? tb : 1 - tb);
                    const size_t i = (size_t(b0 + dz) * n * n + size_t(g0 + dy) * n + size_t(r0 + dx)) * 3;
                    out[0] += m_lut3[i] * w;
                    out[1] += m_lut3[i + 1] * w;
                    out[2] += m_lut3[i + 2] * w;
                }
        r = clamp01(out[0]);
        g = clamp01(out[1]);
        b = clamp01(out[2]);
        break;
    }
    case AdjKind::SelectiveColor: {
        const bool absolute = p.value("absolute").toBool();
        const float in[3] = {r, g, b};
        float v[3], change[3] = {0, 0, 0};
        const float mx = std::max({r, g, b}), mn = std::min({r, g, b});
        const float md = r + g + b - mx - mn;
        float w[9] = {};
        // colour ranges
        if (r == mx) w[0] = mx - md;          // reds
        if (g == mx) w[2] = mx - md;          // greens
        if (b == mx) w[4] = mx - md;          // blues
        if (b == mn) w[1] = md - mn;          // yellows (R+G)
        if (r == mn) w[3] = md - mn;          // cyans (G+B)
        if (g == mn) w[5] = md - mn;          // magentas (R+B)
        w[6] = clamp01((mn - 0.5f) * 2.f);    // whites
        w[8] = clamp01((0.5f - mx) * 2.f);    // blacks
        w[7] = clamp01(1.f - std::fabs(mx - 0.5f) - std::fabs(mn - 0.5f)); // neutrals
        for (int rg = 0; rg < 9; ++rg) {
            if (w[rg] <= 0.f)
                continue;
            const float k = float(m_a[rg * 4 + 3]);
            for (int c = 0; c < 3; ++c) {
                const float ink = float(m_a[rg * 4 + c]); // cyan affects red, magenta green, yellow blue
                const float amount = absolute ? 1.f : 1.f - in[c];
                change[c] += std::clamp((-(1.f + ink) * k - ink) * amount, -in[c], 1.f - in[c]) * w[rg];
            }
        }
        for (int c = 0; c < 3; ++c)
            v[c] = clamp01(in[c] + change[c]);
        r = v[0];
        g = v[1];
        b = v[2];
        break;
    }
    case AdjKind::Desaturate: {
        const float l = (std::max({r, g, b}) + std::min({r, g, b})) / 2.f;
        r = g = b = l;
        break;
    }
    case AdjKind::ReplaceColor: {
        const float fz = std::max(1.0, num(p, "fuzziness", 40)) / 200.f;
        const float d = std::sqrt((r - m_c1.redF()) * (r - m_c1.redF()) + (g - m_c1.greenF()) * (g - m_c1.greenF()) +
                                  (b - m_c1.blueF()) * (b - m_c1.blueF()));
        const float wgt = clamp01(1.f - d / fz);
        if (wgt <= 0.f)
            break;
        float h, s, l;
        rgbToHsl(r, g, b, h, s, l);
        h = std::fmod(h + float(num(p, "hue")) / 360.f + 1.f, 1.f);
        s = clamp01(s + float(num(p, "saturation")) / 100.f);
        l = clamp01(l + float(num(p, "lightness")) / 100.f);
        float nr, ng, nb;
        hslToRgb(h, s, l, nr, ng, nb);
        r += (nr - r) * wgt;
        g += (ng - g) * wgt;
        b += (nb - b) * wgt;
        break;
    }
    default:
        break;
    }
}

// ------------------------------------------------------------------ destructive

QImage apply(const QImage& base, const AdjustmentData& d, const Layer* layer, const Document* doc)
{
    QImage out = base.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const QPoint off = layer ? layer->offset : QPoint();
    const int w = out.width(), h = out.height();
    if (w == 0 || h == 0)
        return out;

    std::vector<float> blurLum;
    Processor proc(d);
    std::vector<float> eqLut;
    const bool clarityBlur = d.kind == AdjKind::ClarityDehaze && num(d.params, "clarity") != 0;
    if (d.kind == AdjKind::ShadowsHighlights || d.kind == AdjKind::HDRToning || clarityBlur) {
        blurLum.resize(size_t(w) * h);
        for (int y = 0; y < h; ++y) {
            const QRgb* s = reinterpret_cast<const QRgb*>(out.constScanLine(y));
            for (int x = 0; x < w; ++x) {
                const int a = qAlpha(s[x]);
                blurLum[size_t(y) * w + x] = a ? lum(qRed(s[x]), qGreen(s[x]), qBlue(s[x])) / a : 0.f;
            }
        }
        // Clarity compares with the same neighbourhood as the Camera Raw filter (size of the document).
        const QSize docSize = doc ? doc->size() : QSize(w, h);
        const int radius = clarityBlur ? int(RawMath::clarityRadius(docSize.width(), docSize.height()) + 0.5)
                                       : int(num(d.params, "radius", d.kind == AdjKind::HDRToning ? 60 : 30) / 3);
        blurPlane(blurLum, w, h, std::max(1, radius));
    } else if (d.kind == AdjKind::Equalize) {
        std::array<long long, 256> hist{};
        long long total = 0;
        for (int y = 0; y < h; ++y) {
            const QRgb* s = reinterpret_cast<const QRgb*>(out.constScanLine(y));
            for (int x = 0; x < w; ++x) {
                const int a = qAlpha(s[x]);
                if (!a || selectionWeight(doc, x + off.x(), y + off.y()) <= 0.f)
                    continue;
                const int l = std::clamp(int(lum(qRed(s[x]), qGreen(s[x]), qBlue(s[x])) * 255.f / a), 0, 255);
                ++hist[size_t(l)];
                ++total;
            }
        }
        eqLut.resize(256);
        long long acc = 0;
        for (int i = 0; i < 256; ++i) {
            acc += hist[size_t(i)];
            eqLut[size_t(i)] = total ? float(acc) / float(total) : i / 255.f;
        }
    }
    const double shAmt = num(d.params, "shadows", 35) / 100.0, hiAmt = num(d.params, "highlights", 0) / 100.0;

    // 16-bit layers: work from (and keep) the 16-bit values.
    // 32-bit layers: floats, colours above 1.0 kept where the adjustment allows.
    const bool deep = layer && HighBit::has(*layer) && base.size() == layer->image.size();
    const bool fl = deep && HighBit::isFloatImage(layer->hi);
    QImage out16 = deep ? (fl ? HighBit::mergedFloat(*layer, base) : HighBit::merged16(*layer, base)) : QImage();
    for (int y = 0; y < h; ++y) {
        QRgb* line = reinterpret_cast<QRgb*>(out.scanLine(y));
        QRgba64* line16 = deep && !fl ? reinterpret_cast<QRgba64*>(out16.scanLine(y)) : nullptr;
        float* lineF = fl ? reinterpret_cast<float*>(out16.scanLine(y)) : nullptr;
        for (int x = 0; x < w; ++x) {
            const QRgb px = line[x];
            const int a = qAlpha(px);
            if (!a)
                continue;
            const float sw = selectionWeight(doc, x + off.x(), y + off.y());
            if (sw <= 0.f)
                continue;
            float r0 = qRed(px) / float(a), g0 = qGreen(px) / float(a), b0 = qBlue(px) / float(a);
            if (fl && lineF[x * 4 + 3] > 0.f) {
                const float af = lineF[x * 4 + 3];
                r0 = lineF[x * 4] / af;
                g0 = lineF[x * 4 + 1] / af;
                b0 = lineF[x * 4 + 2] / af;
            } else if (line16 && line16[x].alpha()) {
                const float a16 = line16[x].alpha();
                r0 = std::min(1.f, line16[x].red() / a16);
                g0 = std::min(1.f, line16[x].green() / a16);
                b0 = std::min(1.f, line16[x].blue() / a16);
            }
            float r = r0, g = g0, b = b0;
            if (d.kind == AdjKind::ShadowsHighlights) {
                const float bl = blurLum[size_t(y) * w + x];
                const float lift = float(shAmt) * (1.f - bl) * (1.f - bl) * 1.5f;
                const float drop = float(hiAmt) * bl * bl * 0.8f;
                const float k = (1.f + lift) * (1.f - drop);
                r = clamp01(r * k);
                g = clamp01(g * k);
                b = clamp01(b * k);
            } else if (d.kind == AdjKind::HDRToning) {
                // Local contrast (the image minus its blurred self), then tone and colour.
                const float bl = blurLum[size_t(y) * w + x];
                const float l = lum(r, g, b);
                const float strength = float(num(d.params, "strength", 0.6));
                const float detail = float(num(d.params, "detail", 30) / 100.0);
                const float local = (l - bl) * (strength * 1.5f + detail);
                // Compress the overall range towards the middle so local detail can show.
                const float base = 0.5f + (bl - 0.5f) * (1.f - strength * 0.5f);
                float nl = clamp01(base + (l - bl) + local);
                nl = clamp01(nl * std::pow(2.f, float(num(d.params, "exposure", 0))));
                nl = std::pow(nl, 1.f / float(std::max(0.1, num(d.params, "gamma", 1.0))));
                const float k = l > 1e-4f ? nl / l : 1.f;
                r = clamp01(r * k);
                g = clamp01(g * k);
                b = clamp01(b * k);
                if (l <= 1e-4f)
                    r = g = b = nl;
                const float vib = float(num(d.params, "vibrance", 0) / 100.0), sa = float(num(d.params, "saturation", 20) / 100.0);
                const float L2 = lum(r, g, b);
                const float s0 = std::max({r, g, b}) - std::min({r, g, b});
                const float ks = (1.f + vib * (1.f - s0)) * (1.f + sa);
                r = clamp01(L2 + (r - L2) * ks);
                g = clamp01(L2 + (g - L2) * ks);
                b = clamp01(L2 + (b - L2) * ks);
            } else if (d.kind == AdjKind::Equalize) {
                const float l = lum(r, g, b);
                const float nl = eqLut[size_t(std::clamp(int(l * 255.f + 0.5f), 0, 255))];
                const float k = l > 1e-4f ? nl / l : 1.f;
                r = clamp01(r * k);
                g = clamp01(g * k);
                b = clamp01(b * k);
                if (l <= 1e-4f)
                    r = g = b = nl;
            } else if (proc.needsPosition()) {
                const float local = blurLum.empty() ? 0.f : lum(r, g, b) - blurLum[size_t(y) * w + x];
                proc.applyAt(r, g, b, x + off.x(), y + off.y(), local);
            } else {
                proc.apply(r, g, b);
            }
            r = r0 + (r - r0) * sw;
            g = g0 + (g - g0) * sw;
            b = b0 + (b - b0) * sw;
            if (fl) {
                float* q = lineF + x * 4;
                q[0] = std::max(0.f, r) * q[3];
                q[1] = std::max(0.f, g) * q[3];
                q[2] = std::max(0.f, b) * q[3];
                line[x] = HighBit::to8(q);
                continue;
            }
            if (deep) {
                const quint16 a16 = line16[x].alpha();
                line16[x] = qRgba64(quint16(clamp01(r) * a16 + 0.5f), quint16(clamp01(g) * a16 + 0.5f),
                                    quint16(clamp01(b) * a16 + 0.5f), a16);
                line[x] = HighBit::to8(line16[x]);
                continue;
            }
            line[x] = qRgba(int(clamp01(r) * a + 0.5f), int(clamp01(g) * a + 0.5f), int(clamp01(b) * a + 0.5f), a);
        }
    }
    if (deep)
        HighBit::remember(out, out16);
    return out;
}

void boxBlurPlane(std::vector<float>& plane, int w, int h, int radius)
{
    blurPlane(plane, w, h, radius);
}

QImage layerIcon(AdjKind k, int size)
{
    QImage img(size, size, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    const double u = size / 20.0; // drawing unit: icons are designed on a 20x20 grid
    const QRectF r(3 * u, 3 * u, 14 * u, 14 * u);
    const QColor ink(220, 220, 220), dark(30, 30, 30);
    QPen pen(ink, std::max(1.0, 1.3 * u), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    auto halfCircle = [&](const QRectF& c) {
        p.setBrush(Qt::white);
        p.drawEllipse(c);
        p.setBrush(dark);
        p.drawPie(c, 90 * 16, 180 * 16);
        p.setBrush(Qt::NoBrush);
    };
    switch (k) {
    case AdjKind::BrightnessContrast: {
        // Sun: half-filled disc with rays.
        const QPointF c = r.center();
        for (int i = 0; i < 8; ++i) {
            const double a = i * 3.14159265358979 / 4;
            p.drawLine(c + QPointF(std::cos(a), std::sin(a)) * 5.4 * u, c + QPointF(std::cos(a), std::sin(a)) * 7 * u);
        }
        halfCircle(QRectF(c.x() - 3.6 * u, c.y() - 3.6 * u, 7.2 * u, 7.2 * u));
        break;
    }
    case AdjKind::Levels: {
        // Histogram bars over three slider triangles.
        const double heights[7] = {3, 6, 9, 11, 8, 5, 2};
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        for (int i = 0; i < 7; ++i)
            p.drawRect(QRectF(r.left() + i * 2 * u, 13 * u - heights[i] * u, 1.5 * u, heights[i] * u));
        for (double x : {r.left() + 0.5 * u, r.center().x(), r.right() - 0.5 * u}) {
            QPolygonF tri;
            tri << QPointF(x, 14 * u) << QPointF(x - 1.5 * u, 17 * u) << QPointF(x + 1.5 * u, 17 * u);
            p.drawPolygon(tri);
        }
        break;
    }
    case AdjKind::Curves: {
        p.drawRect(r);
        QPainterPath path;
        path.moveTo(r.bottomLeft());
        path.cubicTo(QPointF(r.left() + 7 * u, r.bottom()), QPointF(r.right() - 7 * u, r.top()), r.topRight());
        p.drawPath(path);
        break;
    }
    case AdjKind::Exposure: {
        // Square split by a diagonal, with + and - .
        p.drawRect(r);
        p.drawLine(r.bottomLeft(), r.topRight());
        p.drawLine(QPointF(5 * u, 7 * u), QPointF(9 * u, 7 * u));
        p.drawLine(QPointF(7 * u, 5 * u), QPointF(7 * u, 9 * u));
        p.drawLine(QPointF(11 * u, 13 * u), QPointF(15 * u, 13 * u));
        break;
    }
    case AdjKind::Vibrance: {
        // Downward triangle, half filled.
        QPolygonF tri;
        tri << QPointF(r.left(), 4 * u) << QPointF(r.right(), 4 * u) << QPointF(r.center().x(), 16.5 * u);
        p.drawPolygon(tri);
        QPolygonF half;
        half << QPointF(r.left(), 4 * u) << QPointF(r.center().x(), 4 * u) << QPointF(r.center().x(), 16.5 * u);
        p.setBrush(ink);
        p.drawPolygon(half);
        break;
    }
    case AdjKind::HueSaturation: {
        // Three bars of colour rising (hue / saturation / lightness).
        p.setPen(Qt::NoPen);
        const QColor cols[3] = {QColor(230, 80, 80), QColor(90, 200, 90), QColor(80, 130, 240)};
        for (int i = 0; i < 3; ++i) {
            const double h = 6 + i * 4;
            p.setBrush(cols[i]);
            p.drawRoundedRect(QRectF(r.left() + i * 5 * u, r.bottom() - h * u, 3.6 * u, h * u), u, u);
        }
        break;
    }
    case AdjKind::ColorBalance: {
        // A balance scale.
        const double cx = r.center().x();
        p.drawLine(QPointF(cx, 4 * u), QPointF(cx, 16 * u));
        p.drawLine(QPointF(7 * u, 16 * u), QPointF(13 * u, 16 * u));
        p.drawLine(QPointF(3.5 * u, 6 * u), QPointF(16.5 * u, 6 * u));
        for (double x : {5.5 * u, 14.5 * u}) {
            p.drawLine(QPointF(x, 6 * u), QPointF(x - 2 * u, 11 * u));
            p.drawLine(QPointF(x, 6 * u), QPointF(x + 2 * u, 11 * u));
            p.drawArc(QRectF(x - 2.4 * u, 9 * u, 4.8 * u, 4 * u), 180 * 16, 180 * 16);
        }
        break;
    }
    case AdjKind::BlackWhite: {
        // Square: white half and black half on a diagonal.
        p.setBrush(Qt::white);
        p.drawRect(r);
        QPolygonF tri;
        tri << r.topRight() << r.bottomRight() << r.bottomLeft();
        p.setBrush(dark);
        p.drawPolygon(tri);
        break;
    }
    case AdjKind::PhotoFilter: {
        // Lens with a warm filter in front.
        p.drawEllipse(r);
        p.setBrush(QColor(240, 150, 40, 200));
        p.drawEllipse(r.adjusted(3 * u, 3 * u, -3 * u, -3 * u));
        break;
    }
    case AdjKind::ChannelMixer: {
        // Three overlapping circles.
        const double rad = 4.2 * u;
        const QPointF cs[3] = {QPointF(7.5 * u, 7.5 * u), QPointF(12.5 * u, 7.5 * u), QPointF(10 * u, 12 * u)};
        const QColor cl[3] = {QColor(235, 80, 80), QColor(80, 210, 90), QColor(90, 140, 245)};
        for (int i = 0; i < 3; ++i) {
            p.setPen(QPen(cl[i], pen.widthF()));
            p.drawEllipse(cs[i], rad, rad);
        }
        break;
    }
    case AdjKind::Invert: {
        // Square with a disc whose halves swap colour.
        p.setBrush(Qt::white);
        p.drawRect(QRectF(r.left(), r.top(), r.width() / 2, r.height()));
        p.setBrush(dark);
        p.drawRect(QRectF(r.center().x(), r.top(), r.width() / 2, r.height()));
        const QRectF c = r.adjusted(3.5 * u, 3.5 * u, -3.5 * u, -3.5 * u);
        p.setPen(Qt::NoPen);
        p.setBrush(dark);
        p.drawPie(c, 90 * 16, 180 * 16);
        p.setBrush(Qt::white);
        p.drawPie(c, -90 * 16, 180 * 16);
        break;
    }
    case AdjKind::Posterize: {
        // Staircase.
        QPainterPath path;
        path.moveTo(r.left(), r.bottom());
        for (int i = 0; i < 4; ++i) {
            const double x = r.left() + i * 3.5 * u, y = r.bottom() - (i + 1) * 3.5 * u;
            path.lineTo(x, y);
            path.lineTo(x + 3.5 * u, y);
        }
        path.lineTo(r.right(), r.bottom());
        path.closeSubpath();
        p.setBrush(QColor(220, 220, 220, 90));
        p.drawPath(path);
        break;
    }
    case AdjKind::Threshold: {
        // Square cut into black and white by a jagged edge.
        p.setBrush(Qt::white);
        p.drawRect(r);
        QPolygonF jag;
        jag << r.topLeft() << QPointF(9 * u, r.top()) << QPointF(7 * u, 8 * u) << QPointF(11 * u, 11 * u)
            << QPointF(8 * u, r.bottom()) << r.bottomLeft();
        p.setBrush(dark);
        p.drawPolygon(jag);
        break;
    }
    case AdjKind::GradientMap: {
        QLinearGradient g(r.topLeft(), r.topRight());
        g.setColorAt(0, QColor(40, 20, 120));
        g.setColorAt(0.5, QColor(220, 60, 90));
        g.setColorAt(1, QColor(255, 230, 120));
        p.setBrush(g);
        p.drawRect(r.adjusted(0, 3 * u, 0, -3 * u));
        break;
    }
    case AdjKind::SelectiveColor: {
        // Target of colour sectors.
        const QColor cl[6] = {QColor(230, 70, 70), QColor(240, 220, 60), QColor(80, 200, 90),
                              QColor(70, 210, 230), QColor(80, 110, 240), QColor(220, 80, 220)};
        p.setPen(Qt::NoPen);
        for (int i = 0; i < 6; ++i) {
            p.setBrush(cl[i]);
            p.drawPie(r, i * 60 * 16, 60 * 16);
        }
        p.setBrush(dark);
        p.drawEllipse(r.adjusted(4.5 * u, 4.5 * u, -4.5 * u, -4.5 * u));
        break;
    }
    case AdjKind::ColorLookup: {
        // 3x3 grid of colour cells.
        for (int y = 0; y < 3; ++y)
            for (int x = 0; x < 3; ++x) {
                p.setPen(Qt::NoPen);
                p.setBrush(QColor::fromHsv((x * 120 + y * 40) % 360, 140 + y * 40, 230));
                p.drawRect(QRectF(r.left() + x * 4.8 * u, r.top() + y * 4.8 * u, 4.2 * u, 4.2 * u));
            }
        break;
    }
    case AdjKind::ShadowsHighlights: {
        p.drawRect(r);
        p.setBrush(dark);
        p.drawRect(QRectF(r.left(), r.center().y(), r.width(), r.height() / 2));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QPointF(r.center().x(), 7 * u), 2.2 * u, 2.2 * u);
        break;
    }
    case AdjKind::Desaturate: {
        QLinearGradient g(r.topLeft(), r.topRight());
        g.setColorAt(0, QColor(230, 80, 80));
        g.setColorAt(1, QColor(128, 128, 128));
        p.setBrush(g);
        p.drawEllipse(r);
        break;
    }
    case AdjKind::ClarityDehaze: {
        // A triangle (mountain) half lost in haze bands.
        QPolygonF m;
        m << QPointF(r.left(), r.bottom()) << QPointF(r.center().x(), r.top() + 1 * u) << QPointF(r.right(), r.bottom());
        p.drawPolygon(m);
        p.setPen(QPen(ink, std::max(1.0, 1.0 * u), Qt::DashLine, Qt::RoundCap));
        p.drawLine(QPointF(r.left(), 11 * u), QPointF(r.right(), 11 * u));
        p.drawLine(QPointF(r.left() + 2 * u, 14 * u), QPointF(r.right() - 2 * u, 14 * u));
        break;
    }
    case AdjKind::Grain: {
        // A square full of dots.
        p.drawRect(r);
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        for (int i = 0; i < 18; ++i) {
            const float hx = RawMath::hashUnit(i, 3, 11), hy = RawMath::hashUnit(i, 5, 17);
            p.drawEllipse(QPointF(r.left() + (1 + hx * 12) * u, r.top() + (1 + hy * 12) * u), 0.7 * u, 0.7 * u);
        }
        break;
    }
    case AdjKind::ColorVibrance: {
        // Thermometer beside a warm/cool circle.
        QLinearGradient g(r.topLeft(), r.topRight());
        g.setColorAt(0, QColor(90, 140, 235));
        g.setColorAt(1, QColor(240, 160, 70));
        p.setBrush(g);
        p.drawEllipse(QRectF(r.left(), r.top() + 3 * u, 10 * u, 10 * u));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(r.right() - 2.5 * u, r.top(), 2.5 * u, 10 * u), 1.2 * u, 1.2 * u);
        p.setBrush(ink);
        p.drawEllipse(QPointF(r.right() - 1.25 * u, r.bottom() - 2 * u), 2 * u, 2 * u);
        break;
    }
    case AdjKind::LiveFilter: {
        // A picture going out of focus: circles getting softer.
        for (int i = 0; i < 3; ++i) {
            QColor c = ink;
            c.setAlpha(230 - i * 80);
            pen.setColor(c);
            p.setPen(pen);
            p.drawEllipse(r.center(), (2.2 + i * 2.4) * u, (2.2 + i * 2.4) * u);
        }
        break;
    }
    case AdjKind::Light: {
        // A sun: circle with rays.
        const QPointF c = r.center();
        p.drawEllipse(c, 3.5 * u, 3.5 * u);
        for (int i = 0; i < 8; ++i) {
            const double a = i * 0.78539816339744831; // 45 degrees
            p.drawLine(c + QPointF(std::cos(a), std::sin(a)) * 5.2 * u, c + QPointF(std::cos(a), std::sin(a)) * 7 * u);
        }
        break;
    }
    default:
        halfCircle(r);
        break;
    }
    return img;
}

QJsonObject toJson(const AdjustmentData& d)
{
    QJsonObject o;
    o["kind"] = int(d.kind);
    o["params"] = d.params;
    return o;
}

AdjustmentData fromJson(const QJsonObject& o)
{
    AdjustmentData d;
    d.kind = AdjKind(std::clamp(o.value("kind").toInt(), 0, int(AdjKind::Count) - 1));
    d.params = defaults(d.kind);
    const QJsonObject p = o.value("params").toObject();
    for (auto it = p.begin(); it != p.end(); ++it)
        d.params[it.key()] = it.value();
    return d;
}

// ------------------------------------------------------------------ PSD blocks

namespace {
struct BeReader {
    const QByteArray& d;
    int pos = 0;
    bool ok() const { return pos <= d.size(); }
    int u16()
    {
        if (pos + 2 > d.size()) { pos = d.size() + 1; return 0; }
        const int v = qFromBigEndian<quint16>(reinterpret_cast<const uchar*>(d.constData() + pos));
        pos += 2;
        return v;
    }
    int s16() { return qint16(u16()); }
    quint32 u32()
    {
        if (pos + 4 > d.size()) { pos = d.size() + 1; return 0; }
        const quint32 v = qFromBigEndian<quint32>(reinterpret_cast<const uchar*>(d.constData() + pos));
        pos += 4;
        return v;
    }
    int u8()
    {
        if (pos + 1 > d.size()) { pos = d.size() + 1; return 0; }
        return uchar(d[pos++]);
    }
};
struct BeWriter {
    QByteArray d;
    void u16(int v) { char b[2]; qToBigEndian<quint16>(quint16(v), b); d.append(b, 2); }
    void u32(quint32 v) { char b[4]; qToBigEndian<quint32>(v, b); d.append(b, 4); }
    void u8(int v) { d.append(char(v)); }
};

QString hex(int r, int g, int b) { return QColor(r, g, b).name(); }

// A colour as Photoshop stores it outside descriptors: colour space + four 16-bit values.
QColor storedColor(BeReader& r)
{
    const int space = r.u16();
    const int v[4] = {r.u16(), r.u16(), r.u16(), r.u16()};
    switch (space) {
    case 1:
        return QColor::fromHsvF(float(std::min(v[0] / 65535.0, 0.99999)), float(v[1] / 65535.0), float(v[2] / 65535.0)).toRgb();
    case 2:
        return QColor(Channels::cmykToRgb(255 - (v[0] >> 8), 255 - (v[1] >> 8), 255 - (v[2] >> 8), 255 - (v[3] >> 8)));
    case 7:
        return QColor(Channels::labToRgb(v[0] / 100.0, qint16(quint16(v[1])) / 100.0, qint16(quint16(v[2])) / 100.0));
    case 8: {
        const int g = 255 - std::clamp(int(std::lround(v[0] * 255 / 10000.0)), 0, 255);
        return QColor(g, g, g);
    }
    default:
        return QColor(v[0] >> 8, v[1] >> 8, v[2] >> 8);
    }
}

void putColor(BeWriter& w, const QColor& c)
{
    w.u16(0); // RGB
    w.u16(c.red() * 257);
    w.u16(c.green() * 257);
    w.u16(c.blue() * 257);
    w.u16(0);
}

QColor descColor(const QVariant& v)
{
    const QVariantMap m = v.toMap();
    if (m.contains("Rd  "))
        return QColor(int(m.value("Rd  ").toDouble()), int(m.value("Grn ").toDouble()), int(m.value("Bl  ").toDouble()));
    return QColor();
}
} // namespace

bool fromPsd(const QByteArray& key, const QByteArray& data, AdjustmentData& out)
{
    BeReader r{data};
    QJsonObject p;
    if (key == "nvrt") {
        out.kind = AdjKind::Invert;
    } else if (key == "brit") {
        out.kind = AdjKind::BrightnessContrast;
        p["brightness"] = r.s16();
        p["contrast"] = r.s16();
        p["legacy"] = true;
    } else if (key == "CgEd") {
        PsdDescReader dr{data, 4};
        const QVariantMap m = dr.descriptor();
        if (!m.contains("Brgh"))
            return false; // the same block also remembers presets of other adjustments
        out.kind = AdjKind::BrightnessContrast;
        p["brightness"] = m.value("Brgh").toDouble();
        p["contrast"] = m.value("Cntr").toDouble();
        p["legacy"] = m.value("useLegacy").toBool();
    } else if (key == "post") {
        out.kind = AdjKind::Posterize;
        p["levels"] = r.u16();
    } else if (key == "thrs") {
        out.kind = AdjKind::Threshold;
        p["level"] = r.u16();
    } else if (key == "levl") {
        out.kind = AdjKind::Levels;
        r.u16(); // version
        const char* ch[4] = {"rgb", "r", "g", "b"};
        for (int c = 0; c < 4; ++c) {
            const int inB = r.u16(), inW = r.u16(), outB = r.u16(), outW = r.u16(), gam = r.u16();
            p[ch[c]] = arr({double(inB), double(inW), gam / 100.0, double(outB), double(outW)});
        }
    } else if (key == "curv") {
        out.kind = AdjKind::Curves;
        const bool drawn = r.u8() != 0; // drawn with the pencil: 256 values per channel instead of points
        r.u16(); // version
        const quint32 bits = r.u32();
        const char* ch[4] = {"rgb", "r", "g", "b"};
        for (int c = 0; c < 4 && r.ok(); ++c) {
            if (!(bits & (1u << c)))
                continue;
            if (drawn) {
                QJsonArray pts;
                for (int i = 0; i < 256 && r.ok(); ++i) {
                    const int v = r.u8();
                    if (i % 17 == 0) {
                        pts.append(i);
                        pts.append(v);
                    }
                }
                p[ch[c]] = pts;
                continue;
            }
            const int n = r.u16();
            QJsonArray pts;
            std::vector<std::pair<int, int>> v;
            for (int i = 0; i < n && r.ok(); ++i) {
                const int out = r.u16(), in = r.u16();
                v.push_back({in, out});
            }
            std::sort(v.begin(), v.end());
            for (auto& [x, y] : v) {
                pts.append(x);
                pts.append(y);
            }
            if (pts.size() >= 4)
                p[ch[c]] = pts;
        }
    } else if (key == "hue2") {
        out.kind = AdjKind::HueSaturation;
        r.u16();
        const bool colorize = r.u8();
        r.u8();
        const int ch = r.s16(), cs = r.s16(), cl = r.s16();
        const int h = r.s16(), s = r.s16(), l = r.s16();
        p["colorize"] = colorize;
        p["hue"] = colorize ? (ch < 0 ? ch + 360 : ch) : h;
        for (int i = 0; i < 6 && !colorize; ++i) {
            const int a = r.s16(), b = r.s16(), c = r.s16(), e = r.s16();
            const int rh = r.s16(), rs = r.s16(), rl = r.s16();
            if (r.ok())
                p[hueRangeKeys()[i]] = arr({double(rh), double(rs), double(rl), double(a), double(b), double(c), double(e)});
        }
        r.pos = std::min(r.pos, int(data.size()));
        p["saturation"] = colorize ? cs : s;
        p["lightness"] = colorize ? cl : l;
    } else if (key == "expA") {
        out.kind = AdjKind::Exposure;
        r.u16();
        auto f32 = [&r] { const quint32 u = r.u32(); float f; std::memcpy(&f, &u, 4); return double(f); };
        p["exposure"] = f32();
        p["offset"] = f32();
        p["gamma"] = f32();
    } else if (key == "vibA") {
        out.kind = AdjKind::Vibrance;
        PsdDescReader dr{data, 4};
        const QVariantMap m = dr.descriptor();
        p["vibrance"] = m.value("vibrance").toDouble();
        p["saturation"] = m.value("Strt").toDouble();
    } else if (key == "blnc") {
        out.kind = AdjKind::ColorBalance;
        const char* ranges[3] = {"shadows", "midtones", "highlights"};
        for (const char* rg : ranges) {
            const int a = r.s16(), b = r.s16(), c = r.s16();
            p[rg] = arr({double(a), double(b), double(c)});
        }
        p["preserveLuminosity"] = r.u8() != 0;
    } else if (key == "blwh") {
        out.kind = AdjKind::BlackWhite;
        PsdDescReader dr{data, 4};
        const QVariantMap m = dr.descriptor();
        p["reds"] = m.value("Rd  ").toDouble();
        p["yellows"] = m.value("Yllw").toDouble();
        p["greens"] = m.value("Grn ").toDouble();
        p["cyans"] = m.value("Cyn ").toDouble();
        p["blues"] = m.value("Bl  ").toDouble();
        p["magentas"] = m.value("Mgnt").toDouble();
        p["tint"] = m.value("useTint").toBool();
        const QColor tc = descColor(m.value("tintColor"));
        if (tc.isValid())
            p["tintColor"] = tc.name();
    } else if (key == "phfl") {
        out.kind = AdjKind::PhotoFilter;
        const int ver = r.u16();
        if (ver == 3) {
            // XYZ (D50) as 1/32768 parts, turned into sRGB.
            const double X = qint32(r.u32()) / 32768.0, Y = qint32(r.u32()) / 32768.0, Z = qint32(r.u32()) / 32768.0;
            auto enc = [](double v) {
                v = std::clamp(v, 0.0, 1.0);
                return int(std::lround(255 * (v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1 / 2.4) - 0.055)));
            };
            p["color"] = hex(enc(3.1338561 * X - 1.6168667 * Y - 0.4906146 * Z), enc(-0.9787684 * X + 1.9161415 * Y + 0.0334540 * Z),
                             enc(0.0719453 * X - 0.2289914 * Y + 1.4052427 * Z));
        } else {
            p["color"] = storedColor(r).name();
        }
        p["density"] = int(r.u32());
        p["preserveLuminosity"] = r.u8() != 0;
    } else if (key == "mixr") {
        out.kind = AdjKind::ChannelMixer;
        r.u16();
        p["monochrome"] = r.u16() != 0;
        const char* rows[3] = {"red", "green", "blue"};
        for (const char* row : rows) {
            const int a = r.s16(), b = r.s16(), c = r.s16();
            r.s16();
            const int k = r.s16();
            p[row] = arr({double(a), double(b), double(c), double(k)});
        }
    } else if (key == "selc") {
        out.kind = AdjKind::SelectiveColor;
        r.u16();
        p["absolute"] = r.u16() != 0;
        for (int i = 0; i < 4; ++i)
            r.u16(); // first record is unused
        const char* ranges[9] = {"reds", "yellows", "greens", "cyans", "blues", "magentas", "whites", "neutrals", "blacks"};
        for (const char* rg : ranges) {
            const int c = r.s16(), m = r.s16(), y = r.s16(), k = r.s16();
            p[rg] = arr({double(c), double(m), double(y), double(k)});
        }
    } else if (key == "grdm") {
        out.kind = AdjKind::GradientMap;
        const int gver = r.u16();
        p["reverse"] = r.u8() != 0;
        r.u8(); // dither
        if (gver >= 3)
            r.u32(); // how colours mix along the gradient
        // Gradient name (unicode) then colour stops.
        const quint32 n = r.u32();
        r.pos += int(n) * 2;
        const int stops = r.u16();
        std::vector<std::pair<double, QColor>> st;
        for (int i = 0; i < stops && r.ok(); ++i) {
            const double at = r.u32() / 4096.0;
            r.u32(); // midpoint
            const QColor c = storedColor(r);
            r.u16();
            st.push_back({at, c});
        }
        if (!st.empty()) {
            p["color1"] = st.front().second.name();
            p["color2"] = st.back().second.name();
            QJsonArray inner;
            for (size_t i = 0; i < st.size(); ++i)
                if ((i > 0 && i + 1 < st.size()) || (i == 0 && st[0].first > 0.001) || (st.size() > 1 && i + 1 == st.size() && st[i].first < 0.999))
                    inner.append(QJsonArray{st[i].first, st[i].second.name()});
            if (!inner.isEmpty())
                p["stops"] = inner;
        }
    } else if (key == "clrL") {
        out.kind = AdjKind::ColorLookup;
        PsdDescReader dr{data, 6};
        const QVariantMap m = dr.descriptor();
        const QByteArray text = m.value("LUT3DFileData").toByteArray();
        std::vector<float> table;
        int size = 0;
        if (text.isEmpty() || !parseLut(text, table, size))
            return false; // no table in a form we read (e.g. only a colour profile)
        p["look"] = "";
        p["cube"] = QString::fromLatin1(qCompress(text).toBase64());
        QString nm = m.value("LUT3DFileName").toString();
        if (nm.isEmpty())
            nm = m.value("Nm  ").toString();
        p["cubeName"] = nm.section('/', -1).section('\\', -1);
    } else {
        return false;
    }
    if (!r.ok() && key != "CgEd" && key != "vibA" && key != "blwh" && key != "clrL")
        return false;
    out.params = defaults(out.kind);
    for (auto it = p.begin(); it != p.end(); ++it)
        out.params[it.key()] = it.value();
    return true;
}

QByteArray toPsd(const AdjustmentData& d, QByteArray* key)
{
    BeWriter w;
    const QJsonObject p = [&] {
        QJsonObject o = defaults(d.kind);
        for (auto it = d.params.begin(); it != d.params.end(); ++it)
            o[it.key()] = it.value();
        return o;
    }();
    // A 3D table of colors ("Color Lookup"), from its .cube text or the numbers themselves (red fastest).
    auto lookup = [&](const std::vector<float>& t, int n, const QString& name, QByteArray text) {
        *key = "clrL";
        if (text.isEmpty() || !text.contains("LUT_3D_SIZE")) {
            text = "TITLE \"" + name.toUtf8() + "\"\nLUT_3D_SIZE " + QByteArray::number(n) + "\n";
            for (size_t i = 0; i + 2 < t.size(); i += 3)
                text += QByteArray::number(t[i], 'f', 6) + ' ' + QByteArray::number(t[i + 1], 'f', 6) + ' '
                        + QByteArray::number(t[i + 2], 'f', 6) + '\n';
        }
        QString file = name.isEmpty() ? QString("Lookup") : name;
        if (!file.endsWith(".cube", Qt::CaseInsensitive))
            file += ".cube";
        w.u16(1);
        w.d += PsdObj()
                   .enumv("lookupType", "colorLookupType", "3DLUT")
                   .text("Nm  ", file)
                   .boolean("Dthr", true)
                   .data("profile", ColorProfiles::lookupProfile(t, n, file))
                   .enumv("LUTFormat", "LUTFormatType", "LUTFormatCUBE")
                   .enumv("dataOrder", "colorLookupOrder", "rgbOrder")
                   .enumv("tableOrder", "colorLookupOrder", "bgrOrder")
                   .data("LUT3DFileData", text)
                   .text("LUT3DFileName", file)
                   .versioned();
        return w.d;
    };
    // Adjustments only this app has (and several in one layer): other programs get the same colors as a table.
    const bool stacked = !p.value("stack").toArray().isEmpty() && d.kind != AdjKind::Grain;
    if (stacked || d.kind == AdjKind::Light || d.kind == AdjKind::ColorVibrance
        || (d.kind == AdjKind::ClarityDehaze && num(p, "dehaze") != 0)) {
        const Processor proc(d);
        const int n = 33;
        std::vector<float> t;
        t.reserve(size_t(n) * n * n * 3);
        for (int b = 0; b < n; ++b)
            for (int g = 0; g < n; ++g)
                for (int r = 0; r < n; ++r) {
                    float c[3] = {r / float(n - 1), g / float(n - 1), b / float(n - 1)};
                    proc.apply(c[0], c[1], c[2]);
                    t.insert(t.end(), c, c + 3);
                }
        return lookup(t, n, name(d.kind), {});
    }
    switch (d.kind) {
    case AdjKind::Invert:
        *key = "nvrt";
        return QByteArray();
    case AdjKind::Posterize:
        *key = "post";
        w.u16(int(num(p, "levels", 4)));
        w.u16(0);
        return w.d;
    case AdjKind::Threshold:
        *key = "thrs";
        w.u16(int(num(p, "level", 128)));
        w.u16(0);
        return w.d;
    case AdjKind::BrightnessContrast: {
        *key = "CgEd";
        w.u32(16);
        PsdDescWriter dw;
        dw.begin("null", 7);
        dw.lng("Vrsn", 1);
        dw.lng("Brgh", int(num(p, "brightness")));
        dw.lng("Cntr", int(num(p, "contrast")));
        dw.lng("means", 127);
        dw.boolean("Lab ", false);
        dw.boolean("useLegacy", p.value("legacy").toBool());
        dw.boolean("Auto", false);
        return w.d + dw.d;
    }
    case AdjKind::Levels: {
        *key = "levl";
        w.u16(2);
        const char* ch[4] = {"rgb", "r", "g", "b"};
        for (int c = 0; c < 29; ++c) {
            const QJsonArray a = c < 4 ? p.value(ch[c]).toArray() : QJsonArray();
            const int inB = a.size() > 0 ? a[0].toInt() : 0, inW = a.size() > 1 ? a[1].toInt() : 255;
            const double g = a.size() > 2 ? a[2].toDouble() : 1.0;
            const int outB = a.size() > 3 ? a[3].toInt() : 0, outW = a.size() > 4 ? a[4].toInt() : 255;
            w.u16(inB);
            w.u16(inW);
            w.u16(outB);
            w.u16(outW);
            w.u16(int(std::lround(g * 100)));
        }
        return w.d;
    }
    case AdjKind::Curves: {
        *key = "curv";
        w.u8(0);
        w.u16(1);
        w.u32(0xF); // composite + R, G, B
        const char* ch[4] = {"rgb", "r", "g", "b"};
        for (const char* c : ch) {
            const QJsonArray a = p.value(c).toArray();
            w.u16(int(a.size() / 2));
            for (int i = 0; i + 1 < a.size(); i += 2) {
                w.u16(a[i + 1].toInt()); // output
                w.u16(a[i].toInt());     // input
            }
        }
        return w.d;
    }
    case AdjKind::HueSaturation: {
        *key = "hue2";
        w.u16(2);
        const bool colorize = p.value("colorize").toBool();
        w.u8(colorize ? 1 : 0);
        w.u8(0);
        const int h = int(num(p, "hue")), s = int(num(p, "saturation")), l = int(num(p, "lightness"));
        w.u16(colorize ? (h > 180 ? h - 360 : h) : 0);
        w.u16(colorize ? s : 25);
        w.u16(colorize ? l : 0);
        w.u16(colorize ? 0 : h);
        w.u16(colorize ? 0 : s);
        w.u16(colorize ? 0 : l);
        for (int i = 0; i < 6; ++i) {
            QJsonArray a = p.value(hueRangeKeys()[i]).toArray();
            if (a.size() < 7)
                a = hueRangeDefault(i);
            for (int c : {3, 4, 5, 6, 0, 1, 2})
                w.u16(int(std::lround(a[c].toDouble())));
        }
        return w.d;
    }
    case AdjKind::ColorBalance: {
        *key = "blnc";
        for (const char* rg : {"shadows", "midtones", "highlights"}) {
            const QJsonArray a = p.value(rg).toArray();
            for (int c = 0; c < 3; ++c)
                w.u16(c < a.size() ? a[c].toInt() : 0);
        }
        w.u8(p.value("preserveLuminosity").toBool(true) ? 1 : 0);
        w.u8(0);
        return w.d;
    }
    case AdjKind::Exposure: {
        *key = "expA";
        w.u16(1);
        auto f32 = [&w](double v) { const float f = float(v); quint32 u; std::memcpy(&u, &f, 4); w.u32(u); };
        f32(num(p, "exposure"));
        f32(num(p, "offset"));
        f32(num(p, "gamma", 1));
        return w.d;
    }
    case AdjKind::ChannelMixer: {
        *key = "mixr";
        w.u16(1);
        w.u16(p.value("monochrome").toBool() ? 1 : 0);
        for (const char* row : {"red", "green", "blue", "red"}) {
            const QJsonArray a = p.value(row).toArray();
            for (int c = 0; c < 3; ++c)
                w.u16(c < a.size() ? a[c].toInt() : 0);
            w.u16(0);
            w.u16(a.size() > 3 ? a[3].toInt() : 0);
        }
        return w.d;
    }
    case AdjKind::SelectiveColor: {
        *key = "selc";
        w.u16(1);
        w.u16(p.value("absolute").toBool() ? 1 : 0);
        for (int i = 0; i < 4; ++i)
            w.u16(0);
        for (const char* rg : {"reds", "yellows", "greens", "cyans", "blues", "magentas", "whites", "neutrals", "blacks"}) {
            const QJsonArray a = p.value(rg).toArray();
            for (int c = 0; c < 4; ++c)
                w.u16(c < a.size() ? a[c].toInt() : 0);
        }
        return w.d;
    }
    case AdjKind::Vibrance: {
        *key = "vibA";
        return PsdObj().lng("vibrance", int(num(p, "vibrance"))).lng("Strt", int(num(p, "saturation"))).versioned();
    }
    case AdjKind::BlackWhite: {
        *key = "blwh";
        const QColor t(p.value("tintColor").toString("#e1d3b3"));
        return PsdObj()
            .lng("Rd  ", int(num(p, "reds", 40)))
            .lng("Yllw", int(num(p, "yellows", 60)))
            .lng("Grn ", int(num(p, "greens", 40)))
            .lng("Cyn ", int(num(p, "cyans", 60)))
            .lng("Bl  ", int(num(p, "blues", 20)))
            .lng("Mgnt", int(num(p, "magentas", 80)))
            .boolean("useTint", p.value("tint").toBool())
            .rgb("tintColor", t.red(), t.green(), t.blue())
            .lng("bwPresetKind", 1)
            .text("blackAndWhitePresetFileName", QString())
            .versioned();
    }
    case AdjKind::PhotoFilter:
        *key = "phfl";
        w.u16(2);
        putColor(w, QColor(p.value("color").toString("#ec8a00")));
        w.u32(quint32(std::clamp(int(num(p, "density", 25)), 0, 100)));
        w.u8(p.value("preserveLuminosity").toBool(true) ? 1 : 0);
        return w.d;
    case AdjKind::GradientMap: {
        *key = "grdm";
        std::vector<std::pair<double, QColor>> st = {{0.0, QColor(p.value("color1").toString("#000000"))}};
        for (const QJsonValue& v : p.value("stops").toArray())
            st.push_back({v.toArray().at(0).toDouble(), QColor(v.toArray().at(1).toString())});
        st.push_back({1.0, QColor(p.value("color2").toString("#ffffff"))});
        std::stable_sort(st.begin(), st.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
        w.u16(1);
        w.u8(p.value("reverse").toBool() ? 1 : 0);
        w.u8(0); // dither
        const QString name = "Custom";
        w.u32(quint32(name.size() + 1));
        for (QChar c : name)
            w.u16(c.unicode());
        w.u16(0);
        w.u16(int(st.size()));
        for (const auto& s : st) {
            w.u32(quint32(std::lround(std::clamp(s.first, 0.0, 1.0) * 4096)));
            w.u32(50);
            putColor(w, s.second);
            w.u16(0);
        }
        w.u16(2);
        for (int i = 0; i < 2; ++i) {
            w.u32(quint32(i * 4096));
            w.u32(50);
            w.u16(255); // opaque
        }
        w.u16(2);
        w.u16(4096); // smoothness
        w.u16(32);
        w.u16(0);
        w.u32(0);
        w.u16(0);
        w.u16(0);
        w.u32(2048);
        w.u16(3);
        for (int i = 0; i < 4; ++i)
            w.u16(0);
        for (int i = 0; i < 4; ++i)
            w.u16(0x8000);
        w.u16(0);
        return w.d;
    }
    case AdjKind::ColorLookup: {
        const Processor proc(d);
        const QString name = p.value("cube").toString().isEmpty() ? p.value("look").toString() : p.value("cubeName").toString();
        return lookup(proc.lookupTable(), proc.lookupSize(), name,
                      qUncompress(QByteArray::fromBase64(p.value("cube").toString().toLatin1())));
    }
    default:
        key->clear();
        return {};
    }
}

bool psdKeepsAll(const AdjustmentData& d)
{
    return !psdKey(d.kind).isEmpty() && d.params.value("stack").toArray().isEmpty();
}

} // namespace Adjustments
