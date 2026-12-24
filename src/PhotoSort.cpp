#include "PhotoSort.h"

#include "FilterUtil.h"

#include <QFileInfo>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace PhotoSort {
namespace {

struct Gray {
    int w = 0, h = 0;
    std::vector<float> v;
    float at(int x, int y) const { return v[size_t(y) * size_t(w) + size_t(x)]; }
};

Gray gray(const QImage& in, const QRect& part)
{
    const QRect r = (part.isNull() ? in.rect() : part) & in.rect();
    const QImage img = in.copy(r).convertToFormat(QImage::Format_Grayscale8);
    Gray g{img.width(), img.height(), {}};
    g.v.resize(size_t(g.w) * size_t(g.h));
    for (int y = 0; y < g.h; ++y) {
        const uchar* s = img.constScanLine(y);
        for (int x = 0; x < g.w; ++x)
            g.v[size_t(y) * size_t(g.w) + size_t(x)] = s[x];
    }
    return g;
}

} // namespace

// Edges are compared with a blurred copy of themselves: blurring changes a crisp edge a lot and a soft one hardly at
// all. That doesn't depend on how much contrast or detail there is.
double sharpness(const QImage& img, const QRect& part)
{
    const Gray g = gray(img, part);
    if (g.w < 16 || g.h < 16)
        return 0;
    constexpr int R = 3;
    Gray b = g;
    std::vector<float> tmp(g.v.size());
    for (int y = 0; y < g.h; ++y)
        for (int x = 0; x < g.w; ++x) {
            float s = 0;
            for (int i = -R; i <= R; ++i)
                s += g.at(std::clamp(x + i, 0, g.w - 1), y);
            tmp[size_t(y) * size_t(g.w) + size_t(x)] = s / (2 * R + 1);
        }
    for (int y = 0; y < g.h; ++y)
        for (int x = 0; x < g.w; ++x) {
            float s = 0;
            for (int i = -R; i <= R; ++i)
                s += tmp[size_t(std::clamp(y + i, 0, g.h - 1)) * size_t(g.w) + size_t(x)];
            b.v[size_t(y) * size_t(g.w) + size_t(x)] = s / (2 * R + 1);
        }
    const int tile = std::clamp(std::min(g.w, g.h) / 12, 12, 64);
    std::vector<double> tiles;
    for (int ty = 0; ty + tile <= g.h; ty += tile)
        for (int tx = 0; tx + tile <= g.w; tx += tile) {
            double fine = 0, coarse = 0, most = 0;
            for (int y = std::max(1, ty); y < std::min(g.h - 1, ty + tile); ++y)
                for (int x = std::max(1, tx); x < std::min(g.w - 1, tx + tile); ++x) {
                    const double fx = g.at(x + 1, y) - g.at(x - 1, y), fy = g.at(x, y + 1) - g.at(x, y - 1);
                    const double e = fx * fx + fy * fy;
                    if (e < 150) // noise and plain areas say nothing
                        continue;
                    const double cx = b.at(x + 1, y) - b.at(x - 1, y), cy = b.at(x, y + 1) - b.at(x, y - 1);
                    fine += e;
                    coarse += cx * cx + cy * cy;
                    most += 1;
                }
            if (most < tile * tile * 0.02)
                continue;
            tiles.push_back(std::sqrt(fine / std::max(1.0, coarse)));
        }
    if (tiles.empty())
        return part.isNull() ? 20 : 10; // fog, or nothing in focus at all
    std::sort(tiles.begin(), tiles.end());
    // Only the sharpest part has to be sharp: a soft background is no fault.
    const double v = tiles[size_t(double(tiles.size() - 1) * 0.85)];
    // 1.0 = no difference (very soft), 3 and more = crisp to the pixel.
    return std::clamp((v - 1.05) / (2.6 - 1.05), 0.0, 1.0) * 100;
}

Shot look(const QString& path, const QImage& img, const QDateTime& taken)
{
    Shot s;
    s.path = path;
    s.taken = taken;
    s.readable = !img.isNull();
    if (!s.readable)
        return s;
    s.size = img.size();
    s.sharp = sharpness(img);
    const QImage small = img.scaled(160, 160, Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
    int dark = 0, burnt = 0;
    for (int y = 0; y < small.height(); ++y) {
        const QRgb* l = reinterpret_cast<const QRgb*>(small.constScanLine(y));
        for (int x = 0; x < small.width(); ++x) {
            dark += std::max({qRed(l[x]), qGreen(l[x]), qBlue(l[x])}) < 14;
            burnt += std::min({qRed(l[x]), qGreen(l[x]), qBlue(l[x])}) > 250;
        }
    }
    const double all = std::max(1, small.width() * small.height());
    s.dark = dark / all;
    s.burnt = burnt / all;
    constexpr int n = 12;
    const QImage tiny = small.scaled(n * 4, n * 4, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).scaled(n, n, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
    for (int y = 0; y < n; ++y) {
        const QRgb* l = reinterpret_cast<const QRgb*>(tiny.constScanLine(y));
        for (int x = 0; x < n; ++x) {
            const float r = float(qRed(l[x])), g = float(qGreen(l[x])), b = float(qBlue(l[x]));
            s.look.push_back(0.3f * r + 0.6f * g + 0.1f * b);
            s.look.push_back((r - g) * 0.8f);
            s.look.push_back((b - g) * 0.8f);
        }
    }
    return s;
}

void addFaces(Shot& s, const QImage& img, const std::vector<Face>& faces)
{
    double largest = 0;
    for (const Face& f : faces)
        largest = std::max(largest, f.box.width());
    double sum = 0;
    int counted = 0;
    for (const Face& f : faces) {
        // People in the background don't count.
        if (f.box.width() < largest * 0.45 || f.box.width() < img.width() * 0.025)
            continue;
        ++s.faces;
        if (f.measured && f.open[0] < 0.15 && f.open[1] < 0.15)
            ++s.shut;
        if (f.box.width() > 40) {
            sum += sharpness(img, f.box.adjusted(-f.box.width() * 0.1, -f.box.height() * 0.1, f.box.width() * 0.1, f.box.height() * 0.1).toRect());
            ++counted;
        }
    }
    if (counted) // faces are soft by nature: skin has few edges
        s.sharp = std::min(100.0, sum / counted * 1.25);
}

void judge(std::vector<Shot>& shots, const Rules& rules)
{
    std::stable_sort(shots.begin(), shots.end(), [](const Shot& a, const Shot& b) {
        if (a.taken != b.taken && a.taken.isValid() && b.taken.isValid())
            return a.taken < b.taken;
        return QString::localeAwareCompare(a.path, b.path) < 0;
    });
    auto apart = [](const Shot& a, const Shot& b) {
        if (a.look.size() != b.look.size() || a.look.empty() || (a.size.width() > a.size.height()) != (b.size.width() > b.size.height()))
            return 1e9;
        // Without the overall brightness: the same scene with another exposure is still the same scene.
        double ma = 0, mb = 0;
        for (size_t i = 0; i < a.look.size(); i += 3)
            ma += a.look[i], mb += b.look[i];
        const double shift = (ma - mb) / double(a.look.size() / 3);
        double sum = 0;
        for (size_t i = 0; i < a.look.size(); ++i) {
            const double d = a.look[i] - b.look[i] - (i % 3 ? 0 : shift);
            sum += d * d;
        }
        return std::sqrt(sum / double(a.look.size()));
    };
    int groups = 0;
    const double near = 4 + rules.alike * 0.26;
    for (size_t i = 0; i < shots.size(); ++i) {
        Shot& s = shots[i];
        s.group = -1;
        s.why.clear();
        s.verdict = 0;
        s.best = false;
        if (rules.similar)
            for (size_t j = i; j-- > 0 && i - j <= 12 && s.group < 0;) {
                const Shot& o = shots[j];
                // A few seconds apart, a little more may have changed.
                const qint64 gap = s.taken.isValid() && o.taken.isValid() ? std::llabs(o.taken.secsTo(s.taken)) : 30;
                const double k = gap <= 4 ? 1.35 : gap <= 60 ? 1.0 : gap <= 900 ? 0.6 : 0.3;
                if (apart(s, o) < near * k)
                    s.group = o.group;
            }
        if (s.group < 0)
            s.group = groups++;
        s.score = s.sharp * 0.75 + 25;
        if (s.readable && s.sharp < rules.blurry) {
            s.why << "Blurry";
            s.score -= 25;
        }
        if (rules.eyes && s.shut) {
            s.why << (s.faces > 1 ? QString("%1 of %2 with closed eyes").arg(s.shut).arg(s.faces) : QString("Eyes closed"));
            s.score -= 15 + 30.0 * s.shut / std::max(1, s.faces);
        }
        if (rules.exposure && s.dark > 0.55) {
            s.why << "Very dark";
            s.score -= 20;
        }
        if (rules.exposure && s.burnt > 0.3) {
            s.why << "Overexposed";
            s.score -= 20;
        }
        if (!s.readable) {
            s.why = QStringList{"Can't be read"};
            s.score = 0;
        }
        s.score = std::clamp(s.score, 0.0, 100.0);
    }
    for (int g = 0; g < groups; ++g) {
        std::vector<Shot*> in;
        for (Shot& s : shots)
            if (s.group == g)
                in.push_back(&s);
        std::stable_sort(in.begin(), in.end(), [](const Shot* a, const Shot* b) { return a->score > b->score; });
        for (size_t i = 0; i < in.size(); ++i) {
            Shot& s = *in[i];
            s.best = i == 0 && in.size() > 1;
            const bool faulty = !s.why.isEmpty();
            if (!s.readable)
                continue;
            if (i < size_t(std::max(1, rules.keep)) && !faulty)
                s.verdict = 1;
            else if (i == 0 && in.size() > 1)
                s.verdict = 0; // the best there is, but not good: the person decides
            else {
                s.verdict = -1;
                if (!faulty)
                    s.why << "A similar one is better";
            }
        }
    }
}

} // namespace PhotoSort
