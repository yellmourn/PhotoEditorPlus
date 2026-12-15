#include "ImageCalc.h"

#include "Channels.h"
#include "Compositor.h"
#include "Document.h"
#include "ImageOps.h"

#include <QPainter>

#include <algorithm>
#include <cmath>

namespace ImageCalc {
namespace {

struct ModeEntry {
    const char* name;
    BlendMode mode;
    int special; // 0 separable, 1 add, 2 subtract
};

const std::vector<ModeEntry>& modes()
{
    static const std::vector<ModeEntry> m = {
        {"Normal", BlendMode::Normal, 0},       {"Darken", BlendMode::Darken, 0},
        {"Multiply", BlendMode::Multiply, 0},   {"Color Burn", BlendMode::ColorBurn, 0},
        {"Linear Burn", BlendMode::LinearBurn, 0}, {"Lighten", BlendMode::Lighten, 0},
        {"Screen", BlendMode::Screen, 0},       {"Color Dodge", BlendMode::ColorDodge, 0},
        {"Linear Dodge (Add)", BlendMode::LinearDodge, 0}, {"Overlay", BlendMode::Overlay, 0},
        {"Soft Light", BlendMode::SoftLight, 0}, {"Hard Light", BlendMode::HardLight, 0},
        {"Vivid Light", BlendMode::VividLight, 0}, {"Linear Light", BlendMode::LinearLight, 0},
        {"Pin Light", BlendMode::PinLight, 0},  {"Hard Mix", BlendMode::HardMix, 0},
        {"Add", BlendMode::Normal, 1},          {"Subtract", BlendMode::Normal, 2},
        {"Difference", BlendMode::Difference, 0}, {"Exclusion", BlendMode::Exclusion, 0},
        {"Divide", BlendMode::Divide, 0},
    };
    return m;
}

inline float u(int v) { return v / 255.f; }
inline int b8(float v) { return std::clamp(int(std::lround(v * 255.f)), 0, 255); }

QImage gray(const QImage& src, int which)
{
    QImage out(src.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < src.height(); ++y) {
        const QRgb* l = reinterpret_cast<const QRgb*>(src.constScanLine(y));
        uchar* o = out.scanLine(y);
        for (int x = 0; x < src.width(); ++x) {
            const QRgb p = qUnpremultiply(l[x]);
            switch (which) {
            case Red: o[x] = uchar(qRed(p)); break;
            case Green: o[x] = uchar(qGreen(p)); break;
            case Blue: o[x] = uchar(qBlue(p)); break;
            case Transparency: o[x] = uchar(qAlpha(l[x])); break;
            default: o[x] = uchar(Channels::luminance(p)); break;
            }
        }
    }
    return out;
}

} // namespace

std::vector<ChannelChoice> channelsOf(const Document* doc, bool withComposite)
{
    std::vector<ChannelChoice> c;
    const ColorSetup& cs = Channels::setup(doc);
    const bool grayDoc = cs.mode == ColorMode::Grayscale || cs.mode == ColorMode::Bitmap || cs.mode == ColorMode::Duotone;
    if (grayDoc) {
        c.push_back({"Gray", Gray});
    } else {
        if (withComposite)
            c.push_back({"RGB", Composite});
        else
            c.push_back({"Gray", Gray});
        c.push_back({"Red", Red});
        c.push_back({"Green", Green});
        c.push_back({"Blue", Blue});
    }
    c.push_back({"Transparency", Transparency});
    const auto& alphas = Channels::list(doc).list;
    for (size_t i = 0; i < alphas.size(); ++i)
        c.push_back({alphas[i].name, AlphaBase + int(i)});
    if (doc->hasSelection())
        c.push_back({"Selection", Selection});
    return c;
}

QImage layerPixels(const Document* doc, quint64 layerId)
{
    if (layerId == 0)
        return doc->image().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const Layer* found = nullptr;
    ImageOps::forEachLayer(doc->root(), [&](Layer* l) {
        if (l->id() == layerId)
            found = l;
    });
    QImage out(doc->size(), QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    if (found && !found->image.isNull()) {
        QPainter p(&out);
        p.drawImage(found->offset, found->image);
    }
    return out;
}

QImage channel(const Document* doc, quint64 layerId, int id, bool invert)
{
    QImage g;
    if (id == Selection) {
        g = Channels::selectionOrAll(doc).convertToFormat(QImage::Format_Grayscale8);
    } else if (id >= AlphaBase) {
        const auto& alphas = Channels::list(doc).list;
        const size_t i = size_t(id - AlphaBase);
        g = i < alphas.size() ? alphas[i].image.convertToFormat(QImage::Format_Grayscale8) : QImage();
    } else {
        g = gray(layerPixels(doc, layerId), id == Composite ? Gray : id);
    }
    if (g.isNull()) {
        g = QImage(doc->size(), QImage::Format_Grayscale8);
        g.fill(0);
    }
    if (g.size() != doc->size())
        g = g.scaled(doc->size());
    if (invert)
        g.invertPixels();
    return g;
}

QStringList blendNames()
{
    QStringList n;
    for (const ModeEntry& m : modes())
        n << m.name;
    return n;
}

float blend(const Blend& b, float base, float src)
{
    const ModeEntry& m = modes()[size_t(std::clamp(b.mode, 0, int(modes().size()) - 1))];
    float r;
    if (m.special == 1)
        r = (base + src) / float(b.scale) + b.offset / 255.f;
    else if (m.special == 2)
        r = (base - src) / float(b.scale) + b.offset / 255.f;
    else
        r = Compositor::blendSeparable(m.mode, base, src);
    r = std::clamp(r, 0.f, 1.f);
    return base + (r - base) * float(b.opacity);
}

void applyImage(QImage& target, const QPoint& offset, const QImage& src, bool srcGray, const Blend& b,
                const QImage& mask, bool preserveTransparency)
{
    if (target.format() != QImage::Format_ARGB32_Premultiplied)
        target = target.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const QImage s = srcGray ? src.convertToFormat(QImage::Format_Grayscale8) : src.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < target.height(); ++y) {
        const int dy = y + offset.y();
        if (dy < 0 || dy >= s.height())
            continue;
        QRgb* t = reinterpret_cast<QRgb*>(target.scanLine(y));
        const uchar* sg = srcGray ? s.constScanLine(dy) : nullptr;
        const QRgb* sc = srcGray ? nullptr : reinterpret_cast<const QRgb*>(s.constScanLine(dy));
        const uchar* m = mask.isNull() ? nullptr : mask.constScanLine(dy);
        for (int x = 0; x < target.width(); ++x) {
            const int dx = x + offset.x();
            if (dx < 0 || dx >= s.width())
                continue;
            const float mk = m ? m[dx] / 255.f : 1.f;
            if (mk <= 0.f)
                continue;
            const QRgb tp = qUnpremultiply(t[x]);
            float sr, sg2, sb, sa;
            if (srcGray) {
                sr = sg2 = sb = u(sg[dx]);
                sa = 1.f;
            } else {
                const QRgb sp = qUnpremultiply(sc[dx]);
                sr = u(qRed(sp));
                sg2 = u(qGreen(sp));
                sb = u(qBlue(sp));
                sa = u(qAlpha(sc[dx]));
            }
            const float ta = u(qAlpha(t[x]));
            // Where the target is empty, the source shows as it is (unless transparency is kept).
            const float br = ta > 0 ? u(qRed(tp)) : sr, bg = ta > 0 ? u(qGreen(tp)) : sg2, bb = ta > 0 ? u(qBlue(tp)) : sb;
            const float w = mk * sa;
            const float nr = br + (blend(b, br, sr) - br) * w;
            const float ng = bg + (blend(b, bg, sg2) - bg) * w;
            const float nb = bb + (blend(b, bb, sb) - bb) * w;
            const float na = preserveTransparency ? ta : ta + (1.f - ta) * w * float(b.opacity);
            t[x] = qPremultiply(qRgba(b8(nr), b8(ng), b8(nb), b8(na)));
        }
    }
}

QImage calculate(const QImage& a, const QImage& bImg, const Blend& b, const QImage& mask)
{
    const QImage ga = a.convertToFormat(QImage::Format_Grayscale8), gb = bImg.convertToFormat(QImage::Format_Grayscale8);
    QImage out(ga.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < out.height(); ++y) {
        const uchar* pa = ga.constScanLine(y);
        const uchar* pb = gb.constScanLine(std::min(y, gb.height() - 1));
        const uchar* m = mask.isNull() ? nullptr : mask.constScanLine(y);
        uchar* o = out.scanLine(y);
        for (int x = 0; x < out.width(); ++x) {
            // Source 1 is blended onto source 2, as in the familiar dialog.
            const float base = u(pb[std::min(x, gb.width() - 1)]), src = u(pa[x]);
            const float r = blend(b, base, src);
            const float mk = m ? m[x] / 255.f : 1.f;
            o[x] = uchar(b8(base + (r - base) * mk));
        }
    }
    return out;
}

QImage matchColor(const QImage& target, const QImage& targetSel, const QImage& source, const QImage& sourceSel,
                  const MatchOptions& o)
{
    struct Stats {
        double mean[3] = {0, 0, 0}, sd[3] = {0, 0, 0};
    };
    auto stats = [](const QImage& img, const QImage& sel) {
        Stats s;
        double sum[3] = {0, 0, 0}, sq[3] = {0, 0, 0}, n = 0;
        // Every pixel of small images, a grid of about 250k samples of large ones.
        const int step = std::max(1, int(std::sqrt(double(img.width()) * img.height() / 250000.0)));
        for (int y = 0; y < img.height(); y += step) {
            const QRgb* l = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            const uchar* m = sel.isNull() ? nullptr : sel.constScanLine(std::min(y, sel.height() - 1));
            for (int x = 0; x < img.width(); x += step) {
                const double w = (qAlpha(l[x]) / 255.0) * (m ? m[std::min(x, sel.width() - 1)] / 255.0 : 1.0);
                if (w <= 0.01)
                    continue;
                const QRgb p = qUnpremultiply(l[x]);
                double L, A, B;
                Channels::rgbToLab(qRed(p), qGreen(p), qBlue(p), L, A, B);
                const double v[3] = {L, A, B};
                for (int c = 0; c < 3; ++c) {
                    sum[c] += v[c] * w;
                    sq[c] += v[c] * v[c] * w;
                }
                n += w;
            }
        }
        if (n > 0)
            for (int c = 0; c < 3; ++c) {
                s.mean[c] = sum[c] / n;
                s.sd[c] = std::sqrt(std::max(0.0, sq[c] / n - s.mean[c] * s.mean[c]));
            }
        return s;
    };
    const QImage t = target.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const Stats ts = stats(t, targetSel);
    Stats ss = ts;
    if (!source.isNull())
        ss = stats(source.convertToFormat(QImage::Format_ARGB32_Premultiplied), sourceSel);
    if (o.neutralize) {
        ss.mean[1] = 0;
        ss.mean[2] = 0;
    }
    const double lum = o.luminance / 100.0, inten = o.intensity / 100.0, fade = o.fade / 100.0;
    double gain[3], add[3];
    for (int c = 0; c < 3; ++c) {
        const double g = ts.sd[c] > 1e-3 ? ss.sd[c] / ts.sd[c] : 1.0;
        gain[c] = std::clamp(g, 0.2, 5.0);
        add[c] = ss.mean[c];
    }
    QImage out = t;
    for (int y = 0; y < out.height(); ++y) {
        QRgb* l = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < out.width(); ++x) {
            if (!qAlpha(l[x]))
                continue;
            const QRgb p = qUnpremultiply(l[x]);
            double L, A, B;
            Channels::rgbToLab(qRed(p), qGreen(p), qBlue(p), L, A, B);
            double nL = (L - ts.mean[0]) * gain[0] + add[0];
            double nA = (A - ts.mean[1]) * gain[1] + add[1];
            double nB = (B - ts.mean[2]) * gain[2] + add[2];
            nL = std::clamp(nL * lum, 0.0, 100.0);
            nA *= inten;
            nB *= inten;
            const QRgb q = Channels::labToRgb(nL, nA, nB);
            const int r = int(std::lround(qRed(q) + (qRed(p) - qRed(q)) * fade));
            const int g = int(std::lround(qGreen(q) + (qGreen(p) - qGreen(q)) * fade));
            const int b = int(std::lround(qBlue(q) + (qBlue(p) - qBlue(q)) * fade));
            l[x] = qPremultiply(qRgba(r, g, b, qAlpha(l[x])));
        }
    }
    return out;
}

} // namespace ImageCalc
