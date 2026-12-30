#include "Lithophane.h"

#include "Parallel.h"
#include "minecraft/AddonFiles.h"
#include "model/ModelRender.h"

#include <QtEndian>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Lithophane {

namespace {

// How fast white plastic swallows light, per millimeter. An estimate for ordinary white PLA: 2.2 mm more let through about a fourteenth.
constexpr double kSwallow = 1.2;
constexpr double kFootThick = 2.4, kFootHigh = 4; // the base, and where the panel rises out of it
constexpr double kMostCells = 1.5e6;

struct Grid { // numbers from the top left
    int w = 0, h = 0;
    std::vector<float> v;
    float at(double x, double y) const // between the middles of the cells; the edge goes on outside
    {
        x = std::clamp(x - 0.5, 0., double(w - 1));
        y = std::clamp(y - 0.5, 0., double(h - 1));
        const int x0 = std::min(int(x), std::max(0, w - 2)), y0 = std::min(int(y), std::max(0, h - 2));
        const int x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
        const float fx = float(x - x0), fy = float(y - y0);
        const float a = v[size_t(y0) * w + x0], b = v[size_t(y0) * w + x1], c = v[size_t(y1) * w + x0], d = v[size_t(y1) * w + x1];
        return (a + (b - a) * fx) * (1 - fy) + (c + (d - c) * fx) * fy;
    }
};

// Which cells of the old size make up each cell of the new one.
struct Share {
    int first;
    std::vector<float> weight;
};
std::vector<Share> shares(int from, int to)
{
    std::vector<Share> out(to);
    const double k = double(from) / to, reach = std::max(1., k);
    for (int i = 0; i < to; ++i) {
        const double mid = (i + 0.5) * k - 0.5;
        const int a = std::clamp(int(std::ceil(mid - reach)), 0, from - 1), b = std::clamp(int(std::floor(mid + reach)), a, from - 1);
        out[i].first = a;
        double sum = 0;
        for (int x = a; x <= b; ++x) {
            const double w = std::max(1e-6, 1 - std::abs(x - mid) / reach);
            out[i].weight.push_back(float(w));
            sum += w;
        }
        for (float& w : out[i].weight)
            w = float(w / sum);
    }
    return out;
}

// The photo's light in w x h cells. See-through places count as white.
Grid measured(const QImage& photo, int w, int h)
{
    const QImage img = photo.convertToFormat(QImage::Format_RGBA64_Premultiplied);
    std::vector<float> linear(4096);
    for (int i = 0; i < 4096; ++i) {
        const double c = i / 4095.;
        linear[i] = float(c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4));
    }
    const std::vector<Share> across = shares(img.width(), w), down = shares(img.height(), h);
    std::vector<float> rows(size_t(w) * img.height());
    parallelBands(0, img.height() - 1, img.width(), [&](int a, int b) {
        std::vector<float> line(img.width());
        for (int y = a; y <= b; ++y) {
            const QRgba64* in = reinterpret_cast<const QRgba64*>(img.constScanLine(y));
            for (int x = 0; x < img.width(); ++x) {
                const int white = 65535 - in[x].alpha();
                auto part = [&](int c) { return linear[std::min(65535, c + white) >> 4]; };
                line[x] = 0.2126f * part(in[x].red()) + 0.7152f * part(in[x].green()) + 0.0722f * part(in[x].blue());
            }
            float* out = rows.data() + size_t(y) * w;
            for (int x = 0; x < w; ++x) {
                float s = 0;
                for (size_t i = 0; i < across[x].weight.size(); ++i)
                    s += across[x].weight[i] * line[across[x].first + i];
                out[x] = s;
            }
        }
    });
    Grid g{w, h, std::vector<float>(size_t(w) * h)};
    parallelBands(0, h - 1, w * 4, [&](int a, int b) {
        for (int y = a; y <= b; ++y) {
            float* out = g.v.data() + size_t(y) * w;
            for (size_t i = 0; i < down[y].weight.size(); ++i) {
                const float* in = rows.data() + size_t(down[y].first + i) * w;
                for (int x = 0; x < w; ++x)
                    out[x] += down[y].weight[i] * in[x];
            }
        }
    });
    return g;
}

// Soft, by about `radius` cells (which may be a fraction).
void blur(Grid& g, double radius)
{
    if (radius < 0.05)
        return;
    const int n = int(std::ceil(radius * 2.5));
    std::vector<float> k(n + 1);
    float sum = 0;
    for (int i = 0; i <= n; ++i) {
        k[i] = float(std::exp(-i * i / (2 * radius * radius)));
        sum += i ? 2 * k[i] : k[i];
    }
    for (float& v : k)
        v /= sum;
    std::vector<float> t(g.v.size());
    const int w = g.w, h = g.h;
    parallelBands(0, h - 1, w * n, [&](int a, int b) {
        for (int y = a; y <= b; ++y)
            for (int x = 0; x < w; ++x) {
                const float* in = g.v.data() + size_t(y) * w;
                float s = in[x] * k[0];
                for (int i = 1; i <= n; ++i)
                    s += k[i] * (in[std::max(0, x - i)] + in[std::min(w - 1, x + i)]);
                t[size_t(y) * w + x] = s;
            }
    });
    parallelBands(0, h - 1, w * n, [&](int a, int b) {
        for (int y = a; y <= b; ++y)
            for (int x = 0; x < w; ++x) {
                float s = t[size_t(y) * w + x] * k[0];
                for (int i = 1; i <= n; ++i)
                    s += k[i] * (t[size_t(std::max(0, y - i)) * w + x] + t[size_t(std::min(h - 1, y + i)) * w + x]);
                g.v[size_t(y) * w + x] = s;
            }
    });
}

double frameDepth(const Settings& s) { return s.thick + (s.frame > 0 ? 1 : 0); }

// The panel laid out flat: x to the right, y up from the bottom edge.
struct Panel {
    Settings s;
    double pw = 0, ph = 0;   // the picture
    double w = 0, h = 0;     // everything
    double left = 0, low = 0; // where the picture starts
    double base = 0, deep = 0; // the base's height, and how far it sticks out on both sides
    double pitch = 0.3;
    Grid thick;              // of the picture

    Panel(const QImage& photo, const Settings& settings, double least) : s(settings)
    {
        const double shape = double(photo.height()) / photo.width();
        const bool lamp = s.shape == Lamp;
        left = lamp ? 0 : s.frame;
        // (A lamp's picture is measured halfway through the plastic.)
        w = lamp ? kTurn * (s.width / 2 - frameDepth(s) + (s.thin + s.thick) / 2) : s.width;
        pw = w - 2 * left;
        ph = pw * shape;
        base = s.shape == Flat && s.foot ? kFootHigh : 0;
        low = base + s.frame;
        h = low + ph + s.frame;
        deep = base > 0 ? std::clamp(h * 0.12, 10., 30.) : 0;
        pitch = std::max({s.detail, least, std::sqrt(w * h / kMostCells)});

        thick = measured(photo, std::max(4, int(std::lround(pw / pitch))), std::max(4, int(std::lround(ph / pitch))));
        for (float& v : thick.v)
            v = std::pow(std::max(0.f, v), 1 / 2.2f);
        if (s.stretch) {
            // (A few specks don't count.)
            std::vector<float> order = thick.v;
            auto nth = [&](double part) {
                const auto at = order.begin() + std::ptrdiff_t(part * double(order.size() - 1));
                std::nth_element(order.begin(), at, order.end());
                return *at;
            };
            const float dark = nth(0.003), bright = nth(0.997);
            if (bright - dark > 0.05f)
                for (float& v : thick.v)
                    v = std::clamp((v - dark) / (bright - dark), 0.f, 1.f);
        }
        const double cell = pw / thick.w;
        blur(thick, s.smooth * 0.01 / cell);
        if (s.sharpen > 0) {
            Grid soft = thick;
            blur(soft, 0.9 / cell);
            const float k = float(s.sharpen) / 50;
            for (size_t i = 0; i < thick.v.size(); ++i)
                thick.v[i] += k * (thick.v[i] - soft.v[i]);
        }
        const double gamma = std::pow(2., -s.brightness / 60.), k = std::pow(2.5, s.contrast / 100.);
        for (float& v : thick.v) {
            const double c = std::pow(std::clamp(double(v), 0., 1.), gamma);
            const double g = std::clamp(0.5 + (c - 0.5) * k, 0., 1.);
            v = float(thickness(std::pow(g, 2.2), s));
        }
    }
    static constexpr double kTurn = 6.283185307179586;

    double rise(double y) const { return base > 0 ? std::clamp((base - y) / (base - kFootThick), 0., 1.) : 0; } // 1 = in the base
    double front(double x, double y) const
    {
        const double px = x - left, py = y - low;
        const double cell = pw / thick.w;
        const double t = thick.at(px / cell, (ph - py) * thick.h / ph);
        // The frame starts with a slope of 45 degrees, so that it can be printed upright without supports.
        const double out = std::max({0., -px, px - pw, -py, py - ph});
        const double here = out > 0 ? std::min(frameDepth(s), t + out) : t;
        const double b = rise(y);
        return here + (deep - here) * b;
    }
    double back(double y) const { return -deep * rise(y); }
    std::array<float, 3> place(double x, double y, double z) const
    {
        double X = x - w / 2, Z = z;
        if (s.shape != Flat) {
            const double r = s.shape == Lamp ? s.width / 2 - frameDepth(s) : w / qDegreesToRadians(s.curve);
            const double a = s.shape == Lamp ? kTurn * (x / w - 0.5) : X / r;
            X = std::sin(a) * (r + z);
            Z = std::cos(a) * (r + z);
            if (s.shape == Curved)
                Z -= r;
        }
        // Whole micrometers: both file formats then hold the same places.
        auto whole = [](double v) { return float(std::round(v * 1000) / 1000); };
        return {whole(X), whole(y), whole(Z)};
    }
};

Mesh meshOf(const Panel& p)
{
    Mesh m;
    const bool round = p.s.shape == Lamp;
    const int nx = std::max(4, int(std::lround(p.w / p.pitch))) + (round ? 0 : 1);
    std::vector<double> ys;
    if (p.base > 0)
        ys = {0, kFootThick};
    const int steps = std::max(4, int(std::lround((p.h - p.base) / p.pitch)));
    for (int i = 0; i <= steps; ++i)
        ys.push_back(p.base + (p.h - p.base) * i / steps);
    const int ny = int(ys.size());
    // The smooth back needs only the rows where it bends.
    std::vector<int> rows{0};
    if (p.base > 0)
        rows.insert(rows.end(), {1, 2});
    rows.push_back(ny - 1);
    std::vector<double> xs(nx);
    for (int i = 0; i < nx; ++i)
        xs[i] = p.w * i / (round ? nx : nx - 1);

    const size_t n = size_t(nx) * ny;
    m.points.resize(n);
    m.places.resize(n);
    std::vector<float> depth(n);
    parallelBands(0, ny - 1, nx * 8, [&](int a, int b) {
        for (int j = a; j <= b; ++j)
            for (int i = 0; i < nx; ++i) {
                const size_t at = size_t(j) * nx + i;
                depth[at] = float(p.front(xs[i], ys[j]));
                m.points[at] = p.place(xs[i], ys[j], depth[at]);
                m.places[at] = {float(xs[i] / p.w), float(1 - ys[j] / p.h)};
            }
    });
    auto F = [&](int i, int j) { return quint32(size_t(j) * nx + (round ? i % nx : i)); };
    const int cells = round ? nx : nx - 1;
    m.triangles.reserve(n * 2 + size_t(nx + ny) * 8);
    for (int j = 0; j + 1 < ny; ++j)
        for (int i = 0; i < cells; ++i) {
            const quint32 a = F(i, j), b = F(i + 1, j), c = F(i + 1, j + 1), d = F(i, j + 1);
            if (std::abs(depth[a] - depth[c]) <= std::abs(depth[b] - depth[d])) {
                m.triangles.push_back({a, b, c});
                m.triangles.push_back({a, c, d});
            } else {
                m.triangles.push_back({a, b, d});
                m.triangles.push_back({b, c, d});
            }
        }
    m.front = m.triangles.size();

    // The back, with every place along the open edges, because the walls need them.
    std::vector<std::vector<quint32>> back(rows.size());
    std::vector<quint32> side[2];
    for (int e = 0; e < 2 && !round; ++e)
        side[e].resize(ny);
    size_t next = 0;
    for (int j = 0; j < ny; ++j) {
        const bool all = rows[next] == j;
        for (int i = 0; i < nx; ++i) {
            const bool edge = !round && (i == 0 || i == nx - 1);
            if (!all && !edge)
                continue;
            const quint32 at = quint32(m.points.size());
            m.points.push_back(p.place(xs[i], ys[j], p.back(ys[j])));
            if (all)
                back[next].push_back(at);
            if (edge)
                side[i ? 1 : 0][j] = at;
        }
        if (all)
            ++next;
    }
    auto add = [&](quint32 a, quint32 b, quint32 c) { m.triangles.push_back({a, b, c}); };
    for (size_t r = 0; r + 1 < rows.size(); ++r) {
        const auto &lo = back[r], &hi = back[r + 1];
        for (int i = 0; i < cells; ++i) {
            const int k = (i + 1) % nx;
            if (!round && i == 0) {
                add(lo[1], side[0][rows[r + 1]], hi[1]);
                for (int j = rows[r]; j < rows[r + 1]; ++j)
                    add(lo[1], side[0][j], side[0][j + 1]);
            } else if (!round && i == cells - 1) {
                add(lo[i], hi[i], side[1][rows[r + 1]]);
                for (int j = rows[r]; j < rows[r + 1]; ++j)
                    add(lo[i], side[1][j + 1], side[1][j]);
            } else {
                add(lo[i], hi[k], lo[k]);
                add(lo[i], hi[i], hi[k]);
            }
        }
    }
    m.back = m.triangles.size();
    const auto &bottom = back.front(), &top = back.back();
    for (int i = 0; i < cells; ++i) {
        const int k = (i + 1) % nx, t = ny - 1;
        add(F(i + 1, 0), F(i, 0), bottom[i]);
        add(F(i + 1, 0), bottom[i], bottom[k]);
        add(F(i, t), F(i + 1, t), top[k]);
        add(F(i, t), top[k], top[i]);
    }
    if (!round)
        for (int j = 0; j + 1 < ny; ++j) {
            add(F(0, j), F(0, j + 1), side[0][j + 1]);
            add(F(0, j), side[0][j + 1], side[0][j]);
            add(F(nx - 1, j + 1), F(nx - 1, j), side[1][j]);
            add(F(nx - 1, j + 1), side[1][j], side[1][j + 1]);
        }

    std::array<float, 3> low = m.points[0], high = low;
    for (const auto& q : m.points)
        for (int i = 0; i < 3; ++i) {
            low[i] = std::min(low[i], q[i]);
            high[i] = std::max(high[i], q[i]);
        }
    for (int i = 0; i < 3; ++i)
        m.size[i] = double(high[i]) - low[i];
    double six = 0;
    for (const auto& t : m.triangles) {
        const auto &a = m.points[t[0]], &b = m.points[t[1]], &c = m.points[t[2]];
        six += double(a[0]) * (double(b[1]) * c[2] - double(b[2]) * c[1]) - double(a[1]) * (double(b[0]) * c[2] - double(b[2]) * c[0]) + double(a[2]) * (double(b[0]) * c[1] - double(b[1]) * c[0]);
    }
    m.volume = six / 6000;
    return m;
}

// Where the points go on the print bed: Z up, the corner of everything at zero.
std::vector<std::array<float, 3>> onBed(const Mesh& m, const Settings& s)
{
    std::vector<std::array<float, 3>> out = m.points;
    if (!(s.shape == Flat && !s.foot && s.lying))
        for (auto& p : out)
            p = {p[0], -p[2], p[1]};
    std::array<float, 3> low = out[0];
    for (const auto& p : out)
        for (int i = 0; i < 3; ++i)
            low[i] = std::min(low[i], p[i]);
    for (auto& p : out)
        for (int i = 0; i < 3; ++i)
            p[i] = float(std::round((double(p[i]) - low[i]) * 1000) / 1000);
    return out;
}

QByteArray stl(const Mesh& m, const std::vector<std::array<float, 3>>& points)
{
    QByteArray out(84 + qsizetype(m.triangles.size()) * 50, '\0');
    constexpr char kHead[] = "Lithophane made with PhotoEditorPlus, in millimeters"; // (must not start with "solid")
    std::memcpy(out.data(), kHead, sizeof kHead - 1);
    qToLittleEndian(quint32(m.triangles.size()), out.data() + 80);
    char* at = out.data() + 84;
    for (const auto& t : m.triangles) {
        const auto &a = points[t[0]], &b = points[t[1]], &c = points[t[2]];
        QVector3D n = QVector3D::crossProduct(QVector3D(b[0] - a[0], b[1] - a[1], b[2] - a[2]), QVector3D(c[0] - a[0], c[1] - a[1], c[2] - a[2]));
        n /= std::max(1e-12f, n.length());
        const float v[12] = {n.x(), n.y(), n.z(), a[0], a[1], a[2], b[0], b[1], b[2], c[0], c[1], c[2]};
        for (int i = 0; i < 12; ++i)
            qToLittleEndian(v[i], at + i * 4);
        at += 50;
    }
    return out;
}

void number(QByteArray& out, float v) // three digits behind the point, never negative
{
    const quint32 n = quint32(std::lround(double(v) * 1000));
    char t[16];
    int at = 16;
    quint32 left = n;
    for (int i = 0; i < 3 || left > 0 || i == 3; ++i) {
        if (i == 3)
            t[--at] = '.';
        t[--at] = char('0' + left % 10);
        left /= 10;
    }
    out.append(t + at, 16 - at);
}

QByteArray threeMf(const Mesh& m, const std::vector<std::array<float, 3>>& points)
{
    QByteArray x;
    x.reserve(qsizetype(m.points.size()) * 50 + qsizetype(m.triangles.size()) * 50 + 2000);
    x += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<model unit=\"millimeter\" xml:lang=\"en-US\" xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\">\n"
         "<metadata name=\"Title\">Lithophane</metadata>\n<metadata name=\"Application\">PhotoEditorPlus</metadata>\n"
         "<resources><object id=\"1\" name=\"Lithophane\" type=\"model\"><mesh><vertices>\n";
    for (const auto& p : points) {
        x += "<vertex x=\"";
        number(x, p[0]);
        x += "\" y=\"";
        number(x, p[1]);
        x += "\" z=\"";
        number(x, p[2]);
        x += "\"/>\n";
    }
    x += "</vertices><triangles>\n";
    for (const auto& t : m.triangles) {
        x += "<triangle v1=\"";
        x += QByteArray::number(t[0]);
        x += "\" v2=\"";
        x += QByteArray::number(t[1]);
        x += "\" v3=\"";
        x += QByteArray::number(t[2]);
        x += "\"/>\n";
    }
    x += "</triangles></mesh></object></resources>\n<build><item objectid=\"1\"/></build>\n</model>\n";
    return AddonFiles::makeZip({
        {"[Content_Types].xml", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                                "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
                                "<Default Extension=\"model\" ContentType=\"application/vnd.ms-package.3dmanufacturing-3dmodel+xml\"/></Types>\n"},
        {"_rels/.rels", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                        "<Relationship Target=\"/3D/3dmodel.model\" Id=\"rel0\" Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\"/></Relationships>\n"},
        {"3D/3dmodel.model", x},
    });
}

} // namespace

Settings Settings::from(const QJsonObject& o)
{
    Settings s;
    const QString kind = o.value("shape").toString();
    s.shape = kind == "lamp" ? Lamp : kind == "curved" ? Curved : Flat;
    s.width = std::clamp(o.value(s.shape == Lamp ? "across" : "width").toDouble(s.shape == Lamp ? 80 : 120), 30., 1000.);
    s.curve = std::clamp(o.value("curve").toDouble(120), 10., 300.);
    s.thin = std::clamp(o.value("thin").toDouble(0.8), 0.3, 5.);
    s.thick = std::clamp(o.value("thick").toDouble(3), s.thin + 0.4, 12.);
    s.frame = std::clamp(o.value("frame").toDouble(4), 0., s.width / 4);
    s.foot = s.shape == Flat && o.value("foot").toBool(true);
    s.lying = s.shape == Flat && !s.foot && o.value("lying").toBool();
    constexpr double kDetail[] = {0.2, 0.3, 0.5};
    s.detail = kDetail[std::clamp(o.value("detail").toInt(1), 0, 2)];
    s.stretch = o.value("stretch").toBool(true);
    s.brightness = std::clamp(o.value("brightness").toInt(), -100, 100);
    s.contrast = std::clamp(o.value("contrast").toInt(), -100, 100);
    s.sharpen = std::clamp(o.value("sharpen").toInt(30), 0, 100);
    s.smooth = std::clamp(o.value("smooth").toInt(), 0, 100);
    return s;
}

double light(double thickness, const Settings& s) { return std::exp(-kSwallow * (thickness - s.thin)); }

double thickness(double gray, const Settings& s)
{
    // The thickest plastic still lets some light through. All grays move up a little for that, so that dark places keep their detail.
    const double least = light(s.thick, s);
    return s.thin - std::log(least + (1 - least) * std::clamp(gray, 0., 1.)) / kSwallow;
}

Mesh build(const QImage& photo, const Settings& s) { return meshOf(Panel(photo, s, 0)); }

QByteArray file(const Mesh& mesh, const Settings& s, const QString& ending)
{
    const auto points = onBed(mesh, s);
    return ending == "stl" ? stl(mesh, points) : threeMf(mesh, points);
}

Preview::Preview(const QImage& photo, const Settings& s) : m_settings(s)
{
    const double about = s.shape == Lamp ? s.width * 3.2 : s.width;
    const double tall = double(photo.height()) / photo.width();
    // The shape in rough steps, its thickness as fine as the printer will get it (or as the screen can show).
    const Panel rough(photo, s, about * std::sqrt(std::max(0.05, tall)) / 260);
    m_mesh = meshOf(rough);
    const Panel fine(photo, s, about * std::max(1., tall) / 1100);
    m_w = std::max(2, int(fine.w / fine.pitch));
    m_h = std::max(2, int(fine.h / fine.pitch));
    m_pitchX = fine.w / m_w;
    m_pitchY = fine.h / m_h;
    m_thick.resize(size_t(m_w) * m_h);
    parallelBands(0, m_h - 1, m_w * 8, [&](int a, int b) {
        for (int y = a; y <= b; ++y)
            for (int x = 0; x < m_w; ++x)
                m_thick[size_t(y) * m_w + x] = float(fine.front((x + 0.5) * m_pitchX, fine.h - (y + 0.5) * m_pitchY) - fine.back(fine.h - (y + 0.5) * m_pitchY));
    });
    auto model = std::make_shared<Model3d>();
    model->points.reserve(qsizetype(m_mesh.points.size()));
    for (const auto& p : m_mesh.points)
        model->points << QVector3D(p[0], p[1], p[2]);
    model->low = model->high = model->points[0];
    for (const QVector3D& p : std::as_const(model->points))
        for (int i = 0; i < 3; ++i) {
            model->low[i] = std::min(model->low[i], p[i]);
            model->high[i] = std::max(model->high[i], p[i]);
        }
    model->triangles.reserve(qsizetype(m_mesh.triangles.size()));
    for (const auto& t : m_mesh.triangles) {
        Model3d::Triangle q;
        for (int i = 0; i < 3; ++i)
            q.v[i] = int(t[i]);
        model->triangles << q;
    }
    model->uvs.resize(model->triangles.size() * 3); // (unused here)
    m_model = model;
}

QImage Preview::draw(double yaw, double pitch, bool lit, const QSize& size) const
{
    ModelCamera camera;
    camera.fov = 28;
    camera.frame(*m_model);
    camera.yaw = yaw;
    camera.pitch = pitch;
    // As large as the picture allows: the box around the panel instead of the ball around it.
    const double half = std::tan(qDegreesToRadians(camera.fov / 2)), aspect = double(size.width()) / size.height();
    double need = 0;
    for (int i = 0; i < 8; ++i) {
        const QVector3D q = QVector3D(i & 1 ? m_model->high.x() : m_model->low.x(), i & 2 ? m_model->high.y() : m_model->low.y(), i & 4 ? m_model->high.z() : m_model->low.z()) - camera.target;
        const double ahead = QVector3D::dotProduct(q, camera.direction());
        need = std::max({need, ahead + std::abs(QVector3D::dotProduct(q, camera.up())) / half, ahead + std::abs(QVector3D::dotProduct(q, camera.right())) / (half * aspect)});
    }
    camera.distance = need * 1.08;
    ModelRender render;
    render.setModel(m_model);
    render.trace(ModelProjection(camera, size));

    QImage out(size, QImage::Format_RGB32);
    const QVector3D lamp = (camera.direction() * 0.55f + camera.up() * 0.5f - camera.right() * 0.65f).normalized();
    std::vector<uchar> seen(4097); // light -> screen
    for (int i = 0; i <= 4096; ++i) {
        const double c = i / 4096.;
        seen[i] = uchar(std::lround(255 * (c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1 / 2.4) - 0.055)));
    }
    auto screen = [&](double v) { return int(seen[size_t(std::clamp(v, 0., 1.) * 4096)]); };
    const double curve = m_settings.shape == Lamp ? Panel::kTurn : m_settings.shape == Curved ? qDegreesToRadians(m_settings.curve) : 0;
    parallelBands(0, size.height() - 1, size.width() * 8, [&](int first, int last) {
        for (int y = first; y <= last; ++y) {
            QRgb* line = reinterpret_cast<QRgb*>(out.scanLine(y));
            const double down = double(y) / size.height();
            const QRgb empty = lit ? qRgb(22 - int(8 * down), 20 - int(8 * down), 20 - int(8 * down)) : qRgb(96 - int(30 * down), 100 - int(30 * down), 106 - int(30 * down));
            for (int x = 0; x < size.width(); ++x) {
                const ModelRender::Pixel& px = render.at(x, y);
                if (px.triangle < 0) {
                    line[x] = empty;
                    continue;
                }
                const auto& t = m_mesh.triangles[size_t(px.triangle)];
                const bool front = size_t(px.triangle) < m_mesh.front;
                double through = size_t(px.triangle) < m_mesh.back ? 0.75 : 0.03; // (the edges are far from the light)
                QVector3D n;
                if (front) {
                    const auto &a = m_mesh.places[t[0]], &b = m_mesh.places[t[1]], &c = m_mesh.places[t[2]];
                    // (Around the lamp's seam the last cell goes back to the start.)
                    const float bu = b[0] + (b[0] - a[0] > 0.5f ? -1 : a[0] - b[0] > 0.5f ? 1 : 0), cu = c[0] + (c[0] - a[0] > 0.5f ? -1 : a[0] - c[0] > 0.5f ? 1 : 0);
                    double u = a[0] + (bu - a[0]) * px.b + (cu - a[0]) * px.c;
                    const double v = a[1] + (b[1] - a[1]) * px.b + (c[1] - a[1]) * px.c;
                    u -= std::floor(u) * (m_settings.shape == Lamp ? 1 : 0);
                    const double tx = std::clamp(u * m_w - 0.5, 0., m_w - 1.001), ty = std::clamp(v * m_h - 0.5, 0., m_h - 1.001);
                    const int x0 = std::min(int(tx), m_w - 2), y0 = std::min(int(ty), m_h - 2);
                    const float* p = m_thick.data() + size_t(y0) * m_w + x0;
                    const double fx = tx - x0, fy = ty - y0;
                    const double h = (p[0] * (1 - fx) + p[1] * fx) * (1 - fy) + (p[m_w] * (1 - fx) + p[m_w + 1] * fx) * fy;
                    through = light(h, m_settings);
                    if (!lit) {
                        const double sx = ((p[1] - p[0]) * (1 - fy) + (p[m_w + 1] - p[m_w]) * fy) / m_pitchX, sy = ((p[m_w] - p[0]) * (1 - fx) + (p[m_w + 1] - p[1]) * fx) / m_pitchY;
                        n = QVector3D(float(-sx), float(sy), 1).normalized();
                        const double turn = curve * (u - 0.5);
                        n = QVector3D(float(n.x() * std::cos(turn) + n.z() * std::sin(turn)), n.y(), float(n.z() * std::cos(turn) - n.x() * std::sin(turn)));
                    }
                } else if (!lit) {
                    const QVector3D &a = m_model->points[int(t[0])], &b = m_model->points[int(t[1])], &c = m_model->points[int(t[2])];
                    n = QVector3D::crossProduct(b - a, c - a).normalized();
                }
                if (lit) {
                    // A warm light bulb in a dark room.
                    line[x] = qRgb(screen(through + 0.004), screen(through * 0.84 + 0.0035), screen(through * 0.62 + 0.003));
                } else {
                    const double bright = 0.16 + 0.72 * std::max(0.f, QVector3D::dotProduct(n, lamp));
                    line[x] = qRgb(screen(bright), screen(bright * 0.985), screen(bright * 0.95));
                }
            }
        }
    });
    return out;
}

} // namespace Lithophane
