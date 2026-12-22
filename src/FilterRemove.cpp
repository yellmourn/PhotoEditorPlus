// Batch J filters: Remove Wires and Power Lines (finds thin long lines and fills them from around)
// and Relight (a movable light that reshapes the light on a photo using its own shading as relief).
#include "FilterUtil.h"
#include "ContentAware.h"
#include "WireRemoval.h"

#include <QPointF>

#include <algorithm>
#include <cmath>
#include <deque>

namespace Filters {

using namespace util;

namespace {

Param Col(const QString& key, const QString& label, QRgb def)
{
    Param p;
    p.key = key;
    p.label = label;
    p.type = Param::Color;
    p.def = double(def);
    return p;
}

// Running max (or min) over a window of 2r+1 along rows (vertical = false) or columns, in place.
void runningExtreme(std::vector<float>& v, int w, int h, int r, bool vertical, bool takeMax)
{
    const int n = vertical ? h : w, lines = vertical ? w : h;
    parallelRows(lines, [&](int line) {
        std::vector<float> src(static_cast<size_t>(n)), out(static_cast<size_t>(n));
        auto at = [&](int i) -> float& {
            return vertical ? v[size_t(i) * size_t(w) + size_t(line)] : v[size_t(line) * size_t(w) + size_t(i)];
        };
        for (int i = 0; i < n; ++i)
            src[size_t(i)] = at(i);
        std::deque<int> q;
        for (int i = 0, added = 0; i < n; ++i) {
            for (; added < n && added <= i + r; ++added) {
                while (!q.empty() && (takeMax ? src[size_t(q.back())] <= src[size_t(added)]
                                              : src[size_t(q.back())] >= src[size_t(added)]))
                    q.pop_back();
                q.push_back(added);
            }
            while (q.front() < i - r)
                q.pop_front();
            out[size_t(i)] = src[size_t(q.front())];
        }
        for (int i = 0; i < n; ++i)
            at(i) = out[size_t(i)];
    });
}

void extreme2D(std::vector<float>& v, int w, int h, int r, bool takeMax)
{
    runningExtreme(v, w, h, r, false, takeMax);
    runningExtreme(v, w, h, r, true, takeMax);
}

// Fills pixels where weight == 0 from the pixels around them (push-pull pyramid). f is premultiplied.
void pushPullFill(FImg& f, const std::vector<float>& known)
{
    struct Level {
        int w, h;
        std::vector<float> c; // premultiplied rgba * weight
        std::vector<float> wt;
    };
    std::vector<Level> lv;
    Level base{f.w, f.h, f.d, known};
    for (size_t i = 0; i < known.size(); ++i)
        for (int k = 0; k < 4; ++k)
            base.c[i * 4 + size_t(k)] *= known[i];
    lv.push_back(std::move(base));
    while (lv.back().w > 1 || lv.back().h > 1) {
        const Level& a = lv.back();
        Level b{std::max(1, (a.w + 1) / 2), std::max(1, (a.h + 1) / 2), {}, {}};
        b.c.assign(size_t(b.w) * size_t(b.h) * 4, 0.f);
        b.wt.assign(size_t(b.w) * size_t(b.h), 0.f);
        for (int y = 0; y < a.h; ++y)
            for (int x = 0; x < a.w; ++x) {
                const size_t s = size_t(y) * size_t(a.w) + size_t(x), d = size_t(y / 2) * size_t(b.w) + size_t(x / 2);
                b.wt[d] += a.wt[s];
                for (int k = 0; k < 4; ++k)
                    b.c[d * 4 + size_t(k)] += a.c[s * 4 + size_t(k)];
            }
        // Normalise so a full cell counts as weight 1.
        for (size_t i = 0; i < b.wt.size(); ++i) {
            const float wsum = b.wt[i];
            if (wsum > 0) {
                const float k = std::min(1.f, wsum) / wsum;
                for (int c = 0; c < 4; ++c)
                    b.c[i * 4 + size_t(c)] *= k;
                b.wt[i] = std::min(1.f, wsum);
            }
        }
        lv.push_back(std::move(b));
    }
    // Pull: fill the missing part of each level from the (bilinear) coarser one.
    for (int li = int(lv.size()) - 2; li >= 0; --li) {
        Level& a = lv[size_t(li)];
        const Level& b = lv[size_t(li + 1)];
        for (int y = 0; y < a.h; ++y)
            for (int x = 0; x < a.w; ++x) {
                const size_t s = size_t(y) * size_t(a.w) + size_t(x);
                const float wa = a.wt[s];
                if (wa >= 1.f)
                    continue;
                const float fx = std::clamp((x + 0.5f) / 2.f - 0.5f, 0.f, float(b.w - 1));
                const float fy = std::clamp((y + 0.5f) / 2.f - 0.5f, 0.f, float(b.h - 1));
                const int x0 = int(fx), y0 = int(fy), x1 = std::min(b.w - 1, x0 + 1), y1 = std::min(b.h - 1, y0 + 1);
                const float tx = fx - x0, ty = fy - y0;
                float col[4];
                float wb = 0;
                const size_t i00 = size_t(y0) * size_t(b.w) + size_t(x0), i10 = size_t(y0) * size_t(b.w) + size_t(x1);
                const size_t i01 = size_t(y1) * size_t(b.w) + size_t(x0), i11 = size_t(y1) * size_t(b.w) + size_t(x1);
                const float w00 = (1 - tx) * (1 - ty), w10 = tx * (1 - ty), w01 = (1 - tx) * ty, w11 = tx * ty;
                wb = b.wt[i00] * w00 + b.wt[i10] * w10 + b.wt[i01] * w01 + b.wt[i11] * w11;
                for (int k = 0; k < 4; ++k)
                    col[k] = b.c[i00 * 4 + size_t(k)] * w00 + b.c[i10 * 4 + size_t(k)] * w10
                             + b.c[i01 * 4 + size_t(k)] * w01 + b.c[i11 * 4 + size_t(k)] * w11;
                if (wb <= 0)
                    continue;
                const float need = 1.f - wa;
                for (int k = 0; k < 4; ++k)
                    a.c[s * 4 + size_t(k)] += col[k] / wb * need;
                a.wt[s] = 1.f;
            }
    }
    const Level& top = lv.front();
    for (size_t i = 0; i < known.size(); ++i) {
        if (known[i] >= 1.f)
            continue;
        const float wt = std::max(top.wt[i], 1e-6f);
        for (int k = 0; k < 4; ++k)
            f.d[i * 4 + size_t(k)] = top.c[i * 4 + size_t(k)] / wt;
    }
}

struct WireFind {
    std::vector<float> mask; // 1 = wire
    std::vector<float> busy; // how busy the picture is around each pixel without the wires (blurred)
    std::vector<float> texture; // fine detail around each pixel, leaving out the line pixels
};

// Follows a found wire beyond its ends, across busy parts of the picture where it breaks up:
// fits a gentle curve (wires sag) to the piece and walks along it while there is still a weaker line.
void followWire(const std::vector<int>& members, int w, int h, const std::vector<float>& resp, float thr, int thickness,
                std::vector<float>& mask)
{
    if (members.size() < 8)
        return;
    double mx = 0, my = 0;
    for (int i : members) {
        mx += i % w;
        my += i / w;
    }
    mx /= members.size();
    my /= members.size();
    double sxx = 0, sxy = 0, syy = 0;
    for (int i : members) {
        const double dx = i % w - mx, dy = i / w - my;
        sxx += dx * dx;
        sxy += dx * dy;
        syy += dy * dy;
    }
    const double ang = 0.5 * std::atan2(2 * sxy, sxx - syy);
    const double ux = std::cos(ang), uy = std::sin(ang), vx = -uy, vy = ux;
    // Least squares s = a + b t + c t^2 (t along the wire, s across it).
    double S[5] = {0, 0, 0, 0, 0}, R[3] = {0, 0, 0};
    double tmin = 1e30, tmax = -1e30;
    for (int i : members) {
        const double dx = i % w - mx, dy = i / w - my;
        const double t = dx * ux + dy * uy, sv = dx * vx + dy * vy;
        tmin = std::min(tmin, t);
        tmax = std::max(tmax, t);
        double tp = 1;
        for (int k = 0; k < 5; ++k) {
            S[k] += tp;
            if (k < 3)
                R[k] += sv * tp;
            tp *= t;
        }
    }
    // Solve the 3x3 normal equations (Cramer's rule).
    const double A[3][3] = {{S[0], S[1], S[2]}, {S[1], S[2], S[3]}, {S[2], S[3], S[4]}};
    auto det3 = [](const double m[3][3]) {
        return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
            + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    };
    const double D = det3(A);
    double coef[3] = {0, 0, 0};
    if (std::abs(D) > 1e-9) {
        for (int c = 0; c < 3; ++c) {
            double M[3][3];
            for (int r = 0; r < 3; ++r)
                for (int k = 0; k < 3; ++k)
                    M[r][k] = k == c ? R[r] : A[r][k];
            coef[c] = det3(M) / D;
        }
    }
    // Keep the bend modest: far outside the piece a strong curve would wander off.
    const double span = std::max(1.0, tmax - tmin);
    coef[2] = std::clamp(coef[2], -2.0 / span, 2.0 / span);
    const int half = std::max(1, thickness / 2 + 2), search = thickness + 2;
    const int maxGap = std::max(40, thickness * 16);
    const float low = thr * 0.45f;
    for (int dir = -1; dir <= 1; dir += 2) {
        double t = dir < 0 ? tmin : tmax;
        double drift = 0; // follows the real wire when it leaves the fitted curve a little
        int gap = 0;
        std::vector<QPointF> pending;
        while (gap <= maxGap) {
            t += dir;
            const double sv = coef[0] + coef[1] * t + coef[2] * t * t + drift;
            const double cx = mx + t * ux + sv * vx, cy = my + t * uy + sv * vy;
            if (cx < -search || cy < -search || cx >= w + search || cy >= h + search)
                break;
            // Strongest line response across the path.
            int best = 0;
            float bestV = low;
            for (int o = -search; o <= search; ++o) {
                const int x = int(std::lround(cx + o * vx)), y = int(std::lround(cy + o * vy));
                if (x < 0 || y < 0 || x >= w || y >= h)
                    continue;
                const float r = resp[size_t(y) * size_t(w) + size_t(x)];
                if (r > bestV || (r == bestV && std::abs(o) < std::abs(best))) {
                    bestV = r;
                    best = o;
                }
            }
            if (bestV <= low) {
                ++gap;
                pending.push_back(QPointF(cx, cy)); // marked too if the wire shows up again further on
                continue;
            }
            // The wire was hidden for a stretch (it crossed something just as dark): fill that part too.
            for (const QPointF& g : pending)
                for (int o = -half; o <= half; ++o) {
                    const int x = int(std::lround(g.x() + o * vx)), y = int(std::lround(g.y() + o * vy));
                    if (x >= 0 && y >= 0 && x < w && y < h)
                        mask[size_t(y) * size_t(w) + size_t(x)] = 1.f;
                }
            pending.clear();
            gap = 0;
            drift = std::clamp(drift + best * 0.5, -double(search * 3), double(search * 3));
            for (int o = best - half; o <= best + half; ++o) {
                const int x = int(std::lround(cx + o * vx)), y = int(std::lround(cy + o * vy));
                if (x >= 0 && y >= 0 && x < w && y < h)
                    mask[size_t(y) * size_t(w) + size_t(x)] = 1.f;
            }
        }
    }
}

// Finds thin, long lines. region (optional, w*h): only look where it is non-zero (the wire brush).
WireFind findWires(const FImg& f, int thickness, int minLength, double sensitivity, int color, bool smoothOnly, bool follow,
                   const std::vector<uchar>* region = nullptr)
{
    const int w = f.w, h = f.h;
    std::vector<float> lum(size_t(w) * size_t(h));
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float* p = f.px(x, y);
            lum[size_t(y) * size_t(w) + size_t(x)] = lumf(p[0], p[1], p[2]);
        }
    const int r = std::max(1, thickness);
    std::vector<float> resp(lum.size(), 0.f), background;
    // Dark wires: closing (max then min) minus the picture. Light wires: picture minus opening.
    if (color != 1) {
        std::vector<float> cl = lum;
        extreme2D(cl, w, h, r, true);
        extreme2D(cl, w, h, r, false);
        for (size_t i = 0; i < lum.size(); ++i)
            resp[i] = std::max(resp[i], cl[i] - lum[i]);
        background = cl;
    }
    if (color != 0) {
        std::vector<float> op = lum;
        extreme2D(op, w, h, r, false);
        extreme2D(op, w, h, r, true);
        for (size_t i = 0; i < lum.size(); ++i)
            resp[i] = std::max(resp[i], lum[i] - op[i]);
        if (background.empty())
            background = op;
    }
    if (region)
        for (size_t i = 0; i < resp.size(); ++i)
            if (!(*region)[i])
                resp[i] = 0.f;
    const float thr = float(0.30 - 0.28 * std::clamp(sensitivity / 100.0, 0.0, 1.0));
    std::vector<uchar> on(lum.size(), 0);
    for (size_t i = 0; i < lum.size(); ++i)
        on[i] = resp[i] > thr ? 1 : 0;
    WireFind out;
    // How busy the picture is around each pixel without the wires.
    std::vector<float>& busy = out.busy;
    busy.assign(lum.size(), 0.f);
    for (int y = 1; y + 1 < h; ++y)
        for (int x = 1; x + 1 < w; ++x) {
            const size_t i = size_t(y) * size_t(w) + size_t(x);
            busy[i] = std::abs(background[i + 1] - background[i - 1]) + std::abs(background[i + size_t(w)] - background[i - size_t(w)]);
        }
    {
        FImg b{w, h, {}};
        b.d.resize(lum.size() * 4);
        for (size_t i = 0; i < lum.size(); ++i)
            b.d[i * 4] = b.d[i * 4 + 1] = b.d[i * 4 + 2] = b.d[i * 4 + 3] = busy[i];
        boxBlurF(b, std::max(4, r * 3), 2);
        for (size_t i = 0; i < lum.size(); ++i)
            busy[i] = b.d[i * 4];
    }
    {
        // Fine detail (leaves, grass, brick) around each pixel, not counting the line itself.
        FImg t{w, h, {}};
        t.d.assign(lum.size() * 4, 0.f);
        for (int y = 1; y + 1 < h; ++y)
            for (int x = 1; x + 1 < w; ++x) {
                const size_t i = size_t(y) * size_t(w) + size_t(x);
                if (on[i] || on[i - 1] || on[i + 1] || on[i - size_t(w)] || on[i + size_t(w)])
                    continue;
                t.d[i * 4] = std::abs(lum[i + 1] - lum[i - 1]) + std::abs(lum[i + size_t(w)] - lum[i - size_t(w)]);
                t.d[i * 4 + 1] = 1.f;
            }
        boxBlurF(t, std::max(6, r * 4), 2);
        out.texture.resize(lum.size());
        for (size_t i = 0; i < lum.size(); ++i)
            out.texture[i] = t.d[i * 4 + 1] > 1e-4f ? t.d[i * 4] / t.d[i * 4 + 1] : 0.f;
    }
    // Keep long, thin connected pieces.
    std::vector<int> label(lum.size(), 0);
    std::vector<float>& mask = out.mask;
    mask.assign(lum.size(), 0.f);
    std::vector<int> stack, members;
    std::vector<std::vector<int>> kept;
    int next = 0;
    for (size_t start = 0; start < lum.size(); ++start) {
        if (!on[start] || label[start])
            continue;
        ++next;
        members.clear();
        stack.assign(1, int(start));
        label[start] = next;
        int x0 = w, y0 = h, x1 = -1, y1 = -1;
        double busySum = 0;
        while (!stack.empty()) {
            const int i = stack.back();
            stack.pop_back();
            members.push_back(i);
            const int x = i % w, y = i / w;
            x0 = std::min(x0, x);
            x1 = std::max(x1, x);
            y0 = std::min(y0, y);
            y1 = std::max(y1, y);
            busySum += busy[size_t(i)];
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = x + dx, ny = y + dy;
                    if (nx < 0 || ny < 0 || nx >= w || ny >= h)
                        continue;
                    const size_t j = size_t(ny) * size_t(w) + size_t(nx);
                    if (on[j] && !label[j]) {
                        label[j] = next;
                        stack.push_back(int(j));
                    }
                }
        }
        const double len = std::hypot(x1 - x0 + 1, y1 - y0 + 1);
        const double avgWidth = members.size() / std::max(1.0, len);
        if (len < minLength || avgWidth > thickness * 1.6 + 1.0)
            continue;
        if (smoothOnly && busySum / members.size() > 0.08)
            continue;
        for (int i : members)
            mask[size_t(i)] = 1.f;
        if (follow)
            kept.push_back(members);
    }
    for (const auto& m : kept)
        followWire(m, w, h, resp, thr, thickness, mask);
    // Grow by a pixel or two to catch the soft edges of the wire.
    extreme2D(mask, w, h, std::max(1, thickness / 2 + 1), true);
    return out;
}

// Fills the wire pixels: smooth areas from around (push-pull), busy areas with copied texture
// (Content-Aware). fill: 0 automatic, 1 smooth only, 2 texture everywhere.
void fillWires(QImage& img, const WireFind& found, int thickness, int fill)
{
    FImg f = toF(img);
    const std::vector<float>& mask = found.mask;
    std::vector<float> known(mask.size());
    for (size_t i = 0; i < mask.size(); ++i)
        known[i] = mask[i] > 0 ? 0.f : 1.f;
    pushPullFill(f, known);
    // Keep the grain of the surroundings: a touch of noise matching nearby texture.
    for (size_t i = 0; i < mask.size(); ++i)
        if (mask[i] > 0) {
            Rng rng(7, int(i % size_t(f.w)), int(i / size_t(f.w)));
            const float n = (rng.uni() - 0.5f) * 0.012f;
            float* px = f.d.data() + i * 4;
            for (int k = 0; k < 3; ++k)
                px[k] = std::clamp(px[k] + n * px[3], 0.f, px[3]);
        }
    fromF(f, img);
    if (fill == 1)
        return;
    const int w = f.w, h = f.h;
    QImage hole(w, h, QImage::Format_Grayscale8);
    hole.fill(0);
    bool any = false;
    for (int y = 0; y < h; ++y) {
        uchar* hl = hole.scanLine(y);
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * size_t(w) + size_t(x);
            if (mask[i] > 0 && (fill == 2 || found.texture[i] > 0.03f)) {
                hl[x] = 255;
                any = true;
            }
        }
    }
    if (!any)
        return;
    // Copy texture only from close to the wire (the same kind of surroundings).
    std::vector<float> band(mask.size());
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            band[size_t(y) * size_t(w) + size_t(x)] = hole.constScanLine(y)[x] ? 1.f : 0.f;
    extreme2D(band, w, h, std::max(12, thickness * 8), true);
    // Not right next to the wire either: bits of it the finder missed must not be copied back in.
    std::vector<float> near = mask;
    extreme2D(near, w, h, thickness + 2, true);
    QImage allowed(w, h, QImage::Format_Grayscale8);
    for (int y = 0; y < h; ++y) {
        uchar* a = allowed.scanLine(y);
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * size_t(w) + size_t(x);
            a[x] = band[i] > 0 && near[i] <= 0 ? 255 : 0;
        }
    }
    ContentAware::FillOptions o;
    o.patch = std::max(7, (thickness * 2 + 3) | 1);
    const QImage res = ContentAware::fill(img, hole, allowed, o);
    if (res.isNull() || res.size() != img.size())
        return;
    const QImage r32 = res.convertToFormat(img.format());
    for (int y = 0; y < h; ++y) {
        const uchar* hl = hole.constScanLine(y);
        QRgb* d = reinterpret_cast<QRgb*>(img.scanLine(y));
        const QRgb* sr = reinterpret_cast<const QRgb*>(r32.constScanLine(y));
        for (int x = 0; x < w; ++x)
            if (hl[x])
                d[x] = sr[x];
    }
}

} // namespace

void addRemoveFilters(std::vector<Def>& v)
{
    Def wr;
    wr.menu = "Noise";
    wr.id = "removeWires";
    wr.name = "Remove Wires and Power Lines…";
    wr.params = {P("thickness", "Wire Thickness", 1, 20, 3, " px"), P("length", "Minimum Length", 10, 2000, 80, " px"),
                 P("sensitivity", "Sensitivity", 0, 100, 60, " %"), C("color", "Wires Are", {"Darker", "Lighter", "Both"}, 0),
                 B("smooth", "Only Start Where the Background Is Smooth (Sky)", true),
                 B("follow", "Follow Wires Across Busy Areas", true),
                 C("fill", "Fill With", {"Automatic", "Smooth Colour (Sky)", "Copied Texture (Content-Aware)"}, 0),
                 C("show", "Result", {"Remove the Wires", "Show What Was Found"}, 0)};
    wr.run = [](QImage& img, const QJsonObject& p, const Context&) {
        if (img.width() < 3 || img.height() < 3)
            return;
        img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        WireRemoval::Options o;
        o.thickness = int(num(p, "thickness", 3));
        o.minLength = int(num(p, "length", 80));
        o.sensitivity = num(p, "sensitivity", 60);
        o.color = int(num(p, "color", 0));
        o.smoothOnly = p.value("smooth").toBool(true);
        o.follow = p.value("follow").toBool(true);
        o.fill = int(num(p, "fill", 0));
        if (int(num(p, "show", 0)) == 1) {
            const std::vector<float> mask = WireRemoval::find(img, o);
            FImg f = toF(img);
            for (size_t i = 0; i < mask.size(); ++i)
                if (mask[i] > 0) {
                    float* px = f.d.data() + i * 4;
                    px[0] = px[3];
                    px[1] = px[2] = 0;
                }
            fromF(f, img);
            return;
        }
        WireRemoval::remove(img, o);
    };
    v.push_back(wr);

    // Relight: one movable light. The picture's own shading gives the relief the light falls on.
    Def rl;
    rl.menu = "Render";
    rl.id = "relight";
    rl.name = "Relight…";
    rl.params = {P("x", "Light Position Across", 0, 100, 25, " %"), P("y", "Light Position Down", 0, 100, 25, " %"),
                 P("height", "Light Height", 1, 200, 40, " %"), P("brightness", "Light Brightness", 0, 300, 100, " %"),
                 P("reach", "Light Reach", 5, 300, 80, " %"), P("ambient", "Darken the Rest", 0, 100, 35, " %"),
                 P("relief", "Surface Relief", 0, 100, 40, " %"), P("smooth", "Relief Smoothness", 1, 60, 8, " px"),
                 Col("color", "Light Color", qRgb(255, 244, 225)), B("depth", "Shape From Depth (offline AI)", false)};
    rl.run = [](QImage& img, const QJsonObject& p, const Context& c) {
        FImg f = toF(img);
        if (f.w < 2 || f.h < 2)
            return;
        // Light position is relative to the whole document (so tiles and layers agree).
        const QSize ds = c.docSize.isValid() && !c.docSize.isEmpty() ? c.docSize : QSize(f.w, f.h);
        const double diag = std::hypot(ds.width(), ds.height());
        const double lx = num(p, "x", 25) / 100.0 * ds.width() - c.offset.x();
        const double ly = num(p, "y", 25) / 100.0 * ds.height() - c.offset.y();
        const double lz = num(p, "height", 40) / 100.0 * diag * 0.5;
        const double gain = num(p, "brightness", 100) / 100.0;
        const double reach = std::max(1.0, num(p, "reach", 80) / 100.0 * diag);
        const double ambient = 1.0 - num(p, "ambient", 35) / 100.0;
        const double relief = num(p, "relief", 40) / 100.0 * 12.0;
        const QColor lc = QColor::fromRgba(QRgb(quint32(num(p, "color", double(qRgb(255, 244, 225))))));
        const float cr = float(lc.redF()), cg = float(lc.greenF()), cb = float(lc.blueF());
        // Relief: blurred brightness as a height map, or the AI depth map (the real shape of the scene).
        FImg hmap{f.w, f.h, {}};
        hmap.d.resize(f.d.size());
        const QImage& dm = depthMap();
        const bool useDepth = p.value("depth").toBool() && !dm.isNull() && dm.size() == ds;
        // Depth 0..1 becomes a height in pixels (Surface Relief still scales it).
        const float depthScale = float(diag * 0.025);
        for (int y = 0; y < f.h; ++y)
            for (int x = 0; x < f.w; ++x) {
                const size_t i = (size_t(y) * f.w + x) * 4;
                float l;
                if (useDepth) {
                    const int dx = std::clamp(x + c.offset.x(), 0, dm.width() - 1), dy = std::clamp(y + c.offset.y(), 0, dm.height() - 1);
                    l = reinterpret_cast<const quint16*>(dm.constScanLine(dy))[dx] / 65535.f * depthScale;
                } else {
                    const float a = f.d[i + 3];
                    l = a > 0 ? lumf(f.d[i], f.d[i + 1], f.d[i + 2]) / a : 0.f;
                }
                hmap.d[i] = hmap.d[i + 1] = hmap.d[i + 2] = l;
                hmap.d[i + 3] = 1;
            }
        blurF(hmap, num(p, "smooth", 8) / 2.0);
        parallelRows(f.h, [&](int y) {
            for (int x = 0; x < f.w; ++x) {
                float* px = f.px(x, y);
                if (px[3] <= 0)
                    continue;
                const float* hl = hmap.px(std::max(0, x - 1), y);
                const float* hr = hmap.px(std::min(f.w - 1, x + 1), y);
                const float* hu = hmap.px(x, std::max(0, y - 1));
                const float* hd = hmap.px(x, std::min(f.h - 1, y + 1));
                double nx = -(hr[0] - hl[0]) * relief, ny = -(hd[0] - hu[0]) * relief, nz = 1.0;
                const double nl = std::sqrt(nx * nx + ny * ny + nz * nz);
                nx /= nl;
                ny /= nl;
                nz /= nl;
                double dx = lx - x, dy = ly - y, dz = lz;
                const double dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                dx /= dist;
                dy /= dist;
                dz /= dist;
                const double lambert = std::max(0.0, nx * dx + ny * dy + nz * dz);
                const double planar = std::hypot(lx - x, ly - y);
                const double fall = 1.0 / (1.0 + (planar / reach) * (planar / reach) * 4.0);
                const double light = lambert * fall * gain;
                px[0] = std::min(px[3], px[0] * float(ambient) + px[0] * float(light) * cr * 1.15f);
                px[1] = std::min(px[3], px[1] * float(ambient) + px[1] * float(light) * cg * 1.15f);
                px[2] = std::min(px[3], px[2] * float(ambient) + px[2] * float(light) * cb * 1.15f);
            }
        });
        fromF(f, img);
    };
    v.push_back(rl);
}

} // namespace Filters

namespace Filters {
namespace {
QImage& depthStore()
{
    static QImage s;
    return s;
}
} // namespace
void setDepthMap(const QImage& depth)
{
    depthStore() = depth.isNull() ? QImage() : depth.convertToFormat(QImage::Format_Grayscale16);
}
const QImage& depthMap()
{
    return depthStore();
}
} // namespace Filters

namespace WireRemoval {

std::vector<float> find(const QImage& img, const Options& o, const std::vector<uchar>* region)
{
    const Filters::util::FImg f = Filters::util::toF(img);
    if (f.w < 3 || f.h < 3)
        return std::vector<float>(size_t(std::max(0, f.w)) * size_t(std::max(0, f.h)), 0.f);
    return Filters::findWires(f, o.thickness, o.minLength, o.sensitivity, o.color, o.smoothOnly, o.follow, region).mask;
}

int remove(QImage& img, const Options& o, const std::vector<uchar>* region)
{
    if (img.width() < 3 || img.height() < 3)
        return 0;
    const Filters::util::FImg f = Filters::util::toF(img);
    const Filters::WireFind found =
        Filters::findWires(f, o.thickness, o.minLength, o.sensitivity, o.color, o.smoothOnly, o.follow, region);
    int count = 0;
    for (float m : found.mask)
        count += m > 0;
    if (count)
        Filters::fillWires(img, found, o.thickness, o.fill);
    return count;
}

} // namespace WireRemoval
