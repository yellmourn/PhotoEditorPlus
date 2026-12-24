#include "GradientMesh.h"

#include "Document.h"
#include "Layer.h"

#include <QJsonArray>
#include <QPainter>

#include <algorithm>
#include <array>
#include <cmath>

namespace GradientMesh {

namespace {

using Color = std::array<float, 4>; // red, green, blue times opacity, opacity; 0..1

Color premultiplied(const QColor& c)
{
    const float a = float(c.alphaF());
    return {float(c.redF()) * a, float(c.greenF()) * a, float(c.blueF()) * a, a};
}

// Weights of the four points around a stretch, for a curve through all of them.
std::array<double, 4> weights(double t)
{
    const double t2 = t * t, t3 = t2 * t;
    return {0.5 * (-t3 + 2 * t2 - t), 0.5 * (3 * t3 - 5 * t2 + 2), 0.5 * (-3 * t3 + 4 * t2 + t), 0.5 * (t3 - t2)};
}

// A point of the net; past the edge the net goes straight on.
QPointF node(const Data& d, int r, int c)
{
    if (r < 0)
        return node(d, 0, c) * 2 - node(d, 1, c);
    if (r > d.rows)
        return node(d, d.rows, c) * 2 - node(d, d.rows - 1, c);
    if (c < 0)
        return d.at(r, 0).p * 2 - d.at(r, 1).p;
    if (c > d.columns)
        return d.at(r, d.columns).p * 2 - d.at(r, d.columns - 1).p;
    return d.at(r, c).p;
}

// The sixteen points around a square, ready for many places in it.
struct Patch {
    std::array<QPointF, 16> p;
    std::array<Color, 16> c;
    Color low, high;

    Patch(const Data& d, int row, int column)
    {
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) {
                p[size_t(i * 4 + j)] = node(d, row + i - 1, column + j - 1);
                c[size_t(i * 4 + j)] = premultiplied(d.at(std::clamp(row + i - 1, 0, d.rows), std::clamp(column + j - 1, 0, d.columns)).color);
            }
        low = high = c[5];
        for (size_t k : {6, 9, 10})
            for (size_t n = 0; n < 4; ++n) {
                low[n] = std::min(low[n], c[k][n]);
                high[n] = std::max(high[n], c[k][n]);
            }
    }
    QPointF place(const std::array<double, 4>& u, const std::array<double, 4>& v) const
    {
        QPointF out;
        for (size_t i = 0; i < 4; ++i)
            for (size_t j = 0; j < 4; ++j)
                out += p[i * 4 + j] * (u[i] * v[j]);
        return out;
    }
    // Never past the four corners' colors.
    Color color(const std::array<double, 4>& u, const std::array<double, 4>& v) const
    {
        Color out{};
        for (size_t i = 0; i < 4; ++i)
            for (size_t j = 0; j < 4; ++j)
                for (size_t n = 0; n < 4; ++n)
                    out[n] += c[i * 4 + j][n] * float(u[i] * v[j]);
        for (size_t n = 0; n < 4; ++n)
            out[n] = std::clamp(out[n], low[n], high[n]);
        return out;
    }
};

void square(const Data& d, double row, double column, int* r, int* c, double* u, double* v)
{
    *r = std::clamp(int(std::floor(row)), 0, d.rows - 1);
    *c = std::clamp(int(std::floor(column)), 0, d.columns - 1);
    *u = std::clamp(row - *r, 0.0, 1.0);
    *v = std::clamp(column - *c, 0.0, 1.0);
}

struct Vertex {
    QPointF p;
    Color c;
};

// Colors every pixel whose middle is in the triangle.
void triangle(std::vector<Color>& out, std::vector<uchar>& hit, int w, int h, const Vertex& a, const Vertex& b, const Vertex& c)
{
    const double area = (b.p.x() - a.p.x()) * (c.p.y() - a.p.y()) - (b.p.y() - a.p.y()) * (c.p.x() - a.p.x());
    if (std::fabs(area) < 1e-9)
        return;
    const int y0 = std::max(0, int(std::floor(std::min({a.p.y(), b.p.y(), c.p.y()}) - 0.5)));
    const int y1 = std::min(h - 1, int(std::ceil(std::max({a.p.y(), b.p.y(), c.p.y()}) - 0.5)));
    const int x0 = std::max(0, int(std::floor(std::min({a.p.x(), b.p.x(), c.p.x()}) - 0.5)));
    const int x1 = std::min(w - 1, int(std::ceil(std::max({a.p.x(), b.p.x(), c.p.x()}) - 0.5)));
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            const double px = x + 0.5, py = y + 0.5;
            const double kb = ((px - a.p.x()) * (c.p.y() - a.p.y()) - (py - a.p.y()) * (c.p.x() - a.p.x())) / area;
            const double kc = ((b.p.x() - a.p.x()) * (py - a.p.y()) - (b.p.y() - a.p.y()) * (px - a.p.x())) / area;
            const double ka = 1 - kb - kc;
            if (ka < -1e-6 || kb < -1e-6 || kc < -1e-6)
                continue;
            const size_t i = size_t(y) * size_t(w) + size_t(x);
            for (size_t n = 0; n < 4; ++n)
                out[i][n] = float(ka) * a.c[n] + float(kb) * b.c[n] + float(kc) * c.c[n];
            hit[i] = 1;
        }
}

} // namespace

QJsonObject Data::toJson() const
{
    QJsonArray p;
    for (const Point& x : points)
        p << QJsonArray{std::round(x.p.x() * 100) / 100, std::round(x.p.y() * 100) / 100, x.color.name(QColor::HexArgb)};
    return {{"kind", "mesh"}, {"rows", rows}, {"columns", columns}, {"points", p}};
}

Data Data::fromJson(const QJsonObject& o)
{
    Data d;
    d.rows = std::clamp(o.value("rows").toInt(), 1, 64);
    d.columns = std::clamp(o.value("columns").toInt(), 1, 64);
    const QJsonArray p = o.value("points").toArray();
    d.points.resize(size_t((d.rows + 1) * (d.columns + 1)));
    for (int i = 0; i < int(d.points.size()) && i < p.size(); ++i) {
        const QJsonArray x = p[i].toArray();
        d.points[size_t(i)] = {{x.at(0).toDouble(), x.at(1).toDouble()}, QColor(x.at(2).toString("#ffffffff"))};
    }
    return d;
}

Data grid(const QRectF& area, int rows, int columns, const QColor& color)
{
    Data d;
    d.rows = std::max(1, rows);
    d.columns = std::max(1, columns);
    for (int r = 0; r <= d.rows; ++r)
        for (int c = 0; c <= d.columns; ++c)
            d.points.push_back({{area.left() + area.width() * c / d.columns, area.top() + area.height() * r / d.rows}, color});
    return d;
}

void sample(Data& d, const QImage& picture, const std::vector<int>& which)
{
    const QImage img = picture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (img.isNull())
        return;
    // The middle color of a small area, a fraction of the way to the next point.
    const double way = std::sqrt(std::fabs(outline(d).boundingRect().width() * outline(d).boundingRect().height()) / (d.rows * d.columns));
    const int r = std::clamp(int(way * 0.08), 0, 24);
    auto one = [&](Point& x) {
        const int cx = std::clamp(int(std::floor(x.p.x())), 0, img.width() - 1), cy = std::clamp(int(std::floor(x.p.y())), 0, img.height() - 1);
        qint64 sum[4] = {0, 0, 0, 0}, n = 0;
        for (int y = std::max(0, cy - r); y <= std::min(img.height() - 1, cy + r); ++y) {
            const QRgb* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int xx = std::max(0, cx - r); xx <= std::min(img.width() - 1, cx + r); ++xx, ++n) {
                sum[0] += qRed(line[xx]);
                sum[1] += qGreen(line[xx]);
                sum[2] += qBlue(line[xx]);
                sum[3] += qAlpha(line[xx]);
            }
        }
        if (n == 0 || sum[3] == 0) {
            x.color.setAlpha(0);
            return;
        }
        auto channel = [&](int i) { return std::clamp(int(std::lround(255.0 * double(sum[i]) / double(sum[3]))), 0, 255); };
        x.color = QColor(channel(0), channel(1), channel(2), int(std::lround(double(sum[3]) / double(n))));
    };
    if (which.empty())
        for (Point& x : d.points)
            one(x);
    for (int i : which)
        if (i >= 0 && i < int(d.points.size()))
            one(d.points[size_t(i)]);
}

QPointF place(const Data& d, double row, double column)
{
    int r, c;
    double u, v;
    square(d, row, column, &r, &c, &u, &v);
    return Patch(d, r, c).place(weights(u), weights(v));
}

QColor color(const Data& d, double row, double column)
{
    int r, c;
    double u, v;
    square(d, row, column, &r, &c, &u, &v);
    const Color k = Patch(d, r, c).color(weights(u), weights(v));
    if (k[3] <= 0.f)
        return QColor(0, 0, 0, 0);
    auto part = [&](size_t n) { return std::clamp(k[n] / k[3], 0.f, 1.f); };
    return QColor::fromRgbF(part(0), part(1), part(2), std::clamp(k[3], 0.f, 1.f));
}

bool locate(const Data& d, const QPointF& p, double* row, double* column)
{
    const int n = 12;
    for (int r = d.rows - 1; r >= 0; --r)
        for (int c = d.columns - 1; c >= 0; --c) {
            const Patch patch(d, r, c);
            std::vector<QPointF> net;
            for (int i = 0; i <= n; ++i)
                for (int j = 0; j <= n; ++j)
                    net.push_back(patch.place(weights(double(i) / n), weights(double(j) / n)));
            for (int i = 0; i < n; ++i)
                for (int j = 0; j < n; ++j) {
                    const QPointF a = net[size_t(i * (n + 1) + j)], b = net[size_t(i * (n + 1) + j + 1)], e = net[size_t((i + 1) * (n + 1) + j)],
                                  f = net[size_t((i + 1) * (n + 1) + j + 1)];
                    // Two triangles; inside one the place follows from its corners.
                    for (int half = 0; half < 2; ++half) {
                        const QPointF o = half ? f : a, x = half ? e - f : b - a, y = half ? b - f : e - a, q = p - o;
                        const double det = x.x() * y.y() - x.y() * y.x();
                        if (std::fabs(det) < 1e-12)
                            continue;
                        const double s = (q.x() * y.y() - q.y() * y.x()) / det, t = (x.x() * q.y() - x.y() * q.x()) / det;
                        if (s < 0 || t < 0 || s + t > 1)
                            continue;
                        *column = c + (half ? j + 1 - s : j + s) / n;
                        *row = r + (half ? i + 1 - t : i + t) / n;
                        return true;
                    }
                }
        }
    return false;
}

QPainterPath line(const Data& d, bool alongRow, int index)
{
    // The curve through the points as Bezier pieces.
    QPainterPath out;
    const int n = alongRow ? d.columns : d.rows;
    auto at = [&](int i) { return alongRow ? node(d, index, i) : node(d, i, index); };
    out.moveTo(at(0));
    for (int i = 0; i < n; ++i)
        out.cubicTo(at(i) + (at(i + 1) - at(i - 1)) / 6, at(i + 1) - (at(i + 2) - at(i)) / 6, at(i + 1));
    return out;
}

QPainterPath outline(const Data& d)
{
    QPainterPath p = line(d, true, 0);
    p.connectPath(line(d, false, d.columns));
    p.connectPath(line(d, true, d.rows).toReversed());
    p.connectPath(line(d, false, 0).toReversed());
    p.closeSubpath();
    p.setFillRule(Qt::WindingFill);
    return p;
}

void insertRow(Data& d, double at)
{
    if (d.rows >= 64)
        return;
    const int after = std::clamp(int(std::floor(at)), 0, d.rows - 1);
    std::vector<Point> line;
    for (int c = 0; c <= d.columns; ++c)
        line.push_back({place(d, at, c), color(d, at, c)});
    d.points.insert(d.points.begin() + (after + 1) * (d.columns + 1), line.begin(), line.end());
    ++d.rows;
}

void insertColumn(Data& d, double at)
{
    if (d.columns >= 64)
        return;
    const int after = std::clamp(int(std::floor(at)), 0, d.columns - 1);
    std::vector<Point> out;
    for (int r = 0; r <= d.rows; ++r)
        for (int c = 0; c <= d.columns; ++c) {
            out.push_back(d.at(r, c));
            if (c == after)
                out.push_back({place(d, r, at), color(d, r, at)});
        }
    d.points = std::move(out);
    ++d.columns;
}

bool removeRow(Data& d, int row)
{
    if (row <= 0 || row >= d.rows)
        return false;
    d.points.erase(d.points.begin() + row * (d.columns + 1), d.points.begin() + (row + 1) * (d.columns + 1));
    --d.rows;
    return true;
}

bool removeColumn(Data& d, int column)
{
    if (column <= 0 || column >= d.columns)
        return false;
    for (int r = d.rows; r >= 0; --r)
        d.points.erase(d.points.begin() + r * (d.columns + 1) + column);
    --d.columns;
    return true;
}

QImage render(const Data& d, const QRect& limits, QPoint* offset)
{
    const QPainterPath edge = outline(d);
    QRectF b = edge.boundingRect();
    for (int r = 0; r <= d.rows; ++r) // (a net that folds over reaches past its edge)
        b |= line(d, true, r).boundingRect();
    const QRect area = b.toAlignedRect().adjusted(-1, -1, 1, 1) & limits;
    if (area.isEmpty() || d.points.empty()) {
        *offset = limits.topLeft();
        QImage none(1, 1, QImage::Format_ARGB32_Premultiplied);
        none.fill(Qt::transparent);
        return none;
    }
    const int w = area.width(), h = area.height();
    std::vector<Color> px(size_t(w) * size_t(h), Color{});
    std::vector<uchar> hit(px.size(), 0);
    for (int r = 0; r < d.rows; ++r)
        for (int c = 0; c < d.columns; ++c) {
            const Patch patch(d, r, c);
            // Pieces of a few pixels each.
            double size = 0;
            for (const auto& [i, j] : {std::pair<size_t, size_t>{5, 6}, {9, 10}, {5, 9}, {6, 10}}) {
                const QPointF e = patch.p[i] - patch.p[j];
                size = std::max(size, std::hypot(e.x(), e.y()));
            }
            const int n = std::clamp(int(size / 6), 4, 160);
            std::vector<std::array<double, 4>> k;
            for (int i = 0; i <= n; ++i)
                k.push_back(weights(double(i) / n));
            std::vector<Vertex> net(size_t((n + 1) * (n + 1)));
            for (int i = 0; i <= n; ++i)
                for (int j = 0; j <= n; ++j)
                    net[size_t(i * (n + 1) + j)] = {patch.place(k[size_t(i)], k[size_t(j)]) - QPointF(area.topLeft()), patch.color(k[size_t(i)], k[size_t(j)])};
            for (int i = 0; i < n; ++i)
                for (int j = 0; j < n; ++j) {
                    const Vertex &a = net[size_t(i * (n + 1) + j)], &e = net[size_t(i * (n + 1) + j + 1)], &f = net[size_t((i + 1) * (n + 1) + j)],
                                 &g = net[size_t((i + 1) * (n + 1) + j + 1)];
                    triangle(px, hit, w, h, a, e, f);
                    triangle(px, hit, w, h, g, f, e);
                }
        }
    // The colors go on a little past the edge, so that the soft edge has something to show.
    for (int pass = 0; pass < 2; ++pass) {
        const std::vector<uchar> old = hit;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y) * size_t(w) + size_t(x);
                if (old[i])
                    continue;
                Color sum{};
                int n = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (x + dx < 0 || y + dy < 0 || x + dx >= w || y + dy >= h)
                            continue;
                        const size_t j = size_t(y + dy) * size_t(w) + size_t(x + dx);
                        if (!old[j])
                            continue;
                        for (size_t k = 0; k < 4; ++k)
                            sum[k] += px[j][k];
                        ++n;
                    }
                if (n) {
                    for (size_t k = 0; k < 4; ++k)
                        px[i][k] = sum[k] / float(n);
                    hit[i] = 2;
                }
            }
    }
    QImage soft(w, h, QImage::Format_ARGB32_Premultiplied);
    soft.fill(Qt::transparent);
    {
        QPainter p(&soft);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(-area.topLeft());
        p.fillPath(edge, Qt::white);
        for (int r = 0; r < d.rows; ++r) { // folds that reach past it
            QPainterPath strip = line(d, true, r);
            strip.connectPath(line(d, true, r + 1).toReversed());
            strip.closeSubpath();
            strip.setFillRule(Qt::WindingFill);
            if (!edge.boundingRect().contains(strip.boundingRect()))
                p.fillPath(strip, Qt::white);
        }
    }
    QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
    static const int dither[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    for (int y = 0; y < h; ++y) {
        QRgb* out = reinterpret_cast<QRgb*>(img.scanLine(y));
        const QRgb* m = reinterpret_cast<const QRgb*>(soft.constScanLine(y));
        for (int x = 0; x < w; ++x) {
            const size_t i = size_t(y) * size_t(w) + size_t(x);
            const float k = hit[i] ? qAlpha(m[x]) / 255.f : 0.f;
            const float noise = (float(dither[y & 3][x & 3]) + 0.5f) / 16.f; // no steps in slow gradients
            const int a = std::clamp(int(px[i][3] * k * 255.f + 0.5f), 0, 255);
            auto part = [&](size_t n) { return std::clamp(int(px[i][n] * k * 255.f + noise), 0, a); };
            out[x] = qRgba(part(0), part(1), part(2), a);
        }
    }
    *offset = area.topLeft();
    return img;
}

bool is(const Layer* l)
{
    return l && l->recipe && !l->isGroup && l->recipe->value("kind").toString() == "mesh";
}

Data data(const Layer* l)
{
    Data d = Data::fromJson(*l->recipe);
    const QJsonArray was = l->recipe->value("drawn").toArray(); // where the picture was put
    const QRectF old(was.at(0).toDouble(), was.at(1).toDouble(), was.at(2).toDouble(), was.at(3).toDouble()), now(l->bounds());
    if (old.width() < 1 || old.height() < 1 || now == old)
        return d;
    for (Point& x : d.points)
        x.p = QPointF(now.left() + (x.p.x() - old.left()) * now.width() / old.width(), now.top() + (x.p.y() - old.top()) * now.height() / old.height());
    return d;
}

void apply(Document* doc, Layer* l, const Data& d)
{
    const QRect before = l->bounds();
    QPoint at;
    l->image = render(d, QRect(QPoint(), doc->size()), &at);
    l->offset = at;
    l->hi = QImage();
    QJsonObject o = d.toJson();
    const QRect r = l->bounds();
    o["drawn"] = QJsonArray{r.x(), r.y(), r.width(), r.height()};
    l->recipe = std::make_shared<const QJsonObject>(o);
    doc->refresh(before | r);
}

} // namespace GradientMesh
