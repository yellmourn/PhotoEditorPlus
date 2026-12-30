#include "CraftPattern.h"

#include "Channels.h"
#include "FilterUtil.h"
#include "SafeFile.h"

#include <QFile>
#include <QFont>
#include <QFontMetricsF>
#include <QLocale>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <numeric>
#include <unordered_map>

using Filters::util::parallelRows;

namespace Craft {

const std::vector<PaperSize>& papers()
{
    static const std::vector<PaperSize> list = {{"Letter", 215.9, 279.4}, {"A4", 210, 297}, {"A3", 297, 420}, {"Tabloid 11 x 17 in", 279.4, 431.8},
                                                {"A5", 148, 210}, {"30 x 40 cm", 300, 400}, {"40 x 50 cm", 400, 500}, {"16 x 20 in", 406.4, 508}};
    return list;
}

bool inches() { return QLocale().measurementSystem() == QLocale::ImperialUSSystem; }
int usualPaper() { return inches() ? 0 : 1; }

const std::vector<Fabric>& fabrics()
{
    static const std::vector<Fabric> list = {{"11 count (large stitches)", 11, 3}, {"14 count (usual)", 14, 2}, {"16 count", 16, 2}, {"18 count (small stitches)", 18, 1}};
    return list;
}

const std::vector<Thread>& threads()
{
    static const std::vector<Thread> list = [] {
        std::vector<Thread> out;
        QFile f(":/craft/floss.csv");
        if (f.open(QIODevice::ReadOnly))
            for (const QString& line : QString::fromUtf8(f.readAll()).split('\n', Qt::SkipEmptyParts)) {
                const QStringList c = line.trimmed().split(',');
                if (c.size() == 3)
                    out.push_back({c[0], c[1], QColor("#" + c[2])});
            }
        return out;
    }();
    return list;
}

namespace {

// ------------------------------------------------------------------ colors

struct Lab {
    float l = 0, a = 0, b = 0;
};

double distance2(const Lab& x, const Lab& y)
{
    const double l = x.l - y.l, a = x.a - y.a, b = x.b - y.b;
    return l * l + a * a + b * b;
}

Lab labOf(QRgb c)
{
    double l, a, b;
    Channels::rgbToLab(qRed(c), qGreen(c), qBlue(c), l, a, b);
    return {float(l), float(a), float(b)};
}

QColor colorOf(const Lab& c) { return QColor(Channels::labToRgb(c.l, c.a, c.b)); }

QString nameOf(const QColor& c)
{
    const Lab lab = labOf(c.rgb());
    const double chroma = std::hypot(lab.a, lab.b);
    const QString depth = lab.l < 22 ? "Very dark " : lab.l < 42 ? "Dark " : lab.l > 86 ? "Very light " : lab.l > 70 ? "Light " : "";
    QString hue;
    if (chroma < 9) {
        if (lab.l < 12)
            return "Black";
        if (lab.l > 95)
            return "White";
        hue = "gray";
    } else {
        const double h = std::fmod(std::atan2(lab.b, lab.a) * 180 / Filters::util::kPi + 360, 360);
        if (h < 20 || h >= 345)
            hue = lab.l > 60 ? "pink" : "red";
        else if (h < 45)
            hue = chroma > 45 ? (lab.l > 68 ? "salmon" : "red") : lab.l > 65 ? "skin tone" : "brown";
        else if (h < 80)
            hue = chroma > 38 && lab.l > 55 ? "orange" : lab.l > 65 ? "beige" : "brown";
        else if (h < 105)
            hue = lab.l > 60 ? (chroma > 35 ? "yellow" : "cream") : "olive";
        else if (h < 170)
            hue = "green";
        else if (h < 225)
            hue = "teal";
        else if (h < 295)
            hue = "blue";
        else
            hue = "purple";
    }
    QString all = depth + hue;
    all[0] = all[0].toUpper();
    return all;
}

// The picture as Lab numbers; `there` = 0 where it is see-through.
struct Field {
    int w = 0, h = 0;
    std::vector<Lab> c;
    std::vector<uchar> there;
    size_t at(int x, int y) const { return size_t(y) * size_t(w) + size_t(x); }
};

Field fieldOf(const QImage& picture, int w, int h)
{
    // Halved first: Qt's smooth scaling averages well then, also when much smaller.
    QImage img = picture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    while (img.width() > w * 4 && img.height() > h * 4)
        img = img.scaled(img.width() / 2, img.height() / 2, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    img = img.scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    Field f;
    f.w = w;
    f.h = h;
    f.c.resize(size_t(w) * size_t(h));
    f.there.resize(f.c.size());
    parallelRows(h, [&](int y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < w; ++x) {
            f.there[f.at(x, y)] = qAlpha(s[x]) >= 128;
            const int rest = 255 - qAlpha(s[x]); // on white
            f.c[f.at(x, y)] = labOf(qRgb(qRed(s[x]) + rest, qGreen(s[x]) + rest, qBlue(s[x]) + rest));
        }
    });
    return f;
}

// The mean over a square of 2r + 1, any number of floats per pixel; edges repeat.
void boxMean(std::vector<float>& v, int w, int h, int n, int r)
{
    if (r < 1)
        return;
    const float k = 1.f / float(2 * r + 1);
    parallelRows(h, [&](int y) {
        float* row = v.data() + size_t(y) * size_t(w) * size_t(n);
        std::vector<float> src(row, row + size_t(w) * size_t(n));
        for (int c = 0; c < n; ++c) {
            float sum = 0;
            for (int i = -r; i <= r; ++i)
                sum += src[size_t(std::clamp(i, 0, w - 1) * n + c)];
            for (int x = 0; x < w; ++x) {
                row[x * n + c] = sum * k;
                sum += src[size_t(std::min(x + r + 1, w - 1) * n + c)] - src[size_t(std::max(x - r, 0) * n + c)];
            }
        }
    });
    const std::vector<float> src = v;
    const int line = w * n, block = 256, blocks = (line + block - 1) / block;
    parallelRows(blocks * 64, [&](int task) { // (parallelRows gives out rows by eights and stays alone below 64)
        if (task % 64)
            return;
        const int x0 = task / 64 * block, x1 = std::min(line, x0 + block);
        std::vector<float> sum(size_t(x1 - x0), 0.f);
        for (int i = -r; i <= r; ++i)
            for (int x = x0; x < x1; ++x)
                sum[size_t(x - x0)] += src[size_t(std::clamp(i, 0, h - 1)) * size_t(line) + size_t(x)];
        for (int y = 0; y < h; ++y) {
            const float *in = src.data() + size_t(std::min(y + r + 1, h - 1)) * size_t(line), *out = src.data() + size_t(std::max(y - r, 0)) * size_t(line);
            float* to = v.data() + size_t(y) * size_t(line);
            for (int x = x0; x < x1; ++x) {
                to[x] = sum[size_t(x - x0)] * k;
                sum[size_t(x - x0)] += in[x] - out[x];
            }
        }
    });
}

// Evens out grain and fine texture and keeps edges (a guided filter that guides itself). `strength` = differences
// up to about this much, in Lab units, are taken for texture.
void evenOut(Field& f, int r, double strength)
{
    if (r < 1 || strength <= 0)
        return;
    std::vector<float> v(f.c.size() * 6);
    parallelRows(f.h, [&](int y) {
        for (int x = 0; x < f.w; ++x) {
            const Lab& c = f.c[f.at(x, y)];
            float* o = v.data() + f.at(x, y) * 6;
            o[0] = c.l, o[1] = c.a, o[2] = c.b;
            o[3] = c.l * c.l, o[4] = c.a * c.a, o[5] = c.b * c.b;
        }
    });
    boxMean(v, f.w, f.h, 6, r);
    const float eps = float(strength * strength);
    parallelRows(f.h, [&](int y) {
        for (int x = 0; x < f.w; ++x) {
            float* o = v.data() + f.at(x, y) * 6;
            float var = 0;
            for (int c = 0; c < 3; ++c)
                var += std::max(0.f, o[3 + c] - o[c] * o[c]);
            const float a = var / (var + eps); // one for all three, so colors don't come apart
            for (int c = 0; c < 3; ++c)
                o[c] *= 1 - a;
            o[3] = a;
        }
    });
    boxMean(v, f.w, f.h, 6, r);
    parallelRows(f.h, [&](int y) {
        for (int x = 0; x < f.w; ++x) {
            const float* o = v.data() + f.at(x, y) * 6;
            Lab& c = f.c[f.at(x, y)];
            c = {c.l * o[3] + o[0], c.a * o[3] + o[1], c.b * o[3] + o[2]};
        }
    });
}

struct Spot { // colors that are nearly the same, together
    Lab c;
    double weight = 0;
};

// Large areas count for less than their size, or a small red boat would lose against a hundred shades of sky.
std::vector<Spot> spotsOf(const Field& f)
{
    struct Sum {
        double l = 0, a = 0, b = 0, n = 0;
    };
    std::unordered_map<int, Sum> bins;
    for (size_t i = 0; i < f.c.size(); ++i) {
        if (!f.there[i])
            continue;
        const Lab& c = f.c[i];
        Sum& s = bins[(int(c.l / 4) << 16) | (int((c.a + 128) / 4) << 8) | int((c.b + 128) / 4)];
        s.l += c.l, s.a += c.a, s.b += c.b, s.n += 1;
    }
    std::vector<std::pair<int, Sum>> sorted(bins.begin(), bins.end()); // (always the same order: the same result everywhere)
    std::sort(sorted.begin(), sorted.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
    std::vector<Spot> out;
    for (const auto& [key, s] : sorted)
        out.push_back({{float(s.l / s.n), float(s.a / s.n), float(s.b / s.n)}, std::pow(s.n, 0.65)});
    return out;
}

int nearest(const std::vector<Lab>& list, const Lab& c)
{
    int best = 0;
    double d = 1e18;
    for (size_t i = 0; i < list.size(); ++i)
        if (const double e = distance2(list[i], c); e < d) {
            d = e;
            best = int(i);
        }
    return best;
}

// `snap` (may be null) moves each middle to a color that exists, all different ones.
std::vector<Lab> pickColors(const std::vector<Spot>& spots, int k, const std::function<void(std::vector<Lab>&)>& snap = {})
{
    std::vector<Lab> mid;
    if (spots.empty())
        return mid;
    k = std::clamp(k, 1, int(spots.size()));
    std::vector<double> d(spots.size(), 1e9);
    size_t next = 0;
    for (size_t i = 0; i < spots.size(); ++i)
        if (spots[i].weight > spots[next].weight)
            next = i;
    while (int(mid.size()) < k) {
        mid.push_back(spots[next].c);
        double best = -1;
        for (size_t i = 0; i < spots.size(); ++i) {
            d[i] = std::min(d[i], distance2(spots[i].c, mid.back()));
            if (d[i] * spots[i].weight > best) {
                best = d[i] * spots[i].weight;
                next = i;
            }
        }
    }
    for (int round = 0; round < 24; ++round) {
        std::vector<std::array<double, 4>> sum(mid.size(), {0, 0, 0, 0});
        for (const Spot& s : spots) {
            auto& t = sum[size_t(nearest(mid, s.c))];
            t[0] += s.c.l * s.weight, t[1] += s.c.a * s.weight, t[2] += s.c.b * s.weight, t[3] += s.weight;
        }
        double moved = 0;
        for (size_t i = 0; i < mid.size(); ++i)
            if (sum[i][3] > 0) {
                const Lab to{float(sum[i][0] / sum[i][3]), float(sum[i][1] / sum[i][3]), float(sum[i][2] / sum[i][3])};
                moved = std::max(moved, distance2(to, mid[i]));
                mid[i] = to;
            }
        if (moved < 0.01)
            break;
    }
    if (snap)
        snap(mid);
    return mid;
}

// ------------------------------------------------------------------ words and signs, as shapes

QFont plainFont(bool bold)
{
    QFont f;
    f.setPixelSize(100);
    f.setBold(bold);
    f.setHintingPreference(QFont::PreferNoHinting);
    return f;
}

// `at` = left end, middle or right end of the text, half-way up its capitals.
void write(QPainter& p, QPointF at, double capitals, const QString& s, const QColor& c, Qt::Alignment side = Qt::AlignLeft, bool bold = false, double widest = 0)
{
    const QFont f = plainFont(bold);
    const QFontMetricsF m(f);
    double k = capitals / std::max(1.0, m.capHeight());
    const double w = m.horizontalAdvance(s);
    if (widest > 0 && w * k > widest)
        k = widest / w;
    QPainterPath path;
    path.addText(0, 0, f, s);
    p.save();
    p.translate(at);
    p.scale(k, k);
    p.translate(side & Qt::AlignRight ? -w : side & Qt::AlignHCenter ? -w / 2 : 0, m.capHeight() / 2);
    p.fillPath(path, c);
    p.restore();
}

QPainterPath polygon(std::initializer_list<QPointF> pts)
{
    QPainterPath p;
    p.addPolygon(QPolygonF(QList<QPointF>(pts)));
    p.closeSubpath();
    return p;
}

std::vector<QPainterPath> makeSymbols()
{
    std::vector<QPainterPath> solid;
    QPainterPath disc, star, heart, plus, cross, moon;
    disc.addEllipse(QPointF(0, 0), 0.33, 0.33);
    for (int i = 0; i < 10; ++i) {
        const double r = i % 2 ? 0.16 : 0.4, a = (i * 36 - 90) * Filters::util::kPi / 180;
        const QPointF q(r * std::cos(a), r * std::sin(a) + 0.03);
        i ? star.lineTo(q) : star.moveTo(q);
    }
    star.closeSubpath();
    heart.moveTo(0, 0.36);
    heart.cubicTo(-0.62, -0.08, -0.28, -0.52, 0, -0.16);
    heart.cubicTo(0.28, -0.52, 0.62, -0.08, 0, 0.36);
    plus.addRect(QRectF(-0.36, -0.08, 0.72, 0.16));
    QPainterPath up;
    up.addRect(QRectF(-0.08, -0.36, 0.16, 0.72));
    plus = plus.united(up);
    cross = QTransform().rotate(45).map(plus);
    moon.addEllipse(QPointF(0, 0), 0.35, 0.35);
    QPainterPath bite;
    bite.addEllipse(QPointF(0.17, -0.06), 0.29, 0.29);
    moon = moon.subtracted(bite);
    const QPainterPath square = polygon({{-0.3, -0.3}, {0.3, -0.3}, {0.3, 0.3}, {-0.3, 0.3}}), up3 = polygon({{0, -0.36}, {0.38, 0.3}, {-0.38, 0.3}});
    const QPainterPath diamond = polygon({{0, -0.4}, {0.33, 0}, {0, 0.4}, {-0.33, 0}});
    solid = {disc, cross, up3, square, plus, diamond, heart, QTransform().rotate(180).map(up3), star, moon, QTransform().rotate(90).map(up3), QTransform().rotate(-90).map(up3)};
    std::vector<QPainterPath> out = solid;
    auto hollow = [&](const QPainterPath& s) {
        QPainterPathStroker line;
        line.setWidth(0.09);
        line.setJoinStyle(Qt::MiterJoin);
        return line.createStroke(QTransform::fromScale(0.94, 0.94).map(s)).simplified();
    };
    for (const QPainterPath& s : {disc, square, up3, diamond, heart, QTransform().rotate(180).map(up3), star})
        out.push_back(hollow(s));
    // Half filled, dotted, struck through.
    QPainterPath lower, left, dot, bar;
    lower.addRect(QRectF(-0.5, 0, 1, 0.5));
    left.addRect(QRectF(-0.5, -0.5, 0.5, 1));
    dot.addEllipse(QPointF(0, 0), 0.1, 0.1);
    bar.addRect(QRectF(-0.36, -0.07, 0.72, 0.14));
    out.push_back(hollow(square).united(square.intersected(lower)));
    out.push_back(hollow(disc).united(disc.intersected(left)));
    out.push_back(hollow(diamond).united(diamond.intersected(lower)));
    out.push_back(hollow(disc).united(dot));
    out.push_back(hollow(square).united(dot));
    out.push_back(bar);
    out.push_back(QTransform().rotate(-45).map(bar));
    out.push_back(bar.translated(0, -0.14).united(bar.translated(0, 0.14)));
    // No letters that look like others (I, O, Q, S) or like the signs above (X, V, T).
    const QFont f = plainFont(true);
    for (const QChar c : QString("AEHKMNPRUWZBCDFGJLY23456789aeghmr")) {
        QPainterPath t;
        t.addText(0, 0, f, QString(c));
        const QRectF b = t.boundingRect();
        const double k = std::min(0.68 / b.height(), 0.74 / b.width());
        out.push_back((QTransform::fromTranslate(-b.center().x(), -b.center().y()) * QTransform::fromScale(k, k)).map(t));
    }
    return out;
}

bool isLight(const QColor& c) { return labOf(c.rgb()).l > 58; }

QString sizeText(QSizeF mm)
{
    const bool in = inches();
    const double k = in ? 25.4 : 10;
    return QString("%1 x %2 %3").arg(mm.width() / k, 0, 'f', 1).arg(mm.height() / k, 0, 'f', 1).arg(in ? "in" : "cm");
}

// ------------------------------------------------------------------ areas

constexpr short kNone = -1;

// Every area of one color, by number; -1 where there is no picture.
struct Areas {
    std::vector<int> id;
    std::vector<int> size;
    std::vector<short> ink;
    std::vector<float> inside; // radius of the largest circle that fits, in pixels
    std::vector<QPoint> middle;
};

// How far every pixel is from another area (pixels).
std::vector<float> depth(const std::vector<int>& id, int w, int h)
{
    std::vector<float> d(id.size(), 1e6f);
    auto edge = [&](int x, int y) {
        const int me = id[size_t(y) * size_t(w) + size_t(x)];
        return x == 0 || y == 0 || x == w - 1 || y == h - 1 || id[size_t(y) * size_t(w) + size_t(x) - 1] != me || id[size_t(y) * size_t(w) + size_t(x) + 1] != me ||
               id[size_t(y - 1) * size_t(w) + size_t(x)] != me || id[size_t(y + 1) * size_t(w) + size_t(x)] != me;
    };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * size_t(w) + size_t(x);
            if (edge(x, y)) {
                d[i] = 0.5f;
                continue;
            }
            d[i] = std::min({d[i - 1] + 1, d[i - size_t(w)] + 1, d[i - size_t(w) - 1] + 1.414f, d[i - size_t(w) + 1] + 1.414f});
        }
    for (int y = h - 2; y > 0; --y)
        for (int x = w - 2; x > 0; --x) {
            const size_t i = size_t(y) * size_t(w) + size_t(x);
            d[i] = std::min({d[i], d[i + 1] + 1, d[i + size_t(w)] + 1, d[i + size_t(w) + 1] + 1.414f, d[i + size_t(w) - 1] + 1.414f});
        }
    return d;
}

Areas areasOf(const std::vector<short>& ink, int w, int h, std::vector<float>* depths = nullptr)
{
    Areas a;
    a.id.assign(ink.size(), -1);
    std::vector<int> stack;
    for (size_t s = 0; s < ink.size(); ++s) {
        if (ink[s] == kNone || a.id[s] >= 0)
            continue;
        const int n = int(a.size.size());
        const short c = ink[s];
        int count = 0;
        a.id[s] = n;
        stack.push_back(int(s));
        while (!stack.empty()) {
            const int i = stack.back();
            stack.pop_back();
            ++count;
            const int x = i % w, y = i / w;
            auto go = [&](int j) {
                if (ink[size_t(j)] == c && a.id[size_t(j)] < 0) {
                    a.id[size_t(j)] = n;
                    stack.push_back(j);
                }
            };
            if (x > 0) go(i - 1);
            if (x < w - 1) go(i + 1);
            if (y > 0) go(i - w);
            if (y < h - 1) go(i + w);
        }
        a.size.push_back(count);
        a.ink.push_back(c);
    }
    a.inside.assign(a.size.size(), 0);
    a.middle.assign(a.size.size(), {});
    std::vector<float> d = depth(a.id, w, h);
    for (size_t i = 0; i < d.size(); ++i)
        if (const int n = a.id[i]; n >= 0 && d[i] > a.inside[size_t(n)]) {
            a.inside[size_t(n)] = d[i];
            a.middle[size_t(n)] = QPoint(int(i) % w, int(i) / w);
        }
    if (depths)
        *depths = std::move(d);
    return a;
}

// Rounds off the areas: every pixel goes to the color that is strongest around it. Thin bits disappear.
void calm(std::vector<short>& ink, int w, int h, int colors, int r)
{
    if (r < 1)
        return;
    std::vector<float> best(ink.size(), 0.f), one(ink.size());
    std::vector<short> out(ink.size(), kNone);
    for (short c = 0; c < colors; ++c) {
        for (size_t i = 0; i < ink.size(); ++i)
            one[i] = ink[i] == c ? 1.f : 0.f;
        boxMean(one, w, h, 1, r);
        boxMean(one, w, h, 1, std::max(1, r / 2));
        for (size_t i = 0; i < ink.size(); ++i)
            if (one[i] > best[i]) {
                best[i] = one[i];
                out[i] = c;
            }
    }
    for (size_t i = 0; i < ink.size(); ++i)
        if (ink[i] != kNone && out[i] != kNone)
            ink[i] = out[i];
}

// Areas that are too small or too thin to paint join a neighbor.
void joinSmall(std::vector<short>& ink, int w, int h, const std::vector<Lab>& colors, double smallest, double thinnest)
{
    for (int round = 0; round < 14; ++round) {
        const Areas a = areasOf(ink, w, h);
        const int n = int(a.size.size());
        std::vector<std::map<int, int>> next(static_cast<size_t>(n)); // neighbors and the length of the border
        auto touch = [&](int p, int q) {
            if (p >= 0 && q >= 0 && p != q) {
                ++next[size_t(p)][q];
                ++next[size_t(q)][p];
            }
        };
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y) * size_t(w) + size_t(x);
                if (x + 1 < w) touch(a.id[i], a.id[i + 1]);
                if (y + 1 < h) touch(a.id[i], a.id[i + size_t(w)]);
            }
        std::vector<int> bad;
        for (int i = 0; i < n; ++i) {
            // What stands out clearly may be smaller: eyes, a boat on the lake.
            bool clear = !next[size_t(i)].empty();
            for (const auto& [other, length] : next[size_t(i)])
                clear = clear && distance2(colors[size_t(a.ink[size_t(i)])], colors[size_t(a.ink[size_t(other)])]) > 30 * 30;
            if (a.size[size_t(i)] < smallest * (clear ? 0.4 : 1) || a.inside[size_t(i)] * 2 < thinnest * (clear ? 0.8 : 1))
                bad.push_back(i);
        }
        if (bad.empty())
            return;
        std::sort(bad.begin(), bad.end(), [&](int p, int q) { return a.size[size_t(p)] != a.size[size_t(q)] ? a.size[size_t(p)] < a.size[size_t(q)] : p < q; });
        std::vector<int> up(static_cast<size_t>(n));
        std::iota(up.begin(), up.end(), 0);
        std::vector<double> size(a.size.begin(), a.size.end());
        std::vector<char> grown(size_t(n), 0);
        auto top = [&](int i) {
            while (up[size_t(i)] != i)
                i = up[size_t(i)] = up[size_t(up[size_t(i)])];
            return i;
        };
        bool any = false;
        for (const int b : bad) {
            const int me = top(b);
            if (grown[size_t(me)] && size[size_t(me)] >= smallest)
                continue; // looked at again in the next round
            std::map<int, int> around;
            int border = 0;
            for (const auto& [other, length] : next[size_t(me)])
                if (const int t = top(other); t != me) {
                    around[t] += length;
                    border += length;
                }
            int to = -1;
            double best = 1e18;
            for (const auto& [other, length] : around) {
                const double score = (distance2(colors[size_t(a.ink[size_t(me)])], colors[size_t(a.ink[size_t(other)])]) + 20) / (0.35 + double(length) / border);
                if (score < best) {
                    best = score;
                    to = other;
                }
            }
            if (to < 0)
                continue; // stands alone
            up[size_t(me)] = to;
            size[size_t(to)] += size[size_t(me)];
            grown[size_t(to)] = 1;
            next[size_t(me)].clear();
            for (const auto& [other, length] : around)
                if (other != to)
                    next[size_t(to)][other] += length;
            any = true;
        }
        if (!any)
            return;
        for (size_t i = 0; i < ink.size(); ++i)
            if (a.id[i] >= 0)
                ink[i] = a.ink[size_t(top(a.id[i]))];
    }
}

// ------------------------------------------------------------------ the borders between areas

struct Chain {
    std::vector<QPointF> pts; // pixels
    bool closed = false;
    short left = kNone, right = kNone;
    int from = -1, to = -1;   // the corners it ends at
};

// Each border once, from one place where three areas meet to the next.
std::vector<Chain> chainsOf(const std::vector<short>& ink, int w, int h)
{
    const int gw = w + 1;
    auto at = [&](int x, int y) { return x < 0 || y < 0 || x >= w || y >= h ? kNone : ink[size_t(y) * size_t(w) + size_t(x)]; };
    // Directions: 0 right, 1 down, 2 left, 3 up. Is there a border from the corner x,y that way?
    auto wall = [&](int x, int y, int dir) {
        switch (dir) {
        case 0: return x < w && at(x, y - 1) != at(x, y);
        case 1: return y < h && at(x - 1, y) != at(x, y);
        case 2: return x > 0 && at(x - 1, y - 1) != at(x - 1, y);
        default: return y > 0 && at(x - 1, y - 1) != at(x, y - 1);
        }
    };
    constexpr int dx[4] = {1, 0, -1, 0}, dy[4] = {0, 1, 0, -1};
    std::vector<uchar> used(size_t(gw) * size_t(h + 1), 0); // bit 0: the border to the right, 1: downwards
    auto mark = [&](int x, int y, int dir) -> uchar& { return used[size_t(dir == 3 ? y - 1 : y) * size_t(gw) + size_t(dir == 2 ? x - 1 : x)]; };
    auto bit = [](int dir) { return uchar(dir % 2 ? 2 : 1); };
    auto degree = [&](int x, int y) {
        int n = 0;
        for (int d = 0; d < 4; ++d)
            n += wall(x, y, d);
        return n;
    };
    std::vector<Chain> out;
    auto follow = [&](int x, int y, int dir, bool loop) {
        Chain c;
        c.closed = loop;
        const int sx = x, sy = y;
        // What lies left and right when walking that way.
        const short above = dir == 0 ? at(x, y - 1) : dir == 1 ? at(x, y) : dir == 2 ? at(x - 1, y) : at(x - 1, y - 1);
        const short below = dir == 0 ? at(x, y) : dir == 1 ? at(x - 1, y) : dir == 2 ? at(x - 1, y - 1) : at(x, y - 1);
        c.left = above;
        c.right = below;
        c.from = y * gw + x;
        c.pts.push_back(QPointF(x, y));
        for (;;) {
            mark(x, y, dir) |= bit(dir);
            x += dx[dir];
            y += dy[dir];
            if (loop && x == sx && y == sy)
                break;
            c.pts.push_back(QPointF(x, y));
            if (!loop && degree(x, y) != 2)
                break;
            for (const int turn : {0, 1, 3}) {
                const int d = (dir + turn) % 4;
                if (wall(x, y, d)) {
                    dir = d;
                    break;
                }
            }
        }
        c.to = y * gw + x;
        out.push_back(std::move(c));
    };
    for (const bool loop : {false, true})
        for (int y = 0; y <= h; ++y)
            for (int x = 0; x <= w; ++x) {
                if (!loop && degree(x, y) < 3)
                    continue;
                for (int d = 0; d < (loop ? 2 : 4); ++d)
                    if (wall(x, y, d) && !(mark(x, y, d) & bit(d)))
                        follow(x, y, d, loop);
            }
    return out;
}

// Takes the stairs out without making loops smaller (a step in, a step out). Points on the picture's edge stay on it.
void smoothChain(Chain& c, int w, int h, int rounds)
{
    const int n = int(c.pts.size());
    if (n < 3)
        return;
    const std::vector<QPointF> start = c.pts;
    std::vector<QPointF> next(c.pts);
    for (int i = 0; i < rounds * 2; ++i) {
        const double k = i % 2 ? -0.52 : 0.5;
        for (int j = 0; j < n; ++j) {
            if (!c.closed && (j == 0 || j == n - 1))
                continue;
            const QPointF mean = (c.pts[size_t((j + n - 1) % n)] + c.pts[size_t((j + 1) % n)]) / 2;
            next[size_t(j)] = c.pts[size_t(j)] + (mean - c.pts[size_t(j)]) * k;
        }
        c.pts.swap(next);
        if (!c.closed) {
            next.front() = c.pts.front();
            next.back() = c.pts.back();
        }
    }
    for (int j = 0; j < n; ++j) {
        QPointF& p = c.pts[size_t(j)];
        const QPointF& s = start[size_t(j)];
        if (s.x() == 0 || s.x() == w)
            p.setX(s.x());
        if (s.y() == 0 || s.y() == h)
            p.setY(s.y());
    }
}

// Leaves out points that change nothing you could see.
void thinOut(std::vector<QPointF>& pts, double tolerance)
{
    if (pts.size() < 4)
        return;
    std::vector<char> keep(pts.size(), 0);
    keep.front() = keep.back() = keep[pts.size() / 2] = 1;
    std::vector<std::pair<size_t, size_t>> todo = {{0, pts.size() / 2}, {pts.size() / 2, pts.size() - 1}};
    while (!todo.empty()) {
        const auto [a, b] = todo.back();
        todo.pop_back();
        const QPointF d = pts[b] - pts[a];
        const double len = std::hypot(d.x(), d.y());
        double worst = tolerance;
        size_t at = 0;
        for (size_t i = a + 1; i < b; ++i) {
            const QPointF e = pts[i] - pts[a];
            const double off = len > 1e-9 ? std::abs(e.x() * d.y() - e.y() * d.x()) / len : std::hypot(e.x(), e.y());
            if (off > worst) {
                worst = off;
                at = i;
            }
        }
        if (at) {
            keep[at] = 1;
            todo.push_back({a, at});
            todo.push_back({at, b});
        }
    }
    size_t n = 0;
    for (size_t i = 0; i < pts.size(); ++i)
        if (keep[i])
            pts[n++] = pts[i];
    pts.resize(n);
}

// The area of one color as closed shapes, put together from the borders.
QPainterPath fillOf(const std::vector<Chain>& chains, short color)
{
    QPainterPath path;
    path.setFillRule(Qt::OddEvenFill);
    std::map<int, std::vector<int>> ends;
    std::vector<int> open;
    for (int i = 0; i < int(chains.size()); ++i) {
        const Chain& c = chains[size_t(i)];
        if ((c.left == color) == (c.right == color))
            continue;
        if (c.closed) {
            path.addPolygon(QPolygonF(QList<QPointF>(c.pts.begin(), c.pts.end())));
            path.closeSubpath();
        } else {
            open.push_back(i);
            ends[c.from].push_back(i);
            ends[c.to].push_back(i);
        }
    }
    std::vector<char> done(chains.size(), 0);
    for (const int first : open) {
        if (done[size_t(first)])
            continue;
        const int home = chains[size_t(first)].from;
        path.moveTo(chains[size_t(first)].pts.front());
        int i = first, corner = home;
        while (i >= 0) {
            const Chain& c = chains[size_t(i)];
            done[size_t(i)] = 1;
            const bool forward = c.from == corner;
            for (size_t k = 1; k < c.pts.size(); ++k)
                path.lineTo(c.pts[forward ? k : c.pts.size() - 1 - k]);
            corner = forward ? c.to : c.from;
            i = -1;
            if (corner != home)
                for (const int j : ends[corner])
                    if (!done[size_t(j)]) {
                        i = j;
                        break;
                    }
        }
        path.closeSubpath();
    }
    return path;
}

} // namespace

QPainterPath symbol(int i)
{
    static const std::vector<QPainterPath> list = makeSymbols();
    return list[size_t(std::clamp(i, 0, int(list.size()) - 1))];
}

int skeinsFor(int stitches, int count, int strands)
{
    // Two diagonals in front, two short ways behind, and a quarter more for beginnings, ends and mistakes.
    // A skein has 8 m of six strands.
    const double mm = 25.4 / count * 4.83 * 1.25;
    return std::max(1, int(std::ceil(stitches * mm * strands / 48000)));
}

// ------------------------------------------------------------------ making them

class Maker
{
public:
    Maker(const QImage& picture, const QJsonObject& settings, bool quick) : m_picture(picture), m_quick(quick), s(settings) {}

    PatternPtr make()
    {
        if (m_picture.isNull())
            return nullptr;
        out = std::make_shared<Pattern>();
        out->m_kind = int(num("kind", 0));
        out->m_title = s.value("title").toString();
        out->m_margin = num("margin", 10);
        const PaperSize& size = papers()[size_t(std::clamp(int(num("paper", usualPaper())), 0, int(papers().size()) - 1))];
        const int lying = int(num("lying", 0));
        const bool across = lying == 2 || (lying == 0 && m_picture.width() > m_picture.height());
        out->paper = across ? QSizeF(size.h, size.w) : QSizeF(size.w, size.h);
        const bool ok = out->m_kind == CrossStitch ? stitch() : out->m_kind == ColoringPage && num("style", 0) == 0 ? drawn() : areas();
        return ok ? out : nullptr;
    }

private:
    double num(const char* key, double def) const { return s.value(QLatin1String(key)).toDouble(def); }

    QRectF usable() const
    {
        const double m = out->m_margin;
        return QRectF(m, m, out->paper.width() - 2 * m, out->paper.height() - 2 * m);
    }
    void placePicture(const QRectF& room)
    {
        const QSizeF fit = QSizeF(m_picture.size()).scaled(room.size(), Qt::KeepAspectRatio);
        out->m_picture = QRectF(room.center().x() - fit.width() / 2, room.center().y() - fit.height() / 2, fit.width(), fit.height());
    }
    QTransform toPage(int w, int h) const
    {
        const QRectF& r = out->m_picture;
        return QTransform(r.width() / w, 0, 0, r.height() / h, r.left(), r.top());
    }

    bool areas()
    {
        const bool page = out->m_kind == ColoringPage;
        const double detail = num("detail", 50);
        const int colors = page ? int(std::lround(4 + detail * 0.12)) : std::clamp(int(num("colors", 20)), 2, 60);
        const double smallest = page ? 14 - detail * 0.1 : std::clamp(num("smallest", 5), 1.0, 40.0), smooth = page ? 60 : num("smooth", 40);
        const int key = page ? 2 : int(num("key", 0));
        QRectF room = usable();
        constexpr double keyW = 34, keyH = 9;
        out->m_keyColumns = std::max(1, int(room.width() / keyW));
        if (key == 0) {
            // Never more than a third of the page: with that many colors they get a page of their own.
            const double h = std::ceil(double(colors) / out->m_keyColumns) * keyH + 4;
            if (h < room.height() / 3) {
                out->m_key = QRectF(room.left(), room.bottom() - h + 4, room.width(), h - 4);
                room.setBottom(room.bottom() - h);
            }
        }
        out->m_keyRows = std::max(1, int((usable().height() - 14) / keyH));
        placePicture(room);
        const double longest = std::max(out->m_picture.width(), out->m_picture.height());
        const double k = std::min(3.8, 1300 / longest); // pixels per mm
        const int w = std::max(8, int(std::lround(out->m_picture.width() * k))), h = std::max(8, int(std::lround(out->m_picture.height() * k)));
        Field f = fieldOf(m_picture, w, h);
        evenOut(f, std::max(1, int(std::lround(k * (0.5 + smooth * 0.02)))), 3 + smooth * 0.14);
        std::vector<Lab> mid = pickColors(spotsOf(f), colors);
        if (mid.empty())
            return false;
        std::vector<short> ink(f.c.size(), kNone);
        parallelRows(h, [&](int y) {
            for (int x = 0; x < w; ++x)
                if (f.there[f.at(x, y)])
                    ink[f.at(x, y)] = short(nearest(mid, f.c[f.at(x, y)]));
        });
        calm(ink, w, h, int(mid.size()), int(std::lround(k * (0.25 + smooth * 0.012))));
        joinSmall(ink, w, h, mid, smallest * smallest * k * k, std::clamp(smallest * 0.45, 1.7, 6.0) * k);

        // Colors nobody uses any more go; the rest is numbered from light to dark.
        std::vector<int> count(mid.size(), 0);
        int all = 0;
        for (const short i : ink)
            if (i != kNone) {
                ++count[size_t(i)];
                ++all;
            }
        std::vector<int> order;
        for (int i = 0; i < int(mid.size()); ++i)
            if (count[size_t(i)])
                order.push_back(i);
        std::sort(order.begin(), order.end(), [&](int a, int b) { return mid[size_t(a)].l > mid[size_t(b)].l; });
        std::vector<short> to(mid.size(), kNone);
        for (size_t i = 0; i < order.size(); ++i) {
            to[size_t(order[i])] = short(i);
            Ink one;
            one.color = colorOf(mid[size_t(order[i])]);
            one.name = nameOf(one.color);
            one.share = double(count[size_t(order[i])]) / std::max(1, all);
            out->inks.push_back(one);
        }
        for (short& i : ink)
            if (i != kNone)
                i = to[size_t(i)];

        std::vector<float> depths;
        const Areas a = areasOf(ink, w, h, &depths);
        out->areas = int(a.size.size());
        const QTransform map = toPage(w, h);
        if (!page)
            numbers(a, depths, w, k, map);
        std::vector<Chain> chains = chainsOf(ink, w, h);
        for (Chain& c : chains) {
            smoothChain(c, w, h, 8 + int(smooth * 0.2));
            thinOut(c.pts, 0.12);
            for (QPointF& p : c.pts)
                p = map.map(p);
            Pattern::Line line;
            line.points = QPolygonF(QList<QPointF>(c.pts.begin(), c.pts.end()));
            line.closed = c.closed;
            out->m_lines.push_back(line);
        }
        for (short i = 0; i < short(out->inks.size()); ++i)
            out->m_fills.push_back(fillOf(chains, i));
        const int dark = page ? 0 : 255 - int(std::lround(num("gray", 60) * 2.55));
        out->m_lineColor = QColor(dark, dark, dark);
        out->m_lineWidth = page ? std::clamp(num("thick", 6) / 10, 0.1, 5.0) : 0.2;
        out->pages = 1 + (page ? 0 : out->keyPages());
        return true;
    }

    void numbers(const Areas& a, const std::vector<float>& depths, int w, double k, const QTransform& map)
    {
        const size_t n = a.size.size();
        std::vector<std::vector<int>> cells(n); // only of the large ones, which get several numbers
        const double apart = 45 * k;
        for (size_t i = 0; i < a.id.size(); ++i)
            if (const int id = a.id[i]; id >= 0 && a.size[size_t(id)] > apart * apart * 1.5 && depths[i] > std::max(3 * k, a.inside[size_t(id)] * 0.45))
                cells[size_t(id)].push_back(int(i));
        for (size_t i = 0; i < n; ++i) {
            const int digits = a.ink[i] >= 9 ? 2 : 1;
            auto put = [&](QPoint at, double r) {
                const double height = std::min(2.8, 1.9 * r / k / std::hypot(1, 0.72 * digits));
                out->m_numbers.push_back({map.map(QPointF(at) + QPointF(0.5, 0.5)), height, a.ink[i]});
            };
            put(a.middle[i], a.inside[i]);
            std::vector<QPoint> have = {a.middle[i]};
            while (have.size() < 6) {
                int best = -1;
                for (const int c : cells[i]) {
                    if (best >= 0 && depths[size_t(c)] <= depths[size_t(best)])
                        continue;
                    const QPoint q(c % w, c / w);
                    if (std::all_of(have.begin(), have.end(), [&](const QPoint& p) { return std::hypot(p.x() - q.x(), p.y() - q.y()) > apart; }))
                        best = c;
                }
                if (best < 0)
                    break;
                have.push_back(QPoint(best % w, best / w));
                put(have.back(), depths[size_t(best)]);
            }
        }
    }

    // Coloring page with drawn lines.
    bool drawn()
    {
        placePicture(usable());
        const double detail = std::clamp(num("detail", 50), 0.0, 100.0), thick = std::clamp(num("thick", 6) / 10, 0.1, 5.0);
        const double longest = std::max(out->m_picture.width(), out->m_picture.height());
        const double k = std::min(5.0, 1500 / longest);
        const int w = std::max(8, int(std::lround(out->m_picture.width() * k))), h = std::max(8, int(std::lround(out->m_picture.height() * k)));
        Field f = fieldOf(m_picture, w, h);
        const double coarse = (100 - detail) / 100;
        evenOut(f, std::max(1, int(std::lround(k * (0.4 + coarse * 1.6)))), 3 + coarse * 13);
        evenOut(f, std::max(1, int(std::lround(k * (0.3 + coarse * 0.8)))), 2 + coarse * 7);

        // Which way the edges run.
        std::vector<float> way(f.c.size() * 3);
        parallelRows(h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const Lab &l = f.c[f.at(std::max(0, x - 1), y)], &r = f.c[f.at(std::min(w - 1, x + 1), y)], &u = f.c[f.at(x, std::max(0, y - 1))], &d = f.c[f.at(x, std::min(h - 1, y + 1))];
                const float gx[3] = {r.l - l.l, r.a - l.a, r.b - l.b}, gy[3] = {d.l - u.l, d.a - u.a, d.b - u.b};
                float* o = way.data() + f.at(x, y) * 3;
                o[0] = o[1] = o[2] = 0;
                for (int c = 0; c < 3; ++c)
                    o[0] += gx[c] * gx[c], o[1] += gx[c] * gy[c], o[2] += gy[c] * gy[c];
            }
        });
        const int spread = std::max(1, int(std::lround(k * 0.5)));
        boxMean(way, w, h, 3, spread);
        boxMean(way, w, h, 3, spread);
        std::vector<QPointF> across(f.c.size());
        parallelRows(h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const float* t = way.data() + f.at(x, y) * 3;
                const double angle = 0.5 * std::atan2(2.0 * t[1], double(t[0]) - t[2]);
                across[f.at(x, y)] = QPointF(std::cos(angle), std::sin(angle));
            }
        });

        // A narrow mean less a wide one, across the edge.
        const double inner = std::max(0.55, thick * k * 0.62), wide = inner * 1.6;
        const int reach = std::max(2, int(std::ceil(wide * 2.4)));
        std::vector<double> weight(size_t(2 * reach + 1));
        double sumA = 0, sumB = 0;
        for (int i = -reach; i <= reach; ++i) {
            sumA += std::exp(-i * i / (2 * inner * inner));
            sumB += std::exp(-i * i / (2 * wide * wide));
        }
        for (int i = -reach; i <= reach; ++i)
            weight[size_t(i + reach)] = std::exp(-i * i / (2 * inner * inner)) / sumA - std::exp(-i * i / (2 * wide * wide)) / sumB;
        std::vector<float> edge(f.c.size());
        parallelRows(h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const QPointF g = across[f.at(x, y)];
                double l = 0, a = 0, b = 0;
                for (int i = -reach; i <= reach; ++i) {
                    const double px = std::clamp(x + g.x() * i, 0.0, w - 1.001), py = std::clamp(y + g.y() * i, 0.0, h - 1.001);
                    const int ix = int(px), iy = int(py);
                    const double tx = px - ix, ty = py - iy, v = weight[size_t(i + reach)];
                    const Lab *p = &f.c[f.at(ix, iy)], *q = p + w;
                    const double w00 = (1 - tx) * (1 - ty) * v, w10 = tx * (1 - ty) * v, w01 = (1 - tx) * ty * v, w11 = tx * ty * v;
                    l += p[0].l * w00 + p[1].l * w10 + q[0].l * w01 + q[1].l * w11;
                    a += p[0].a * w00 + p[1].a * w10 + q[0].a * w01 + q[1].a * w11;
                    b += p[0].b * w00 + p[1].b * w10 + q[0].b * w01 + q[1].b * w11;
                }
                // The line goes on the darker side; between equally light colors on the greener or bluer one.
                const double side = l + 0.3 * a + 0.2 * b;
                edge[f.at(x, y)] = float((side < 0 ? 1 : -1) * std::sqrt(l * l + a * a + b * b));
            }
        });
        // Gathered along the edge: gaps close, crumbs fade.
        const double along = k * 0.9;
        const int steps = std::max(3, int(std::ceil(along * 2)));
        std::vector<float> ink(f.c.size());
        parallelRows(h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                double sum = edge[f.at(x, y)], total = 1;
                for (const int dir : {-1, 1}) {
                    double px = x, py = y;
                    const QPointF g0 = across[f.at(x, y)];
                    QPointF t(-g0.y() * dir, g0.x() * dir);
                    for (int i = 1; i <= steps; ++i) {
                        px += t.x();
                        py += t.y();
                        const int ix = int(std::lround(px)), iy = int(std::lround(py));
                        if (ix < 0 || iy < 0 || ix >= w || iy >= h)
                            break;
                        const double v = std::exp(-i * i / (2 * along * along));
                        sum += edge[f.at(ix, iy)] * v;
                        total += v;
                        const QPointF g = across[f.at(ix, iy)];
                        QPointF next(-g.y(), g.x());
                        if (QPointF::dotProduct(next, t) < 0)
                            next = -next;
                        t = next;
                    }
                }
                ink[f.at(x, y)] = float(sum / total);
            }
        });
        // What counts as an edge depends on the photo: a soft one has weaker ones than a crisp one.
        std::vector<float> some;
        for (size_t i = 0; i < ink.size(); i += 7)
            if (ink[i] > 0)
                some.push_back(ink[i]);
        float limit = 1;
        if (!some.empty()) {
            const auto at = some.begin() + std::ptrdiff_t(double(some.size() - 1) * (0.62 + coarse * 0.31));
            std::nth_element(some.begin(), at, some.end());
            limit = std::clamp(*at, 0.35f, float(0.8 + coarse * coarse * 3.4));
        }
        for (float& v : ink)
            v = v / limit - 1;
        dropCrumbs(ink, w, h, (1.2 + coarse * 8) * k * thick * k * 0.8);

        // Sharp at the size it is printed.
        const double dots = m_quick ? 6 : std::min(300 / 25.4, 5200 / longest);
        const int W = std::max(w, int(std::lround(out->m_picture.width() * dots))), H = std::max(h, int(std::lround(out->m_picture.height() * dots)));
        QImage img(W, H, QImage::Format_Alpha8);
        parallelRows(H, [&](int y) {
            uchar* o = img.scanLine(y);
            const double py = std::clamp((y + 0.5) * h / H - 0.5, 0.0, h - 1.001);
            const int iy = int(py);
            const float ty = float(py - iy);
            for (int x = 0; x < W; ++x) {
                const double px = std::clamp((x + 0.5) * w / W - 0.5, 0.0, w - 1.001);
                const int ix = int(px);
                const float tx = float(px - ix);
                const float *p = &ink[f.at(ix, iy)], *q = p + w;
                const float v = (p[0] * (1 - tx) + p[1] * tx) * (1 - ty) + (q[0] * (1 - tx) + q[1] * tx) * ty;
                o[x] = uchar(std::clamp(v / 0.3f + 0.5f, 0.f, 1.f) * 255);
            }
        });
        out->m_ink = img;
        // A frame, unless something was cut out.
        if (std::all_of(f.there.begin(), f.there.end(), [](uchar v) { return v; })) {
            Pattern::Line line;
            line.points = QPolygonF({out->m_picture.topLeft(), out->m_picture.topRight(), out->m_picture.bottomRight(), out->m_picture.bottomLeft()});
            line.closed = true;
            out->m_lines.push_back(line);
        }
        out->m_lineWidth = std::max(0.25, thick * 0.8);
        return true;
    }

    // Short and faint strokes go.
    static void dropCrumbs(std::vector<float>& ink, int w, int h, double smallest)
    {
        constexpr float kFaint = -0.15f; // from here on something shows
        std::vector<char> seen(ink.size(), 0);
        std::vector<int> stroke;
        for (size_t s = 0; s < ink.size(); ++s) {
            if (seen[s] || ink[s] <= kFaint)
                continue;
            stroke.assign(1, int(s));
            seen[s] = 1;
            double strength = 0;
            for (size_t i = 0; i < stroke.size(); ++i) {
                const int x = stroke[i] % w, y = stroke[i] / w;
                strength = std::max(strength, double(ink[size_t(stroke[i])]));
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = x + dx, ny = y + dy;
                        if (nx < 0 || ny < 0 || nx >= w || ny >= h)
                            continue;
                        const int j = ny * w + nx;
                        if (!seen[size_t(j)] && ink[size_t(j)] > kFaint) {
                            seen[size_t(j)] = 1;
                            stroke.push_back(j);
                        }
                    }
            }
            // Clear ones may be shorter: eyes, buttons.
            if (double(stroke.size()) * std::clamp(strength, 0.25, 3.0) < smallest)
                for (const int i : stroke)
                    ink[size_t(i)] = -1;
        }
    }

    bool stitch()
    {
        const int gw = std::clamp(int(num("stitches", 100)), 10, 400);
        const int gh = std::clamp(int(std::lround(double(gw) * m_picture.height() / m_picture.width())), 1, 800);
        const Fabric& fabric = fabrics()[size_t(std::clamp(int(num("fabric", 1)), 0, int(fabrics().size()) - 1))];
        const Field f = fieldOf(m_picture, gw, gh);
        const std::vector<Thread>& all = threads();
        if (all.empty())
            return false;
        std::vector<Lab> labs;
        for (const Thread& t : all)
            labs.push_back(labOf(t.color.rgb()));
        std::vector<int> chosen; // threads
        const std::vector<Lab> mid = pickColors(spotsOf(f), std::clamp(int(num("threads", 25)), 2, kMostThreads), [&](std::vector<Lab>& m) {
            std::vector<Lab> real;
            for (const Lab& c : m) {
                const int t = nearest(labs, c);
                if (std::find(chosen.begin(), chosen.end(), t) == chosen.end()) {
                    chosen.push_back(t);
                    real.push_back(labs[size_t(t)]);
                }
            }
            m = real;
        });
        if (mid.empty())
            return false;
        std::vector<short>& cells = out->m_cells;
        cells.assign(f.c.size(), kNone);
        for (size_t i = 0; i < cells.size(); ++i)
            if (f.there[i])
                cells[i] = short(nearest(mid, f.c[i]));
        for (int round = int(num("tidy", 1)); round > 0; --round)
            tidy(cells, gw, gh, mid, round);

        // A thread for a handful of stitches isn't worth buying.
        std::vector<int> count(mid.size(), 0);
        for (const short c : cells)
            if (c != kNone)
                ++count[size_t(c)];
        const int total = std::accumulate(count.begin(), count.end(), 0), few = std::min(8, total / 400);
        std::vector<Lab> left = mid;
        for (size_t i = 0; i < mid.size(); ++i)
            if (count[i] <= few)
                left[i] = {1e6f, 0, 0};
        for (size_t i = 0; i < cells.size(); ++i)
            if (cells[i] != kNone && count[size_t(cells[i])] <= few)
                cells[i] = short(nearest(left, f.c[i]));
        std::fill(count.begin(), count.end(), 0);
        for (const short c : cells)
            if (c != kNone)
                ++count[size_t(c)];
        std::vector<int> order;
        for (int i = 0; i < int(mid.size()); ++i)
            if (count[size_t(i)])
                order.push_back(i);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return count[size_t(a)] > count[size_t(b)]; });
        std::vector<short> to(mid.size(), kNone);
        for (size_t i = 0; i < order.size(); ++i) {
            to[size_t(order[i])] = short(i);
            const Thread& t = all[size_t(chosen[size_t(order[i])])];
            Ink one{t.color, t.code, t.name, double(count[size_t(order[i])]) / std::max(1, total), count[size_t(order[i])]};
            out->inks.push_back(one);
        }
        for (short& c : cells)
            if (c != kNone)
                c = to[size_t(c)];

        out->stitches = QSize(gw, gh);
        out->m_count = fabric.count;
        out->m_strands = fabric.strands;
        out->finishedMm = QSizeF(gw, gh) * 25.4 / fabric.count;
        out->m_look = int(num("look", 0));
        for (const Ink& i : out->inks)
            out->skeins += skeinsFor(i.stitches, fabric.count, fabric.strands);
        // The chart: whole tens of stitches on every page.
        const QRectF room = usable().adjusted(8, 22, 0, 0);
        out->m_cell = std::clamp(num("square", 30) / 10, 1.0, 10.0);
        for (;;) {
            out->m_perPage = QSize(std::max(10, int(room.width() / out->m_cell / 10) * 10), std::max(10, int(room.height() / out->m_cell / 10) * 10));
            out->m_sheets = QSize((gw + out->m_perPage.width() - 1) / out->m_perPage.width(), (gh + out->m_perPage.height() - 1) / out->m_perPage.height());
            if (out->m_sheets.width() * out->m_sheets.height() <= kMostPages || out->m_cell <= 1)
                break;
            out->m_cell -= 0.1;
        }
        placeCover();
        out->pages = 1 + out->keyPages() + out->m_sheets.width() * out->m_sheets.height();
        return true;
    }

    void placeCover()
    {
        const QRectF u = usable();
        const int columns = u.width() >= 165 ? 2 : 1;
        // A little smaller when the list of threads then fits below it.
        const double list = (int(out->inks.size()) + columns - 1) / columns * 6 + 6 + 36 + 0.5, left = u.height() - list;
        const double most = u.height() * (left > u.height() * 0.24 ? std::min(0.55, left / u.height()) : 0.46);
        const QSizeF fit = QSizeF(m_picture.size()).scaled(QSizeF(u.width(), most), Qt::KeepAspectRatio);
        out->m_picture = QRectF(u.center().x() - fit.width() / 2, u.top() + 12, fit.width(), fit.height());
        out->m_keyColumns = columns;
        const double top = out->m_picture.bottom() + 24;
        out->m_threadsFirst = std::max(0, int((u.bottom() - top - 6) / 6)) * columns;
        out->m_threadsMore = std::max(1, int((u.height() - 12 - 6) / 6)) * columns;
    }

    // Single stitches of a color are no fun: they join what is around them, unless they stand out on purpose.
    static void tidy(std::vector<short>& cells, int w, int h, const std::vector<Lab>& colors, int strength)
    {
        const std::vector<short> src = cells;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const short me = src[size_t(y * w + x)];
                if (me == kNone)
                    continue;
                std::map<short, int> around;
                int same = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = x + dx, ny = y + dy;
                        if ((!dx && !dy) || nx < 0 || ny < 0 || nx >= w || ny >= h)
                            continue;
                        const short c = src[size_t(ny * w + nx)];
                        same += c == me;
                        if (c != kNone && c != me)
                            ++around[c];
                    }
                if (same >= strength || around.empty())
                    continue;
                short to = me;
                double best = 1e18;
                for (const auto& [c, n] : around)
                    if (const double d = distance2(colors[size_t(c)], colors[size_t(me)]) / n; d < best) {
                        best = d;
                        to = c;
                    }
                const double most = strength > 1 ? 45 : 24;
                if (distance2(colors[size_t(to)], colors[size_t(me)]) < most * most)
                    cells[size_t(y * w + x)] = to;
            }
    }

    QImage m_picture;
    bool m_quick;
    QJsonObject s;
    std::shared_ptr<Pattern> out;
};

PatternPtr make(const QImage& picture, const QJsonObject& settings, bool quick) { return Maker(picture, settings, quick).make(); }

// ------------------------------------------------------------------ drawing them

int Pattern::keyPages() const
{
    const int n = int(inks.size());
    if (m_kind == CrossStitch)
        return n <= m_threadsFirst ? 0 : (n - m_threadsFirst + m_threadsMore - 1) / m_threadsMore;
    if (m_kind == ColoringPage || !m_key.isEmpty())
        return 0;
    return (n + m_keyColumns * m_keyRows - 1) / (m_keyColumns * m_keyRows);
}

std::vector<Pattern::Layer> Pattern::layers(int page) const
{
    if (m_kind == ColoringPage)
        return {{Lines, "Lines", true}};
    if (m_kind == PaintByNumber) {
        if (page > 0)
            return {{Key, "Colors", true}};
        std::vector<Layer> l = {{Fill, "Finished Picture", false}, {Lines, "Outlines", true}, {Marks, "Numbers", true}};
        if (!m_key.isEmpty())
            l.push_back({Key, "Colors", true});
        return l;
    }
    if (page == 0)
        return {{Fill, "Finished Picture", true}, {Key, "Threads", true}};
    if (page <= keyPages())
        return {{Key, "Threads", true}};
    return {{Fill, "Colors", m_look != 1}, {Marks, "Symbols", m_look != 2}, {Lines, "Grid", true}, {Key, "Heading", true}};
}

void Pattern::draw(QPainter& p, int page, int parts) const
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    if (m_kind == CrossStitch)
        drawStitches(p, page, parts);
    else
        drawPainting(p, page, parts);
    p.restore();
}

void Pattern::drawPainting(QPainter& p, int page, int parts) const
{
    if (page > 0) {
        if (parts & Key) {
            const double m = m_margin;
            write(p, {m, m + 3}, 4, m_title.isEmpty() ? QString("Colors") : "Colors: " + m_title, Qt::black, Qt::AlignLeft, true, paper.width() - 2 * m);
            const int each = m_keyColumns * m_keyRows, first = (page - 1) * each;
            drawKey(p, QRectF(m, m + 14, paper.width() - 2 * m, m_keyRows * 9), first, std::min(each, int(inks.size()) - first), m_keyColumns);
        }
        return;
    }
    if (parts & Fill)
        for (size_t i = 0; i < m_fills.size(); ++i) {
            p.fillPath(m_fills[i], inks[i].color);
            p.strokePath(m_fills[i], QPen(inks[i].color, 0.12)); // no light seams between neighbors
        }
    if (parts & Lines) {
        if (!m_ink.isNull())
            p.drawImage(m_picture, m_ink);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(m_lineColor, m_lineWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        for (const Line& l : m_lines)
            l.closed ? p.drawPolygon(l.points) : p.drawPolyline(l.points);
    }
    if (parts & Marks)
        for (const Number& n : m_numbers)
            write(p, n.at, n.height, QString::number(n.ink + 1), m_lineColor, Qt::AlignHCenter);
    if ((parts & Key) && !m_key.isEmpty())
        drawKey(p, m_key, 0, int(inks.size()), m_keyColumns);
}

void Pattern::drawKey(QPainter& p, const QRectF& r, int first, int count, int columns) const
{
    const double w = r.width() / columns, h = 9;
    for (int i = 0; i < count; ++i) {
        const Ink& c = inks[size_t(first + i)];
        const QRectF cell(r.left() + i % columns * w, r.top() + i / columns * h, w, h);
        const QRectF box(cell.left(), cell.top() + 1, 10, 7);
        p.setPen(QPen(QColor(90, 90, 90), 0.15));
        p.setBrush(c.color);
        p.drawRoundedRect(box, 0.8, 0.8);
        write(p, box.center(), 2.8, QString::number(first + i + 1), isLight(c.color) ? Qt::black : Qt::white, Qt::AlignHCenter, true);
        write(p, {box.right() + 1.8, box.top() + 1.9}, 1.9, c.name, Qt::black, Qt::AlignLeft, false, w - 13);
        write(p, {box.right() + 1.8, box.bottom() - 1.7}, 1.6, c.color.name().toUpper(), QColor(110, 110, 110), Qt::AlignLeft, false, w - 13);
    }
}

void Pattern::drawThreads(QPainter& p, const QRectF& r, int first, int count) const
{
    const double w = (r.width() - (m_keyColumns - 1) * 6) / m_keyColumns, h = 6;
    const int rows = std::max(1, (count + m_keyColumns - 1) / m_keyColumns);
    const QColor gray(110, 110, 110);
    for (int c = 0; c < m_keyColumns && c * rows < count; ++c) {
        const double x = r.left() + c * (w + 6), y = r.top() + 2;
        write(p, {x + 18, y}, 1.7, "DMC", gray);
        write(p, {x + 30, y}, 1.7, "Color", gray);
        write(p, {x + w - 11, y}, 1.7, "Stitches", gray, Qt::AlignRight);
        write(p, {x + w, y}, 1.7, "Skeins", gray, Qt::AlignRight);
        for (int i = c * rows; i < std::min(count, (c + 1) * rows); ++i) {
            const Ink& k = inks[size_t(first + i)];
            const double top = r.top() + 4.5 + (i - c * rows) * h, mid = top + h / 2;
            p.setPen(QPen(QColor(90, 90, 90), 0.15));
            p.setBrush(Qt::white);
            p.drawRect(QRectF(x, top + 0.5, 5, 5));
            p.fillPath(QTransform(4.4, 0, 0, 4.4, x + 2.5, mid).map(symbol(first + i)), Qt::black);
            p.setBrush(k.color);
            p.drawRect(QRectF(x + 6.5, top + 0.5, 9.5, 5));
            write(p, {x + 18, mid}, 2, k.code, Qt::black, Qt::AlignLeft, true);
            write(p, {x + 30, mid}, 2, k.name, Qt::black, Qt::AlignLeft, false, w - 30 - 24);
            write(p, {x + w - 11, mid}, 2, QLocale().toString(k.stitches), Qt::black, Qt::AlignRight);
            write(p, {x + w, mid}, 2, QString::number(skeinsFor(k.stitches, m_count, m_strands)), Qt::black, Qt::AlignRight);
        }
    }
}

void Pattern::drawStitches(QPainter& p, int page, int parts) const
{
    const double m = m_margin, wide = paper.width() - 2 * m;
    const QColor gray(110, 110, 110);
    if (page <= keyPages()) {
        if (page == 0) {
            if (parts & Fill)
                p.drawImage(m_picture, finished(1600));
            if (parts & Key) {
                write(p, {m, m + 3}, 4.2, m_title.isEmpty() ? QString("Cross-Stitch") : m_title, Qt::black, Qt::AlignLeft, true, wide);
                const QSizeF fabric = finishedMm + QSizeF(150, 150);
                double y = m_picture.bottom() + 6;
                write(p, {m, y}, 2.2,
                      QString("%1 x %2 stitches, %3 colors. Finished size on %4 count fabric: %5.").arg(stitches.width()).arg(stitches.height()).arg(inks.size()).arg(m_count).arg(sizeText(finishedMm)),
                      Qt::black, Qt::AlignLeft, false, wide);
                write(p, {m, y + 5}, 2.2,
                      QString("Cut the fabric to about %1. Stitch with %2 of the six strands. One square of the chart is one stitch.").arg(sizeText(fabric)).arg(m_strands == 1 ? QString("one") : m_strands == 2 ? QString("two") : QString("three")),
                      Qt::black, Qt::AlignLeft, false, wide);
                write(p, {m, y + 10}, 2.2, "Start in the middle: small triangles at the edges of the chart point to it. Colors on screen and paper differ a little from real thread.", gray, Qt::AlignLeft, false, wide);
                drawThreads(p, QRectF(m, m_picture.bottom() + 24 - 3, wide, 0), 0, std::min(m_threadsFirst, int(inks.size())));
            }
        } else if (parts & Key) {
            write(p, {m, m + 3}, 4.2, "Threads", Qt::black, Qt::AlignLeft, true);
            const int first = m_threadsFirst + (page - 1) * m_threadsMore;
            drawThreads(p, QRectF(m, m + 10, wide, 0), first, std::min(m_threadsMore, int(inks.size()) - first));
        }
        return;
    }
    const int sheet = page - 1 - keyPages(), sx = sheet % m_sheets.width(), sy = sheet / m_sheets.width();
    const QRect part = QRect(sx * m_perPage.width(), sy * m_perPage.height(), m_perPage.width(), m_perPage.height()) & QRect(QPoint(0, 0), stitches);
    const QRectF room(m + 8, m + 22, wide - 8, paper.height() - 2 * m - 22);
    const double c = m_cell;
    // A chart on a single page stands in the middle.
    const QPointF o(m_sheets.width() == 1 ? room.left() + std::max(0.0, (room.width() - part.width() * c) / 2 - 4) : room.left(), room.top());
    auto cell = [&](int x, int y) { return m_cells[size_t((part.top() + y) * stitches.width() + part.left() + x)]; };
    if (parts & Fill && (m_look != 1 || parts != All)) {
        p.setRenderHint(QPainter::Antialiasing, false);
        for (int y = 0; y < part.height(); ++y)
            for (int x = 0; x < part.width();) {
                const short k = cell(x, y);
                int n = 1;
                while (x + n < part.width() && cell(x + n, y) == k)
                    ++n;
                if (k != kNone)
                    p.fillRect(QRectF(o.x() + x * c, o.y() + y * c, n * c, c), inks[size_t(k)].color);
                x += n;
            }
        p.setRenderHint(QPainter::Antialiasing);
    }
    if (parts & Marks && (m_look != 2 || parts != All)) {
        std::vector<QPainterPath> signs;
        std::vector<QColor> pens;
        for (int i = 0; i < int(inks.size()); ++i) {
            signs.push_back(QTransform::fromScale(c, c).map(symbol(i)));
            pens.push_back(m_look == 1 || isLight(inks[size_t(i)].color) ? Qt::black : Qt::white);
        }
        for (int y = 0; y < part.height(); ++y)
            for (int x = 0; x < part.width(); ++x)
                if (const short k = cell(x, y); k != kNone)
                    p.fillPath(signs[size_t(k)].translated(o.x() + (x + 0.5) * c, o.y() + (y + 0.5) * c), pens[size_t(k)]);
    }
    if (parts & Lines) {
        const double W = part.width() * c, H = part.height() * c;
        const QPen fine(QColor(120, 120, 120), 0.08, Qt::SolidLine, Qt::FlatCap), bold(Qt::black, 0.35, Qt::SolidLine, Qt::SquareCap);
        for (const bool tens : {false, true}) {
            p.setPen(tens ? bold : fine);
            for (int x = 0; x <= part.width(); ++x)
                if (((part.left() + x) % 10 == 0 || x == part.width()) == tens)
                    p.drawLine(QPointF(o.x() + x * c, o.y()), QPointF(o.x() + x * c, o.y() + H));
            for (int y = 0; y <= part.height(); ++y)
                if (((part.top() + y) % 10 == 0 || y == part.height()) == tens)
                    p.drawLine(QPointF(o.x(), o.y() + y * c), QPointF(o.x() + W, o.y() + y * c));
        }
        const double size = std::min(1.8, c * 0.7);
        for (int x = 10; x <= part.width(); x += 10)
            write(p, {o.x() + x * c, o.y() - 2}, size, QString::number(part.left() + x), Qt::black, x + 1 > part.width() ? Qt::AlignRight : Qt::AlignHCenter);
        for (int y = 10; y <= part.height(); y += 10)
            write(p, {o.x() - 1.2, o.y() + y * c - (y + 1 > part.height() ? size / 2 : 0)}, size, QString::number(part.top() + y), Qt::black, Qt::AlignRight);
        // The middle of the whole picture.
        const double mx = stitches.width() / 2.0 - part.left(), my = stitches.height() / 2.0 - part.top();
        auto arrow = [&](const QPainterPath& s) { p.fillPath(s, Qt::black); };
        if (mx >= 0 && mx < part.width()) {
            const double x = o.x() + mx * c;
            if (part.top() == 0)
                arrow(polygon({{x, o.y() - 0.4}, {x - 1.7, o.y() - 3.6}, {x + 1.7, o.y() - 3.6}}));
        }
        if (my >= 0 && my < part.height()) {
            const double y = o.y() + my * c;
            if (part.left() == 0)
                arrow(polygon({{o.x() - 0.4, y}, {o.x() - 3.6, y - 1.7}, {o.x() - 3.6, y + 1.7}}));
        }
    }
    if (parts & Key) {
        const int total = m_sheets.width() * m_sheets.height();
        write(p, {m, m + 3}, 3.4, total > 1 ? QString("Chart %1 of %2").arg(sheet + 1).arg(total) : QString("Chart"), Qt::black, Qt::AlignLeft, true);
        write(p, {m, m + 9}, 2, QString("Stitches %1 to %2 across, %3 to %4 down").arg(part.left() + 1).arg(part.right() + 1).arg(part.top() + 1).arg(part.bottom() + 1), gray);
        if (total > 1) {
            // Which part of the picture this is.
            const QSizeF all = QSizeF(m_sheets.width() * m_perPage.width(), m_sheets.height() * m_perPage.height()).scaled(QSizeF(40, 14), Qt::KeepAspectRatio);
            const double k = all.width() / (m_sheets.width() * m_perPage.width());
            const QPointF at(paper.width() - m - stitches.width() * k, m);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(150, 150, 150));
            p.drawRect(QRectF(at + QPointF(part.topLeft()) * k, QSizeF(part.size()) * k));
            p.setPen(QPen(QColor(70, 70, 70), 0.15));
            p.setBrush(Qt::NoBrush);
            for (int i = 0; i < total; ++i) {
                const QRect r = QRect(QPoint(i % m_sheets.width() * m_perPage.width(), i / m_sheets.width() * m_perPage.height()), m_perPage) & QRect(QPoint(0, 0), stitches);
                p.drawRect(QRectF(at + QPointF(r.topLeft()) * k, QSizeF(r.size()) * k));
            }
        }
    }
}

QImage Pattern::render(int page, double dpi, int parts) const
{
    const double k = dpi / 25.4;
    QImage img(std::max(1, int(std::lround(paper.width() * k))), std::max(1, int(std::lround(paper.height() * k))), QImage::Format_ARGB32_Premultiplied);
    img.fill(parts == All ? Qt::white : Qt::transparent);
    int shown = parts;
    if (parts == All) {
        shown = 0;
        for (const Layer& l : layers(page))
            if (l.visible)
                shown |= l.part;
    }
    QPainter p(&img);
    p.scale(k, k);
    draw(p, page, shown);
    return img;
}

QImage Pattern::finished(int longest) const
{
    if (m_kind == ColoringPage)
        return {};
    if (m_kind == PaintByNumber) {
        const double k = longest / std::max(m_picture.width(), m_picture.height());
        QImage img(std::max(1, int(m_picture.width() * k)), std::max(1, int(m_picture.height() * k)), QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::white);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(k, k);
        p.translate(-m_picture.topLeft());
        drawPainting(p, 0, Fill);
        return img;
    }
    // Every stitch is a cross on woven fabric.
    const int s = std::clamp(longest / std::max(stitches.width(), stitches.height()), 1, 16), w = stitches.width(), h = stitches.height();
    std::vector<float> cover(size_t(s * s)), light(size_t(s * s));
    for (int y = 0; y < s; ++y)
        for (int x = 0; x < s; ++x) {
            const double u = (x + 0.5) / s, v = (y + 0.5) / s;
            const double top = std::abs(u + v - 1) * 0.7071, under = std::abs(u - v) * 0.7071; // how far from each arm's middle
            const double soft = 0.7 / s, a = std::clamp((0.29 - top) / soft + 0.5, 0.0, 1.0), b = std::clamp((0.29 - under) / soft + 0.5, 0.0, 1.0);
            const double shade = a * (1.06 - 0.7 * top) + (1 - a) * (0.9 - 0.7 * under);
            cover[size_t(y * s + x)] = float(std::max(a, b));
            light[size_t(y * s + x)] = float(shade);
        }
    QImage img(w * s, h * s, QImage::Format_ARGB32_Premultiplied);
    const QColor cloth(246, 243, 235);
    for (int y = 0; y < h * s; ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < w * s; ++x) {
            const short c = m_cells[size_t(y / s * w + x / s)];
            const int t = y % s * s + x % s;
            const bool hole = s > 4 && ((x % s == 0 && y % s == 0));
            const QColor under = hole ? QColor(190, 185, 172) : cloth;
            if (c == kNone) {
                o[x] = under.rgb();
                continue;
            }
            const QColor& k = inks[size_t(c)].color;
            if (s < 4) {
                o[x] = k.rgb();
                continue;
            }
            const float a = cover[size_t(t)], l = light[size_t(t)];
            auto mix = [&](int from, int to) { return std::clamp(int(from * (1 - a) + (to * l + (l > 1 ? (l - 1) * 60 : 0)) * a), 0, 255); };
            o[x] = qRgb(mix(under.red(), k.red()), mix(under.green(), k.green()), mix(under.blue(), k.blue()));
        }
    }
    return img;
}

bool Pattern::writePdf(const QString& path, QString* why) const
{
    return SafeFile::replace(path, [&](const QString& file) {
        QPdfWriter pdf(file);
        pdf.setResolution(1200);
        pdf.setPageSize(QPageSize(paper, QPageSize::Millimeter, QString(), QPageSize::ExactMatch));
        pdf.setPageMargins(QMarginsF(0, 0, 0, 0));
        pdf.setCreator("PhotoEditorPlus");
        pdf.setTitle(m_title);
        QPainter p;
        if (!p.begin(&pdf)) {
            if (why)
                *why = "Couldn't create the PDF file.";
            return false;
        }
        p.scale(1200 / 25.4, 1200 / 25.4);
        for (int i = 0; i < pages; ++i) {
            if (i)
                pdf.newPage();
            int shown = 0;
            for (const Layer& l : layers(i))
                if (l.visible)
                    shown |= l.part;
            draw(p, i, shown);
        }
        return p.end();
    }, why);
}

} // namespace Craft
