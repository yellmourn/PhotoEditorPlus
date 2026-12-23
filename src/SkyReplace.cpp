#include "SkyReplace.h"

#include "Adjustments.h"
#include "Document.h"
#include "Layer.h"
#include "Matting.h"
#include "SelectOps.h"

#include <QColor>
#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QStandardPaths>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace SkyReplace {

namespace {

// ---- Drawn skies: layers of noise seen in perspective, lit from the sun's side.

struct Look {
    const char* id;
    const char* name;
    QRgb top, horizon;     // clear sky
    QRgb lit, shade;       // clouds, sun side and underside
    float cover;           // 0 none .. 1 closed
    float softness;        // how gradually clouds fade out
    float size;            // cloud size
    float streak;          // > 1 stretches them sideways (high, thin clouds)
    float sunX, sunY;      // 0..1 from the left/top; y > 1 = below the horizon
    QRgb glow;
    float glowSize;        // 0 = none
    bool stars;
};

const Look kLooks[] = {
    {"clear", "Clear Blue", 0xff2f6fb8, 0xffb9d8ee, 0xffffffff, 0xffc4d4e4, 0.00f, 0.5f, 1.0f, 1.0f, 0.7f, 0.1f, 0xfffff8e8, 0.35f, false},
    {"clouds", "Scattered Clouds", 0xff2b69b2, 0xffb4d3ea, 0xffffffff, 0xff93a6bc, 0.42f, 0.16f, 1.0f, 1.2f, 0.72f, 0.12f, 0xfffff8e8, 0.3f, false},
    {"big", "Big White Clouds", 0xff245fa8, 0xffa9cbe6, 0xffffffff, 0xff7f92aa, 0.56f, 0.10f, 1.9f, 1.3f, 0.25f, 0.1f, 0xfffffaf0, 0.3f, false},
    {"high", "High Wisps", 0xff2e6cb6, 0xffc3dcee, 0xffffffff, 0xffdfe8f2, 0.46f, 0.45f, 1.5f, 3.6f, 0.6f, 0.15f, 0xfffff8e8, 0.35f, false},
    {"overcast", "Bright Overcast", 0xffb4bec9, 0xffdfe4e8, 0xfff3f5f7, 0xffa6b0bb, 0.80f, 0.50f, 1.8f, 1.8f, 0.5f, 0.1f, 0xffffffff, 0.4f, false},
    {"storm", "Storm", 0xff39434f, 0xff8b98a3, 0xff97a3ad, 0xff27303a, 0.80f, 0.22f, 1.7f, 1.4f, 0.3f, 0.95f, 0xffd8dcd6, 0.35f, false},
    {"golden", "Golden Hour", 0xff4c78a8, 0xffffd9a0, 0xffffe3b8, 0xff9a7f86, 0.45f, 0.22f, 1.2f, 1.8f, 0.72f, 0.88f, 0xffffc766, 0.6f, false},
    {"sunset", "Sunset", 0xff3d4b7e, 0xffffa45c, 0xffff9d6e, 0xff5b4469, 0.55f, 0.25f, 1.2f, 2.2f, 0.35f, 0.97f, 0xffff7a3a, 0.7f, false},
    {"dusk", "Pink Dusk", 0xff4a5a92, 0xfff6b9b4, 0xfff7b5c2, 0xff6b6592, 0.50f, 0.35f, 1.3f, 2.8f, 0.6f, 1.05f, 0xffffa7a0, 0.6f, false},
    {"night", "Starry Night", 0xff070c1e, 0xff27365c, 0xff3a4768, 0xff141b32, 0.18f, 0.40f, 1.6f, 2.0f, 0.5f, 1.2f, 0xff40558a, 0.5f, true},
};

inline float lattice(int x, int y, int seed)
{
    quint32 h = quint32(x) * 374761393u + quint32(y) * 668265263u + quint32(seed) * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xffffff) / float(0xffffff);
}

float noise(float x, float y, int seed)
{
    const int ix = int(std::floor(x)), iy = int(std::floor(y));
    float fx = x - ix, fy = y - iy;
    fx = fx * fx * fx * (fx * (fx * 6 - 15) + 10);
    fy = fy * fy * fy * (fy * (fy * 6 - 15) + 10);
    const float a = lattice(ix, iy, seed), b = lattice(ix + 1, iy, seed), c = lattice(ix, iy + 1, seed), d = lattice(ix + 1, iy + 1, seed);
    return a + (b - a) * fx + (c - a) * fy + (a - b - c + d) * fx * fy;
}

float fbm(float x, float y, int octaves, int seed)
{
    float v = 0, amp = 0.5f, sum = 0;
    for (int i = 0; i < octaves; ++i) {
        v += amp * noise(x, y, seed + i * 17);
        sum += amp;
        // Turned a little each time, so the lattice doesn't show.
        const float nx = x * 1.62f + y * 1.18f, ny = -x * 1.18f + y * 1.62f;
        x = nx + 3.1f;
        y = ny + 7.7f;
        amp *= 0.52f;
    }
    return v / sum;
}

inline float smoothstep(float a, float b, float v)
{
    const float t = std::clamp((v - a) / (b - a), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

struct C3 { float r, g, b; };
inline C3 col(QRgb c) { return {qRed(c) / 255.f, qGreen(c) / 255.f, qBlue(c) / 255.f}; }
inline C3 mix(C3 a, C3 b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }

QImage draw(const Look& k, int w)
{
    const int h = w * 9 / 16;
    QImage out(w, h, QImage::Format_ARGB32);
    const int octaves = std::clamp(int(std::log2(w / 60.0)) + 1, 4, 8);
    const int seed = int(qHash(QString(k.id)) & 0xffff);
    const C3 top = col(k.top), hor = col(k.horizon), lit = col(k.lit), shade = col(k.shade), glow = col(k.glow);
    std::vector<int> rows(static_cast<size_t>(h));
    std::iota(rows.begin(), rows.end(), 0);
    QtConcurrent::blockingMap(rows, [&](int y) {
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        const float v = (y + 0.5f) / h;               // 0 top, 1 horizon
        const float far = 1.f / (1.12f - v * 0.98f);  // cloud ceiling seen in perspective
        auto density = [&](float px, float py) {
            const float f = 1.f / k.size;
            const float X = px * 2.4f * f / k.streak, Y = py * 2.4f * f;
            // Shapes pushed around by a slower noise look less like noise.
            const float wx = fbm(X * 0.7f + 11, Y * 0.7f, 3, seed + 100) - 0.5f, wy = fbm(X * 0.7f, Y * 0.7f + 29, 3, seed + 200) - 0.5f;
            return fbm(X + wx * 0.9f, Y + wy * 0.9f, octaves, seed);
        };
        for (int x = 0; x < w; ++x) {
            const float u = (x + 0.5f) / w;
            C3 c = mix(top, hor, std::pow(v, 1.7f));
            const float dx = (u - k.sunX) * 1.78f, dy = v - k.sunY;
            const float dist = std::sqrt(dx * dx + dy * dy);
            const float g = k.glowSize > 0 ? std::exp(-dist / (k.glowSize * 0.5f)) : 0.f;
            c = mix(c, glow, g * 0.9f);
            if (k.stars) {
                // One chance of a star per small cell.
                const float cell = w / 260.f;
                const int cx = int(x / cell), cy = int(y / cell);
                const float r = lattice(cx, cy, 91);
                if (r > 0.93f) {
                    const float sx = (cx + 0.3f + 0.4f * lattice(cx, cy, 92)) * cell, sy = (cy + 0.3f + 0.4f * lattice(cx, cy, 93)) * cell;
                    const float size = cell * (0.08f + 0.16f * lattice(cx, cy, 94));
                    const float dd = ((x - sx) * (x - sx) + (y - sy) * (y - sy)) / (size * size);
                    const float a = std::exp(-dd) * (0.35f + 0.65f * (r - 0.93f) / 0.07f) * (1 - v * 0.6f);
                    c = mix(c, {0.95f, 0.96f, 1.f}, std::min(1.f, a));
                }
            }
            if (k.cover > 0) {
                const float px = (u - 0.5f) * far, py = far;
                const float n = density(px, py);
                const float edge = 0.72f - k.cover * 0.46f;
                float a = smoothstep(edge, edge + k.softness * 0.6f + 0.02f, n);
                a *= 1 - 0.75f * smoothstep(0.82f, 1.0f, v); // haze near the horizon
                if (a > 0.002f) {
                    // Lit where the cloud gets thinner towards the sun, dark where it is thick.
                    const float len = std::max(0.05f, dist);
                    const float n2 = density(px - dx / len * 0.06f * far, py + dy / len * 0.10f);
                    const float thick = smoothstep(edge, edge + 0.42f, n);
                    const float light = std::clamp(0.62f + (n - n2) * 5.5f - thick * 0.42f, 0.f, 1.f);
                    C3 cl = mix(shade, lit, light);
                    cl = mix(cl, glow, g * 0.5f * light);
                    cl = mix(cl, hor, 0.45f * smoothstep(0.55f, 1.0f, v));
                    c = mix(c, cl, a);
                }
            }
            // A hair of noise keeps gradients from banding.
            const float dither = (lattice(x, y, 7) - 0.5f) / 255.f;
            auto b8 = [dither](float f) { return int(std::clamp(f + dither, 0.f, 1.f) * 255.f + 0.5f); };
            o[x] = qRgb(b8(c.r), b8(c.g), b8(c.b));
        }
    });
    return out;
}

// Mean colour (0..1) of `img` where mask (over `area`, or null = everywhere) is set.
C3 mean(const QImage& img, const QImage* mask)
{
    double s[4] = {0, 0, 0, 0};
    const int step = std::max(1, std::max(img.width(), img.height()) / 400);
    for (int y = 0; y < img.height(); y += step) {
        const QRgb* p = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        const uchar* m = mask ? mask->constScanLine(y) : nullptr;
        for (int x = 0; x < img.width(); x += step) {
            const double w = m ? m[x] : 255;
            s[0] += w * qRed(p[x]);
            s[1] += w * qGreen(p[x]);
            s[2] += w * qBlue(p[x]);
            s[3] += w * 255;
        }
    }
    if (s[3] <= 0)
        return {0.5f, 0.5f, 0.5f};
    return {float(s[0] / s[3]), float(s[1] / s[3]), float(s[2] / s[3])};
}

inline float luma(C3 c) { return 0.299f * c.r + 0.587f * c.g + 0.114f * c.b; }

} // namespace

// Feathers without letting the picture's own border fade: the mask is carried on past it first.
static QImage featherInside(const QImage& m, double radius)
{
    const int pad = int(std::ceil(radius * 3)) + 2, w = m.width(), h = m.height();
    QImage big(w + 2 * pad, h + 2 * pad, QImage::Format_Grayscale8);
    for (int y = 0; y < big.height(); ++y) {
        const uchar* s = m.constScanLine(std::clamp(y - pad, 0, h - 1));
        uchar* d = big.scanLine(y);
        std::fill_n(d, pad, s[0]);
        std::copy_n(s, w, d + pad);
        std::fill_n(d + pad + w, pad, s[w - 1]);
    }
    return SelectOps::feather(big, radius).copy(pad, pad, w, h);
}

QList<Sky> skies()
{
    QList<Sky> out;
    for (const Look& k : kLooks)
        out << Sky{k.id, k.name, false};
    const QFileInfoList files = QDir(userFolder()).entryInfoList({"*.png", "*.jpg", "*.jpeg"}, QDir::Files, QDir::Time);
    for (const QFileInfo& f : files)
        out << Sky{f.absoluteFilePath(), f.completeBaseName(), true};
    return out;
}

QImage skyImage(const QString& id, int width)
{
    for (const Look& k : kLooks)
        if (id == k.id)
            return draw(k, std::clamp(width, 64, 6000));
    QImageReader r(id);
    r.setAutoTransform(true);
    r.setAllocationLimit(1024);
    QImage img = r.read();
    if (img.isNull())
        return img;
    if (img.width() > width)
        img = img.scaledToWidth(width, Qt::SmoothTransformation);
    QImage flat(img.size(), QImage::Format_ARGB32);
    flat.fill(Qt::white);
    QPainter p(&flat);
    p.drawImage(0, 0, img);
    return flat;
}

QString userFolder() { return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/Skies"; }

QString addUserSky(const QString& file, QString* why)
{
    QImageReader r(file);
    r.setAutoTransform(true);
    r.setAllocationLimit(1024);
    const QImage img = r.read();
    if (img.isNull()) {
        *why = "This picture couldn't be opened.";
        return {};
    }
    QDir().mkpath(userFolder());
    const QString base = QFileInfo(file).completeBaseName();
    QString to = userFolder() + "/" + base + ".jpg";
    for (int i = 2; QFileInfo::exists(to); ++i)
        to = QString("%1/%2 %3.jpg").arg(userFolder(), base).arg(i);
    if (!img.convertToFormat(QImage::Format_RGB32).save(to, "JPG", 94)) {
        *why = "The picture couldn't be copied to your skies folder.";
        return {};
    }
    return to;
}

QRectF placement(const QImage& mask, const QSize& sky, const Settings& s)
{
    // The sky's box, ignoring specks: rows and columns with a real share of it.
    const int w = mask.width(), h = mask.height();
    int bottom = 0;
    for (int y = 0; y < h; ++y) {
        const uchar* m = mask.constScanLine(y);
        int n = 0;
        for (int x = 0; x < w; x += 2)
            n += m[x] > 127;
        if (n * 2 > w / 50)
            bottom = y + 1;
    }
    if (bottom == 0)
        bottom = h;
    // Covers the picture's width and everything down to the horizon.
    double k = std::max(double(w) / sky.width(), double(bottom) / sky.height());
    k *= s.scale / 100.0;
    const double sw = sky.width() * k, sh = sky.height() * k;
    return QRectF((w - sw) / 2 + s.offset.x() * w, bottom - sh + s.offset.y() * w, sw, sh);
}

bool apply(Document* d, const QImage& maskIn, const QImage& skyIn, const Settings& s)
{
    if (maskIn.isNull() || skyIn.isNull() || maskIn.size() != d->size())
        return false;
    const QImage before = d->composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const double unit = std::max(d->width(), d->height()) / 1000.0;
    // Fade keeps the border's middle in place; shift moves it by up to 1% of the picture.
    QImage mask = maskIn.convertToFormat(QImage::Format_Grayscale8);
    if (s.shiftEdge != 0) {
        const int r = int(std::lround(std::abs(s.shiftEdge) / 100.0 * 10 * unit));
        if (r > 0)
            mask = s.shiftEdge > 0 ? SelectOps::expand(mask, r) : SelectOps::contract(mask, r);
        // contract() treats the picture's border as an edge; the sky runs past it.
        if (r > 0 && s.shiftEdge < 0)
            for (int y = 0; y < mask.height(); ++y) {
                uchar* m = mask.scanLine(y);
                const uchar* o = maskIn.constScanLine(y);
                for (int x = 0; x < mask.width(); ++x)
                    if (y <= r || x <= r || x >= mask.width() - 1 - r)
                        m[x] = std::max(m[x], uchar(o[x] >= 250 ? 255 : 0));
            }
    }
    if (s.fadeEdge > 0)
        mask = featherInside(mask, s.fadeEdge / 100.0 * 6 * unit);

    // ---- The sky picture, placed; its edges repeat where it doesn't reach.
    QImage sky = (s.flip ? skyIn.mirrored(true, false) : skyIn).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const QRectF at = placement(mask, sky.size(), s);
    QImage placed(d->size(), QImage::Format_ARGB32_Premultiplied);
    {
        const double k = at.width() / sky.width();
        QPainter p(&placed);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        // Mirrored tiles, so moving or shrinking the sky never leaves an empty strip.
        const QImage mx = sky.mirrored(true, false), my = sky.mirrored(false, true), mxy = sky.mirrored(true, true);
        const int x0 = int(std::floor(-at.x() / at.width())), x1 = int(std::floor((d->width() - at.x()) / at.width()));
        const int y0 = int(std::floor(-at.y() / at.height())), y1 = int(std::floor((d->height() - at.y()) / at.height()));
        for (int ty = y0; ty <= y1; ++ty)
            for (int tx = x0; tx <= x1; ++tx) {
                const QImage& t = (tx & 1) ? ((ty & 1) ? mxy : mx) : ((ty & 1) ? my : sky);
                p.setTransform(QTransform(k, 0, 0, k, at.x() + tx * at.width(), at.y() + ty * at.height()));
                p.drawImage(0, 0, t);
            }
    }
    if (s.brightness != 0 || s.temperature != 0) {
        const double gamma = std::pow(2.0, -s.brightness / 100.0);
        uchar lut[3][256];
        for (int i = 0; i < 256; ++i) {
            const double v = std::pow(i / 255.0, gamma);
            const double t = s.temperature / 100.0;
            lut[0][i] = uchar(std::clamp(v * (1 + 0.18 * t) * 255 + 0.5, 0.0, 255.0));
            lut[1][i] = uchar(std::clamp(v * (1 + 0.03 * t) * 255 + 0.5, 0.0, 255.0));
            lut[2][i] = uchar(std::clamp(v * (1 - 0.18 * t) * 255 + 0.5, 0.0, 255.0));
        }
        for (int y = 0; y < placed.height(); ++y) {
            QRgb* p = reinterpret_cast<QRgb*>(placed.scanLine(y));
            for (int x = 0; x < placed.width(); ++x)
                p[x] = qRgb(lut[0][qRed(p[x])], lut[1][qGreen(p[x])], lut[2][qBlue(p[x])]);
        }
    }

    // ---- Foreground: everything the mask isn't.
    QImage fore = mask;
    fore.invertPixels();
    // The sky goes under the whole soft border; the border itself comes back on top without the old
    // sky's colour.
    QImage skyMask(mask.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < mask.height(); ++y) {
        const uchar* m = mask.constScanLine(y);
        uchar* o = skyMask.scanLine(y);
        for (int x = 0; x < mask.width(); ++x)
            o[x] = m[x] > 2 ? 255 : 0;
    }
    const QImage clean = Matting::decontaminate(before, fore, 1.0).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QImage edges(d->size(), QImage::Format_ARGB32_Premultiplied);
    edges.fill(Qt::transparent);
    QRect er;
    for (int y = 0; y < edges.height(); ++y) {
        const uchar* f = fore.constScanLine(y);
        const uchar* sm = skyMask.constScanLine(y);
        const QRgb* c = reinterpret_cast<const QRgb*>(clean.constScanLine(y));
        QRgb* o = reinterpret_cast<QRgb*>(edges.scanLine(y));
        int l = -1, r = -1;
        for (int x = 0; x < edges.width(); ++x)
            if (sm[x] && f[x]) {
                const int a = f[x];
                o[x] = qRgba(qRed(c[x]) * a / 255, qGreen(c[x]) * a / 255, qBlue(c[x]) * a / 255, qAlpha(c[x]) * a / 255);
                if (l < 0)
                    l = x;
                r = x;
            }
        if (l >= 0)
            er |= QRect(QPoint(l, y), QPoint(r, y));
    }

    const C3 was = mean(before, &mask), now = mean(placed, &mask);
    auto withMask = [](Layer* l, const QImage& m, uchar outside) {
        l->mask.image = m;
        l->mask.offset = QPoint();
        l->mask.defaultColor = outside;
        l->mask.enabled = true;
    };
    std::vector<LayerPtr> made;
    auto skyLayer = Layer::createPixelLayer("Sky", placed);
    withMask(skyLayer.get(), skyMask, 0);
    made.push_back(skyLayer);
    if (!er.isEmpty())
        made.push_back(Layer::createPixelLayer("Foreground Edges", edges.copy(er), er.topLeft()));
    auto adjust = [&](const QString& name, AdjKind kind, const QJsonObject& set) {
        auto l = Layer::createPixelLayer(name, QImage());
        QJsonObject p = Adjustments::defaults(kind);
        for (auto it = set.begin(); it != set.end(); ++it)
            p[it.key()] = it.value();
        l->adjustment = std::make_shared<AdjustmentData>(AdjustmentData{kind, p});
        withMask(l.get(), fore, 255);
        made.push_back(l);
    };
    if (s.light > 0) {
        // A darker sky means less light on the ground (half the change in stops, at most 1.5 at 100%).
        const double stops = std::log2((luma(now) + 0.08) / (luma(was) + 0.08));
        const double ev = std::clamp(stops, -1.5, 0.9) * s.light / 100.0;
        if (std::abs(ev) > 0.01)
            adjust("Foreground Light", AdjKind::Light, {{"exposure", std::round(ev * 100) / 100}});
    }
    if (s.color > 0) {
        // Its colour at full strength (a filter in front of the lens), weaker for greyish skies.
        const float mx = std::max({now.r, now.g, now.b, 0.05f}), mn = std::min({now.r, now.g, now.b});
        const QColor c = QColor::fromRgbF(now.r / mx, now.g / mx, now.b / mx);
        const double density = s.color * std::clamp(0.25 + (mx - mn) / mx * 1.2, 0.0, 1.0) * 0.7;
        if (density >= 1)
            adjust("Foreground Color", AdjKind::PhotoFilter, {{"color", c.name()}, {"density", int(density)}, {"preserveLuminosity", true}});
    }

    // ---- Into the document, above everything.
    Layer* root = d->root();
    if (s.singleLayer) {
        Document tmp(before);
        for (const LayerPtr& l : made)
            tmp.root()->addChild(l);
        tmp.refresh();
        const LayerPtr one = Layer::createPixelLayer("Sky Replacement", tmp.composite8().convertToFormat(QImage::Format_ARGB32_Premultiplied));
        root->addChild(one);
        d->setActiveLayer(one.get());
    } else {
        auto group = Layer::createGroup("Sky Replacement");
        for (const LayerPtr& l : made)
            group->addChild(l);
        root->addChild(group);
        d->setActiveLayer(group.get());
    }
    d->refresh();
    return true;
}

} // namespace SkyReplace
