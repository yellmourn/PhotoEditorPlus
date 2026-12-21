// Batch J filters: Remove Wires and Power Lines (finds thin long lines and fills them from around)
// and Relight (a movable light that reshapes the light on a photo using its own shading as relief).
#include "FilterUtil.h"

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

// Finds thin, long lines. Returns a 0..1 mask (1 = wire).
std::vector<float> findWires(const FImg& f, int thickness, int minLength, double sensitivity, int color, bool smoothOnly)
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
    const float thr = float(0.30 - 0.28 * std::clamp(sensitivity / 100.0, 0.0, 1.0));
    std::vector<uchar> on(lum.size(), 0);
    for (size_t i = 0; i < lum.size(); ++i)
        on[i] = resp[i] > thr ? 1 : 0;
    // How busy the picture is around each pixel without the wires (for "smooth areas only").
    std::vector<float> busy;
    if (smoothOnly) {
        busy.assign(lum.size(), 0.f);
        for (int y = 1; y + 1 < h; ++y)
            for (int x = 1; x + 1 < w; ++x) {
                const size_t i = size_t(y) * size_t(w) + size_t(x);
                busy[i] = std::abs(background[i + 1] - background[i - 1]) + std::abs(background[i + size_t(w)] - background[i - size_t(w)]);
            }
        FImg b{w, h, {}};
        b.d.resize(lum.size() * 4);
        for (size_t i = 0; i < lum.size(); ++i)
            b.d[i * 4] = b.d[i * 4 + 1] = b.d[i * 4 + 2] = b.d[i * 4 + 3] = busy[i];
        boxBlurF(b, std::max(4, r * 3), 2);
        for (size_t i = 0; i < lum.size(); ++i)
            busy[i] = b.d[i * 4];
    }
    // Keep long, thin connected pieces.
    std::vector<int> label(lum.size(), 0);
    std::vector<float> mask(lum.size(), 0.f);
    std::vector<int> stack, members;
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
            if (smoothOnly)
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
    }
    // Grow by a pixel or two to catch the soft edges of the wire.
    extreme2D(mask, w, h, std::max(1, thickness / 2 + 1), true);
    return mask;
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
                 B("smooth", "Only Where the Background Is Smooth (Sky)", true),
                 C("show", "Result", {"Remove the Wires", "Show What Was Found"}, 0)};
    wr.run = [](QImage& img, const QJsonObject& p, const Context&) {
        FImg f = toF(img);
        if (f.w < 3 || f.h < 3)
            return;
        const std::vector<float> mask = findWires(f, int(num(p, "thickness", 3)), int(num(p, "length", 80)),
                                                  num(p, "sensitivity", 60), int(num(p, "color", 0)),
                                                  p.value("smooth").toBool(true));
        if (int(num(p, "show", 0)) == 1) {
            for (size_t i = 0; i < mask.size(); ++i)
                if (mask[i] > 0) {
                    float* px = f.d.data() + i * 4;
                    px[0] = px[3];
                    px[1] = px[2] = 0;
                }
            fromF(f, img);
            return;
        }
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
                 Col("color", "Light Color", qRgb(255, 244, 225))};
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
        // Relief: blurred brightness as a height map.
        FImg hmap{f.w, f.h, {}};
        hmap.d.resize(f.d.size());
        for (size_t i = 0; i < f.d.size(); i += 4) {
            const float a = f.d[i + 3];
            const float l = a > 0 ? lumf(f.d[i], f.d[i + 1], f.d[i + 2]) / a : 0.f;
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
