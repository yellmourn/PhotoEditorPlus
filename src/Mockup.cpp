#include "Mockup.h"

#include "Render3d.h"

#include <QColor>
#include <QPainter>
#include <QPainterPath>
#include <QtConcurrent>

#include <array>
#include <functional>
#include <numeric>
#include <vector>

namespace Mockup {

using namespace Render3d;

const std::vector<Kind>& kinds()
{
    static const std::vector<Kind> k{{"shirt", "T-Shirt", 0.8, "#f4f4f2"},     {"tote", "Tote Bag", 0.85, "#efe6d2"},    {"mug", "Mug", 1.17, "#fbfbfb"},
                                     {"phone", "Phone", 0.47, "#1c1d20"},      {"laptop", "Laptop", 1.6, "#b9bcc2"},     {"poster", "Framed Poster", 0, "#22201e"},
                                     {"canvas", "Canvas on a Wall", 0, "#f2efe8"}, {"cards", "Business Cards", 1.75, "#fafafa"}, {"book", "Book", 0.68, "#fafafa"},
                                     {"box", "Box", 0.74, "#f6f4ef"},          {"can", "Can", 1.05, "#d9dce0"}};
    return k;
}

namespace {

constexpr float kPi3 = 3.14159265f;

struct Sample {
    float light[3] = {0, 0, 0}; // what its color is multiplied with
    float gloss = 0;            // light that comes on top
    float u = -1, v = -1;       // place on the design (0..1), when it is on the printed area
    uchar what = 0;             // 0 background, 1 object, 2 dark parts, 3 pale parts (pages, wood), 4 screen
};

// ---- things with a distance

class Thing : public Scene
{
public:
    float turn = 0; // radians
    Camera camera;
    V3 toLight = normalize(V3{-0.5f, 0.9f, 0.6f});
    bool wall = false;      // a wall behind instead of an endless floor
    float ground = -1;      // the floor's height
    float shine = 0.1f;     // of the object
    // Place on the printed area; false = not on it.
    virtual bool print(const V3& p, const V3& n, int what, float* u, float* v) const = 0;
    float map(const V3& p, int* what) const override
    {
        int w = 0;
        float d = wall ? p.z : p.y - ground;
        const float o = object(p, &w);
        if (o < d)
            d = o;
        else
            w = 0;
        if (what)
            *what = w;
        return d;
    }

protected:
    virtual float object(const V3& p, int* what) const = 0;
    static float least(float a, float b, int* what, int n) // b is thing n
    {
        if (b < a && what)
            *what = n;
        return std::min(a, b);
    }
};

class Mug : public Thing
{
public:
    explicit Mug(bool can) : m_can(can)
    {
        camera.from = {0, 1.35f, 7.4f};
        camera.at = {can ? 0.f : 0.18f, -0.02f, 0};
        camera.view = 0.235f;
        shine = can ? 0.45f : 0.3f;
        ground = -1.1f;
    }
    bool print(const V3& q, const V3&, int what, float* u, float* v) const override
    {
        if (what != 1)
            return false;
        const V3 p = turnY(q, turn);
        const float r = std::hypot(p.x, p.z);
        if (r < (m_can ? 0.9f : 0.955f) || std::abs(p.y) > (m_can ? 0.86f : 0.98f) || r > 1.02f)
            return false;
        // The front of the cylinder; the handle is at the right.
        const float a = std::atan2(p.x, p.z), wide = m_can ? 1.9f : 2.3f;
        *u = 0.5f + a / wide;
        *v = 0.5f - p.y / ((m_can ? 0.86f : 0.98f) * 2);
        return *u >= 0 && *u <= 1;
    }

protected:
    float object(const V3& q, int* what) const override
    {
        const V3 p = turnY(q, turn);
        if (what)
            *what = 1;
        if (m_can) {
            const float neck = 0.13f * smooth(0.86f, 1.05f, std::abs(p.y));
            float d = cylinder(p, 0.95f - neck, 1.08f, 0.05f) * 0.8f;
            d = std::max(d, -cylinder(p - V3{0, 1.12f, 0}, 0.74f, 0.09f, 0.02f));
            // The ring on the lid.
            const V3 t = p - V3{0, 1.045f, -0.12f};
            const float ring = box(t, {0.17f, 0.012f, 0.3f}, 0.011f);
            return least(least(d, ring, what, 3), std::max(d, std::abs(p.y) < 0.9f ? 1.f : d), what, 3);
        }
        const float outer = cylinder(p, 1, 1.1f, 0.09f), inside = cylinder(p - V3{0, 0.18f, 0}, 0.91f, 1.13f, 0.12f);
        // The rim is round, not cut.
        float d = -smin(-outer, inside, 0.06f);
        d = std::max(outer, -inside);
        d = smin(d, std::hypot(std::hypot(p.x, p.z) - 0.955f, p.y - 1.06f) - 0.046f, 0.02f);
        V3 h = p - V3{0.98f, 0.02f, 0};
        h.y *= 0.82f;
        const float ring = std::hypot(std::hypot(h.x, h.y) - 0.52f, h.z * 0.75f) - 0.105f;
        const float handle = std::max(ring * 0.85f, 0.9f - std::hypot(p.x, p.z));
        return smin(d, std::max(handle, -inside), 0.09f);
    }
    bool m_can;
};

class Phone : public Thing
{
public:
    Phone()
    {
        camera.from = {0.9f, 1.1f, 7.6f};
        camera.at = {0, 0, 0};
        camera.view = 0.21f;
        ground = -1.42f;
        shine = 0.5f;
    }
    bool print(const V3& q, const V3&, int what, float* u, float* v) const override
    {
        const V3 p = place(q);
        if (what != 4)
            return false;
        *u = 0.5f + p.x / (2 * 0.615f);
        *v = 0.5f - p.y / (2 * 1.31f);
        return *u >= 0 && *u <= 1 && *v >= 0 && *v <= 1;
    }

protected:
    V3 place(const V3& q) const { return turnX(turnY(q, turn + 0.42f), 0.1f); }
    float object(const V3& q, int* what) const override
    {
        const V3 p = place(q);
        // Rounded outline, then thin.
        const float ax = std::abs(p.x) - 0.67f + 0.2f, ay = std::abs(p.y) - 1.38f + 0.2f;
        const float flat = std::hypot(std::max(ax, 0.f), std::max(ay, 0.f)) + std::min(std::max(ax, ay), 0.f) - 0.2f;
        const float e = 0.035f, a = flat + e, b = std::abs(p.z) - 0.085f + e;
        const float d = std::min(std::max(a, b), 0.f) + std::hypot(std::max(a, 0.f), std::max(b, 0.f)) - e;
        if (what) {
            *what = 1;
            const float sx = std::abs(p.x) - 0.615f + 0.15f, sy = std::abs(p.y) - 1.31f + 0.15f;
            const float screen = std::hypot(std::max(sx, 0.f), std::max(sy, 0.f)) + std::min(std::max(sx, sy), 0.f) - 0.15f;
            if (p.z > 0.08f && flat < -0.012f)
                *what = screen < 0 && std::hypot(std::max(std::abs(p.x) - 0.1f, 0.f), p.y - 1.215f) > 0.04f ? 4 : 2;
        }
        // Buttons on the side.
        return std::min(d, box(p - V3{0.675f, 0.45f, 0}, {0.012f, 0.16f, 0.025f}, 0.008f));
    }
};

class Laptop : public Thing
{
public:
    Laptop()
    {
        camera.from = {0, 2.1f, 9};
        camera.at = {0, 0.12f, 0.2f};
        camera.view = 0.21f;
        ground = -0.9f;
        shine = 0.25f;
    }
    bool print(const V3& q, const V3&, int what, float* u, float* v) const override
    {
        if (what != 4)
            return false;
        const V3 p = lid(turnY(q, turn));
        *u = 0.5f + p.x / (2 * 1.52f);
        *v = 0.5f - (p.y - 1.02f) / (2 * 0.95f);
        return *u >= 0 && *u <= 1 && *v >= 0 && *v <= 1;
    }

protected:
    static V3 lid(const V3& p) { return turnX(p - V3{0, -0.82f, -0.98f}, 0.27f); }
    float object(const V3& q, int* what) const override
    {
        const V3 p = turnY(q, turn);
        const V3 b = p - V3{0, -0.855f, 0.1f};
        float d = box(b, {1.62f, 0.045f, 1.08f}, 0.04f);
        if (what) {
            *what = 1;
            if (b.y > 0.03f && std::abs(b.x) < 1.42f && b.z < 0.18f && b.z > -0.9f) { // keys
                const float kx = std::fmod(b.x + 10.03f, 0.19f), kz = std::fmod(b.z + 10.02f, 0.18f);
                *what = kx > 0.022f && kz > 0.022f ? 2 : 1;
            }
        }
        const V3 l = lid(p) - V3{0, 1.02f, 0};
        const float s = box(l, {1.62f, 1.05f, 0.032f}, 0.03f);
        if (s < d) {
            d = s;
            if (what)
                *what = l.z > 0.02f ? (std::abs(l.x) < 1.52f && std::abs(l.y) < 0.95f ? 4 : 2) : 1;
        }
        return d;
    }
};

class Framed : public Thing
{
public:
    Framed(double aspect, bool canvas) : m_canvas(canvas)
    {
        const float a = float(std::clamp(aspect, 0.3, 3.0));
        const float k = std::min(1.25f, 1.75f / a);
        m_w = k * a;
        m_h = k;
        wall = true;
        camera.from = {0, 0.1f, 10};
        camera.view = 0.2f;
        shine = canvas ? 0.02f : 0.12f;
        toLight = normalize(V3{-0.7f, 0.75f, 0.8f});
    }
    bool print(const V3& p, const V3& n, int what, float* u, float* v) const override
    {
        if (what != 4 && !(m_canvas && what == 1 && n.z > 0.5f))
            return false;
        *u = 0.5f + p.x / (2 * m_w);
        *v = 0.5f - p.y / (2 * m_h);
        return true;
    }

protected:
    float object(const V3& p, int* what) const override
    {
        if (what)
            *what = 1;
        if (m_canvas)
            return box(p - V3{0, 0, 0.09f}, {m_w, m_h, 0.075f}, 0.02f);
        const float f = 0.075f;
        const float outer = box(p - V3{0, 0, 0.08f}, {m_w + f, m_h + f, 0.08f}, 0.008f);
        const float hole = std::max(std::max(std::abs(p.x) - m_w, std::abs(p.y) - m_h), 0.1f - p.z);
        float d = std::max(outer, -hole);
        const float sheet = std::max(std::max(std::abs(p.x) - m_w - 0.01f, std::abs(p.y) - m_h - 0.01f), std::abs(p.z - 0.09f) - 0.012f);
        return least(d, sheet, what, 4);
    }
    float m_w, m_h;
    bool m_canvas;
};

class Cards : public Thing
{
public:
    Cards()
    {
        camera.from = {0.4f, 4.6f, 5.4f};
        camera.at = {0, -0.1f, 0.05f};
        camera.view = 0.215f;
        ground = -0.3f;
        shine = 0.05f;
    }
    bool print(const V3& q, const V3& n, int what, float* u, float* v) const override
    {
        if (what != 1 || n.y < 0.7f)
            return false;
        for (int i = 0; i < 2; ++i) {
            const V3 p = card(q, i);
            if (std::abs(p.x) <= 1.05f && std::abs(p.z) <= 0.6f && std::abs(p.y) < 0.25f) {
                *u = 0.5f + p.x / 2.1f;
                *v = 0.5f + p.z / 1.2f;
                return true;
            }
        }
        return false;
    }

protected:
    V3 card(const V3& q, int i) const
    {
        const V3 p = turnY(q, turn);
        return i == 0 ? turnY(p - V3{-0.35f, -0.13f, -0.5f}, 0.3f) : turnY(p - V3{0.45f, -0.285f, 0.85f}, 0.12f);
    }
    float object(const V3& q, int* what) const override
    {
        if (what)
            *what = 1;
        // A pile, not quite straight, and one card before it.
        const V3 p = card(q, 0);
        const float layer = std::floor(p.y / 0.03f);
        const float off = 0.012f * std::sin(layer * 12.9f);
        const float pile = box(p - V3{off, 0, off * 0.6f}, {1.05f, 0.17f, 0.6f}, 0.006f) * 0.8f;
        return std::min(pile, box(card(q, 1), {1.05f, 0.013f, 0.6f}, 0.006f));
    }
};

class Block : public Thing // a book or a box, standing
{
public:
    explicit Block(bool book) : m_book(book), m_half(book ? V3{0.98f, 1.44f, 0.17f} : V3{0.92f, 1.243f, 0.45f})
    {
        camera.from = {0, 1.25f, 8.6f};
        camera.at = {0, -0.06f, 0};
        camera.view = 0.215f;
        ground = -m_half.y;
        shine = book ? 0.12f : 0.04f;
    }
    bool print(const V3& q, const V3& n, int what, float* u, float* v) const override
    {
        const V3 p = turnY(q, turn + 0.5f), m = turnY(n, turn + 0.5f);
        if (what != 1 || m.z < 0.6f || p.z < 0)
            return false;
        *u = 0.5f + p.x / (2 * m_half.x);
        *v = 0.5f - p.y / (2 * m_half.y);
        return true;
    }

protected:
    float object(const V3& q, int* what) const override
    {
        const V3 p = turnY(q, turn + 0.5f);
        if (what)
            *what = 1;
        if (!m_book)
            return box(p, m_half, 0.012f);
        // Covers with the pages between them, a little smaller.
        const float cover = std::max(box(p, m_half, 0.02f), -std::max({std::abs(p.z) - m_half.z + 0.03f, -p.x - m_half.x + 0.06f}));
        const float pages = box(p - V3{0.0f, 0, 0}, m_half - V3{0.045f, 0.045f, 0.028f}, 0.004f);
        return least(cover, pages, what, 3);
    }
    bool m_book;
    V3 m_half;
};

// ---- cloth: a height map seen from the front

float noise(float x, float y, int seed)
{
    auto h = [seed](int a, int b) {
        quint32 v = quint32(a) * 374761393u + quint32(b) * 668265263u + quint32(seed) * 2246822519u;
        v = (v ^ (v >> 13)) * 1274126177u;
        return float((v ^ (v >> 16)) & 0xFFFF) / 65535.f;
    };
    const int ix = int(std::floor(x)), iy = int(std::floor(y));
    const float fx = smooth(0, 1, x - float(ix)), fy = smooth(0, 1, y - float(iy));
    return (h(ix, iy) * (1 - fx) + h(ix + 1, iy) * fx) * (1 - fy) + (h(ix, iy + 1) * (1 - fx) + h(ix + 1, iy + 1) * fx) * fy;
}

class Cloth
{
public:
    explicit Cloth(bool tote) : m_tote(tote)
    {
        // Outline in a 1000 x 1000 square, then how far inside each point is (soft).
        QPainterPath body, extra;
        if (tote) {
            body.addRoundedRect(QRectF(235, 330, 530, 590), 14, 14);
            QPainterPath a, b;
            a.moveTo(355, 345);
            a.cubicTo(360, 40, 640, 40, 645, 345);
            QPainterPathStroker st;
            st.setWidth(34);
            st.setCapStyle(Qt::FlatCap);
            extra = st.createStroke(a);
        } else {
            body.moveTo(385, 95);
            body.cubicTo(430, 150, 570, 150, 615, 95);
            body.cubicTo(680, 115, 740, 130, 775, 165);
            body.cubicTo(835, 230, 880, 310, 925, 385);
            body.lineTo(790, 465);
            body.cubicTo(775, 435, 760, 410, 742, 385);
            body.cubicTo(738, 560, 742, 760, 752, 925);
            body.cubicTo(600, 945, 400, 945, 248, 925);
            body.cubicTo(258, 760, 262, 560, 258, 385);
            body.cubicTo(240, 410, 225, 435, 210, 465);
            body.lineTo(75, 385);
            body.cubicTo(120, 310, 165, 230, 225, 165);
            body.cubicTo(260, 130, 320, 115, 385, 95);
            body.closeSubpath();
        }
        m_body = raster(body);
        m_soft = blurred(m_body, 14);
        m_wide = blurred(m_body, 60);
        if (tote)
            m_strap = raster(extra);
        m_shadow = blurred(tote ? raster(body.united(extra)) : m_body, 26);
    }
    static constexpr int N = 1024;
    float body(float x, float y) const { return at(m_soft, x, y); } // (cloth has no sharp corners)
    float strap(float x, float y) const { return m_strap.empty() ? 0 : at(m_strap, x, y); }
    float shade(float x, float y) const { return at(m_shadow, x, y); }

    float height(float x, float y) const
    {
        // Puffed up from its edges...
        float h = 26 * std::sqrt(std::max(0.f, at(m_soft, x, y) * 2 - 1)) + 55 * std::max(0.f, at(m_wide, x, y) - 0.3f);
        const float wx = x + 40 * noise(x / 130, y / 130, 3), wy = y + 40 * noise(x / 130, y / 130, 5);
        auto fold = [](float d, float wide, float size) { return size * std::exp(-d * d / (wide * wide)); };
        if (m_tote) {
            // ...with soft dents where it hangs from its straps.
            h += 9 * noise(wx / 150, wy / 260, 11) + 4 * noise(wx / 46, wy / 120, 12);
            for (const float s : {372.f, 628.f})
                h += fold((wx - s) + (y - 340) * (s < 500 ? 0.22f : -0.22f), 16, 9) * smooth(620, 340, y);
            h -= fold(y - 352, 5, 3); // the hem
            return h;
        }
        // ...with folds that run from the arms to the belly, and hang down at the bottom.
        h += 12 * noise(wx / 170, wy / 330, 21) + 4.5f * noise(wx / 52, wy / 150, 22);
        for (int side = -1; side <= 1; side += 2) {
            const float sx = (x - 500) * float(side); // both sides alike, but not the same
            const float ox = sx - 238, oy = y - 385;
            for (int i = 0; i < 5; ++i) {
                const float a = 0.35f + 0.33f * float(i) + 0.08f * float(side) * float(i % 2);
                const float along = -ox * std::cos(a) + oy * std::sin(a), across = ox * std::sin(a) + oy * std::cos(a) + 12 * noise(wx / 80, wy / 80, 30 + i);
                if (along > 0)
                    h += fold(across, 9 + along * 0.06f, 11.f - float(i)) * smooth(0, 60, along) * smooth(330, 90, along);
            }
            // Sleeve creases.
            const float d = (sx - 290) * 0.62f - (y - 330) * 0.78f;
            h += fold(d + 10 * noise(wx / 60, wy / 60, 40 + side), 13, 8) * smooth(235, 300, sx) * smooth(420, 380, sx);
            // The seam between sleeve and body.
            h -= fold(sx - 246 + (y - 270) * (y - 270) * 0.0006f, 3.2f, 5) * smooth(130, 165, y) * smooth(400, 370, y);
        }
        h += 6 * noise(wx / 60, wy / 420, 50) * smooth(560, 900, y);
        h -= fold(y - 902, 2.6f, 3.5f); // the hem
        // The collar: a ribbed band.
        const float r = std::hypot((x - 500) / 1.12f, (y - 60) * 1.05f);
        h -= fold(r - 118, 3, 7);
        if (r < 118 && r > 70)
            h += 5 + 1.1f * std::sin(std::atan2(x - 500, y - 60) * 150);
        return h;
    }

private:
    using Map = std::vector<float>;
    static Map raster(const QPainterPath& path)
    {
        QImage img(N, N, QImage::Format_Grayscale8);
        img.fill(0);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(N / 1000.0, N / 1000.0);
        p.fillPath(path, Qt::white);
        p.end();
        Map m(size_t(N) * N);
        for (int y = 0; y < N; ++y)
            for (int x = 0; x < N; ++x)
                m[size_t(y) * N + size_t(x)] = img.constScanLine(y)[x] / 255.f;
        return m;
    }
    static Map blurred(Map m, int r)
    {
        std::vector<float> line(N);
        for (int pass = 0; pass < 3; ++pass)
            for (int dir = 0; dir < 2; ++dir)
                for (int a = 0; a < N; ++a) {
                    auto at = [&](int b) -> float& { return dir ? m[size_t(b) * N + size_t(a)] : m[size_t(a) * N + size_t(b)]; };
                    float sum = 0;
                    for (int b = -r; b <= r; ++b)
                        sum += b >= 0 && b < N ? at(b) : 0;
                    for (int b = 0; b < N; ++b) {
                        line[size_t(b)] = sum / float(2 * r + 1);
                        sum += (b + r + 1 < N ? at(b + r + 1) : 0) - (b - r >= 0 ? at(b - r) : 0);
                    }
                    for (int b = 0; b < N; ++b)
                        at(b) = line[size_t(b)];
                }
        return m;
    }
    static float at(const Map& m, float x, float y)
    {
        x = x * N / 1000 - 0.5f;
        y = y * N / 1000 - 0.5f;
        const int ix = int(std::floor(x)), iy = int(std::floor(y));
        if (ix < 0 || iy < 0 || ix >= N - 1 || iy >= N - 1)
            return 0;
        const float fx = x - float(ix), fy = y - float(iy);
        const float* a = m.data() + size_t(iy) * N + size_t(ix);
        return (a[0] * (1 - fx) + a[1] * fx) * (1 - fy) + (a[N] * (1 - fx) + a[N + 1] * fx) * fy;
    }
    bool m_tote;
    Map m_body, m_soft, m_wide, m_strap, m_shadow;
};

} // namespace

class Frame
{
public:
    QSize size;
    int samples = 1;
    bool screen = false; // the design glows (phone, laptop)
    std::vector<Sample> d;
    double area = 1;     // width / height of the printed area
};

FramePtr shape(const QJsonObject& o, double design, const QSize& size, int samples)
{
    auto f = std::make_shared<Frame>();
    f->size = size;
    f->samples = samples;
    const int W = size.width() * samples, H = size.height() * samples;
    f->d.resize(size_t(W) * size_t(H));
    const QString kind = o.value("kind").toString("shirt");
    for (const Kind& k : kinds())
        if (kind == k.id)
            f->area = k.aspect > 0 ? k.aspect : design;
    const float side = float(o.value("light").toDouble(-40) / 100), soft = float(o.value("soft").toDouble(50) / 100);
    const float turn = float(o.value("turn").toDouble() / 100);
    const float aspect = float(size.width()) / float(size.height());
    std::vector<int> lines(static_cast<size_t>(H));
    std::iota(lines.begin(), lines.end(), 0);

    if (kind == "shirt" || kind == "tote") {
        const Cloth cloth(kind == "tote");
        const bool tote = kind == "tote";
        const V3 light = normalize(V3{side, 0.55f, 0.75f});
        const float a = std::sin(turn * 0.35f), b = std::cos(turn * 0.35f);
        QtConcurrent::blockingMap(lines, [&](int y) {
            for (int x = 0; x < W; ++x) {
                Sample& s = f->d[size_t(y) * size_t(W) + size_t(x)];
                // The square in the middle of the picture, a little turned.
                const float k = 1000.f / float(std::min(W, H));
                const float qx = (float(x) + 0.5f - float(W) / 2) * k, qy = (float(y) + 0.5f - float(H) / 2) * k;
                const float cx = qx * b + qy * a + 500, cy = qy * b - qx * a + 510;
                const float in = cloth.body(cx, cy), strap = cloth.strap(cx, cy);
                const float cast = cloth.shade(cx + side * 26, cy - 20);
                // The table, with the shadow of the cloth.
                const float far = std::hypot(qx - side * 300, qy + 300) / 1200;
                const float table = (1.03f - 0.16f * far * far) * (1 - (0.22f + 0.3f * (1 - soft)) * smooth(0, 1, cast));
                const float cover = std::max(in, strap);
                if (cover < 0.5f) {
                    s.light[0] = s.light[1] = s.light[2] = table;
                    continue;
                }
                s.what = 1;
                float h0, hx, hy;
                if (in >= 0.5f) {
                    h0 = cloth.height(cx, cy);
                    hx = cloth.height(cx + 1.2f, cy);
                    hy = cloth.height(cx, cy + 1.2f);
                } else {
                    auto rope = [&](float u, float v) { return 9 * std::sqrt(std::max(0.f, cloth.strap(u, v))) + 1.2f * std::sin((u + v) * 0.8f); };
                    h0 = rope(cx, cy);
                    hx = rope(cx + 1.2f, cy);
                    hy = rope(cx, cy + 1.2f);
                }
                const V3 n = normalize(V3{-(hx - h0) / 1.2f * 1.25f, (hy - h0) / 1.2f * 1.25f, 1});
                const float key = std::max(0.f, dot(n, light)), sky = 0.5f + 0.5f * n.y;
                float l = 0.36f + 0.16f * sky + 0.62f * key;
                // Woven threads.
                const float weave = tote ? 0.035f : 0.012f;
                l *= 1 + weave * std::sin(cx * 2.4f) * std::sin(cy * 2.4f);
                if (!tote) { // inside of the collar
                    const float r = std::hypot((cx - 500) / 1.12f, (cy - 60) * 1.05f);
                    if (r < 72)
                        l *= 0.72f;
                }
                l *= 0.82f + 0.18f * smooth(0.5f, 1.f, in >= 0.5f ? in : strap);
                s.light[0] = l * 1.01f;
                s.light[1] = l;
                s.light[2] = l * 1.005f;
                if (in >= 0.5f) {
                    // The print follows the folds.
                    const float px = cx + n.x * 9, py = cy - n.y * 9;
                    const QRectF area = tote ? QRectF(300, 420, 400, 400 / 0.85) : QRectF(330, 255, 340, 340 / 0.8);
                    s.u = (px - float(area.x())) / float(area.width());
                    s.v = (py - float(area.y())) / float(area.height());
                }
            }
        });
        return f;
    }

    std::unique_ptr<Thing> t;
    if (kind == "mug" || kind == "can")
        t = std::make_unique<Mug>(kind == "can");
    else if (kind == "phone")
        t = std::make_unique<Phone>();
    else if (kind == "laptop")
        t = std::make_unique<Laptop>();
    else if (kind == "poster" || kind == "canvas")
        t = std::make_unique<Framed>(design, kind == "canvas");
    else if (kind == "cards")
        t = std::make_unique<Cards>();
    else
        t = std::make_unique<Block>(kind == "book");
    f->screen = kind == "phone" || kind == "laptop";
    t->turn = turn * 1.1f;
    if (t->wall) { // the picture hangs still: walk around it
        t->camera.from = turnY(t->camera.from, turn * 0.8f);
        t->turn = 0;
    }
    if (aspect < 1.2f) // narrow pictures: step back
        t->camera.view *= 1.2f / aspect;
    t->toLight = normalize(V3{side * 1.4f, t->wall ? 0.75f : 1.f, 0.75f});
    const Thing& s = *t;
    const float sharp = 26 - 21 * soft;
    QtConcurrent::blockingMap(lines, [&](int y) {
        for (int x = 0; x < W; ++x) {
            Sample& o1 = f->d[size_t(y) * size_t(W) + size_t(x)];
            V3 from, dir;
            s.camera.ray((float(x) + 0.5f) / float(W) * 2 - 1, 1 - (float(y) + 0.5f) / float(H) * 2, aspect, &from, &dir);
            const Hit h = trace(s, from, dir, 1, 40);
            // The endless floor fades into the background.
            const float back = 1.0f - 0.1f * (1 - (float(y) + 0.5f) / float(H));
            if (!h.on || (h.what == 0 && !s.wall && h.p.z < -14)) {
                o1.light[0] = o1.light[1] = o1.light[2] = back;
                continue;
            }
            const V3 p = h.p + h.n * 0.004f;
            const float key = std::max(0.f, dot(h.n, s.toLight));
            const float lit = key > 0 ? key * shadow(s, p, s.toLight, 6, sharp) : 0;
            const float open = openness(s, p, h.n, 0.5f);
            const float sky = 0.5f + 0.5f * h.n.y, front = std::max(0.f, -dot(h.n, dir));
            o1.what = uchar(h.what);
            if (h.what == 0) {
                // White paper under even light would be exactly 1: only shadows and corners darken it.
                const float full = std::max(0.05f, dot(h.n, s.toLight));
                const float l = 0.42f * (0.35f + 0.65f * open) + 0.6f * lit / full;
                const float away = s.wall ? 0.06f * std::hypot(h.p.x - side * 2, h.p.y - 1) / 2 : 0;
                const float mixBack = s.wall ? 0 : smooth(-3, -14, h.p.z);
                const float v = (l * (1 - mixBack) + back * mixBack) - away;
                o1.light[0] = o1.light[1] = o1.light[2] = v;
                continue;
            }
            float l = 0.3f * (0.4f + 0.6f * open) * (0.75f + 0.5f * sky) + 0.17f * front * open + 0.72f * lit;
            o1.light[0] = l * 1.01f;
            o1.light[1] = l;
            o1.light[2] = l * 1.01f;
            // Reflections of two soft lamps and a bright room.
            const V3 r = dir - h.n * (2 * dot(dir, h.n));
            const float edge = std::pow(1 - front, 4.f);
            const float lamp = smooth(0.86f, 0.97f, dot(r, s.toLight)) + 0.5f * smooth(0.8f, 0.95f, dot(r, normalize(V3{-side - 0.5f, 0.3f, 0.6f})));
            o1.gloss = s.shine * (h.what == 3 ? 0.2f : h.what == 2 ? 0.7f : 1) * (0.75f * lamp * (0.4f + 0.6f * open) + 0.5f * edge * (0.5f + 0.5f * r.y) * open);
            float u, v;
            if (s.print(h.p, h.n, h.what, &u, &v)) {
                o1.u = u;
                o1.v = v;
            }
        }
    });
    return f;
}

Result color(const Frame& f, const QImage& design, const QJsonObject& o)
{
    const int W = f.size.width(), H = f.size.height(), S = f.samples;
    Result out;
    out.object = QImage(f.size, QImage::Format_ARGB32_Premultiplied);
    out.design = QImage(f.size, QImage::Format_ARGB32_Premultiplied);
    // Smaller copies of the design, so that it doesn't flicker where it's drawn small.
    std::vector<QImage> levels{design.convertToFormat(QImage::Format_ARGB32_Premultiplied)};
    while (std::min(levels.back().width(), levels.back().height()) > 16)
        levels.push_back(levels.back().scaled(levels.back().size() / 2, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    // How the design lies in the printed area: u, v -> its own 0..1.
    const double shape = double(std::max(1, design.width())) / std::max(1, design.height()), rel = shape / std::max(0.01, f.area);
    const double size = std::clamp(o.value("size").toDouble(100), 5.0, 400.0) / 100;
    double kx = 1, ky = 1; // how much of the area it takes
    if (o.value("fill").toBool() == (rel > 1))
        kx = rel;
    else
        ky = 1 / rel;
    if (std::abs(rel - 1) < 0.01)
        kx = ky = 1;
    kx *= size;
    ky *= size;
    const double dx = o.value("x").toDouble() / 100 * 0.5, dy = o.value("y").toDouble() / 100 * 0.5;
    // Detail level: from how wide the area is in the picture.
    double least = 2, most = -1;
    int left = W * S, right = 0;
    for (int y = 0; y < H * S; y += 4)
        for (int x = 0; x < W * S; x += 4) {
            const Sample& s = f.d[size_t(y) * size_t(W * S) + size_t(x)];
            if (s.u >= 0 && s.u <= 1 && s.v >= 0 && s.v <= 1) {
                least = std::min<double>(least, s.u), most = std::max<double>(most, s.u);
                left = std::min(left, x), right = std::max(right, x);
            }
        }
    size_t level = 0;
    if (right > left && most > least) {
        const double wide = (right - left) / double(S) / (most - least) * kx; // of the whole design, in picture pixels
        while (level + 1 < levels.size() && levels[level + 1].width() > wide * 0.95)
            ++level;
    }
    const QImage& d = levels[level];

    auto linear = [](double v) { return float(v * v); }; // close enough to real light, and quick
    auto rgb = [&](const QColor& c) { return std::array<float, 3>{linear(c.redF()), linear(c.greenF()), linear(c.blueF())}; };
    const auto object = rgb(QColor(o.value("color").toString("#ffffff"))), paper = rgb(QColor(o.value("paper").toString("#e9e7e3")));
    const std::array<float, 3> dark{0.004f, 0.004f, 0.005f}, pale{0.86f, 0.84f, 0.78f}, off{0.002f, 0.002f, 0.003f};
    std::vector<int> lines(static_cast<size_t>(H));
    std::iota(lines.begin(), lines.end(), 0);
    QtConcurrent::blockingMap(lines, [&](int y) {
        QRgb* a = reinterpret_cast<QRgb*>(out.object.scanLine(y));
        QRgb* b = reinterpret_cast<QRgb*>(out.design.scanLine(y));
        for (int x = 0; x < W; ++x) {
            float sum[3] = {0, 0, 0}, print[3] = {0, 0, 0}, cover = 0;
            for (int j = 0; j < S * S; ++j) {
                const Sample& s = f.d[size_t(y * S + j / S) * size_t(W * S) + size_t(x * S + j % S)];
                const std::array<float, 3>& c = s.what == 0 ? paper : s.what == 1 ? object : s.what == 2 ? dark : s.what == 3 ? pale : f.screen ? off : object;
                for (int k = 0; k < 3; ++k)
                    sum[k] += std::min(1.f, c[size_t(k)] * s.light[k] + s.gloss);
                if (s.what == 0 || s.u < 0 || s.u > 1 || s.v < 0 || s.v > 1)
                    continue;
                const double tx = (double(s.u) - 0.5 - dx) / kx + 0.5, ty = (double(s.v) - 0.5 - dy) / ky + 0.5;
                if (tx < 0 || ty < 0 || tx > 1 || ty > 1)
                    continue;
                // Between four pixels.
                const double fx = std::clamp(tx * d.width() - 0.5, 0.0, d.width() - 1.001), fy = std::clamp(ty * d.height() - 0.5, 0.0, d.height() - 1.001);
                const int ix = int(std::max(0.0, fx)), iy = int(std::max(0.0, fy));
                const float wx = float(fx - ix), wy = float(fy - iy);
                float q[4] = {0, 0, 0, 0};
                for (int m = 0; m < 4; ++m) {
                    const QRgb p = reinterpret_cast<const QRgb*>(d.constScanLine(std::min(iy + (m >> 1), d.height() - 1)))[std::min(ix + (m & 1), d.width() - 1)];
                    const float w = ((m & 1) ? wx : 1 - wx) * ((m >> 1) ? wy : 1 - wy);
                    q[0] += float(qRed(p)) * w;
                    q[1] += float(qGreen(p)) * w;
                    q[2] += float(qBlue(p)) * w;
                    q[3] += float(qAlpha(p)) * w;
                }
                const float al = q[3] / 255;
                if (al <= 0)
                    continue;
                for (int k = 0; k < 3; ++k) {
                    const float v = q[k] / q[3];
                    const float lit = f.screen && s.what == 4 ? v * v * 1.0f + s.gloss * 0.25f : v * v * s.light[k] + s.gloss;
                    print[k] += std::min(1.f, lit) * al;
                }
                cover += al;
            }
            const float n = float(S * S);
            auto show = [](float v) { return int(std::sqrt(std::clamp(v, 0.f, 1.f)) * 255 + 0.5f); };
            a[x] = qRgb(show(sum[0] / n), show(sum[1] / n), show(sum[2] / n));
            const float al = cover / n;
            b[x] = al <= 0 ? 0 : qPremultiply(qRgba(show(print[0] / cover), show(print[1] / cover), show(print[2] / cover), int(al * 255 + 0.5f)));
        }
    });
    return out;
}

} // namespace Mockup
