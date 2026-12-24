#include "Portrait.h"

#include "FilterUtil.h"
#include "ai/AiMake.h"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace Portrait {
namespace {

using Filters::util::parallelRows;

constexpr int kLips[] = {61, 146, 91, 181, 84, 17, 314, 405, 321, 375, 291, 409, 270, 269, 267, 0, 37, 39, 40, 185};
constexpr int kMouth[] = {78, 95, 88, 178, 87, 14, 317, 402, 318, 324, 308, 415, 310, 311, 312, 13, 82, 81, 80, 191};
constexpr int kEyes[2][16] = {{33, 7, 163, 144, 145, 153, 154, 155, 133, 173, 157, 158, 159, 160, 161, 246},
                              {362, 382, 381, 380, 374, 373, 390, 249, 263, 466, 388, 387, 386, 385, 384, 398}};
constexpr int kBrows[2][10] = {{70, 63, 105, 66, 107, 55, 65, 52, 53, 46}, {336, 296, 334, 293, 300, 276, 283, 282, 295, 285}};
constexpr int kOval[] = {10, 338, 297, 332, 284, 251, 389, 356, 454, 323, 361, 288, 397, 365, 379, 378, 400, 377, 152, 148, 176, 149, 150, 136, 172, 58, 132, 93, 234, 127, 162, 21, 54, 103, 67, 109};
constexpr int kIris[2] = {468, 473}; // the centre, then four points around it

double dist(const QPointF& a, const QPointF& b) { return std::hypot(a.x() - b.x(), a.y() - b.y()); }

float smooth(float a, float b, float v)
{
    const float t = std::clamp((v - a) / std::max(1e-6f, b - a), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

// A piece of the picture as brightness and two color differences (0..255), and masks of the same size.
struct Plane {
    int w = 0, h = 0;
    std::vector<float> v;
    float& at(int x, int y) { return v[size_t(y) * size_t(w) + size_t(x)]; }
    float at(int x, int y) const { return v[size_t(y) * size_t(w) + size_t(x)]; }
};

Plane plane(int w, int h, float fill = 0) { return {w, h, std::vector<float>(size_t(w) * size_t(h), fill)}; }

void blur(Plane& p, double radius)
{
    // Three running averages, close to a Gaussian.
    const int r = std::max(1, int(std::lround(radius * 0.58)));
    std::vector<float> line;
    std::vector<float> tmp(p.v.size());
    for (int pass = 0; pass < 3; ++pass) {
        parallelRows(p.h, [&](int y) {
            const float* s = p.v.data() + size_t(y) * size_t(p.w);
            float* d = tmp.data() + size_t(y) * size_t(p.w);
            float sum = s[0] * float(r + 1);
            for (int i = 1; i <= r; ++i)
                sum += s[std::min(i, p.w - 1)];
            for (int x = 0; x < p.w; ++x) {
                d[x] = sum / float(2 * r + 1);
                sum += s[std::min(x + r + 1, p.w - 1)] - s[std::max(x - r, 0)];
            }
        });
        std::vector<float> sum(size_t(p.w), 0.f);
        auto row = [&](int y) { return tmp.data() + size_t(std::clamp(y, 0, p.h - 1)) * size_t(p.w); };
        for (int i = -r; i <= r; ++i)
            for (int x = 0; x < p.w; ++x)
                sum[size_t(x)] += row(i)[x];
        for (int y = 0; y < p.h; ++y) {
            float* d = p.v.data() + size_t(y) * size_t(p.w);
            const float *in = row(y + r + 1), *out = row(y - r);
            for (int x = 0; x < p.w; ++x) {
                d[x] = sum[size_t(x)] / float(2 * r + 1);
                sum[size_t(x)] += in[x] - out[x];
            }
        }
    }
}

struct Piece {
    QRect rect;
    Plane y, cb, cr;
};

Piece read(const QImage& img, const QRect& r)
{
    Piece p{r, plane(r.width(), r.height()), plane(r.width(), r.height()), plane(r.width(), r.height())};
    parallelRows(r.height(), [&](int y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y + r.y())) + r.x();
        for (int x = 0; x < r.width(); ++x) {
            const float R = float(qRed(s[x])), G = float(qGreen(s[x])), B = float(qBlue(s[x]));
            p.y.at(x, y) = 0.299f * R + 0.587f * G + 0.114f * B;
            p.cb.at(x, y) = -0.169f * R - 0.331f * G + 0.5f * B;
            p.cr.at(x, y) = 0.5f * R - 0.419f * G - 0.081f * B;
        }
    });
    return p;
}

void write(const Piece& p, const Piece& before, QImage& img)
{
    parallelRows(p.rect.height(), [&](int y) {
        QRgb* s = reinterpret_cast<QRgb*>(img.scanLine(y + p.rect.y())) + p.rect.x();
        for (int x = 0; x < p.rect.width(); ++x) {
            // Only the difference is added: what wasn't touched stays exactly as it was.
            const float Y = p.y.at(x, y) - before.y.at(x, y), cb = p.cb.at(x, y) - before.cb.at(x, y), cr = p.cr.at(x, y) - before.cr.at(x, y);
            if (std::fabs(Y) + std::fabs(cb) + std::fabs(cr) < 0.25f)
                continue;
            auto c = [](float v) { return std::clamp(int(std::lround(v)), 0, 255); };
            s[x] = qRgba(c(float(qRed(s[x])) + Y + 1.402f * cr), c(float(qGreen(s[x])) + Y - 0.344f * cb - 0.714f * cr), c(float(qBlue(s[x])) + Y + 1.772f * cb), qAlpha(s[x]));
        }
    });
}

// Coverage of a shape, softened by `soft` pixels.
Plane shape(const QRect& r, const QPainterPath& path, double soft)
{
    QImage m(r.size(), QImage::Format_Grayscale8);
    m.fill(0);
    {
        QPainter p(&m);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(-r.topLeft());
        p.fillPath(path, Qt::white);
    }
    Plane out = plane(r.width(), r.height());
    for (int y = 0; y < r.height(); ++y) {
        const uchar* s = m.constScanLine(y);
        for (int x = 0; x < r.width(); ++x)
            out.at(x, y) = s[x] / 255.f;
    }
    if (soft >= 0.8)
        blur(out, soft);
    return out;
}

QPainterPath round(const QPolygonF& poly)
{
    QPainterPath p;
    const int n = int(poly.size());
    if (n < 3)
        return p;
    p.moveTo((poly[n - 1] + poly[0]) / 2);
    for (int i = 0; i < n; ++i)
        p.quadTo(poly[i], (poly[i] + poly[(i + 1) % n]) / 2);
    p.closeSubpath();
    return p;
}

// The shape made larger from its middle.
QPolygonF grown(const QPolygonF& poly, double kx, double ky)
{
    const QPointF c = poly.boundingRect().center();
    QPolygonF out;
    for (const QPointF& p : poly)
        out << QPointF(c.x() + (p.x() - c.x()) * kx, c.y() + (p.y() - c.y()) * ky);
    return out;
}

float middle(std::vector<float> v)
{
    if (v.empty())
        return 0;
    std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end());
    return v[v.size() / 2];
}

struct Tone {
    float y = 128, cb = 0, cr = 10;
};

// The skin's own tone: both cheeks.
Tone skinTone(const Piece& p, const Marks& m)
{
    std::vector<float> ys, cbs, crs;
    const int n = std::max(1, int(m.size() * 0.14));
    for (int side = 0; side < 2; ++side) {
        const QPointF at = m.points[size_t(side)] * 0.45 + m.points[size_t(3 + side)] * 0.55 - QPointF(p.rect.topLeft());
        for (int y = int(at.y()) - n; y <= int(at.y()) + n; ++y)
            for (int x = int(at.x()) - n; x <= int(at.x()) + n; ++x)
                if (x >= 0 && y >= 0 && x < p.y.w && y < p.y.h) {
                    ys.push_back(p.y.at(x, y));
                    cbs.push_back(p.cb.at(x, y));
                    crs.push_back(p.cr.at(x, y));
                }
    }
    return ys.empty() ? Tone() : Tone{middle(ys), middle(cbs), middle(crs)};
}

// Where the face's skin is, without eyes, brows, nostrils and mouth.
Plane skinMask(const Piece& p, const Marks& m, const Tone& t)
{
    const double s = m.size();
    Plane mask = shape(p.rect, round(m.oval), s * 0.05);
    QPainterPath out;
    out.setFillRule(Qt::WindingFill);
    for (int i = 0; i < 2; ++i) {
        out.addPath(round(grown(m.eye[size_t(i)], 1.25, 1.9)));
        out.addPath(round(grown(m.brow[size_t(i)], 1.12, 1.5)));
    }
    out.addPath(round(grown(m.lips, 1.1, 1.2)));
    const QPointF nose = m.points[2] + ((m.points[3] + m.points[4]) / 2 - m.points[2]) * 0.3;
    out.addEllipse(nose, s * 0.26, s * 0.1);
    const Plane no = shape(p.rect, out, s * 0.03);
    // Judged on small areas, so that a red spot is still skin.
    Plane cb = p.cb, cr = p.cr, y = p.y;
    blur(cb, s * 0.05);
    blur(cr, s * 0.05);
    blur(y, s * 0.05);
    for (size_t i = 0; i < mask.v.size(); ++i) {
        const float off = std::hypot(cb.v[i] - t.cb, cr.v[i] - t.cr);
        mask.v[i] *= (1 - no.v[i]) * (1 - smooth(16, 32, off)) * smooth(t.y * 0.25f, t.y * 0.5f, y.v[i]);
    }
    return mask;
}

void whiten(Piece& p, const Marks& m, float k)
{
    if (m.mouth.size() < 3)
        return;
    const double s = m.size();
    const Plane where = shape(p.rect, round(m.exact ? m.mouth : grown(m.mouth, 0.95, 0.9)), s * 0.012);
    // Teeth are the bright, pale part of what's between the lips.
    std::vector<float> ys;
    for (size_t i = 0; i < where.v.size(); ++i)
        if (where.v[i] > 0.6f && p.cr.v[i] < 24)
            ys.push_back(p.y.v[i]);
    if (ys.size() < 8)
        return;
    std::sort(ys.begin(), ys.end());
    const float bright = ys[size_t(double(ys.size() - 1) * 0.92)];
    if (bright < 60) // the mouth is shut or dark
        return;
    Plane w = where;
    for (size_t i = 0; i < w.v.size(); ++i)
        w.v[i] *= smooth(bright * 0.42f, bright * 0.68f, p.y.v[i]) * (1 - smooth(16, 30, p.cr.v[i]));
    blur(w, std::max(0.8, s * 0.008));
    for (size_t i = 0; i < w.v.size(); ++i) {
        const float a = std::min(1.f, w.v[i]) * k;
        if (a <= 0.002f)
            continue;
        p.cb.v[i] += (std::max(p.cb.v[i], -2.f) - p.cb.v[i]) * a * 0.85f; // the yellow
        p.cr.v[i] -= (p.cr.v[i] - 2.f) * a * 0.6f;
        p.y.v[i] += (250 - p.y.v[i]) * a * 0.24f * smooth(0, 150, p.y.v[i]);
    }
}

void eyes(Piece& p, const Marks& m, float whites, float iris)
{
    const double s = m.size();
    for (size_t e = 0; e < 2; ++e) {
        if (m.open[e] < 0.13 || m.eye[e].size() < 3)
            continue; // shut
        const QPainterPath lid = round(grown(m.eye[e], m.exact ? 0.98 : 0.86, m.exact ? 0.96 : 0.7));
        const Plane in = shape(p.rect, lid, std::max(0.8, s * 0.01));
        const QPointF c = m.iris[e] - QPointF(p.rect.topLeft());
        const double r = std::max(1.0, m.irisSize);
        const QRect box = QRectF(c.x() - s * 0.4, c.y() - s * 0.3, s * 0.8, s * 0.6).toAlignedRect() & QRect(0, 0, p.y.w, p.y.h);
        float mean = 0;
        int n = 0;
        for (int y = box.top(); y <= box.bottom(); ++y)
            for (int x = box.left(); x <= box.right(); ++x)
                if (const double d = std::hypot(x - c.x(), y - c.y()); d < r * 0.95 && in.at(x, y) > 0.5f) {
                    mean += p.y.at(x, y);
                    ++n;
                }
        mean = n ? mean / float(n) : 60;
        for (int y = box.top(); y <= box.bottom(); ++y)
            for (int x = box.left(); x <= box.right(); ++x) {
                const float i = in.at(x, y);
                if (i <= 0.01f)
                    continue;
                const float d = float(std::hypot(x - c.x(), y - c.y()) / r);
                const float isWhite = i * smooth(1.0f, 1.18f, d), isIris = i * (1 - smooth(0.9f, 1.05f, d));
                float &Y = p.y.at(x, y), &cb = p.cb.at(x, y), &cr = p.cr.at(x, y);
                if (whites > 0 && isWhite > 0) {
                    const float a = isWhite * whites * smooth(30, 90, Y); // lashes stay dark
                    cb += (-cb) * a * 0.55f;
                    cr += (1 - cr) * a * 0.65f; // the red
                    Y += (238 - Y) * a * 0.2f;
                }
                if (iris > 0 && isIris > 0) {
                    // Light gathers in the lower part of the iris; the pupil and the reflections stay as they are.
                    const float a = isIris * iris * smooth(0.28f, 0.45f, d) * (1 - smooth(170, 215, Y));
                    const float low = float(0.75 + 0.45 * std::clamp((y - c.y()) / r, -1.0, 1.0));
                    Y += a * (Y * 0.38f * low + (Y - mean) * 0.45f);
                    cb += cb * a * 0.45f;
                    cr += cr * a * 0.45f;
                }
            }
    }
}

void circles(Piece& p, const Marks& m, const Tone& t, float k)
{
    const double s = m.size();
    const QPointF down = ((m.points[3] + m.points[4]) / 2 - (m.points[0] + m.points[1]) / 2) / std::max(1.0, dist((m.points[3] + m.points[4]) / 2, (m.points[0] + m.points[1]) / 2));
    Plane ly = p.y, lb = p.cb, lr = p.cr;
    blur(ly, s * 0.05);
    blur(lb, s * 0.05);
    blur(lr, s * 0.05);
    for (size_t e = 0; e < 2; ++e) {
        if (m.eye[e].size() < 3)
            continue;
        const QRectF b = m.eye[e].boundingRect();
        const double wide = b.width();
        // Under the eye: a bowl that starts below the lashes and reaches half an eye's width down.
        const QPointF c = QPointF(b.center().x(), b.bottom()) + down * (wide * 0.3);
        QPainterPath bowl;
        bowl.addEllipse(c, wide * 0.56, wide * 0.27);
        bowl = bowl.subtracted(round(grown(m.eye[e], 1.12, 1.45)));
        const Plane w = shape(p.rect, bowl, wide * 0.09);
        // What the skin looks like just below it.
        std::vector<float> ys, cbs, crs;
        const QPointF ref = c + down * (wide * 0.62) - QPointF(p.rect.topLeft());
        const int n = std::max(1, int(wide * 0.16));
        for (int y = int(ref.y()) - n; y <= int(ref.y()) + n; ++y)
            for (int x = int(ref.x()) - n * 2; x <= int(ref.x()) + n * 2; ++x)
                if (x >= 0 && y >= 0 && x < p.y.w && y < p.y.h) {
                    ys.push_back(ly.at(x, y));
                    cbs.push_back(lb.at(x, y));
                    crs.push_back(lr.at(x, y));
                }
        if (ys.empty())
            continue;
        const float wantY = std::min(middle(ys), t.y * 1.12f), wantB = middle(cbs), wantR = middle(crs);
        for (size_t i = 0; i < w.v.size(); ++i) {
            const float a = w.v[i] * k;
            if (a <= 0.002f)
                continue;
            const float lift = std::max(0.f, wantY - ly.v[i]);
            p.y.v[i] += std::min(lift, 60.f) * a * 0.85f;
            const float dark = smooth(0, 14, lift);
            p.cb.v[i] += (wantB - lb.v[i]) * a * 0.7f * dark;
            p.cr.v[i] += (wantR - lr.v[i]) * a * 0.7f * dark;
        }
    }
}

void shine(Piece& p, const Marks& m, const Plane& skin, const Tone& t, float k)
{
    const double s = m.size();
    // The skin's brightness around each spot, measured without the shine itself.
    Plane sum = plane(p.y.w, p.y.h), weight = plane(p.y.w, p.y.h);
    for (size_t i = 0; i < sum.v.size(); ++i) {
        const float w = skin.v[i] * (1 - smooth(t.y * 1.06f, t.y * 1.3f, p.y.v[i])) + 1e-4f;
        sum.v[i] = std::min(p.y.v[i], t.y * 1.1f) * w;
        weight.v[i] = w;
    }
    blur(sum, s * 0.3);
    blur(weight, s * 0.3);
    for (size_t i = 0; i < sum.v.size(); ++i) {
        const float usual = sum.v[i] / weight.v[i];
        const float from = usual * 1.05f + 3, over = p.y.v[i] - from;
        if (over <= 0)
            continue;
        // Shine is paler than skin that is just well lit.
        const float pale = 1 - smooth(0.75f, 1.15f, (std::fabs(p.cb.v[i]) + std::fabs(p.cr.v[i])) / std::max(6.f, std::fabs(t.cb) + std::fabs(t.cr)));
        const float a = std::min(1.f, skin.v[i] * 1.3f) * k * (0.45f + 0.55f * pale) * smooth(0, 10, over);
        p.y.v[i] -= over * 0.85f * a;
        p.cb.v[i] += (t.cb - p.cb.v[i]) * a * 0.8f;
        p.cr.v[i] += (t.cr - p.cr.v[i]) * a * 0.8f;
    }
}

std::vector<Spot> spots(const Piece& p, const Marks& m, const Plane& skin, int strength)
{
    std::vector<Spot> out;
    if (strength <= 0)
        return out;
    const double s = m.size();
    Plane fineY = p.y, fineR = p.cr, wideY = p.y, wideR = p.cr;
    blur(fineY, std::max(0.8, s * 0.012));
    blur(fineR, std::max(0.8, s * 0.012));
    // Around a spot, measured on skin only: the edge of a brow must not make the skin beside it look odd.
    Plane weight = skin;
    for (size_t i = 0; i < weight.v.size(); ++i) {
        weight.v[i] += 1e-4f;
        wideY.v[i] *= weight.v[i];
        wideR.v[i] *= weight.v[i];
    }
    blur(wideY, s * 0.09);
    blur(wideR, s * 0.09);
    blur(weight, s * 0.09);
    const float need = 26.f - 0.2f * float(strength);
    const int w = p.y.w, h = p.y.h;
    std::vector<uchar> odd(size_t(w) * size_t(h), 0);
    for (size_t i = 0; i < odd.size(); ++i) {
        if (skin.v[i] < 0.75f)
            continue;
        const float dark = wideY.v[i] / weight.v[i] - fineY.v[i], red = fineR.v[i] - wideR.v[i] / weight.v[i];
        odd[i] = std::max(dark, 0.f) + 2.2f * std::max(red, 0.f) > need;
    }
    std::vector<int> stack;
    for (int y0 = 0; y0 < h; ++y0)
        for (int x0 = 0; x0 < w; ++x0) {
            if (odd[size_t(y0) * size_t(w) + size_t(x0)] != 1)
                continue;
            stack.assign(1, y0 * w + x0);
            odd[size_t(stack[0])] = 2;
            int minX = x0, maxX = x0, minY = y0, maxY = y0, n = 0;
            while (!stack.empty()) {
                const int i = stack.back(), x = i % w, y = i / w;
                stack.pop_back();
                ++n;
                minX = std::min(minX, x), maxX = std::max(maxX, x), minY = std::min(minY, y), maxY = std::max(maxY, y);
                for (const auto& [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
                    const int u = x + dx, v = y + dy;
                    if (u < 0 || v < 0 || u >= w || v >= h || odd[size_t(v) * size_t(w) + size_t(u)] != 1)
                        continue;
                    odd[size_t(v) * size_t(w) + size_t(u)] = 2;
                    stack.push_back(v * w + u);
                }
            }
            // Round and small: a wrinkle, a hair or the edge of a shadow is none.
            const double bw = maxX - minX + 1, bh = maxY - minY + 1, big = std::max(bw, bh);
            if (big > s * 0.17 || big / std::min(bw, bh) > 2.4 || n < bw * bh * 0.42 || big < std::max(2.0, s * 0.012))
                continue;
            const Spot spot{QPointF((minX + maxX) / 2.0 + p.rect.x(), (minY + maxY) / 2.0 + p.rect.y()), big / 2 + s * 0.018 + 1};
            // At the edge of the face it is a shadow, hair or the background.
            const double room = spot.r * 1.5 + s * 0.06;
            bool inside = true;
            for (int k = 0; k < 8 && inside; ++k)
                inside = m.oval.containsPoint(spot.at + QPointF(std::cos(k * 0.785398), std::sin(k * 0.785398)) * room, Qt::OddEvenFill);
            if (inside)
                out.push_back(spot);
        }
    return out;
}

void heal(Piece& p, const Plane& skin, const std::vector<Spot>& list, double s)
{
    if (list.empty())
        return;
    const int w = p.y.w, h = p.y.h;
    Plane hole = plane(w, h);
    for (const Spot& o : list) {
        const QPointF c = o.at - QPointF(p.rect.topLeft());
        for (int y = std::max(0, int(c.y() - o.r * 1.6)); y <= std::min(h - 1, int(c.y() + o.r * 1.6)); ++y)
            for (int x = std::max(0, int(c.x() - o.r * 1.6)); x <= std::min(w - 1, int(c.x() + o.r * 1.6)); ++x)
                hole.at(x, y) = std::max(hole.at(x, y), 1 - smooth(0.85f, 1.45f, float(std::hypot(x - c.x(), y - c.y()) / o.r)));
    }
    Plane weight = plane(w, h);
    for (size_t i = 0; i < weight.v.size(); ++i)
        weight.v[i] = (hole.v[i] > 0 ? 0.f : skin.v[i]) + 1e-5f;
    Plane area = weight;
    blur(area, s * 0.07);
    for (Plane* c : {&p.y, &p.cb, &p.cr}) {
        Plane flat = *c, grain = *c;
        for (size_t i = 0; i < flat.v.size(); ++i)
            flat.v[i] *= weight.v[i];
        blur(flat, s * 0.07);
        for (size_t i = 0; i < flat.v.size(); ++i)
            flat.v[i] /= area.v[i];
        Plane soft = *c;
        blur(soft, std::max(1.0, s * 0.03));
        for (const Spot& o : list) {
            const QPointF m = o.at - QPointF(p.rect.topLeft());
            // Skin texture from the clean side of the spot that is most like it.
            const int step = int(o.r * 2.9) + 1;
            QPoint from(0, 0);
            float best = 0;
            for (const QPoint& d : {QPoint(step, 0), QPoint(-step, 0), QPoint(0, step), QPoint(0, -step), QPoint(step, step), QPoint(-step, -step), QPoint(step, -step), QPoint(-step, step)}) {
                const int x = int(m.x()) + d.x(), y = int(m.y()) + d.y();
                if (x < 0 || y < 0 || x >= w || y >= h)
                    continue;
                const float good = skin.at(x, y) * (1 - hole.at(x, y));
                if (good > best + 0.02f)
                    best = good, from = d;
            }
            for (int y = std::max(0, int(m.y() - o.r * 1.6)); y <= std::min(h - 1, int(m.y() + o.r * 1.6)); ++y)
                for (int x = std::max(0, int(m.x() - o.r * 1.6)); x <= std::min(w - 1, int(m.x() + o.r * 1.6)); ++x) {
                    const float a = 1 - smooth(0.85f, 1.45f, float(std::hypot(x - m.x(), y - m.y()) / o.r));
                    if (a <= 0)
                        continue;
                    const int u = std::clamp(x + from.x(), 0, w - 1), v = std::clamp(y + from.y(), 0, h - 1);
                    const float fine = best > 0.3f ? std::clamp(grain.at(u, v) - soft.at(u, v), -14.f, 14.f) : 0.f;
                    c->at(x, y) += (flat.at(x, y) + fine - c->at(x, y)) * a;
                }
        }
    }
}

} // namespace

double Marks::size() const { return std::max(4.0, dist(points[0], points[1])); }

QRect Marks::area() const
{
    const double s = size();
    return oval.boundingRect().adjusted(-s * 0.2, -s * 0.2, s * 0.2, s * 0.2).toAlignedRect();
}

Marks fromMesh(const std::vector<QPointF>& mesh, const std::array<QPointF, 5>& points)
{
    if (mesh.size() < 478)
        return fromPoints(points);
    Marks m;
    m.points = points;
    m.exact = true;
    for (int i : kLips)
        m.lips << mesh[size_t(i)];
    for (int i : kMouth)
        m.mouth << mesh[size_t(i)];
    for (int i : kOval)
        m.oval << mesh[size_t(i)];
    for (size_t e = 0; e < 2; ++e) {
        for (int i : kEyes[e])
            m.eye[e] << mesh[size_t(i)];
        for (int i : kBrows[e])
            m.brow[e] << mesh[size_t(i)];
        const size_t c = size_t(kIris[e]);
        m.iris[e] = mesh[c];
        m.points[e] = m.eye[e].boundingRect().center();
        for (size_t k = 1; k < 5; ++k)
            m.irisSize += dist(mesh[c], mesh[c + k]) / 8;
        const auto& p = m.eye[e];
        // Upper and lower lid at three places, against the width.
        m.open[e] = (dist(p[3], p[13]) + dist(p[4], p[12]) + dist(p[5], p[11])) / 3 / std::max(1.0, dist(p[0], p[8]));
    }
    return m;
}

Marks fromPoints(const std::array<QPointF, 5>& pts)
{
    Marks m;
    m.points = pts;
    const double s = m.size();
    const QPointF right = (pts[1] - pts[0]) / s, eyes = (pts[0] + pts[1]) / 2, mouth = (pts[3] + pts[4]) / 2;
    QPointF down = mouth - eyes;
    const double tall = std::max(s * 0.5, std::hypot(down.x(), down.y()));
    down /= std::max(1.0, std::hypot(down.x(), down.y()));
    auto ellipse = [&](const QPointF& c, double rx, double ry, int n = 20) {
        QPolygonF p;
        for (int i = 0; i < n; ++i) {
            const double a = i * 2 * Filters::util::kPi / n;
            p << c + right * (std::cos(a) * rx) + down * (std::sin(a) * ry);
        }
        return p;
    };
    for (size_t e = 0; e < 2; ++e) {
        m.eye[e] = ellipse(pts[e], s * 0.23, s * 0.085);
        m.brow[e] = ellipse(pts[e] - down * (s * 0.3), s * 0.32, s * 0.09);
        m.iris[e] = pts[e];
    }
    m.irisSize = s * 0.09;
    const double half = std::max(4.0, dist(pts[3], pts[4]) / 2);
    m.lips = ellipse(mouth, half * 1.08, half * 0.5);
    m.mouth = ellipse(mouth, half * 0.86, half * 0.3);
    m.oval = ellipse(eyes + down * (tall * 0.42), s * 1.05, tall * 1.32, 36);
    return m;
}

Marks scaled(const Marks& in, double k)
{
    Marks m = in;
    auto all = [k](QPolygonF& p) {
        for (QPointF& q : p)
            q *= k;
    };
    for (size_t e = 0; e < 2; ++e) {
        all(m.eye[e]);
        all(m.brow[e]);
        m.iris[e] *= k;
    }
    all(m.lips);
    all(m.mouth);
    all(m.oval);
    m.irisSize *= k;
    for (QPointF& q : m.points)
        q *= k;
    return m;
}

std::vector<Spot> findSpots(const QImage& picture, const Marks& m, int strength)
{
    const QImage img = picture.convertToFormat(QImage::Format_ARGB32);
    const QRect r = m.area() & img.rect();
    if (r.width() < 12 || r.height() < 12)
        return {};
    const Piece p = read(img, r);
    return spots(p, m, skinMask(p, m, skinTone(p, m)), strength);
}

QImage retouch(const QImage& picture, const Marks& m, const QJsonObject& o, const std::vector<QPointF>& keep)
{
    QImage img = picture.convertToFormat(QImage::Format_ARGB32);
    const QRect r = m.area() & img.rect();
    if (r.width() < 12 || r.height() < 12)
        return picture;
    auto v = [&](const char* key) { return float(std::clamp(o.value(QLatin1String(key)).toDouble(), 0.0, 100.0) / 100.0); };
    Piece p = read(img, r);
    const Piece before = p;
    const Tone t = skinTone(p, m);
    const Plane skin = skinMask(p, m, t);
    if (v("blemishes") > 0) {
        std::vector<Spot> list = spots(p, m, skin, int(v("blemishes") * 100));
        list.erase(std::remove_if(list.begin(), list.end(), [&](const Spot& s) {
            return std::any_of(keep.begin(), keep.end(), [&](const QPointF& k) { return dist(k, s.at) < s.r + m.size() * 0.03; });
        }), list.end());
        heal(p, skin, list, m.size());
    }
    if (v("circles") > 0)
        circles(p, m, t, v("circles"));
    if (v("shine") > 0)
        shine(p, m, skin, t, v("shine"));
    if (v("whites") > 0 || v("iris") > 0)
        eyes(p, m, v("whites"), v("iris"));
    if (v("teeth") > 0)
        whiten(p, m, v("teeth"));
    write(p, before, img);
    if (v("skin") > 0) {
        AiMake::Face f;
        f.points = m.points;
        const QRectF b = m.oval.boundingRect();
        f.box = QRectF(b.left(), b.top() + b.height() * 0.12, b.width(), b.height() * 0.88);
        img = AiMake::smoothSkin(img, {f}, 35, int(v("skin") * 100));
    }
    return img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
}

} // namespace Portrait
