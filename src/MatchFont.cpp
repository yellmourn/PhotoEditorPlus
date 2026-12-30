#include "MatchFont.h"

#include <QFont>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QRawFont>
#include <QSet>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace MatchFont {
namespace {
constexpr int kHeight = 56; // letters are compared at this height

// Where neighbouring letters touch in one font and not in another, whole words still line up when each run of ink
// is compared at its own place, so a word set a little looser or tighter isn't marked down.
struct Run {
    int from, to; // columns [from, to)
};

std::vector<Run> runs(const QImage& g)
{
    std::vector<Run> out;
    bool in = false;
    for (int x = 0; x < g.width(); ++x) {
        bool any = false;
        for (int y = 0; y < g.height() && !any; ++y)
            any = g.constScanLine(y)[x] > 100;
        if (any && !in)
            out.push_back({x, x + 1});
        else if (any)
            out.back().to = x + 1;
        in = any;
    }
    return out;
}

// How much two coverage pictures of the same size agree: shared ink over all ink.
double overlap(const QImage& a, const QImage& b)
{
    double both = 0, any = 0;
    for (int y = 0; y < a.height(); ++y) {
        const uchar *pa = a.constScanLine(y), *pb = b.constScanLine(y);
        for (int x = 0; x < a.width(); ++x) {
            both += std::min(pa[x], pb[x]);
            any += std::max(pa[x], pb[x]);
        }
    }
    return any > 0 ? both / any : 0;
}

QImage scaled(const QImage& g, int w, int h)
{
    return g.scaled(std::max(1, w), h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
}

double compare(const QImage& a, const QImage& b, bool squeezed)
{
    const double ratio = double(std::min(a.width(), b.width())) / std::max(a.width(), b.width());
    const int w = (a.width() + b.width()) / 2;
    double shape = overlap(scaled(a, w, kHeight), scaled(b, w, kHeight));
    const auto ra = runs(a), rb = runs(b);
    if (ra.size() == rb.size() && ra.size() > 1) {
        double sum = 0, total = 0;
        for (size_t i = 0; i < ra.size(); ++i) {
            const int wa = ra[i].to - ra[i].from, wb = rb[i].to - rb[i].from, m = std::max(wa, wb);
            const QImage la = a.copy(ra[i].from, 0, wa, kHeight), lb = b.copy(rb[i].from, 0, wb, kHeight);
            sum += m * overlap(scaled(la, m, kHeight), scaled(lb, m, kHeight)) * std::sqrt(double(std::min(wa, wb)) / m);
            total += m;
        }
        shape = std::max(shape, sum / total);
    }
    return shape * std::pow(ratio, squeezed ? 0.1 : 0.5);
}
} // namespace

QImage ink(const QImage& crop)
{
    if (crop.isNull())
        return {};
    // On white, so see-through areas count as paper.
    QImage flat(crop.size(), QImage::Format_RGB32);
    flat.fill(Qt::white);
    {
        QPainter p(&flat);
        p.drawImage(0, 0, crop);
    }
    // The paper colour is the middle value of the edge pixels; ink is what differs from it.
    std::array<std::vector<int>, 3> edge;
    auto take = [&](int x, int y) {
        const QRgb c = flat.pixel(x, y);
        edge[0].push_back(qRed(c));
        edge[1].push_back(qGreen(c));
        edge[2].push_back(qBlue(c));
    };
    for (int x = 0; x < flat.width(); ++x) {
        take(x, 0);
        take(x, flat.height() - 1);
    }
    for (int y = 0; y < flat.height(); ++y) {
        take(0, y);
        take(flat.width() - 1, y);
    }
    int paper[3];
    for (int i = 0; i < 3; ++i) {
        auto& e = edge[size_t(i)];
        std::nth_element(e.begin(), e.begin() + long(e.size() / 2), e.end());
        paper[i] = e[e.size() / 2];
    }
    QImage out(flat.size(), QImage::Format_Grayscale8);
    std::array<int, 256> hist{};
    for (int y = 0; y < flat.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(flat.constScanLine(y));
        uchar* d = out.scanLine(y);
        for (int x = 0; x < flat.width(); ++x) {
            d[x] = uchar(std::max({std::abs(qRed(s[x]) - paper[0]), std::abs(qGreen(s[x]) - paper[1]), std::abs(qBlue(s[x]) - paper[2])}));
            ++hist[d[x]];
        }
    }
    // Ink strength: near the top of the differences, leaving out stray specks.
    const int total = flat.width() * flat.height();
    int top = 255;
    for (int seen = 0; top > 0 && (seen += hist[size_t(top)]) < std::max(1, total / 200); --top)
        ;
    if (top < 24)
        return {};
    int x0 = out.width(), y0 = out.height(), x1 = -1, y1 = -1;
    for (int y = 0; y < out.height(); ++y) {
        uchar* d = out.scanLine(y);
        for (int x = 0; x < out.width(); ++x) {
            // A little contrast around the halfway point takes out shading and noise.
            d[x] = uchar(std::clamp((double(d[x]) / top - 0.2) / 0.6, 0.0, 1.0) * 255);
            if (d[x] > 100) {
                x0 = std::min(x0, x);
                x1 = std::max(x1, x);
                y0 = std::min(y0, y);
                y1 = std::max(y1, y);
            }
        }
    }
    return x1 < x0 ? QImage() : out.copy(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
}

QVector<Match> find(const QImage& inkImage, const QString& textIn, int count, const std::function<bool(int)>& progress, bool squeezed)
{
    const QString text = textIn.simplified();
    if (inkImage.isNull() || text.isEmpty())
        return {};
    const QImage want = scaled(inkImage, qRound(double(inkImage.width()) * kHeight / inkImage.height()), kHeight);
    const int drawn = std::clamp(inkImage.height(), 12, 160);
    const double wantRatio = double(want.width()) / kHeight;
    QVector<Match> all;
    const QStringList families = QFontDatabase::families();
    for (int i = 0; i < families.size(); ++i) {
        if (progress && !progress(i * 100 / std::max(1, int(families.size()))))
            break;
        const QString& fam = families[i];
        if (QFontDatabase::isPrivateFamily(fam) || !QFontDatabase::isSmoothlyScalable(fam))
            continue;
        for (const QString& style : QFontDatabase::styles(fam)) {
            QFont f = QFontDatabase::font(fam, style, 72);
            f.setPixelSize(100);
            f.setStyleStrategy(QFont::NoFontMerging);
            const QRawFont raw = QRawFont::fromFont(f);
            bool has = raw.isValid();
            for (const QChar c : text)
                has = has && (c.isSpace() || raw.supportsCharacter(c));
            if (!has)
                continue;
            QPainterPath p;
            p.addText(0, 0, f, text);
            const QRectF r = p.boundingRect();
            if (r.height() < 1 || r.width() < 1)
                continue;
            const double ratio = r.width() / r.height();
            if (ratio > wantRatio * (squeezed ? 2.5 : 1.5) || ratio < wantRatio / (squeezed ? 1.8 : 1.5))
                continue; // much wider or narrower: not worth drawing
            // Drawn as large as in the picture and cleaned up the same way, so both are equally soft.
            const double s = drawn / r.height();
            QImage img(int(std::ceil(r.width() * s)) + 4, drawn + 4, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::white);
            QPainter q(&img);
            q.setRenderHint(QPainter::Antialiasing);
            q.translate(2, 2);
            q.scale(s, s);
            q.translate(-r.topLeft());
            q.fillPath(p, Qt::black);
            q.end();
            const QImage got = ink(img);
            if (got.isNull())
                continue;
            all.push_back({fam, style, 100 * compare(want, scaled(got, qRound(double(got.width()) * kHeight / got.height()), kHeight), squeezed)});
        }
    }
    std::stable_sort(all.begin(), all.end(), [](const Match& a, const Match& b) { return a.score > b.score; });
    if (all.size() > count)
        all.resize(count);
    return all;
}

} // namespace MatchFont
