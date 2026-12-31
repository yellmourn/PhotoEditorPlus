#include "GroupShot.h"

#include "FilterUtil.h"
#include "PhotoSort.h"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <random>

namespace GroupShot {
namespace {

using Filters::util::kPi;
using Filters::util::parallelRows;

double length(const QPointF& p) { return std::hypot(p.x(), p.y()); }

double ramp(double a, double b, double v)
{
    const double t = std::clamp((v - a) / (b - a), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

// ------------------------------------------------------------------ small pictures to compare

struct Patch {
    int w = 0, h = 0;
    std::vector<float> rgb;  // 0..255
    std::vector<char> there; // false = outside the photo
    const float* at(int x, int y) const { return &rgb[(size_t(y) * size_t(w) + size_t(x)) * 3]; }
    bool has(int x, int y) const { return x >= 0 && y >= 0 && x < w && y < h && there[size_t(y) * size_t(w) + size_t(x)]; }
};

// A part of a photo at another size: `toPhoto` leads from the patch's pixels to the photo's.
Patch sample(const QImage& photo, const QTransform& toPhoto, int w, int h)
{
    QImage page(w, h, QImage::Format_ARGB32_Premultiplied);
    page.fill(Qt::transparent);
    const QRect part = toPhoto.mapRect(QRectF(0, 0, w, h)).toAlignedRect().adjusted(-3, -3, 3, 3) & photo.rect();
    if (!part.isEmpty()) {
        const double k = std::min(1.0, 1.0 / std::sqrt(std::max(1e-9, std::fabs(toPhoto.determinant()))));
        QImage src = photo.copy(part);
        if (k < 0.8) // made smaller first, so that nothing is skipped
            src = src.scaled(std::max(1, int(std::lround(part.width() * k))), std::max(1, int(std::lround(part.height() * k))), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        QPainter p(&page);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.setTransform(toPhoto.inverted());
        p.drawImage(QRectF(part), src);
    }
    Patch out{w, h, std::vector<float>(size_t(w) * size_t(h) * 3), std::vector<char>(size_t(w) * size_t(h))};
    for (int y = 0; y < h; ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(page.constScanLine(y));
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * size_t(w) + size_t(x);
            out.there[i] = qAlpha(s[x]) > 250;
            out.rgb[i * 3] = float(qRed(s[x]));
            out.rgb[i * 3 + 1] = float(qGreen(s[x]));
            out.rgb[i * 3 + 2] = float(qBlue(s[x]));
        }
    }
    return out;
}

double turnOf(const QTransform& t) { return std::atan2(t.m12(), t.m11()); }
double sizeOf(const QTransform& t) { return std::sqrt(std::max(1e-9, std::fabs(t.determinant()))); }

// Turned by `angle`, `k` times as large, and `from` ends up at `to`.
QTransform similar(double angle, double k, const QPointF& from, const QPointF& to)
{
    const double c = std::cos(angle) * k, s = std::sin(angle) * k;
    return QTransform(c, s, -s, c, to.x() - c * from.x() + s * from.y(), to.y() - s * from.x() - c * from.y());
}

// The best such movement for pairs of points.
QTransform fit(const std::vector<std::pair<QPointF, QPointF>>& pairs, bool turn = true)
{
    QPointF a, b;
    for (const auto& [p, q] : pairs) {
        a += p;
        b += q;
    }
    a /= double(pairs.size());
    b /= double(pairs.size());
    double re = 0, im = 0, sum = 0;
    for (const auto& [p0, q0] : pairs) {
        const QPointF p = p0 - a, q = q0 - b;
        re += p.x() * q.x() + p.y() * q.y();
        im += p.x() * q.y() - p.y() * q.x();
        sum += p.x() * p.x() + p.y() * p.y();
    }
    if (!turn || sum < 1e-6)
        return QTransform::fromTranslate(b.x() - a.x(), b.y() - a.y());
    return similar(std::atan2(im, re), std::hypot(re, im) / sum, a, b);
}

struct Gray {
    int w = 0, h = 0;
    std::vector<float> v;
    float at(int x, int y) const { return v[size_t(y) * size_t(w) + size_t(x)]; }
};

Gray grayOf(const QImage& img)
{
    Gray g{img.width(), img.height(), std::vector<float>(size_t(img.width()) * size_t(img.height()))};
    for (int y = 0; y < g.h; ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < g.w; ++x)
            g.v[size_t(y) * size_t(g.w) + size_t(x)] = float(qRed(s[x]) * 0.3 + qGreen(s[x]) * 0.59 + qBlue(s[x]) * 0.11);
    }
    return g;
}

// Small squares of `a` looked for in `b`, near where `guess` puts them.
std::vector<std::pair<QPointF, QPointF>> matches(const Gray& a, const Gray& b, const QTransform& guess, int reach)
{
    constexpr int half = 11;
    const int step = std::max(24, a.w / 26);
    std::vector<QPoint> at;
    for (int y = half + 2; y + half + 2 < a.h; y += step)
        for (int x = half + 2; x + half + 2 < a.w; x += step)
            at.push_back({x, y});
    std::vector<std::pair<QPointF, QPointF>> found(at.size(), {{-1, -1}, {}});
    parallelRows(int(at.size()), [&](int n) {
        const QPoint c = at[size_t(n)];
        double mean = 0, var = 0;
        for (int y = -half; y <= half; y += 2)
            for (int x = -half; x <= half; x += 2)
                mean += a.at(c.x() + x, c.y() + y);
        mean /= (half + 1) * (half + 1);
        for (int y = -half; y <= half; y += 2)
            for (int x = -half; x <= half; x += 2)
                var += std::pow(a.at(c.x() + x, c.y() + y) - mean, 2);
        var /= (half + 1) * (half + 1);
        if (var < 60)
            return;
        const QPoint q = guess.map(QPointF(c)).toPoint();
        double best = 0.8;
        QPoint where;
        for (int dy = -reach; dy <= reach; ++dy)
            for (int dx = -reach; dx <= reach; ++dx) {
                const int bx = q.x() + dx, by = q.y() + dy;
                if (bx < half || by < half || bx + half >= b.w || by + half >= b.h)
                    continue;
                double sb = 0, sbb = 0, sab = 0;
                for (int y = -half; y <= half; y += 2)
                    for (int x = -half; x <= half; x += 2) {
                        const double vb = b.at(bx + x, by + y);
                        sb += vb;
                        sbb += vb * vb;
                        sab += vb * (a.at(c.x() + x, c.y() + y) - mean);
                    }
                constexpr double count = (half + 1) * (half + 1);
                const double vb = sbb / count - sb * sb / count / count;
                const double r = sab / count / std::sqrt(std::max(1.0, vb) * var);
                if (r > best) {
                    best = r;
                    where = {bx, by};
                }
            }
        if (best > 0.8)
            found[size_t(n)] = {QPointF(c), QPointF(where)};
    });
    found.erase(std::remove_if(found.begin(), found.end(), [](const auto& f) { return f.first.x() < 0; }), found.end());
    return found;
}

// The movement most pairs agree on. *votes = how many.
QTransform agreed(const std::vector<std::pair<QPointF, QPointF>>& pairs, double close, int* votes)
{
    *votes = 0;
    QTransform best;
    if (pairs.size() < 4)
        return best;
    std::mt19937 rng(7);
    auto near = [&](const QTransform& t) {
        std::vector<std::pair<QPointF, QPointF>> in;
        for (const auto& p : pairs)
            if (length(t.map(p.first) - p.second) < close)
                in.push_back(p);
        return in;
    };
    for (int i = 0; i < 400; ++i) {
        const auto& p = pairs[rng() % pairs.size()];
        const auto& q = pairs[rng() % pairs.size()];
        if (length(p.first - q.first) < 60)
            continue;
        const QTransform t = fit({p, q});
        if (sizeOf(t) < 0.7 || sizeOf(t) > 1.4 || std::fabs(turnOf(t)) > 0.3)
            continue;
        if (const int n = int(near(t).size()); n > *votes) {
            *votes = n;
            best = t;
        }
    }
    for (int i = 0; i < 3 && *votes >= 3; ++i) {
        const auto in = near(best);
        if (in.size() < 3)
            break;
        best = fit(in);
        *votes = int(in.size());
    }
    return best;
}

// The movement of a camera that moved a lot, to within a few pixels: every place and angle, at a very small size.
QTransform roughly(const Gray& a, const Gray& b)
{
    constexpr int cell = 9;
    auto tiny = [](const Gray& g) {
        Gray t{g.w / cell, g.h / cell, {}};
        double mean = 0;
        for (int y = 0; y < t.h; ++y)
            for (int x = 0; x < t.w; ++x) {
                float sum = 0;
                for (int j = 0; j < cell; ++j)
                    for (int i = 0; i < cell; ++i)
                        sum += g.at(x * cell + i, y * cell + j);
                t.v.push_back(sum / (cell * cell));
                mean += double(t.v.back());
            }
        for (float& v : t.v)
            v -= float(mean / double(t.v.size()));
        return t;
    };
    const Gray s = tiny(a), t = tiny(b);
    const int rx = t.w * 2 / 5, ry = t.h * 2 / 5;
    struct Try {
        double off = 1e18;
        QTransform t;
    };
    std::vector<Try> all(9);
    parallelRows(int(all.size()), [&](int n) {
        const double angle = (n - 4) * 0.045;
        const QPointF mid(s.w / 2.0, s.h / 2.0);
        for (int dy = -ry; dy <= ry; ++dy)
            for (int dx = -rx; dx <= rx; ++dx) {
                const QTransform m = similar(angle, 1, mid, QPointF(t.w / 2.0 + dx, t.h / 2.0 + dy));
                double sum = 0;
                int count = 0;
                for (int y = 0; y < s.h; y += 2)
                    for (int x = 0; x < s.w; x += 2) {
                        const int px = int(m.m11() * x + m.m21() * y + m.dx() + 0.5), py = int(m.m12() * x + m.m22() * y + m.dy() + 0.5);
                        if (px < 0 || py < 0 || px >= t.w || py >= t.h)
                            continue;
                        sum += std::min(60.f, std::fabs(s.at(x, y) - t.at(px, py)));
                        ++count;
                    }
                if (count * 4 < s.w * s.h / 3)
                    continue;
                if (const double off = sum / count; off < all[size_t(n)].off)
                    all[size_t(n)] = {off, m};
            }
    });
    const Try best = *std::min_element(all.begin(), all.end(), [](const Try& x, const Try& y) { return x.off < y.off; });
    return QTransform::fromScale(1.0 / cell, 1.0 / cell) * best.t * QTransform::fromScale(cell, cell);
}

// How different two people look, from their colors (0 = the same).
double unlike(const Face& a, const Face& b)
{
    if (a.look.size() != b.look.size() || a.look.empty())
        return 0.5;
    double sum = 0, n = 0;
    for (size_t i = 0; i < a.look.size(); ++i) {
        const double weight = i / 3 == 1 ? 2 : 1; // (skin says more than hair and clothes, where the background shows too)
        sum += weight * std::min(80.f, std::fabs(a.look[i] - b.look[i]));
        n += weight;
    }
    return std::min(1.2, sum / n / 26);
}

// Which faces of two photos belong together. *movement = roughly how the photo moved.
std::vector<std::pair<int, int>> pairUp(const std::vector<Face>& a, const std::vector<Face>& b, double limit, QPointF* movement)
{
    std::vector<std::pair<int, int>> best;
    double bestCost = 1e18;
    auto attempt = [&](const QPointF& shift, double extra) {
        struct Pair {
            double cost;
            int a, b;
        };
        std::vector<Pair> all;
        for (int i = 0; i < int(a.size()); ++i)
            for (int j = 0; j < int(b.size()); ++j) {
                const Face &p = a[size_t(i)], &q = b[size_t(j)];
                const double size = (p.size() + q.size()) / 2;
                const double far = length(p.box.center() + shift - q.box.center()) / size;
                const double cost = 0.55 * far + unlike(p, q) + 1.2 * std::fabs(std::log(p.size() / q.size()));
                if (far < limit && cost < 2.1)
                    all.push_back({cost, i, j});
            }
        std::sort(all.begin(), all.end(), [](const Pair& x, const Pair& y) { return x.cost < y.cost; });
        std::vector<bool> usedA(a.size()), usedB(b.size());
        std::vector<std::pair<int, int>> pairs;
        double cost = extra + 2.1 * double(std::min(a.size(), b.size()));
        for (const Pair& p : all)
            if (!usedA[size_t(p.a)] && !usedB[size_t(p.b)]) {
                usedA[size_t(p.a)] = usedB[size_t(p.b)] = true;
                pairs.push_back({p.a, p.b});
                cost += p.cost - 2.1;
            }
        if (cost < bestCost) {
            bestCost = cost;
            best = pairs;
            *movement = shift;
        }
    };
    attempt({}, 0);
    for (const Face& p : a)
        for (const Face& q : b)
            attempt(q.box.center() - p.box.center(), 0.15);
    return best;
}

} // namespace

// ------------------------------------------------------------------ faces

Face faceOf(const QRectF& box, const std::array<QPointF, 5>& points, const std::vector<QPointF>& mesh)
{
    Face f;
    f.box = box;
    f.marks = mesh.empty() ? Portrait::fromPoints(points) : Portrait::fromMesh(mesh, points);
    f.measured = f.marks.exact;
    const Portrait::Marks& m = f.marks;
    const QPointF across = m.points[1] - m.points[0];
    const double gap = std::max(1.0, length(across));
    const QPointF right = across / gap, down(-right.y(), right.x());
    auto along = [](const QPointF& p, const QPointF& d) { return p.x() * d.x() + p.y() * d.y(); };
    // Looking at the camera, the nose is halfway between the eyes.
    const double nose = along(m.points[2] - m.points[0], right) / gap;
    f.front = 1 - ramp(0.12, 0.6, std::fabs(nose - 0.5));
    if (f.measured) {
        f.open = std::min(m.open[0], m.open[1]);
        // Seen from the side the far eye says little.
        if (std::fabs(nose - 0.5) > 0.3)
            f.open = std::max(m.open[0], m.open[1]);
        // The corners of the mouth: far apart, and higher than the middle of the lips.
        double top = 1e9, bottom = -1e9;
        for (const QPointF& p : m.lips) {
            top = std::min(top, along(p, down));
            bottom = std::max(bottom, along(p, down));
        }
        const double wide = length(m.points[4] - m.points[3]) / gap;
        const double corners = (along(m.points[3], down) + along(m.points[4], down)) / 2;
        f.smile = wide + 0.8 * ((top + bottom) / 2 - corners) / gap;
    }
    return f;
}

Face faceByHand(const QRectF& box)
{
    const auto at = [&](double x, double y) { return QPointF(box.x() + box.width() * x, box.y() + box.height() * y); };
    Face f = faceOf(box, {at(0.3, 0.4), at(0.7, 0.4), at(0.5, 0.6), at(0.34, 0.78), at(0.66, 0.78)}, {});
    QPainterPath p;
    p.addEllipse(box);
    f.byHand = true;
    f.marks.oval = p.toFillPolygon();
    return f;
}

void addLook(Shot& s, Face& f)
{
    const QRectF b(f.box.topLeft() * s.scale, f.box.size() * s.scale);
    f.sharp = PhotoSort::sharpness(s.small, b.toAlignedRect() & s.small.rect());
    f.look.clear();
    // Hair, the middle of the face, and what is worn below.
    for (const QRectF& part : {QRectF(0.15, -0.28, 0.7, 0.24), QRectF(0.25, 0.3, 0.5, 0.45), QRectF(0.0, 1.35, 1.0, 0.5)}) {
        const QRect r = QRectF(b.x() + b.width() * part.x(), b.y() + b.height() * part.y(), b.width() * part.width(), b.height() * part.height()).toAlignedRect() & s.small.rect();
        double sum[3] = {0, 0, 0};
        int n = 0;
        for (int y = r.top(); y <= r.bottom(); ++y)
            for (int x = r.left(); x <= r.right(); ++x, ++n) {
                const QRgb c = s.small.pixel(x, y);
                sum[0] += qRed(c);
                sum[1] += qGreen(c);
                sum[2] += qBlue(c);
            }
        for (double v : sum)
            f.look.push_back(n ? float(v / n) : 128.f);
    }
}

Shot makeShot(const QString& path, const QImage& photo, std::vector<Face> faces)
{
    Shot s;
    s.path = path;
    s.size = photo.size();
    s.scale = std::min(1.0, double(kSmall) / std::max(photo.width(), photo.height()));
    s.small = photo.scaled(std::max(1, int(std::lround(photo.width() * s.scale))), std::max(1, int(std::lround(photo.height() * s.scale))),
                           Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    s.faces = std::move(faces);
    for (Face& f : s.faces)
        addLook(s, f);
    return s;
}

void judge(std::vector<Shot>& shots, const Person& who)
{
    std::vector<Face*> all;
    for (size_t i = 0; i < shots.size() && i < who.face.size(); ++i)
        if (who.face[i] >= 0)
            all.push_back(&shots[i].faces[size_t(who.face[i])]);
    double open = 0, sharp = 0, most = -1e9, least = 1e9;
    for (const Face* f : all) {
        if (f->measured) {
            open = std::max(open, f->open);
            most = std::max(most, f->smile);
            least = std::min(least, f->smile);
        }
        sharp = std::max(sharp, f->sharp);
    }
    // Everybody's eyes are different: what counts is how far they are open compared with the other shots.
    const double wide = std::clamp(open, 0.2, 0.36);
    for (Face* f : all) {
        f->why.clear();
        const double crisp = ramp(0.45, 0.95, f->sharp / std::max(1.0, sharp));
        if (!f->measured) {
            f->score = 28 + 20 * f->front + 17 * crisp;
            if (crisp < 0.3)
                f->why << "Blurry";
            continue;
        }
        const double eyes = ramp(0.4, 0.85, f->open / wide);
        const double smile = most - least > 0.05 ? (f->smile - least) / (most - least) : 0.5;
        f->score = 42 * eyes + 18 * smile * std::min(1.0, (most - least) / 0.25) + 22 * f->front + 18 * crisp;
        if (eyes < 0.3)
            f->why << "Eyes closed";
        if (f->front < 0.35)
            f->why << "Looks away";
        if (crisp < 0.3)
            f->why << "Blurry";
    }
}

// ------------------------------------------------------------------ the same people in every shot

QTransform camera(const Shot& from, const Shot& to)
{
    // Both at the same size, about 900 pixels wide.
    const double side = 900.0 / std::max(to.size.width(), to.size.height());
    auto small = [&](const Shot& s) {
        return s.small.scaled(std::max(1, int(std::lround(s.size.width() * side))), std::max(1, int(std::lround(s.size.height() * side))), Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
            .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    };
    const QImage a = small(from), b = small(to);
    const Gray ga = grayOf(a), gb = grayOf(b);
    // First what the faces say, then the same place, then a search through the whole picture (slow, for cameras that moved a lot).
    QTransform faces, best;
    QPointF moved;
    if (const auto pairs = pairUp(from.faces, to.faces, 1e9, &moved); !pairs.empty()) {
        std::vector<std::pair<QPointF, QPointF>> p;
        for (const auto& [i, j] : pairs)
            p.push_back({from.faces[size_t(i)].box.center() * side, to.faces[size_t(j)].box.center() * side});
        faces = fit(p, p.size() > 2);
    }
    int most = 0;
    size_t looked = 0;
    auto attempt = [&](const QTransform& guess) {
        int votes = 0;
        const auto pairs = matches(ga, gb, guess, 14);
        const QTransform t = agreed(pairs, 2.5, &votes);
        looked = std::max(looked, pairs.size());
        if (votes > most) {
            most = votes;
            best = t;
        }
    };
    attempt({});
    if (!faces.isIdentity())
        attempt(faces);
    if (most < 30 && most < int(looked) / 2)
        attempt(roughly(ga, gb));
    if (most >= 8) {
        int votes = 0;
        const QTransform t = agreed(matches(ga, gb, best, 4), 1.6, &votes);
        if (votes >= 8)
            best = t;
    } else {
        best = faces; // nothing stands still: only the faces tell
    }
    return QTransform::fromScale(side, side) * best * QTransform::fromScale(1 / side, 1 / side);
}

std::vector<Person> people(const std::vector<Shot>& shots)
{
    std::vector<Person> list;
    if (shots.empty())
        return list;
    // The shot with the most faces first: the others are compared with it.
    size_t lead = 0;
    for (size_t i = 1; i < shots.size(); ++i)
        if (shots[i].faces.size() > shots[lead].faces.size())
            lead = i;
    std::vector<size_t> order{lead};
    for (size_t i = 0; i < shots.size(); ++i)
        if (i != lead)
            order.push_back(i);
    std::vector<Face> known; // where they'd be in the lead shot
    for (const size_t i : order) {
        const Shot& s = shots[i];
        std::vector<Face> here = s.faces;
        if (i != lead) {
            const QTransform t = camera(s, shots[lead]);
            for (Face& f : here)
                f.box = t.mapRect(f.box);
        }
        std::vector<int> whose(here.size(), -1);
        QPointF moved;
        for (const auto& [a, b] : pairUp(here, known, 2.6, &moved))
            whose[size_t(a)] = b;
        for (size_t f = 0; f < here.size(); ++f) {
            if (whose[f] < 0) {
                whose[f] = int(known.size());
                known.push_back(here[f]);
                list.push_back({std::vector<int>(shots.size(), -1)});
            }
            list[size_t(whose[f])].face[i] = int(f);
        }
    }
    std::vector<size_t> across(list.size());
    for (size_t i = 0; i < across.size(); ++i)
        across[i] = i;
    std::sort(across.begin(), across.end(), [&](size_t a, size_t b) { return known[a].box.center().x() < known[b].box.center().x(); });
    std::vector<Person> sorted;
    for (const size_t i : across) {
        // Something that looked like a face in just one photo, and not even clearly, is none.
        int in = 0;
        bool sure = false;
        for (size_t k = 0; k < shots.size(); ++k)
            if (const int f = list[i].face[k]; f >= 0) {
                ++in;
                sure |= shots[k].faces[size_t(f)].measured || shots[k].faces[size_t(f)].byHand;
            }
        if (in > 1 || sure)
            sorted.push_back(list[i]);
    }
    return sorted;
}

Face follow(const Shot& in, const Face& face, const Shot& other, const QTransform& toOther)
{
    // The face at about 40 pixels, looked for around the place where it should be.
    const double k = 40 / face.size(), kThere = k / sizeOf(toOther);
    const QPointF should = toOther.map(face.box.center());
    const int w = std::max(8, int(face.box.width() * 1.3 * k)), h = std::max(8, int(face.box.height() * 1.3 * k)), reach = 44;
    const QTransform here = QTransform::fromTranslate(-w / 2.0, -h / 2.0) * QTransform::fromScale(1 / k, 1 / k) *
                            QTransform::fromTranslate(face.box.center().x(), face.box.center().y()) * QTransform::fromScale(in.scale, in.scale);
    const QTransform there = QTransform::fromTranslate(-w / 2.0 - reach, -h / 2.0 - reach) * QTransform::fromScale(1 / kThere, 1 / kThere) *
                             QTransform::fromTranslate(should.x(), should.y()) * QTransform::fromScale(other.scale, other.scale);
    const Patch a = sample(in.small, here, w, h), b = sample(other.small, there, w + 2 * reach, h + 2 * reach);
    double best = 1e18;
    QPoint at;
    for (int dy = 0; dy <= 2 * reach; ++dy)
        for (int dx = 0; dx <= 2 * reach; ++dx) {
            double sum = 0;
            int n = 0, all = 0;
            for (int y = 0; y < h; y += 2)
                for (int x = 0; x < w; x += 2) {
                    ++all;
                    if (!a.has(x, y) || !b.has(x + dx, y + dy))
                        continue;
                    const float *p = a.at(x, y), *q = b.at(x + dx, y + dy);
                    sum += std::min(90.f, std::fabs(p[0] - q[0]) + std::fabs(p[1] - q[1]) + std::fabs(p[2] - q[2]));
                    ++n;
                }
            if (n < all * 0.7)
                continue;
            const double d = sum / n + 6 * std::hypot(dx - reach, dy - reach) / reach;
            if (d < best) {
                best = d;
                at = {dx - reach, dy - reach};
            }
        }
    if (best > 62)
        return {};
    const QPointF c = should + QPointF(at) / kThere;
    const QSizeF s = face.box.size() * sizeOf(toOther);
    return faceByHand(QRectF(c.x() - s.width() / 2, c.y() - s.height() / 2, s.width(), s.height()));
}

// ------------------------------------------------------------------ swapping one face

namespace {

constexpr int kAngles = 256, kRings = 84;

// What a way around the head looks like, and what it costs.
struct Seam {
    std::vector<double> r;   // for each angle, in patch pixels
    double misfit = 1e9;     // how different the photos are along it
    double cost = 1e18;
    std::array<double, 3> gain{{1, 1, 1}};
};

// The faces of both photos inside, the people next to it outside, and in between where the photos look most alike.
Seam findSeam(const Patch& a, const Patch& b, const QImage& inside, const std::vector<char>& outside, const QPointF& c, double face, double area, bool colors)
{
    Seam out;
    const int w = a.w, h = a.h;
    // The farthest it may go: above the hair, and down to the shoulders.
    auto farthest = [&](double t) {
        const double x = std::cos(t), y = std::sin(t);
        const double rx = face * 1.3 * area, ry = face * (y < 0 ? 1.5 : 1.3) * area;
        return 1 / std::sqrt(x * x / rx / rx + y * y / ry / ry);
    };
    const double step = face * 1.6 * std::max(area, 0.9) / kRings;
    std::vector<int> from(kAngles), to(kAngles);
    for (int i = 0; i < kAngles; ++i) {
        const double t = 2 * kPi * i / kAngles, x = std::cos(t), y = std::sin(t);
        int lo = 1, hi = int(farthest(t) / step);
        for (int r = 1; r < kRings; ++r) {
            const int px = int(std::lround(c.x() + x * r * step)), py = int(std::lround(c.y() + y * r * step));
            if (px >= 0 && py >= 0 && px < w && py < h && inside.constScanLine(py)[px] > 100)
                lo = r + 1;
        }
        hi = std::max(hi, lo + 4);
        for (int r = lo; r <= hi; ++r) {
            const int px = int(std::lround(c.x() + x * r * step)), py = int(std::lround(c.y() + y * r * step));
            if (px >= 0 && py >= 0 && px < w && py < h && outside[size_t(py) * size_t(w) + size_t(px)]) {
                hi = r - 1;
                break;
            }
        }
        from[size_t(i)] = std::min(lo, kRings - 2);
        to[size_t(i)] = std::clamp(hi, from[size_t(i)] + 1, kRings - 1);
    }
    // Brightness: what the photos have in common around the face. Twice, the second time without what doesn't fit.
    if (colors) {
        for (int pass = 0; pass < 3; ++pass) {
            double sa[3] = {1, 1, 1}, sb[3] = {1, 1, 1};
            for (int i = 0; i < kAngles; ++i)
                for (int r = from[size_t(i)]; r <= to[size_t(i)]; ++r) {
                    const double t = 2 * kPi * i / kAngles;
                    const int px = int(std::lround(c.x() + std::cos(t) * r * step)), py = int(std::lround(c.y() + std::sin(t) * r * step));
                    if (!a.has(px, py) || !b.has(px, py))
                        continue;
                    const float *p = a.at(px, py), *q = b.at(px, py);
                    double far = 0;
                    bool full = false;
                    for (int k = 0; k < 3; ++k) {
                        far += std::fabs(p[k] - q[k] * out.gain[size_t(k)]);
                        full |= p[k] > 250 || q[k] > 250;
                    }
                    if (full || (pass && far > (pass == 1 ? 60 : 36)))
                        continue;
                    for (int k = 0; k < 3; ++k) {
                        sa[k] += p[k];
                        sb[k] += q[k];
                    }
                }
            for (size_t k = 0; k < 3; ++k)
                out.gain[k] = std::clamp(sa[k] / sb[k], 0.5, 2.0);
        }
    }
    // How different the photos are, place by place. Not just the colors: also the lines.
    std::vector<float> apart(size_t(kAngles) * kRings, 1e6f), price(size_t(kAngles) * kRings, 1e6f);
    auto diff = [&](int px, int py) {
        const float *p = a.at(px, py), *q = b.at(px, py);
        double s = 0;
        for (int k = 0; k < 3; ++k)
            s += std::fabs(p[k] - std::min(255.0, q[k] * out.gain[size_t(k)]));
        return s / 3;
    };
    auto edges = [&](int px, int py) {
        double s = 0;
        for (const auto& [dx, dy] : {std::pair{1, 0}, std::pair{0, 1}}) {
            const float *p0 = a.at(px - dx, py - dy), *p1 = a.at(px + dx, py + dy), *q0 = b.at(px - dx, py - dy), *q1 = b.at(px + dx, py + dy);
            for (int k = 0; k < 3; ++k)
                s += std::fabs((p1[k] - p0[k]) - (q1[k] - q0[k]) * out.gain[size_t(k)]);
        }
        return s / 6;
    };
    for (int i = 0; i < kAngles; ++i)
        for (int r = from[size_t(i)]; r <= to[size_t(i)]; ++r) {
            const double t = 2 * kPi * i / kAngles;
            const int px = int(std::lround(c.x() + std::cos(t) * r * step)), py = int(std::lround(c.y() + std::sin(t) * r * step));
            const size_t at = size_t(i) * kRings + size_t(r);
            if (px < 0 || py < 0 || px >= w || py >= h || !a.has(px, py)) {
                apart[at] = 0; // outside the main photo nobody sees the seam
                price[at] = 0.05f;
                continue;
            }
            if (!b.has(px, py))
                continue; // the other photo ends here
            const bool rim = !a.has(px - 1, py) || !a.has(px + 1, py) || !a.has(px, py - 1) || !a.has(px, py + 1) || !b.has(px - 1, py) || !b.has(px + 1, py) || !b.has(px, py - 1) || !b.has(px, py + 1);
            const double d = diff(px, py) + (rim ? 0 : 0.7 * edges(px, py));
            apart[at] = float(d);
            price[at] = float(0.35 + std::min(d * d / 100, 40.0)) * float(0.5 + 0.5 * r * step / face);
        }
    // The cheapest closed way: twice around, and then once more so that it ends where it started.
    auto walk = [&](int turns, int start, int* end) {
        const int n = kAngles * turns;
        std::vector<float> cost(size_t(kRings), start < 0 ? 0.f : 1e9f);
        if (start >= 0)
            cost[size_t(start)] = 0;
        std::vector<signed char> back(size_t(n) * kRings, 0);
        std::vector<float> next(static_cast<size_t>(kRings));
        for (int i = 0; i < n; ++i) {
            const int a0 = (i + 1) % kAngles;
            for (int r = 0; r < kRings; ++r) {
                float best = 1e18f;
                int from_ = 0;
                for (int d = -3; d <= 3; ++d) {
                    if (r + d < 0 || r + d >= kRings)
                        continue;
                    const float v = cost[size_t(r + d)] + 0.12f * float(d * d);
                    if (v < best) {
                        best = v;
                        from_ = d;
                    }
                }
                const bool in = r >= from[size_t(a0)] && r <= to[size_t(a0)];
                next[size_t(r)] = best + (in ? price[size_t(a0) * kRings + size_t(r)] : 2e5f + 2000.f * float(std::abs(r - from[size_t(a0)])));
                back[size_t(i) * kRings + size_t(r)] = static_cast<signed char>(from_);
            }
            cost.swap(next);
        }
        int r = start >= 0 ? start : int(std::min_element(cost.begin(), cost.end()) - cost.begin());
        *end = r;
        std::vector<int> way(static_cast<size_t>(n));
        out.cost = cost[size_t(r)];
        for (int i = n - 1; i >= 0; --i) {
            way[size_t((i + 1) % n)] = r; // (index = angle, for one turn)
            r += back[size_t(i) * kRings + size_t(r)];
        }
        return way;
    };
    int end = 0;
    const std::vector<int> two = walk(2, -1, &end);
    const std::vector<int> way = walk(1, two[size_t(kAngles)], &end);
    std::vector<float> along;
    for (int i = 0; i < kAngles; ++i)
        along.push_back(std::min(200.f, apart[size_t(i) * kRings + size_t(way[size_t(i)])]));
    std::vector<float> sorted = along;
    std::sort(sorted.begin(), sorted.end());
    double mean = 0;
    for (float v : along)
        mean += v / kAngles;
    out.misfit = 0.5 * mean + 0.5 * sorted[size_t(kAngles * 0.88)];
    out.r.resize(kAngles);
    for (int i = 0; i < kAngles; ++i) {
        double s = 0, n = 0;
        for (int d = -3; d <= 3; ++d) {
            const double g = std::exp(-d * d / 4.0);
            s += g * way[size_t((i + d + kAngles) % kAngles)];
            n += g;
        }
        out.r[size_t(i)] = s / n * step;
    }
    return out;
}

// Fills the gaps of a map from what is known around them, smoothly (weights: 0 = unknown).
void fillIn(std::vector<float>& v, std::vector<float>& weight, int w, int h, int channels)
{
    if (w <= 2 || h <= 2)
        return;
    const int w2 = (w + 1) / 2, h2 = (h + 1) / 2;
    std::vector<float> v2(size_t(w2) * size_t(h2) * size_t(channels), 0.f), n2(size_t(w2) * size_t(h2), 0.f);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * size_t(w) + size_t(x), j = size_t(y / 2) * size_t(w2) + size_t(x / 2);
            n2[j] += weight[i];
            for (int c = 0; c < channels; ++c)
                v2[j * size_t(channels) + size_t(c)] += v[i * size_t(channels) + size_t(c)] * weight[i];
        }
    for (size_t j = 0; j < n2.size(); ++j) {
        if (n2[j] > 1e-6f)
            for (int c = 0; c < channels; ++c)
                v2[j * size_t(channels) + size_t(c)] /= n2[j];
        n2[j] = std::min(1.f, n2[j]);
    }
    fillIn(v2, n2, w2, h2, channels);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * size_t(w) + size_t(x);
            const float k = weight[i];
            if (k >= 1)
                continue;
            const float fx = std::clamp((float(x) + 0.5f) / 2 - 0.5f, 0.f, float(w2 - 1)), fy = std::clamp((float(y) + 0.5f) / 2 - 0.5f, 0.f, float(h2 - 1));
            const int x0 = int(fx), y0 = int(fy), x1 = std::min(x0 + 1, w2 - 1), y1 = std::min(y0 + 1, h2 - 1);
            const float ax = fx - float(x0), ay = fy - float(y0);
            for (int c = 0; c < channels; ++c) {
                auto at = [&](int X, int Y) { return v2[(size_t(Y) * size_t(w2) + size_t(X)) * size_t(channels) + size_t(c)]; };
                const float u = (at(x0, y0) * (1 - ax) + at(x1, y0) * ax) * (1 - ay) + (at(x0, y1) * (1 - ax) + at(x1, y1) * ax) * ay;
                v[i * size_t(channels) + size_t(c)] = v[i * size_t(channels) + size_t(c)] * k + u * (1 - k);
            }
            weight[i] = 1;
        }
}

float cubic(float x)
{
    x = std::fabs(x);
    return x < 1 ? (1.5f * x - 2.5f) * x * x + 1 : x < 2 ? ((-0.5f * x + 2.5f) * x - 4) * x + 2 : 0;
}

// The other photo's pixels moved onto the main photo; crisp (cubic), whole pixels stay as they are.
QImage moved(const QImage& photo, const QTransform& toPhoto, const QRect& r)
{
    QImage out(r.size(), QImage::Format_ARGB32_Premultiplied);
    parallelRows(r.height(), [&](int y) {
        QRgb* d = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < r.width(); ++x) {
            const QPointF q = toPhoto.map(QPointF(r.x() + x + 0.5, r.y() + y + 0.5)) - QPointF(0.5, 0.5);
            const int x0 = int(std::floor(q.x())), y0 = int(std::floor(q.y()));
            float sum[3] = {0, 0, 0};
            const float fx = float(q.x() - x0), fy = float(q.y() - y0);
            float kx[4], ky[4];
            for (int i = 0; i < 4; ++i) {
                kx[i] = cubic(fx - float(i - 1));
                ky[i] = cubic(fy - float(i - 1));
            }
            for (int j = 0; j < 4; ++j) {
                if (ky[j] == 0)
                    continue;
                const QRgb* s = reinterpret_cast<const QRgb*>(photo.constScanLine(std::clamp(y0 + j - 1, 0, photo.height() - 1)));
                for (int i = 0; i < 4; ++i) {
                    if (kx[i] == 0)
                        continue;
                    const QRgb p = s[std::clamp(x0 + i - 1, 0, photo.width() - 1)];
                    const float k = kx[i] * ky[j];
                    sum[0] += k * float(qRed(p));
                    sum[1] += k * float(qGreen(p));
                    sum[2] += k * float(qBlue(p));
                }
            }
            auto b = [](float v) { return std::clamp(int(std::lround(v)), 0, 255); };
            d[x] = qRgb(b(sum[0]), b(sum[1]), b(sum[2]));
        }
    });
    return out;
}

// A soft edge, `sigma` pixels wide.
void soften(QImage& mask, double sigma)
{
    const int w = mask.width(), h = mask.height(), reach = std::max(1, int(std::ceil(sigma * 2.6)));
    std::vector<float> g;
    float sum = 0;
    for (int i = -reach; i <= reach; ++i) {
        g.push_back(float(std::exp(-i * i / (2 * sigma * sigma))));
        sum += g.back();
    }
    for (float& v : g)
        v /= sum;
    std::vector<float> tmp(size_t(w) * size_t(h));
    parallelRows(h, [&](int y) {
        const uchar* s = mask.constScanLine(y);
        for (int x = 0; x < w; ++x) {
            float v = 0;
            for (int i = -reach; i <= reach; ++i)
                v += g[size_t(i + reach)] * float(s[std::clamp(x + i, 0, w - 1)]);
            tmp[size_t(y) * size_t(w) + size_t(x)] = v;
        }
    });
    mask.bits(); // (alone with its pixels before several threads write to them)
    parallelRows(h, [&](int y) {
        uchar* d = mask.scanLine(y);
        for (int x = 0; x < w; ++x) {
            float v = 0;
            for (int i = -reach; i <= reach; ++i)
                v += g[size_t(i + reach)] * tmp[size_t(std::clamp(y + i, 0, h - 1)) * size_t(w) + size_t(x)];
            d[x] = uchar(std::clamp(int(std::lround(v)), 0, 255));
        }
    });
}

// The last few pixels: in finer detail than the seam was found with, both photos are compared along it.
QTransform nudge(const QImage& mainPhoto, const QImage& other, const QTransform& to, const QPolygonF& outline, double face, const std::array<double, 3>& gain)
{
    const double k = std::min(1.0, 360 / face);
    const int reach = std::clamp(int(std::ceil(face * k / 90 * 1.5)), 2, 6);
    const QRectF box = outline.boundingRect().adjusted(-face * 0.1, -face * 0.1, face * 0.1, face * 0.1);
    const int w = int(box.width() * k) + 1, h = int(box.height() * k) + 1, wide = w + 2 * reach, high = h + 2 * reach;
    const QTransform page = QTransform::fromScale(1 / k, 1 / k) * QTransform::fromTranslate(box.x(), box.y());
    const Patch a = sample(mainPhoto, page, w, h);
    const Patch b = sample(other, QTransform::fromTranslate(-reach, -reach) * page * to.inverted(), wide, high);
    const QPointF c = outline.boundingRect().center();
    std::vector<QPoint> along;
    for (const QPointF& p : outline)
        for (const double off : {-0.06, -0.03, 0.0, 0.03, 0.06}) {
            const QPointF d = p - c, q = p + d / std::max(1.0, length(d)) * off * face;
            const QPoint at = ((q - box.topLeft()) * k).toPoint();
            if (a.has(at.x(), at.y()))
                along.push_back(at);
        }
    if (along.size() < 200)
        return {};
    auto apart = [&](int dx, int dy) {
        double sum = 0;
        size_t n = 0;
        for (const QPoint& p : along) {
            const int x = p.x() + reach - dx, y = p.y() + reach - dy;
            if (!b.has(x, y))
                continue;
            const float *u = a.at(p.x(), p.y()), *v = b.at(x, y);
            double s = 0;
            for (int i = 0; i < 3; ++i)
                s += std::fabs(u[i] - v[i] * gain[size_t(i)]);
            sum += std::min(70.0, s);
            ++n;
        }
        return n > along.size() / 2 ? sum / double(n) : 1e9;
    };
    std::vector<double> all;
    const int side = 2 * reach + 1;
    int best = 0;
    for (int dy = -reach; dy <= reach; ++dy)
        for (int dx = -reach; dx <= reach; ++dx) {
            all.push_back(apart(dx, dy) + 0.05 * std::hypot(dx, dy));
            if (all.back() < all[size_t(best)])
                best = int(all.size()) - 1;
        }
    const int bx = best % side, by = best / side;
    if (all[size_t(best)] > all[size_t(reach * side + reach)] * 0.97)
        return {}; // as good as it was
    // Between the pixels, where the difference would be smallest.
    auto between = [&](int step, int at) {
        if (at == 0 || at == side - 1)
            return 0.0;
        const double l = all[size_t(best - step)], m = all[size_t(best)], r = all[size_t(best + step)];
        return l + r - 2 * m > 1e-6 && l < 1e8 && r < 1e8 ? std::clamp((l - r) / (2 * (l + r - 2 * m)), -0.5, 0.5) : 0.0;
    };
    return QTransform::fromTranslate((bx - reach + between(1, bx)) / k, (by - reach + between(side, by)) / k);
}

// The light of the main photo: brightness as a whole, and then what is still different along the seam, spread inwards so
// that no edge is left.
void matchLight(const QImage& below, QImage& img, const QImage& mask, const std::array<double, 3>& gain, double k, bool colors)
{
    if (!colors)
        return;
    const int w = std::max(3, int(std::lround(img.width() * std::min(1.0, k)))), h = std::max(3, int(std::lround(img.height() * std::min(1.0, k))));
    const QImage a = below.scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
    const QImage b = img.scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
    const QImage m = mask.scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
    std::vector<float> d(size_t(w) * size_t(h) * 3, 0.f), known(size_t(w) * size_t(h), 0.f);
    constexpr int R = 4;
    parallelRows(h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            // On the seam (both sides within reach), averaged over a few pixels. What doesn't belong together says nothing.
            int least = 255, most = 0;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int v = m.constScanLine(std::clamp(y + dy, 0, h - 1))[std::clamp(x + dx, 0, w - 1)];
                    least = std::min(least, v);
                    most = std::max(most, v);
                }
            if (most < 100 || least > 155)
                continue;
            float sum[3] = {0, 0, 0}, n = 0;
            for (int dy = -R; dy <= R; ++dy)
                for (int dx = -R; dx <= R; ++dx) {
                    const int px = x + dx, py = y + dy;
                    if (px < 0 || py < 0 || px >= w || py >= h)
                        continue;
                    const QRgb p = reinterpret_cast<const QRgb*>(a.constScanLine(py))[px], q = reinterpret_cast<const QRgb*>(b.constScanLine(py))[px];
                    const float e[3] = {qRed(p) - float(qRed(q) * gain[0]), qGreen(p) - float(qGreen(q) * gain[1]), qBlue(p) - float(qBlue(q) * gain[2])};
                    const float far = (std::fabs(e[0]) + std::fabs(e[1]) + std::fabs(e[2])) / 3;
                    const float g = std::exp(-float(dx * dx + dy * dy) / 8.f - far * far / 500.f);
                    for (int c = 0; c < 3; ++c)
                        sum[c] += g * e[c];
                    n += g;
                }
            const size_t i = size_t(y) * size_t(w) + size_t(x);
            for (size_t c = 0; c < 3; ++c)
                d[i * 3 + c] = n > 1e-4f ? sum[c] / n : 0.f;
            known[i] = std::min(1.f, n / 8);
        }
    });
    fillIn(d, known, w, h, 3);
    img.bits();
    parallelRows(img.height(), [&](int y) {
        QRgb* s = reinterpret_cast<QRgb*>(img.scanLine(y));
        const float fy = std::clamp((float(y) + 0.5f) * float(h) / float(img.height()) - 0.5f, 0.f, float(h - 1));
        const int y0 = int(fy), y1 = std::min(y0 + 1, h - 1);
        const float ay = fy - float(y0);
        for (int x = 0; x < img.width(); ++x) {
            const float fx = std::clamp((float(x) + 0.5f) * float(w) / float(img.width()) - 0.5f, 0.f, float(w - 1));
            const int x0 = int(fx), x1 = std::min(x0 + 1, w - 1);
            const float ax = fx - float(x0);
            int v[3] = {qRed(s[x]), qGreen(s[x]), qBlue(s[x])};
            for (size_t c = 0; c < 3; ++c) {
                auto at = [&](int X, int Y) { return d[(size_t(Y) * size_t(w) + size_t(X)) * 3 + c]; };
                const float add = (at(x0, y0) * (1 - ax) + at(x1, y0) * ax) * (1 - ay) + (at(x0, y1) * (1 - ax) + at(x1, y1) * ax) * ay;
                v[c] = std::clamp(int(std::lround(float(v[c] * gain[c]) + add)), 0, 255);
            }
            s[x] = qRgb(v[0], v[1], v[2]);
        }
    });
}

} // namespace

Swap swap(const QImage& mainPhoto, const Face& inMain, const std::vector<Face>& others, const QImage& other, const Face& inOther,
          const std::vector<Face>& othersThere, const QTransform& toMain, const Options& o)
{
    Swap out;
    // Everything is worked out on a small picture around the head, where the face is about 90 pixels tall.
    const double face = 90, k = face / inMain.size();
    const QPointF centre = inMain.box.center();
    const int side = int(face * 5);
    const QTransform toMainPhoto = QTransform::fromTranslate(-side / 2.0, -side / 2.0) * QTransform::fromScale(1 / k, 1 / k) * QTransform::fromTranslate(centre.x(), centre.y());
    const QTransform fromMainPhoto = toMainPhoto.inverted();
    const Patch a = sample(mainPhoto, toMainPhoto, side, side);
    const QPolygonF ovalMain = fromMainPhoto.map(inMain.marks.oval);

    // Where the other photo's head goes: as the camera saw it, or right onto the old face, or so that the body fits. Which
    // one is best shows in how well the photos meet around the head.
    const double turn = turnOf(toMain), scale = sizeOf(toMain);
    const double byFace = std::clamp(inMain.size() / inOther.size(), 0.5, 2.0);
    std::vector<double> scales{scale};
    if (std::fabs(std::log(byFace / scale)) > 0.05)
        scales.push_back(std::sqrt(byFace * scale));
    if (std::fabs(std::log(byFace / scale)) > 0.15)
        scales.push_back(byFace);
    const QPointF there = inOther.box.center();
    auto eyes = [](const Face& f) { return (f.marks.points[0] + f.marks.points[1]) / 2; };
    Seam best;
    QTransform bestTo; // other photo -> main photo
    for (const double s : scales) {
        // Pixels around the head, compared in many places. The body below counts most, the faces don't.
        const QTransform start = similar(turn, s, there, centre);
        const int reach = int(face * 0.9), wide = side + 2 * reach;
        const QTransform patchToOther = QTransform::fromTranslate(-reach, -reach) * toMainPhoto * start.inverted();
        const Patch b = sample(other, patchToOther, wide, wide);
        struct Point {
            int x, y;
            float weight;
        };
        std::vector<Point> body, around;
        for (int y = 0; y < side; y += 3)
            for (int x = 0; x < side; x += 3) {
                const double dx = (x - side / 2.0) / face, dy = (y - side / 2.0) / face;
                if (!a.has(x, y))
                    continue;
                if (dy > 0.55 && dy < 1.5 && std::fabs(dx) < 1.0)
                    body.push_back({x, y, 1});
                if (std::hypot(dx, dy) < 1.7 && (std::fabs(dx) > 0.55 || dy < -0.75 || dy > 0.65))
                    around.push_back({x, y, 1});
            }
        auto apart = [&](const std::vector<Point>& pts, const QPoint& d) {
            double sum = 0;
            size_t n = 0;
            for (const Point& p : pts) {
                const int x = p.x + reach - d.x(), y = p.y + reach - d.y();
                if (!b.has(x, y))
                    continue;
                const float *u = a.at(p.x, p.y), *v = b.at(x, y);
                sum += std::min(120.f, std::fabs(u[0] - v[0]) + std::fabs(u[1] - v[1]) + std::fabs(u[2] - v[2]));
                ++n;
            }
            return n > pts.size() / 2 ? sum / double(n) : 1e9;
        };
        auto settle = [&](const std::vector<Point>& pts, const QPoint& from, int far) {
            QPoint at = from;
            for (int st = far > 8 ? 3 : 1; st >= 1; st -= 2) {
                double least = 1e18;
                const QPoint mid = at;
                const int span = st == 3 ? far : std::min(far, 3);
                for (int y = -span; y <= span; y += st)
                    for (int x = -span; x <= span; x += st) {
                        const QPoint d = mid + QPoint(x, y);
                        if (std::abs(d.x()) >= reach || std::abs(d.y()) >= reach)
                            continue;
                        const double v = apart(pts, d) + 0.25 * std::hypot(x, y) / face * 10;
                        if (v < least) {
                            least = v;
                            at = d;
                        }
                    }
            }
            return at;
        };
        // (shifts in patch pixels, on top of `start`)
        const auto held = [&](const QPointF& p) { return QPoint(std::clamp(int(std::lround(p.x())), 1 - reach, reach - 1), std::clamp(int(std::lround(p.y())), 1 - reach, reach - 1)); };
        const QPoint seen = held((toMain.map(there) - centre) * k);
        const QPoint onEyes = held((eyes(inMain) - start.map(eyes(inOther))) * k);
        std::vector<QPoint> tries{settle(around, seen, 4), settle(body, onEyes, int(face * 0.45)), settle(around, onEyes, 6), onEyes, settle(body, seen, int(face * 0.3))};
        for (size_t i = 0; i < tries.size(); ++i) {
            if (std::find(tries.begin(), tries.begin() + long(i), tries[i]) != tries.begin() + long(i))
                continue;
            const QPoint d = tries[i];
            const QTransform to = start * QTransform::fromTranslate(d.x() / k, d.y() / k);
            Patch m{side, side, std::vector<float>(a.rgb.size()), std::vector<char>(a.there.size())};
            for (int y = 0; y < side; ++y)
                for (int x = 0; x < side; ++x) {
                    const int bx = x + reach - d.x(), by = y + reach - d.y();
                    if (!b.has(bx, by))
                        continue;
                    const size_t j = size_t(y) * size_t(side) + size_t(x);
                    m.there[j] = 1;
                    std::copy_n(b.at(bx, by), 3, &m.rgb[j * 3]);
                }
            // Both faces have to be inside, or parts of the old one stay.
            QImage inside(side, side, QImage::Format_Grayscale8);
            inside.fill(0);
            const QPolygonF ovalThere = (to * fromMainPhoto).map(inOther.marks.oval);
            {
                QPainter p(&inside);
                p.setRenderHint(QPainter::Antialiasing);
                p.setBrush(Qt::white);
                p.setPen(QPen(Qt::white, face * (o.area < 1 ? 0.08 : 0.16), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                p.drawPolygon(ovalMain);
                p.drawPolygon(ovalThere);
            }
            const QPointF c = (ovalMain.boundingRect() | ovalThere.boundingRect()).center();
            // The people next to it: their faces, and what is closer to them.
            std::vector<char> outside(size_t(side) * size_t(side), 0);
            auto keepOut = [&](const std::vector<Face>& list, const QTransform& t, double large) {
                for (const Face& f : list) {
                    const QRectF r = t.mapRect(f.box);
                    if (!r.adjusted(-face, -face, face, face).intersects(QRectF(0, 0, side, side)))
                        continue;
                    const double size = std::max(r.width(), r.height());
                    for (int y = 0; y < side; ++y)
                        for (int x = 0; x < side; ++x) {
                            const double u = length(QPointF(x, y) - r.center()) / size;
                            if (u < large || (u < 1.2 && u < length(QPointF(x, y) - c) / face))
                                outside[size_t(y) * size_t(side) + size_t(x)] = 1;
                        }
                }
            };
            keepOut(others, fromMainPhoto, 0.62);
            keepOut(othersThere, to * fromMainPhoto, 0.55);
            // Where the other photo ends there is nothing to take.
            bool cut = false;
            for (int y = 0; y < side && !cut; ++y)
                for (int x = 0; x < side; ++x)
                    if (a.has(x, y) && !m.has(x, y)) {
                        outside[size_t(y) * size_t(side) + size_t(x)] = 1;
                        cut |= inside.constScanLine(y)[x] > 200;
                    }
            if (cut)
                continue;
            Seam found = findSeam(a, m, inside, outside, c, face, o.area, o.colors);
            // Moving the head away from where it was is a last resort.
            found.cost += 6 * length(ovalMain.boundingRect().center() - ovalThere.boundingRect().center()) / face;
            if (found.cost < best.cost) {
                best = found;
                bestTo = to;
                best.r.push_back(c.x());
                best.r.push_back(c.y());
            }
        }
    }
    if (best.r.empty() || best.misfit > 190) {
        out.error = "This face doesn't fit: it is cut off at the edge of the photo.";
        return out;
    }
    out.misfit = best.misfit;

    // The outline in the photo, and everything in full size.
    const QPointF c(best.r[kAngles], best.r[kAngles + 1]);
    QPolygonF outline;
    for (int i = 0; i < kAngles; ++i)
        outline << c + QPointF(std::cos(2 * kPi * i / kAngles), std::sin(2 * kPi * i / kAngles)) * best.r[size_t(i)];
    outline = toMainPhoto.map(outline);
    bestTo = bestTo * nudge(mainPhoto, other, bestTo, outline, inMain.size(), best.gain);
    const double soft = std::max(0.8, inMain.size() * 0.018);
    const int pad = int(soft * 4) + 2;
    const QRect r = outline.boundingRect().toAlignedRect().adjusted(-pad, -pad, pad, pad) & mainPhoto.rect();
    if (r.isEmpty()) {
        out.error = "This face is outside of the photo.";
        return out;
    }
    QImage mask(r.size(), QImage::Format_Grayscale8);
    mask.fill(0);
    {
        QPainterPath path;
        path.addPolygon(outline);
        path.closeSubpath();
        QPainter p(&mask);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(-r.topLeft());
        p.fillPath(path, Qt::white);
    }
    soften(mask, soft);
    out.at = r.topLeft();
    out.mask = mask;
    out.image = moved(other, bestTo.inverted(), r);
    matchLight(mainPhoto.copy(r).convertToFormat(QImage::Format_ARGB32_Premultiplied), out.image, mask, best.gain, k, o.colors);
    return out;
}

void put(QImage& photo, const Swap& s)
{
    if (s.image.isNull())
        return;
    photo.bits(); // (alone with its pixels before several threads write to them)
    parallelRows(s.image.height(), [&](int y) {
        const int py = y + s.at.y();
        if (py < 0 || py >= photo.height())
            return;
        QRgb* d = reinterpret_cast<QRgb*>(photo.scanLine(py));
        const QRgb* p = reinterpret_cast<const QRgb*>(s.image.constScanLine(y));
        const uchar* m = s.mask.constScanLine(y);
        for (int x = 0; x < s.image.width(); ++x) {
            const int px = x + s.at.x(), a = m[x];
            if (!a || px < 0 || px >= photo.width())
                continue;
            auto mix = [&](int u, int v) { return (u * (255 - a) + v * a + 127) / 255; };
            d[px] = qRgba(mix(qRed(d[px]), qRed(p[x])), mix(qGreen(d[px]), qGreen(p[x])), mix(qBlue(d[px]), qBlue(p[x])), mix(qAlpha(d[px]), 255));
        }
    });
}

} // namespace GroupShot
