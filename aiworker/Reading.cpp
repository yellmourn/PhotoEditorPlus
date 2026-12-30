// Edit Text in Photo: finds the lines of text in a picture and reads them (PP-OCRv6: one model marks where text is, another
// one reads a line at a time).
#include "Tasks.h"

#include "../src/ai/AiCatalog.h"

#include <QFile>
#include <QJsonArray>
#include <QPainter>
#include <QPolygonF>

#include <algorithm>
#include <cmath>

namespace Ai {
namespace {

// The characters the reading model knows, in its order: the "character_dict" list of the .yml file it comes with.
QStringList alphabet(const QString& file)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QStringList out;
    bool in = false;
    for (QString line : QString::fromUtf8(f.readAll()).split('\n')) {
        if (line.endsWith('\r'))
            line.chop(1);
        if (!in) {
            in = line.contains("character_dict:");
            continue;
        }
        if (!line.startsWith("  - "))
            break;
        QString c = line.mid(4);
        if (c.size() >= 2 && c.startsWith('\'') && c.endsWith('\'')) {
            c = c.mid(1, c.size() - 2).replace("''", "'");
        } else if (c.size() >= 2 && c.startsWith('"') && c.endsWith('"')) {
            c = c.mid(1, c.size() - 2);
            if (c.startsWith("\\u") || c.startsWith("\\x"))
                c = QString(QChar(ushort(c.mid(2).toUInt(nullptr, 16))));
            else if (c.startsWith('\\'))
                c = c.mid(1);
        }
        out << c;
    }
    return out;
}

double across(const QPointF& a, const QPointF& b) { return a.x() * b.y() - a.y() * b.x(); }

std::vector<QPointF> hullOf(std::vector<QPointF> p)
{
    std::sort(p.begin(), p.end(), [](const QPointF& a, const QPointF& b) { return a.x() < b.x() || (a.x() == b.x() && a.y() < b.y()); });
    if (p.size() < 3)
        return p;
    std::vector<QPointF> h(p.size() * 2);
    size_t n = 0;
    for (size_t i = 0; i < p.size(); ++i) {
        while (n >= 2 && across(h[n - 1] - h[n - 2], p[i] - h[n - 2]) <= 0)
            --n;
        h[n++] = p[i];
    }
    for (size_t i = p.size() - 1, lower = n + 1; i-- > 0;) {
        while (n >= lower && across(h[n - 1] - h[n - 2], p[i] - h[n - 2]) <= 0)
            --n;
        h[n++] = p[i];
    }
    h.resize(n - 1);
    return h;
}

struct Box {
    QPointF u, v;          // along and down, one long
    double u0, u1, v0, v1; // extent
    double area() const { return (u1 - u0) * (v1 - v0); }
    QPolygonF quad() const { return {u * u0 + v * v0, u * u1 + v * v0, u * u1 + v * v1, u * u0 + v * v1}; }
};

// The smallest turned box around the points; the top is the side that is closest to up.
Box smallestBox(const std::vector<QPointF>& hull)
{
    Box best{{1, 0}, {0, 1}, 0, 1e9, 0, 1e9};
    for (size_t i = 0; i < hull.size(); ++i) {
        const QPointF e = hull[(i + 1) % hull.size()] - hull[i];
        const double len = std::hypot(e.x(), e.y());
        if (len < 1e-6)
            continue;
        Box b{e / len, {}, 1e9, -1e9, 1e9, -1e9};
        // Of the four ways to look at a box: along to the right, not steeper than 45 degrees.
        while (std::abs(b.u.y()) > std::abs(b.u.x()) + 1e-9 || b.u.x() < 0)
            b.u = QPointF(-b.u.y(), b.u.x());
        b.v = QPointF(-b.u.y(), b.u.x());
        for (const QPointF& p : hull) {
            const double x = p.x() * b.u.x() + p.y() * b.u.y(), y = p.x() * b.v.x() + p.y() * b.v.y();
            b.u0 = std::min(b.u0, x);
            b.u1 = std::max(b.u1, x);
            b.v0 = std::min(b.v0, y);
            b.v1 = std::max(b.v1, y);
        }
        if (b.area() < best.area())
            best = b;
    }
    return best;
}

QImage straightened(const QImage& rgb, const QPolygonF& quad, const QSize& size)
{
    QTransform toLine;
    if (!QTransform::quadToQuad(quad, QPolygonF({{0, 0}, {double(size.width()), 0}, {double(size.width()), double(size.height())}, {0, double(size.height())}}), toLine))
        return {};
    // A line much larger than the model's 48 pixels is made smaller first, or its edges would turn jagged.
    const double shrink = std::hypot(quad[3].x() - quad[0].x(), quad[3].y() - quad[0].y()) / size.height();
    const QRect area = quad.boundingRect().toAlignedRect().adjusted(-4, -4, 4, 4) & rgb.rect();
    if (area.isEmpty())
        return {};
    QImage part = rgb.copy(area);
    QTransform back = QTransform::fromTranslate(area.x(), area.y());
    if (shrink > 1.5) {
        const QSize s(std::max(1, int(part.width() / shrink)), std::max(1, int(part.height() / shrink)));
        back = QTransform::fromScale(double(part.width()) / s.width(), double(part.height()) / s.height()) * back;
        part = part.scaled(s, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    QImage out(size, QImage::Format_RGB888);
    out.fill(QColor(127, 127, 127));
    QPainter p(&out);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.setTransform(back * toLine);
    p.drawImage(0, 0, part);
    return out;
}

} // namespace

// info "lines": [{"text", "score", "quad": [x, y of the corners, from the top left one clockwise]}], from top to bottom.
Result Worker::read(Job& job)
{
    Result r;
    const AiCatalog::Model* m = AiCatalog::findModel(job.modelId);
    if (!m) {
        r.error = "The selected model isn't in the catalog.";
        return r;
    }
    const QStringList letters = alphabet(AiCatalog::modelFile(*m, "alphabet"));
    if (letters.isEmpty()) {
        r.error = "The list of letters that belongs to the reading model is missing.";
        return r;
    }
    Session* find = session(m->id, AiCatalog::modelFile(*m, "find"), &r.error);
    Session* reader = find ? session(m->id, AiCatalog::modelFile(*m, "read"), &r.error) : nullptr;
    if (!reader)
        return r;
    // Empty places count as white.
    QImage rgb(job.image.size(), QImage::Format_RGB888);
    rgb.fill(Qt::white);
    {
        QPainter p(&rgb);
        p.drawImage(0, 0, job.image);
    }
    const int longest = m->spec.value("size").toInt(1600), shortest = 640;
    double k = std::min(1.0, double(longest) / std::max(rgb.width(), rgb.height()));
    if (std::min(rgb.width(), rgb.height()) < shortest) // small pictures are looked at enlarged
        k = std::min({double(shortest) / std::min(rgb.width(), rgb.height()), double(longest) / std::max(rgb.width(), rgb.height()), 3.0});
    auto fit = [k](int v) { return std::max(1, int(std::lround(v * k / 32))) * 32; };
    const int w = fit(rgb.width()), h = fit(rgb.height());
    std::vector<Tensor> out;
    if (!find->run({{find->inputs().front().name, toTensor(rgb.scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation), m->spec.value("input").toObject())}}, out, &r.error))
        return r;
    if (out.empty() || out[0].f.size() != size_t(w) * h) {
        r.error = "The model's answer has an unexpected shape.";
        return r;
    }
    if (job.progress)
        job.progress(0.5);
    // Every island in the map of likely text is a line.
    const std::vector<float>& map = out[0].f;
    const double sx = double(rgb.width()) / w, sy = double(rgb.height()) / h;
    std::vector<uchar> seen(map.size(), 0);
    std::vector<int> stack;
    std::vector<QPolygonF> quads;
    for (int start = 0; start < w * h; ++start) {
        if (seen[size_t(start)] || map[size_t(start)] < 0.2f)
            continue;
        std::vector<QPointF> edge;
        double sum = 0;
        int count = 0;
        stack.assign(1, start);
        seen[size_t(start)] = 1;
        while (!stack.empty()) {
            const int at = stack.back(), x = at % w, y = at / w;
            stack.pop_back();
            sum += map[size_t(at)];
            ++count;
            bool rim = false;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = x + dx, ny = y + dy;
                    if (nx < 0 || ny < 0 || nx >= w || ny >= h || map[size_t(ny) * w + nx] < 0.2f) {
                        rim = true;
                        continue;
                    }
                    uchar& s = seen[size_t(ny) * w + nx];
                    if (!s) {
                        s = 1;
                        stack.push_back(ny * w + nx);
                    }
                }
            if (rim)
                for (const QPointF& c : {QPointF(x, y), QPointF(x + 1, y), QPointF(x + 1, y + 1), QPointF(x, y + 1)})
                    edge.push_back(c);
        }
        if (count < 16 || sum / count < 0.45)
            continue;
        Box b = smallestBox(hullOf(edge));
        // The model marks the core of a line; its letters reach further.
        const double lw = b.u1 - b.u0, lh = b.v1 - b.v0, more = lw * lh * 1.4 / (2 * (lw + lh));
        b.u0 -= more;
        b.u1 += more;
        b.v0 -= more;
        b.v1 += more;
        QPolygonF q = b.quad();
        for (QPointF& p : q)
            p = QPointF(p.x() * sx, p.y() * sy);
        quads.push_back(q);
    }
    std::sort(quads.begin(), quads.end(), [](const QPolygonF& a, const QPolygonF& b) { return a[0].y() + a[2].y() < b[0].y() + b[2].y(); });
    if (quads.size() > 400)
        quads.resize(400);
    QJsonArray lines;
    for (size_t n = 0; n < quads.size(); ++n) {
        if (job.cancelled && *job.cancelled) {
            r.error = "Cancelled.";
            return r;
        }
        QPolygonF best;
        QString text;
        double score = 0;
        const QPolygonF& q = quads[n];
        const double lw = std::hypot(q[1].x() - q[0].x(), q[1].y() - q[0].y()), lh = std::hypot(q[3].x() - q[0].x(), q[3].y() - q[0].y());
        // Text that runs upwards or downwards lies in a tall box: it is read both ways.
        const bool tall = lh > lw * 1.5;
        for (const int turn : tall ? std::vector<int>{1, 3} : std::vector<int>{0}) {
            const QPolygonF t{q[turn % 4], q[(turn + 1) % 4], q[(turn + 2) % 4], q[(turn + 3) % 4]};
            const double along = tall ? lh : lw, down = tall ? lw : lh;
            const QImage line = straightened(rgb, t, QSize(std::clamp(int(std::lround(48 * along / std::max(1.0, down))), 24, 3200), 48));
            if (line.isNull())
                continue;
            std::vector<Tensor> said;
            if (!reader->run({{reader->inputs().front().name, toTensor(line, m->spec.value("readInput").toObject())}}, said, &r.error))
                return r;
            if (said.empty() || said[0].shape.size() != 3) {
                r.error = "The model's answer has an unexpected shape.";
                return r;
            }
            const int steps = int(said[0].shape[1]), kinds = int(said[0].shape[2]);
            QString words;
            double sure = 0;
            int count = 0, last = 0;
            for (int s = 0; s < steps; ++s) {
                const float* p = said[0].f.data() + size_t(s) * kinds;
                const int c = int(std::max_element(p, p + kinds) - p);
                if (c != 0 && c != last) { // 0 = no letter here
                    words += c <= letters.size() ? letters[c - 1] : QString(" ");
                    sure += p[c];
                    ++count;
                }
                last = c;
            }
            if (count && sure / count > score) {
                score = sure / count;
                text = words.simplified();
                best = t;
            }
        }
        if (!text.isEmpty() && score >= job.params.value("minScore").toDouble(0.6)) {
            QJsonArray c;
            for (const QPointF& p : best) {
                c.append(p.x());
                c.append(p.y());
            }
            lines.append(QJsonObject{{"text", text}, {"score", score}, {"quad", c}});
        }
        if (job.progress)
            job.progress(0.5 + 0.5 * double(n + 1) / double(quads.size()));
    }
    r.info["lines"] = lines;
    r.image = QImage(1, 1, QImage::Format_Grayscale8); // an answer always carries a picture
    r.image.fill(0);
    return r;
}

} // namespace Ai
