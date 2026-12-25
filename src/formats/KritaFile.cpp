// Krita documents (.kra, .krz): a zip file with the layer list in maindoc.xml and the pixels of every layer in tiles.
#include "LayeredFiles.h"

#include "../Adjustments.h"
#include "../Channels.h"
#include "../ColorProfiles.h"
#include "../Document.h"
#include "../HighBit.h"
#include "../LayerStyle.h"
#include "../minecraft/AddonFiles.h"
#include "LayerPixels.h"

#include <QDomDocument>
#include <QFileInfo>
#include <QFloat16>
#include <QHash>
#include <QPainter>
#include <QSvgRenderer>

#include <lcms2.h>

#include <cmath>
#include <cstring>
#include <functional>

namespace {

struct Space {
    enum Model { Rgb, Gray, Cmyk, Lab, Mask } model = Rgb;
    int bytes = 1;       // for one number
    bool real = false;   // half or full floats
    int channels = 4;    // with alpha
    int bits() const { return real ? 32 : bytes == 2 ? 16 : 8; }
    int pixel() const { return channels * bytes; }
};

bool spaceFrom(const QString& id, Space& s)
{
    static const struct { const char* name; Space::Model model; int channels; } models[] = {
        {"RGBA", Space::Rgb, 4}, {"GRAYA", Space::Gray, 2}, {"CMYKA", Space::Cmyk, 5}, {"CMYK", Space::Cmyk, 5}, {"LABA", Space::Lab, 4}};
    const QString up = id.toUpper();
    for (const auto& m : models) {
        if (!up.startsWith(m.name))
            continue;
        const QString rest = up.mid(int(strlen(m.name)));
        s.model = m.model;
        s.channels = m.channels;
        if (rest.isEmpty() && m.model == Space::Lab)
            s.bytes = 2; // "LABA" has 16 bits, "LABAU8" has 8
        else if (rest.isEmpty() || rest == "U8" || rest == "8")
            s.bytes = 1;
        else if (rest == "16" || rest == "U16" || rest == "AU16")
            s.bytes = 2;
        else if (rest == "F16" || rest == "AF16")
            s.bytes = 2, s.real = true;
        else if (rest == "F32" || rest == "AF32")
            s.bytes = 4, s.real = true;
        else
            continue;
        return true;
    }
    return false;
}

// The LZF packing Krita uses for its tiles.
bool lzf(const uchar* in, qint64 size, uchar* out, qint64 want)
{
    const uchar* end = in + size;
    qint64 at = 0;
    while (in < end) {
        int c = *in++;
        if (c < 32) {
            ++c;
            if (end - in < c || at + c > want)
                return false;
            memcpy(out + at, in, size_t(c));
            in += c;
            at += c;
            continue;
        }
        int n = c >> 5;
        if (n == 7) {
            if (in >= end)
                return false;
            n += *in++;
        }
        if (in >= end)
            return false;
        const qint64 back = ((c & 31) << 8 | *in++) + 1;
        n += 2;
        if (back > at || at + n > want)
            return false;
        for (int i = 0; i < n; ++i, ++at)
            out[at] = out[at - back];
    }
    return at == want;
}

struct Tile {
    int x, y;
    QByteArray px; // the numbers of each pixel side by side
};
struct Tiles {
    int w = 64, h = 64, pixel = 4;
    QList<Tile> list;
    QRect area() const
    {
        QRect r;
        for (const Tile& t : list)
            r |= QRect(t.x, t.y, w, h);
        return r;
    }
};

bool readTiles(const QByteArray& d, Tiles& out)
{
    qint64 at = 0;
    const auto line = [&] {
        const qint64 e = d.indexOf('\n', at);
        if (e < 0 || e - at > 200)
            return QByteArray();
        const QByteArray l = d.mid(at, e - at);
        at = e + 1;
        return l;
    };
    int count = 0;
    bool interleaved = false;
    if (!line().startsWith("VERSION")) {
        return false;
    }
    for (;;) {
        const QByteArray l = line();
        if (l.isEmpty())
            return false;
        const int v = l.mid(l.indexOf(' ') + 1).toInt();
        if (l.startsWith("TILEWIDTH"))
            out.w = v;
        else if (l.startsWith("TILEHEIGHT"))
            out.h = v;
        else if (l.startsWith("PIXELSIZE"))
            out.pixel = v;
        else if (l.startsWith("DATA")) {
            count = v;
            break;
        }
    }
    Q_UNUSED(interleaved);
    if (out.w < 1 || out.h < 1 || out.w > 1024 || out.h > 1024 || out.pixel < 1 || out.pixel > 64)
        return false;
    const qint64 want = qint64(out.w) * out.h * out.pixel;
    for (int i = 0; i < count; ++i) {
        const QList<QByteArray> f = line().split(',');
        if (f.size() != 4)
            return !out.list.isEmpty();
        const qint64 size = f[3].toLongLong();
        if (size < 1 || at + size > d.size())
            return !out.list.isEmpty();
        const uchar* p = reinterpret_cast<const uchar*>(d.constData()) + at;
        at += size;
        Tile t{f[0].toInt(), f[1].toInt(), QByteArray()};
        if (std::abs(qint64(t.x)) > 1000000 || std::abs(qint64(t.y)) > 1000000)
            continue;
        if (p[0] == 0) { // not packed
            if (size - 1 < want)
                continue;
            t.px = QByteArray(reinterpret_cast<const char*>(p + 1), qsizetype(want));
        } else {
            QByteArray planes(qsizetype(want), Qt::Uninitialized);
            if (!lzf(p + 1, size - 1, reinterpret_cast<uchar*>(planes.data()), want))
                continue;
            // First bytes of all pixels, then all second bytes...
            t.px = QByteArray(qsizetype(want), Qt::Uninitialized);
            const qint64 n = want / out.pixel;
            for (int b = 0; b < out.pixel; ++b) {
                const char* s = planes.constData() + b * n;
                char* o = t.px.data() + b;
                for (qint64 k = 0; k < n; ++k, o += out.pixel)
                    *o = s[k];
            }
        }
        out.list << t;
    }
    return true;
}

// Turns Krita's numbers into this program's pixels.
class Converter
{
public:
    Converter(const Space& s, const QByteArray& icc, int bits, bool keepsProfile) : m_s(s), m_bits(bits)
    {
        if (s.model == Space::Cmyk)
            m_cmyk = ColorProfiles::cmyk(icc);
        // RGB whole numbers keep their profile (the document has it); everything else becomes sRGB here.
        if (icc.isEmpty() || keepsProfile || s.model == Space::Cmyk || s.model == Space::Lab)
            return;
        cmsHPROFILE in = cmsOpenProfileFromMem(icc.constData(), cmsUInt32Number(icc.size()));
        if (!in)
            return;
        cmsHPROFILE to = cmsCreate_sRGBProfile();
        if (s.real) { // HDR numbers: straight light in, brighter than white allowed
            cmsToneCurve* line = cmsBuildGamma(nullptr, 1.0);
            cmsToneCurve* three[3] = {line, line, line};
            const cmsCIExyY white = {0.3127, 0.3290, 1.0};
            const cmsCIExyYTRIPLE rgb = {{0.64, 0.33, 1.0}, {0.30, 0.60, 1.0}, {0.15, 0.06, 1.0}};
            cmsCloseProfile(to);
            to = cmsCreateRGBProfile(&white, &rgb, three);
            cmsFreeToneCurve(line);
        }
        m_t = cmsCreateTransform(in, s.model == Space::Gray ? TYPE_GRAY_FLT : TYPE_RGB_FLT, to, TYPE_RGB_FLT, INTENT_RELATIVE_COLORIMETRIC,
                                 cmsFLAGS_NOCACHE | cmsFLAGS_NOOPTIMIZE);
        cmsCloseProfile(in);
        cmsCloseProfile(to);
    }
    ~Converter()
    {
        if (m_t)
            cmsDeleteTransform(m_t);
    }
    Converter(const Converter&) = delete;
    Converter& operator=(const Converter&) = delete;

    QImage::Format format() const { return m_bits == 8 ? QImage::Format_ARGB32_Premultiplied : HighBit::formatFor(m_bits); }

    void run(const uchar* src, uchar* dst, int n) const
    {
        const int ch = m_s.channels;
        std::vector<float> v(size_t(n) * 4), a;
        a.resize(size_t(n));
        for (int i = 0; i < n; ++i) {
            const uchar* p = src + size_t(i) * size_t(m_s.pixel());
            float c[5];
            for (int k = 0; k < ch; ++k)
                c[k] = number(p + k * m_s.bytes);
            a[size_t(i)] = std::clamp(c[ch - 1], 0.f, 1.f);
            float* o = &v[size_t(i) * 4];
            switch (m_s.model) {
            case Space::Rgb: // whole numbers are stored blue first
                o[0] = c[m_s.real ? 0 : 2];
                o[1] = c[1];
                o[2] = c[m_s.real ? 2 : 0];
                break;
            case Space::Gray:
            case Space::Mask:
                o[0] = o[1] = o[2] = c[0];
                break;
            case Space::Cmyk: {
                const float k = m_s.real ? 2.55f : 255.f;
                const auto ink = [k](float x) { return std::clamp(int(x * k + 0.5f), 0, 255); };
                const QRgb q = m_cmyk->toRgb(ink(c[0]), ink(c[1]), ink(c[2]), ink(c[3]));
                o[0] = float(qRed(q)) / 255.f;
                o[1] = float(qGreen(q)) / 255.f;
                o[2] = float(qBlue(q)) / 255.f;
                break;
            }
            case Space::Lab: {
                const double L = m_s.real ? c[0] : c[0] * 100.0;
                const double half = m_s.bytes == 1 ? 128.0 : 32896.0 / 257.0;
                const QRgb q = Channels::labToRgb(L, m_s.real ? c[1] : c[1] * 255.0 - half, m_s.real ? c[2] : c[2] * 255.0 - half);
                o[0] = float(qRed(q)) / 255.f;
                o[1] = float(qGreen(q)) / 255.f;
                o[2] = float(qBlue(q)) / 255.f;
                break;
            }
            }
        }
        if (m_t) {
            std::vector<float> in, out(size_t(n) * 3);
            const int k = m_s.model == Space::Gray ? 1 : 3;
            in.resize(size_t(n) * size_t(k));
            for (int i = 0; i < n; ++i)
                for (int j = 0; j < k; ++j)
                    in[size_t(i * k + j)] = v[size_t(i) * 4 + size_t(j)];
            cmsDoTransform(m_t, in.data(), out.data(), cmsUInt32Number(n));
            for (int i = 0; i < n; ++i)
                for (int j = 0; j < 3; ++j)
                    v[size_t(i) * 4 + size_t(j)] = out[size_t(i) * 3 + size_t(j)];
        }
        const bool light = m_s.real && (m_s.model == Space::Rgb || m_s.model == Space::Gray);
        for (int i = 0; i < n; ++i) {
            float* o = &v[size_t(i) * 4];
            const float al = a[size_t(i)];
            if (light)
                for (int j = 0; j < 3; ++j)
                    o[j] = HighBit::fromLinear(o[j]);
            if (m_bits == 32) {
                float* d = reinterpret_cast<float*>(dst) + size_t(i) * 4;
                for (int j = 0; j < 3; ++j)
                    d[j] = o[j] * al;
                d[3] = al;
            } else if (m_bits == 16) {
                const auto w = [](float x) { return quint16(std::clamp(x, 0.f, 1.f) * 65535.f + 0.5f); };
                reinterpret_cast<QRgba64*>(dst)[i] = qRgba64(w(o[0]), w(o[1]), w(o[2]), w(al)).premultiplied();
            } else {
                const auto b = [](float x) { return int(std::clamp(x, 0.f, 1.f) * 255.f + 0.5f); };
                reinterpret_cast<QRgb*>(dst)[i] = qPremultiply(qRgba(b(o[0]), b(o[1]), b(o[2]), b(al)));
            }
        }
    }

private:
    float number(const uchar* p) const
    {
        if (m_s.real && m_s.bytes == 2) {
            qfloat16 h;
            memcpy(&h, p, 2);
            const float f = float(h);
            return std::isfinite(f) ? f : 0.f;
        }
        if (m_s.real) {
            float f;
            memcpy(&f, p, 4);
            return std::isfinite(f) ? f : 0.f;
        }
        return m_s.bytes == 2 ? float(p[0] | p[1] << 8) / 65535.f : float(p[0]) / 255.f;
    }

    Space m_s;
    int m_bits;
    cmsHTRANSFORM m_t = nullptr;
    std::shared_ptr<const ColorProfiles::Cmyk> m_cmyk;
};

BlendMode blendFrom(QString op, bool* same)
{
    *same = true;
    op.replace(' ', '_');
    static const QHash<QString, BlendMode> known = {
        {"normal", BlendMode::Normal}, {"dissolve", BlendMode::Dissolve}, {"darken", BlendMode::Darken}, {"multiply", BlendMode::Multiply},
        {"burn", BlendMode::ColorBurn}, {"linear_burn", BlendMode::LinearBurn}, {"darker_color", BlendMode::DarkerColor},
        {"lighten", BlendMode::Lighten}, {"screen", BlendMode::Screen}, {"dodge", BlendMode::ColorDodge},
        {"linear_dodge", BlendMode::LinearDodge}, {"add", BlendMode::LinearDodge}, {"plus", BlendMode::LinearDodge},
        {"lighter_color", BlendMode::LighterColor}, {"overlay", BlendMode::Overlay}, {"soft_light", BlendMode::SoftLight},
        {"soft_light_svg", BlendMode::SoftLight}, {"hard_light", BlendMode::HardLight}, {"vivid_light", BlendMode::VividLight},
        {"linear_light", BlendMode::LinearLight}, {"pin_light", BlendMode::PinLight}, {"hard_mix", BlendMode::HardMix},
        {"hard_mix_photoshop", BlendMode::HardMix}, {"diff", BlendMode::Difference}, {"difference", BlendMode::Difference},
        {"exclusion", BlendMode::Exclusion}, {"subtract", BlendMode::Subtract}, {"minus", BlendMode::Subtract},
        {"divide", BlendMode::Divide}, {"hue", BlendMode::Hue}, {"saturation", BlendMode::Saturation}, {"color", BlendMode::Color},
        {"luminize", BlendMode::Luminosity}, {"pass_through", BlendMode::PassThrough}, {"copy", BlendMode::Normal},
        {"alpha_darken", BlendMode::Normal}};
    if (op.isEmpty())
        return BlendMode::Normal;
    const auto it = known.constFind(op);
    if (it != known.constEnd())
        return *it;
    *same = false;
    // The variants of the four color modes, and the nearest relatives of the rest.
    for (const char* k : {"hue", "saturation", "color", "luminize"})
        if (op.startsWith(k))
            return known.value(k);
    static const QHash<QString, BlendMode> near = {{"hard_overlay", BlendMode::HardLight}, {"grain_merge", BlendMode::LinearLight},
        {"gamma_light", BlendMode::Screen}, {"gamma_dark", BlendMode::Multiply}, {"negation", BlendMode::Exclusion},
        {"inverse_subtract", BlendMode::Subtract}, {"flat_light", BlendMode::PinLight}, {"p-norm_a", BlendMode::Screen},
        {"super_light", BlendMode::VividLight}, {"easy_dodge", BlendMode::ColorDodge}, {"easy_burn", BlendMode::ColorBurn},
        {"geometric_mean", BlendMode::Overlay}, {"penumbra_a", BlendMode::HardLight}, {"allanon", BlendMode::Normal}};
    return near.value(op, BlendMode::Normal);
}

struct Reader {
    std::shared_ptr<AddonFiles> zip;
    Document* doc = nullptr;
    QString folder;      // where the layer files are
    QString source;      // the file itself
    QByteArray icc;
    Space space;         // of the image
    int bits = 8;
    QSize size;
    QHash<QString, LayerPtr> byName, byUuid; // for clone layers
    QStringList notes;
    int depth = 0;

    void note(const QString& t)
    {
        if (!notes.contains(t))
            notes << t;
    }

    QByteArray file(const QString& name) const { return name.isEmpty() ? QByteArray() : zip->read(folder + name); }

    bool pixels(Layer* layer, const QString& name, const QString& spaceName, const QPoint& move)
    {
        Space s = space;
        if (!spaceName.isEmpty() && !spaceFrom(spaceName, s))
            return false;
        Tiles t;
        if (!readTiles(file(name), t))
            return false;
        if (t.pixel != s.pixel())
            return false;
        const QByteArray own = zip->read(folder + name + ".icc");
        const QByteArray& profile = own.isEmpty() ? icc : own;
        const Converter c(s, profile, bits, own.isEmpty() && keepsProfile());
        const QByteArray def = file(name + ".defaultpixel");
        QRect area = t.area();
        const QRect canvas(QPoint(0, 0) - move, size);
        // The color where there are no tiles: nothing, or all of the picture (a layer filled with white).
        const bool filled = def.size() >= s.pixel() && !clear(def, s);
        if (filled)
            area |= canvas;
        // What lies very far outside the picture is left behind.
        area &= canvas.adjusted(-canvas.width() - 4096, -canvas.height() - 4096, canvas.width() + 4096, canvas.height() + 4096);
        if (area.isEmpty()) {
            LayerPixels::set(layer, QImage(), move, bits);
            return true;
        }
        if (!LayerPixels::sane(area))
            return false;
        QImage img(area.size(), c.format());
        if (img.isNull())
            return false;
        img.fill(Qt::transparent);
        const int bytes = img.depth() / 8;
        if (filled) {
            QByteArray one(bytes, 0);
            c.run(reinterpret_cast<const uchar*>(def.constData()), reinterpret_cast<uchar*>(one.data()), 1);
            for (int x = 0; x < img.width(); ++x)
                memcpy(img.scanLine(0) + qint64(x) * bytes, one.constData(), size_t(bytes));
            for (int y = 1; y < img.height(); ++y)
                memcpy(img.scanLine(y), img.constScanLine(0), size_t(img.width()) * size_t(bytes));
        }
        for (const Tile& k : t.list) {
            const QRect r = QRect(k.x, k.y, t.w, t.h) & area;
            for (int y = r.top(); y <= r.bottom(); ++y)
                c.run(reinterpret_cast<const uchar*>(k.px.constData()) + (qint64(y - k.y) * t.w + r.left() - k.x) * t.pixel,
                      img.scanLine(y - area.top()) + qint64(r.left() - area.left()) * bytes, r.width());
        }
        LayerPixels::set(layer, img, area.topLeft() + move, bits);
        return true;
    }

    bool keepsProfile() const { return space.model == Space::Rgb && !space.real; }

    static bool clear(const QByteArray& def, const Space& s)
    {
        for (int i = (s.channels - 1) * s.bytes; i < s.pixel(); ++i)
            if (def[i])
                return false;
        return true;
    }

    // Transparency masks and the like: one byte for each pixel.
    bool readMask(const QString& name, const QPoint& move, LayerMask& m) const
    {
        const QByteArray d = file(name + ".pixelselection");
        Tiles t;
        if (d.isEmpty() || !readTiles(d, t) || t.pixel != 1)
            return false;
        const QByteArray def = file(name + ".pixelselection.defaultpixel");
        m.defaultColor = def.isEmpty() ? 0 : uchar(def[0]);
        QRect area = t.area();
        const QRect canvas(QPoint(0, 0) - move, size);
        area &= canvas.adjusted(-canvas.width(), -canvas.height(), canvas.width(), canvas.height());
        if (area.isEmpty()) {
            m.image = QImage(1, 1, QImage::Format_Grayscale8);
            m.image.fill(m.defaultColor);
            m.offset = move;
            return true;
        }
        if (!LayerPixels::sane(area))
            return false;
        m.image = QImage(area.size(), QImage::Format_Grayscale8);
        m.image.fill(m.defaultColor);
        m.offset = area.topLeft() + move;
        for (const Tile& k : t.list) {
            const QRect r = QRect(k.x, k.y, t.w, t.h) & area;
            for (int y = r.top(); y <= r.bottom(); ++y)
                memcpy(m.image.scanLine(y - area.top()) + (r.left() - area.left()), k.px.constData() + qint64(y - k.y) * t.w + (r.left() - k.x),
                       size_t(std::max(0, r.width())));
        }
        return true;
    }

    QHash<QString, QString> settings(const QString& name, QDomDocument* whole = nullptr) const
    {
        QHash<QString, QString> h;
        QDomDocument dom;
        dom.setContent(file(name));
        const QDomNodeList l = dom.elementsByTagName("param");
        for (int i = 0; i < l.size(); ++i)
            h.insert(l.at(i).toElement().attribute("name"), l.at(i).toElement().text());
        if (whole)
            *whole = dom;
        return h;
    }

    // A filter layer or filter mask as one of our adjustments; null when there is none like it.
    AdjustmentPtr adjustment(const QString& filter, const QString& name) const
    {
        const QHash<QString, QString> v = settings(name + ".filterconfig");
        auto a = std::make_shared<AdjustmentData>();
        const auto kind = [&](AdjKind k) {
            a->kind = k;
            a->params = Adjustments::defaults(k);
        };
        if (filter == "invert") {
            kind(AdjKind::Invert);
        } else if (filter == "threshold") {
            kind(AdjKind::Threshold);
            a->params["level"] = v.value("threshold", "128").toInt();
        } else if (filter == "posterize") {
            kind(AdjKind::Posterize);
            a->params["levels"] = std::clamp(v.value("steps", "16").toInt(), 2, 255);
        } else if (filter == "hsvadjustment" && v.value("type", "1").toInt() <= 1) {
            kind(AdjKind::HueSaturation);
            const bool colorize = v.value("colorize") == "true";
            a->params["colorize"] = colorize;
            const int hue = v.value("h").toInt();
            a->params["hue"] = colorize ? (hue % 360 + 360) % 360 : std::clamp(hue, -180, 180);
            a->params["saturation"] = std::clamp(v.value("s").toInt(), colorize ? 0 : -100, 100);
            a->params["lightness"] = std::clamp(v.value("v").toInt(), -100, 100);
        } else if (filter == "colorbalance") {
            kind(AdjKind::ColorBalance);
            const auto three = [&](const char* tone) {
                QJsonArray l;
                for (const char* c : {"cyan_red_", "magenta_green_", "yellow_blue_"})
                    l << std::clamp(v.value(QString(c) + tone).toInt(), -100, 100);
                return l;
            };
            a->params["shadows"] = three("shadows");
            a->params["midtones"] = three("midtones");
            a->params["highlights"] = three("highlights");
            a->params["preserveLuminosity"] = v.value("preserve_luminosity") != "false";
        } else if (filter == "levels" && v.contains("blackvalue")) {
            kind(AdjKind::Levels);
            a->params["rgb"] = QJsonArray{v.value("blackvalue").toInt(), v.value("whitevalue", "255").toInt(),
                                          v.value("gammavalue", "1").toDouble(), v.value("outblackvalue").toInt(),
                                          v.value("outwhitevalue", "255").toInt()};
        } else if (filter == "levels" && v.contains("lightness") && v.value("mode") != "channels") {
            // "0;1;1;0;1": black, white, gamma and the output range as parts of one
            const QStringList p = v.value("lightness").split(';');
            if (p.size() < 5)
                return nullptr;
            kind(AdjKind::Levels);
            a->params["rgb"] = QJsonArray{qRound(p[0].toDouble() * 255), qRound(p[1].toDouble() * 255), p[2].toDouble(),
                                          qRound(p[3].toDouble() * 255), qRound(p[4].toDouble() * 255)};
        } else if (filter == "perchannel" || filter == "crosschannel" || filter == "brightnesscontrast") {
            if (filter == "crosschannel")
                return nullptr;
            kind(AdjKind::Curves);
            const auto curve = [&](const QString& text) {
                QJsonArray l;
                for (const QString& pt : text.split(';', Qt::SkipEmptyParts)) {
                    const QStringList xy = pt.split(',');
                    if (xy.size() >= 2)
                        l << qRound(xy[0].toDouble() * 255) << qRound(xy[1].toDouble() * 255);
                }
                return l;
            };
            if (filter == "brightnesscontrast") {
                a->params["rgb"] = curve(v.value("curve", v.value("curve0")));
                return a;
            }
            // RGB, red, green, blue, alpha, then hue, saturation and lightness
            const char* names[] = {"rgb", "r", "g", "b"};
            const int first = space.model == Space::Rgb ? 0 : 99;
            for (int i = 0; i < 4 && first == 0; ++i) {
                const QJsonArray l = curve(v.value(QString("curve%1").arg(i)));
                if (l.size() >= 4)
                    a->params[names[i]] = l;
            }
            for (int i = first ? 0 : 4; i < 12; ++i) {
                const QJsonArray l = curve(v.value(QString("curve%1").arg(i)));
                if (!l.isEmpty() && l != QJsonArray{0, 0, 255, 255})
                    return nullptr;
            }
        } else {
            return nullptr;
        }
        return a;
    }

    LayerPtr vectorLayer(const QString& title, const QString& name)
    {
        QByteArray svg = file(name + ".shapelayer/content.svg");
        const QSvgRenderer probe(svg);
        LayerPtr l = Layer::createPixelLayer(title, QImage(), {});
        QImage img;
        if (probe.isValid() && LayerPixels::sane(QRect(QPoint(0, 0), size))) {
            img = QImage(size, QImage::Format_ARGB32_Premultiplied);
            img.fill(0);
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            QSvgRenderer r(svg);
            r.setAspectRatioMode(Qt::IgnoreAspectRatio);
            r.render(&p, QRectF(QPointF(0, 0), QSizeF(size)));
        }
        if (svg.contains("<text"))
            note("Type in Krita vector layers came in as pixels, it may be set a little differently.");
        else if (!img.isNull())
            note("Krita vector layers came in as pixels.");
        LayerPixels::set(l.get(), img, {}, bits);
        return l;
    }

    LayerPtr build(const QDomElement& e)
    {
        const QString kind = e.attribute("nodetype"), name = e.attribute("filename");
        const QString title = e.attribute("name");
        const QPoint move(e.attribute("x").toInt(), e.attribute("y").toInt());
        LayerPtr l;
        if (kind == "grouplayer" || e.attribute("layertype") == "grouplayer") {
            l = Layer::createGroup(title);
            l->expanded = e.attribute("collapsed") != "1";
            children(l.get(), e.firstChildElement("layers"));
            l->blend = e.attribute("passthrough") == "1" ? BlendMode::PassThrough : BlendMode::Normal;
        } else if (kind == "paintlayer" || kind.isEmpty()) {
            l = Layer::createPixelLayer(title, QImage(), {});
            if (!pixels(l.get(), name, e.attribute("colorspacename"), move)) {
                note("The pixels of “" + title + "” could not be read.");
                LayerPixels::set(l.get(), QImage(), move, bits);
            }
            if (!e.attribute("keyframes").isEmpty())
                note("This is a Krita animation: only the frame it was saved at came in.");
        } else if (kind == "adjustmentlayer") {
            const AdjustmentPtr a = adjustment(e.attribute("filtername"), name);
            l = Layer::createPixelLayer(title, QImage(), {});
            if (a) {
                l->adjustment = a;
                LayerMask m;
                // Everything selected = no mask.
                if (readMask(name, move, m) && !(m.image.size() == QSize(1, 1) && m.defaultColor == 255))
                    l->mask = m;
            } else {
                note("The filter layer “" + title + "” has no counterpart here and does nothing.");
                LayerPixels::set(l.get(), QImage(), move, bits);
            }
        } else if (kind == "generatorlayer") {
            l = Layer::createPixelLayer(title, QImage(), {});
            QDomDocument dom;
            settings(name + ".filterconfig", &dom);
            QColor c;
            const QDomNodeList params = dom.elementsByTagName("param");
            for (int i = 0; i < params.size() && !c.isValid(); ++i) {
                QDomDocument inner;
                if (params.at(i).toElement().attribute("name") == "color" && inner.setContent(params.at(i).toElement().text())) {
                    const QDomElement rgb = inner.documentElement().firstChildElement();
                    if (rgb.tagName().toUpper().contains("RGB"))
                        c.setRgbF(std::clamp(rgb.attribute("r").toFloat(), 0.f, 1.f), std::clamp(rgb.attribute("g").toFloat(), 0.f, 1.f),
                                  std::clamp(rgb.attribute("b").toFloat(), 0.f, 1.f));
                }
            }
            if (e.attribute("generatorname") == "color" && c.isValid()) {
                auto f = std::make_shared<FillData>();
                f->color = c;
                l->fill = f;
            } else {
                note("The fill layer “" + title + "” came in empty: its pattern is worked out by Krita.");
                LayerPixels::set(l.get(), QImage(), move, bits);
            }
        } else if (kind == "shapelayer") {
            l = vectorLayer(title, name);
        } else if (kind == "clonelayer") {
            l = Layer::createPixelLayer(title, QImage(), {});
            LayerPtr from = byUuid.value(e.attribute("clonefromuuid"));
            if (!from)
                from = byName.value(e.attribute("clonefrom"));
            if (from && !from->isGroup && !from->image.isNull()) {
                l->image = from->image;
                l->hi = from->hi;
                l->offset = from->offset + move;
                l->hiOffset = from->hiOffset + move;
                note("Clone layers came in as ordinary copies.");
            } else {
                note("The clone layer “" + title + "” came in empty.");
                LayerPixels::set(l.get(), QImage(), move, bits);
            }
        } else if (kind == "filelayer") {
            l = Layer::createPixelLayer(title, QImage(), {});
            QImage img(QFileInfo(source).absolutePath() + "/" + e.attribute("source"));
            if (img.isNull())
                note("The layer “" + title + "” shows the file " + e.attribute("source") + ", which isn't next to this one.");
            LayerPixels::set(l.get(), img.isNull() ? img : img.convertToFormat(QImage::Format_ARGB32_Premultiplied), move, bits);
        } else {
            note("Layers of the kind “" + kind + "” are not supported.");
            return nullptr;
        }
        common(l.get(), e);
        if (e.attribute("inheritalpha") == "1" || e.attribute("channelflags").endsWith("0"))
            l->clipped = !e.nextSiblingElement("layer").isNull(); // (the lowest layer has nothing to be clipped to)
        masks(l, e, move);
        byName.insert(title, l);
        byUuid.insert(e.attribute("uuid"), l);
        return l;
    }

    void common(Layer* l, const QDomElement& e)
    {
        l->visible = e.attribute("visible", "1") != "0";
        l->opacity = std::clamp(e.attribute("opacity", "255").toInt(), 0, 255);
        if (e.attribute("locked") == "1")
            l->locks = Layer::LockAll;
        if (e.attribute("alpha_locked") == "1" || e.attribute("onionskin_alphalock") == "1")
            l->locks |= Layer::LockTransparency;
        // Krita's label colors: blue, green, yellow, orange, brown, red, purple, gray
        static const int labels[] = {0, 5, 4, 3, 2, 2, 1, 6, 7};
        l->colorLabel = labels[std::clamp(e.attribute("colorlabel").toInt(), 0, 8)];
        const QString op = e.attribute("compositeop");
        if (l->blend == BlendMode::PassThrough)
            return;
        bool same = true;
        l->blend = blendFrom(op, &same);
        if (l->blend == BlendMode::PassThrough && !l->isGroup)
            l->blend = BlendMode::Normal;
        if (!same)
            note("The blend mode “" + QString(op).replace('_', ' ') + "” doesn't exist here, the nearest one is used.");
        if (!e.attribute("layerstyle").isEmpty())
            note("Layer styles made in Krita were left out.");
    }

    void masks(const LayerPtr& l, const QDomElement& e, const QPoint& move)
    {
        bool have = !l->mask.image.isNull();
        for (QDomElement m = e.firstChildElement("masks").firstChildElement(); !m.isNull(); m = m.nextSiblingElement()) {
            const QString kind = m.attribute("nodetype");
            const bool shown = m.attribute("visible", "1") != "0";
            if (kind == "transparencymask") {
                LayerMask k;
                if (!readMask(m.attribute("filename"), QPoint(m.attribute("x").toInt(), m.attribute("y").toInt()), k))
                    continue;
                k.enabled = shown;
                if (!have) {
                    l->mask = k;
                    have = true;
                } else if (shown) { // two masks: what both let through
                    const QRect area = (l->mask.enabled ? l->mask.bounds() : QRect()) | k.bounds();
                    LayerMask both;
                    both.defaultColor = uchar((l->mask.enabled ? l->mask.defaultColor : 255) * k.defaultColor / 255);
                    both.offset = area.topLeft();
                    both.image = QImage(area.size(), QImage::Format_Grayscale8);
                    for (int y = 0; y < area.height(); ++y)
                        for (int x = 0; x < area.width(); ++x) {
                            const int px = x + area.left(), py = y + area.top();
                            both.image.scanLine(y)[x] = uchar((l->mask.enabled ? l->mask.valueAt(px, py) : 255) * k.valueAt(px, py) / 255);
                        }
                    l->mask = both;
                }
            } else if (kind == "selectionmask" || !shown) {
                continue;
            } else if (kind == "filtermask") {
                note("Filter masks were left out: those layers show their unfiltered pixels.");
            } else if (kind == "transformmask") {
                note("Transform masks were left out: those layers show their original place and size.");
            } else if (kind == "colorizemask") {
                note("Colorize masks were left out.");
            }
        }
        Q_UNUSED(move);
    }

    void children(Layer* into, const QDomElement& list)
    {
        if (++depth > 200) {
            --depth;
            return;
        }
        LayerPtr base;
        // The list starts at the top; clones may point at layers that come later, so everything is read bottom first.
        for (QDomElement e = list.lastChildElement("layer"); !e.isNull(); e = e.previousSiblingElement("layer"))
            if (const LayerPtr l = build(e)) {
                // Krita takes over how solid the layers below are, their opacity included.
                if (l->clipped) {
                    if (base)
                        l->opacity = l->opacity * base->opacity / 255;
                } else {
                    base = l;
                }
                into->addChild(l);
            }
        --depth;
    }
};

} // namespace

QImage LayeredFiles::previewKrita(const QString& path)
{
    const auto zip = AddonFiles::open(path, nullptr);
    if (!zip)
        return QImage();
    QImage img = QImage::fromData(zip->read("preview.png"));
    if (img.isNull())
        img = QImage::fromData(zip->read("mergedimage.png"));
    return img;
}

Document* LayeredFiles::readKrita(const QString& path, QString* error, QObject* parent)
{
    const auto fail = [&](const QString& why) -> Document* {
        if (error)
            *error = why;
        return nullptr;
    };
    Reader r;
    QString why;
    r.zip = AddonFiles::open(path, &why);
    if (!r.zip)
        return fail("This is not a Krita document, or it is damaged. " + why);
    QDomDocument dom;
    dom.setContent(r.zip->read("maindoc.xml"));
    const QDomElement image = dom.documentElement().firstChildElement("IMAGE");
    r.size = QSize(image.attribute("width").toInt(), image.attribute("height").toInt());
    if (image.isNull() || !LayerPixels::sane(QRect(QPoint(0, 0), r.size)))
        return fail("This is not a Krita document, or it is damaged.");
    const bool known = spaceFrom(image.attribute("colorspacename"), r.space);
    r.bits = r.space.bits();
    r.source = path;
    r.folder = image.attribute("name") + "/layers/";
    if (!known || !r.zip->names().join('\n').contains(r.folder)) {
        for (const QString& n : r.zip->names())
            if (n.contains("/layers/")) {
                r.folder = n.left(n.indexOf("/layers/") + 8);
                break;
            }
    }
    r.icc = r.zip->read(QString(r.folder).replace("/layers/", "/annotations/icc"));
    if (!r.icc.isEmpty() && !ColorProfiles::isValid(r.icc))
        r.icc.clear();

    auto doc = std::make_unique<Document>(r.size, parent);
    r.doc = doc.get();
    if (known)
        r.children(doc->root(), image.firstChildElement("layers"));
    if (doc->root()->children.empty()) {
        // Nothing we know: at least the picture as Krita saw it.
        const QImage merged = QImage::fromData(r.zip->read("mergedimage.png"));
        if (merged.isNull())
            return fail("This Krita document keeps its colors in a way that can't be read here (" + image.attribute("colorspacename") + ").");
        r.bits = 8;
        const LayerPtr l = Layer::createPixelLayer("Krita picture", merged.convertToFormat(QImage::Format_ARGB32_Premultiplied));
        doc->root()->addChild(l);
        r.note("The layers of this Krita document can't be read, so it came in as one picture.");
    }
    const double dpi = image.attribute("x-res").toDouble();
    if (dpi > 1 && dpi < 100000)
        doc->setDpi(dpi);
    ColorSetup cs = Channels::setup(doc.get());
    cs.depth = r.bits;
    if (r.keepsProfile() && !r.icc.isEmpty() && !ColorProfiles::isSrgb(r.icc))
        cs.icc = r.icc;
    Channels::setSetup(doc.get(), cs);
    if (r.space.model == Space::Cmyk)
        r.note("This is a CMYK picture: it was opened in RGB, with the colors it showed.");
    doc->setActiveLayer(doc->root()->children.back().get());
    doc->loadWarnings() << r.notes;
    doc->refresh();
    return doc.release();
}
