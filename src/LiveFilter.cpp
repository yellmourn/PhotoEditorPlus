#include "LiveFilter.h"

#include "Adjustments.h"
#include "Filters.h"
#include "FilterUtil.h"
#include "HighBit.h"
#include "RawMath.h"

#include <QJsonArray>

#include <algorithm>
#include <cmath>

namespace LiveFilter {

const std::vector<Choice>& choices()
{
    static const std::vector<Choice> list = [] {
        std::vector<Choice> v;
        // Filters that draw something new, need their own window or a second file stay in the Filter menu.
        const QStringList no{"clouds", "differenceClouds", "fibers", "flame", "tree", "pictureFrame", "normalMap", "displace",
                             "shear", "custom", "removeWires", "relight", "average", "blur", "blurMore", "shakeReduction"};
        const QStringList menus{"Blur", "Blur Gallery", "Distort", "Noise", "Pixelate", "Render", "Sharpen", "Stylize", "Other", "Video"};
        for (const QString& m : menus)
            for (const Filters::Def& d : Filters::all())
                if (d.menu == m && !no.contains(d.id))
                    v.push_back({d.id, m, QString(d.name).remove(QChar(0x2026))});
        for (const char* g : {"Artistic", "Brush Strokes", "Sketch", "Texture"})
            for (const Filters::Def& d : Filters::all())
                if (d.menu == QString("Gallery/") + g)
                    v.push_back({d.id, g, QString(d.name).remove(QChar(0x2026))});
        return v;
    }();
    return list;
}

std::shared_ptr<const AdjustmentData> make(const QString& id, const QJsonObject& params, const QColor& fg, const QColor& bg)
{
    QJsonObject p = params;
    if (const Filters::Def* def = Filters::find(id)) {
        const QJsonObject d = Filters::defaults(*def);
        for (auto it = d.begin(); it != d.end(); ++it)
            if (!p.contains(it.key()))
                p[it.key()] = it.value();
    }
    p["_fg"] = fg.name();
    p["_bg"] = bg.name();
    return std::make_shared<AdjustmentData>(AdjustmentData{AdjKind::LiveFilter, QJsonObject{{"filter", id}, {"params", p}}});
}

QString id(const AdjustmentData& d)
{
    return d.params.value("filter").toString();
}

QString name(const AdjustmentData& d)
{
    const Filters::Def* def = Filters::find(id(d));
    return def ? QString(def->name).remove(QChar(0x2026)) : QString("Live Filter");
}

QJsonObject params(const AdjustmentData& d)
{
    return d.params.value("params").toObject();
}

bool isBlur(const AdjustmentData& d)
{
    const Filters::Def* def = Filters::find(id(d));
    return def && (def->menu == "Blur" || def->menu == "Blur Gallery" || def->menu == "Sharpen" || def->menu == "Noise");
}

int reach(const AdjustmentData& d)
{
    const QString f = id(d);
    const QJsonObject p = params(d);
    auto n = [&p](const char* k) { return p.value(k).toDouble(); };
    if (f == "gaussianBlur" || f == "highPass" || f == "unsharpMask" || f == "smartSharpen")
        return int(std::ceil(n("radius") * 4)) + 4;
    if (f == "boxBlur" || f == "median" || f == "maximum" || f == "minimum" || f == "surfaceBlur" || f == "dustScratches")
        return int(std::ceil(n("radius"))) + 3;
    if (f == "motionBlur")
        return int(std::ceil(n("distance"))) + 3;
    if (f == "sharpen" || f == "sharpenEdges" || f == "sharpenMore" || f == "findEdges" || f == "fragment" || f == "solarize"
        || f == "traceContour" || f == "despeckle")
        return 10;
    if (f == "emboss")
        return int(n("height")) + 4;
    return -1;
}

void run(const AdjustmentData& d, QImage& img, QImage* deep, const QPoint& offset, const QSize& docSize)
{
    const QJsonObject p = params(d);
    Filters::Context c;
    c.offset = offset;
    c.docSize = docSize;
    if (p.contains("_fg"))
        c.foreground = QColor(p.value("_fg").toString());
    if (p.contains("_bg"))
        c.background = QColor(p.value("_bg").toString());
    if (deep && !deep->isNull()) {
        HighBit::FilterScope scope(img, *deep);
        Filters::run(id(d), img, p, c);
        QImage out = scope.result(img, 32);
        *deep = out.isNull() ? img.convertToFormat(QImage::Format_RGBA32FPx4_Premultiplied) : out;
        return;
    }
    Filters::run(id(d), img, p, c);
}

} // namespace LiveFilter

// ---------------------------------------------------------------- live masks

int LiveMask::reach() const
{
    return int(std::ceil(smooth * 3)) + (detailOn ? int(std::ceil(detailSize * 6)) : 0) + 2;
}

QJsonObject LiveMask::toJson() const
{
    return QJsonObject{{"on", enabled}, {"src", source}, {"inv", invert}, {"smooth", smooth},
                       {"lumOn", lumOn}, {"lum", QJsonArray{lum[0], lum[1], lum[2], lum[3]}},
                       {"hueOn", hueOn}, {"hue", hue}, {"hueW", hueWidth}, {"hueS", hueSoft}, {"minSat", minSat},
                       {"detOn", detailOn}, {"detSize", detailSize}, {"detLevel", detailLevel}};
}

LiveMask LiveMask::fromJson(const QJsonObject& o)
{
    LiveMask m;
    m.enabled = o.value("on").toBool(true);
    m.source = std::clamp(o.value("src").toInt(), 0, 1);
    m.invert = o.value("inv").toBool();
    m.smooth = std::clamp(o.value("smooth").toDouble(), 0.0, 250.0);
    m.lumOn = o.value("lumOn").toBool(true);
    const QJsonArray a = o.value("lum").toArray();
    int last = 0;
    for (int i = 0; i < 4 && a.size() == 4; ++i)
        last = m.lum[size_t(i)] = std::clamp(a[i].toInt(), last, 255);
    m.hueOn = o.value("hueOn").toBool();
    m.hue = o.value("hue").toDouble(m.hue);
    m.hueWidth = o.value("hueW").toDouble(m.hueWidth);
    m.hueSoft = o.value("hueS").toDouble(m.hueSoft);
    m.minSat = o.value("minSat").toDouble(m.minSat);
    m.detailOn = o.value("detOn").toBool();
    m.detailSize = std::clamp(o.value("detSize").toDouble(m.detailSize), 1.0, 100.0);
    m.detailLevel = std::clamp(o.value("detLevel").toDouble(m.detailLevel), 0.0, 100.0);
    return m;
}

LiveMask LiveMask::shadows()
{
    LiveMask m;
    m.lum = {{0, 0, 64, 128}};
    return m;
}
LiveMask LiveMask::midtones()
{
    LiveMask m;
    m.lum = {{32, 96, 160, 224}};
    return m;
}
LiveMask LiveMask::highlights()
{
    return LiveMask();
}

QImage LiveMask::compute(const QImage& pic) const
{
    const int w = pic.width(), h = pic.height();
    QImage out(w, h, QImage::Format_Grayscale16);
    if (out.isNull())
        return out;
    const bool fl = HighBit::isFloatImage(pic);
    std::vector<float> mask(size_t(w) * h, 1.f), grey;
    if (detailOn)
        grey.resize(size_t(w) * h);
    // Trapezoid with straight ends.
    auto range = [](float v, float a, float b, float c, float d) {
        if (v < a || v > d)
            return 0.f;
        float k = 1.f;
        if (v < b)
            k = (v - a) / std::max(1e-6f, b - a);
        if (v > c)
            k = std::min(k, (d - v) / std::max(1e-6f, d - c));
        return k;
    };
    Filters::util::parallelRows(h, [&](int y) {
        const QRgb* s8 = fl ? nullptr : reinterpret_cast<const QRgb*>(pic.constScanLine(y));
        const float* sf = fl ? reinterpret_cast<const float*>(pic.constScanLine(y)) : nullptr;
        float* o = &mask[size_t(y) * w];
        for (int x = 0; x < w; ++x) {
            float r, g, b, a;
            if (fl) {
                a = sf[x * 4 + 3];
                const float i = a > 0 ? 1.f / a : 0.f;
                r = sf[x * 4] * i;
                g = sf[x * 4 + 1] * i;
                b = sf[x * 4 + 2] * i;
            } else {
                const QRgb p = s8[x];
                a = float(qAlpha(p));
                const float i = a > 0 ? 1.f / a : 0.f;
                r = qRed(p) * i;
                g = qGreen(p) * i;
                b = qBlue(p) * i;
            }
            const float lumi = std::clamp(RawMath::lum(r, g, b), 0.f, 1.f);
            if (detailOn)
                grey[size_t(y) * w + x] = lumi;
            float v = a > 0 ? 1.f : 0.f;
            if (lumOn)
                v *= range(lumi * 255.f, float(lum[0]), float(lum[1]), float(lum[2]), float(lum[3]));
            if (hueOn && v > 0) {
                const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), c = mx - mn;
                float hd = 0;
                if (c > 1e-5f) {
                    if (mx == r)
                        hd = std::fmod((g - b) / c + 6.f, 6.f);
                    else if (mx == g)
                        hd = (b - r) / c + 2.f;
                    else
                        hd = (r - g) / c + 4.f;
                    hd *= 60.f;
                }
                float diff = std::fabs(hd - float(hue));
                diff = std::min(diff, 360.f - diff);
                const float soft = std::max(0.5f, float(hueSoft));
                const float sat = mx > 0 ? c / mx * 100.f : 0.f;
                v *= std::clamp((float(hueWidth) + soft - diff) / soft, 0.f, 1.f)
                     * std::clamp((sat - float(minSat) * 0.5f) / std::max(1.f, float(minSat) * 0.5f), 0.f, 1.f);
            }
            o[x] = v;
        }
    });
    if (detailOn) {
        // Fine detail = how far pixels are from their blurred surroundings, gathered over a small area.
        std::vector<float> low = grey;
        const int r = std::max(1, int(std::lround(detailSize)));
        Adjustments::boxBlurPlane(low, w, h, r);
        for (size_t i = 0; i < low.size(); ++i)
            low[i] = std::fabs(grey[i] - low[i]);
        Adjustments::boxBlurPlane(low, w, h, std::max(1, r / 2));
        const float full = 0.10f * std::pow(0.02f, float(detailLevel) / 100.f) + 0.002f; // more level = finer detail counts
        for (size_t i = 0; i < low.size(); ++i) {
            const float t = std::clamp(low[i] / full, 0.f, 1.f);
            mask[i] *= t * t * (3 - 2 * t);
        }
    }
    if (smooth > 0)
        Adjustments::boxBlurPlane(mask, w, h, std::max(1, int(std::lround(smooth))));
    Filters::util::parallelRows(h, [&](int y) {
        quint16* o = reinterpret_cast<quint16*>(out.scanLine(y));
        const float* m = &mask[size_t(y) * w];
        for (int x = 0; x < w; ++x) {
            const float v = std::clamp(m[x], 0.f, 1.f);
            o[x] = quint16((invert ? 1.f - v : v) * 65535.f + 0.5f);
        }
    });
    return out;
}

LayerMask LiveMasks::baked(const Layer& l, const QSize& docSize)
{
    LayerMask m;
    const LayerMask plain = l.mask.baked();
    m.image = QImage(docSize, QImage::Format_Grayscale8);
    const QImage& live = l.liveMaskImage;
    const bool on = l.liveMask && l.liveMask->enabled && live.size() == docSize;
    for (int y = 0; y < docSize.height(); ++y) {
        uchar* o = m.image.scanLine(y);
        const quint16* s = on ? reinterpret_cast<const quint16*>(live.constScanLine(y)) : nullptr;
        for (int x = 0; x < docSize.width(); ++x) {
            const float v = plain.valueAt(x, y) / 255.f * (s ? s[x] / 65535.f : 1.f);
            o[x] = uchar(v * 255.f + 0.5f);
        }
    }
    m.enabled = l.mask.enabled;
    return m;
}
