#include "AiDraw.h"

#include "AiCatalog.h"
#include "Matting.h"
#include "SelectOps.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace AiDraw {

namespace {

QImage empty(const QSize& s)
{
    QImage m(s, QImage::Format_Grayscale8);
    m.fill(0);
    return m;
}

double smoothstep(double a, double b, double v)
{
    const double t = std::clamp((v - a) / (b - a), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

QRect boundsOf(const QImage& gray, int above = 0)
{
    QRect b;
    for (int y = 0; y < gray.height(); ++y) {
        const uchar* s = gray.constScanLine(y);
        int l = 0, r = gray.width() - 1;
        while (l <= r && s[l] <= above)
            ++l;
        if (l > r)
            continue;
        while (s[r] <= above)
            --r;
        b |= QRect(QPoint(l, y), QPoint(r, y));
    }
    return b;
}

// 255 wherever `more` has anything: what is under it is taken from the draft as it is, soft edges are already mixed there.
void mark(QImage& touched, const QImage& more, QPoint at = {})
{
    for (int y = std::max(0, -at.y()); y < more.height() && y + at.y() < touched.height(); ++y) {
        const uchar* s = more.constScanLine(y);
        uchar* d = touched.scanLine(y + at.y());
        for (int x = std::max(0, -at.x()); x < more.width() && x + at.x() < touched.width(); ++x)
            if (s[x])
                d[x + at.x()] = 255;
    }
}

void unite(QImage& mask, const QImage& more)
{
    for (int y = 0; y < mask.height(); ++y) {
        uchar* d = mask.scanLine(y);
        const uchar* s = more.constScanLine(y);
        for (int x = 0; x < mask.width(); ++x)
            d[x] = std::max(d[x], s[x]);
    }
}

void stroke(QPainter& p, const QPolygonF& line, const QColor& c, double width)
{
    p.setPen(QPen(c, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    if (line.size() == 1)
        p.drawPoint(line[0]);
    else
        p.drawPolyline(line);
}

// Some places along a stroke, evenly spread.
QList<QPointF> along(const QPolygonF& line, int n)
{
    double length = 0;
    for (int i = 1; i < line.size(); ++i)
        length += QLineF(line[i - 1], line[i]).length();
    if (length < 2)
        return {line.value(0)};
    QList<QPointF> out;
    double gone = 0;
    for (int i = 1; i < line.size(); ++i) {
        const QLineF part(line[i - 1], line[i]);
        while (out.size() < n && part.length() > 0 && gone + part.length() >= length * (out.size() + 0.5) / n)
            out << part.pointAt((length * (out.size() + 0.5) / n - gone) / part.length());
        gone += part.length();
    }
    return out;
}

// Only the parts of the mask that hang together with one of the seeds.
QImage touching(const QImage& mask, const std::function<void(const std::function<void(int, int)>&)>& seeds, int least = 24)
{
    const int w = mask.width(), h = mask.height();
    QImage in = empty(mask.size());
    std::vector<QPoint> todo;
    auto take = [&](int x, int y) {
        if (x < 0 || y < 0 || x >= w || y >= h || mask.constScanLine(y)[x] < least || in.constScanLine(y)[x])
            return;
        in.scanLine(y)[x] = 255;
        todo.emplace_back(x, y);
    };
    seeds(take);
    while (!todo.empty()) {
        const QPoint p = todo.back();
        todo.pop_back();
        take(p.x() - 1, p.y());
        take(p.x() + 1, p.y());
        take(p.x(), p.y() - 1);
        take(p.x(), p.y() + 1);
    }
    for (int y = 0; y < h; ++y) {
        uchar* d = in.scanLine(y);
        const uchar* s = mask.constScanLine(y);
        for (int x = 0; x < w; ++x)
            d[x] = std::min(d[x], s[x]);
    }
    return in;
}

// The parts that the stroke touches: the model sometimes leaves specks elsewhere.
QImage touching(const QImage& mask, const QPolygonF& line)
{
    return touching(mask, [&line](const std::function<void(int, int)>& take) {
        for (const QPointF& p : along(line, 200))
            take(int(p.x()), int(p.y()));
    });
}

// How well a mask fits what was scribbled over: it has most of the scribble in it, in one piece, with a calm outline.
double fits(const QImage& mask, const QPolygonF& line)
{
    const QList<QPointF> at = along(line, 60);
    double inside = 0;
    for (const QPointF& p : at)
        inside += mask.rect().contains(p.toPoint()) && mask.constScanLine(int(p.y()))[int(p.x())] > 127;
    const QImage piece = touching(mask, line);
    double area = 0, all = 0, edge = 0;
    for (int y = 1; y < mask.height(); ++y) {
        const uchar *m = mask.constScanLine(y), *s = piece.constScanLine(y), *up = piece.constScanLine(y - 1);
        for (int x = 1; x < mask.width(); ++x) {
            all += m[x] > 127;
            area += s[x] > 127;
            edge += (s[x] > 127) != (s[x - 1] > 127) || (s[x] > 127) != (up[x] > 127);
        }
    }
    if (area < 1)
        return -1;
    return inside / at.size() - 0.5 * (1 - area / all) - 0.01 * edge / std::sqrt(area); // (a circle: 0.045, a speckled one 0.5 and more)
}

// The thing at these places or in this box, as a soft mask of the picture's size. Null when there's nothing clear.
QImage outline(const QImage& picture, const QList<QPointF>& at, const QRect& box, const AiMake::Runner& run, QString* why)
{
    QJsonObject params;
    QJsonArray points;
    for (const QPointF& p : at)
        points.append(QJsonArray{p.x(), p.y(), 1});
    if (!points.isEmpty())
        params["points"] = points;
    if (!box.isEmpty())
        params["box"] = QJsonArray{box.x(), box.y(), box.width(), box.height()};
    const AiResult r = run(AiCatalog::kObject, picture.convertToFormat(QImage::Format_RGBA8888), QImage(), params, {});
    if (!r.ok || r.image.isNull()) {
        *why = r.error;
        return {};
    }
    QImage m = empty(picture.size());
    {
        QPainter p(&m);
        p.drawImage(r.rect.isEmpty() ? picture.rect() : r.rect, r.image.convertToFormat(QImage::Format_Grayscale8));
    }
    qint64 n = 0;
    for (int y = 0; y < m.height(); ++y)
        n += std::count_if(m.constScanLine(y), m.constScanLine(y) + m.width(), [](uchar v) { return v > 127; });
    const double share = double(n) / (double(m.width()) * m.height());
    if (n < 16 || share > 0.9)
        return {};
    // The model looks at a picture of 1024 pixels: in a bigger one its outline needs to be drawn finer.
    const int side = std::max(m.width(), m.height());
    return side > 1400 ? Matting::snapToPicture(picture, m, side / 340.0) : m;
}

// The outermost line around a mask, as if a rubber band were put around it.
QPolygonF hull(const QImage& mask)
{
    std::vector<QPointF> p; // the first and last place of every row are enough; sorted by y, then x
    for (int y = 0; y < mask.height(); ++y) {
        const uchar* m = mask.constScanLine(y);
        int a = 0, b = mask.width() - 1;
        while (a <= b && m[a] < 128)
            ++a;
        while (b > a && m[b] < 128)
            --b;
        if (a > b)
            continue;
        p.emplace_back(a, y);
        if (b > a)
            p.emplace_back(b, y);
    }
    if (p.size() < 3)
        return {};
    std::vector<QPointF> h;
    auto half = [&h](auto from, auto to) {
        const size_t base = h.size();
        for (auto it = from; it != to; ++it) {
            while (h.size() >= base + 2) {
                const QPointF a = h[h.size() - 2], b = h.back();
                if ((b.x() - a.x()) * (it->y() - a.y()) - (b.y() - a.y()) * (it->x() - a.x()) > 0)
                    break;
                h.pop_back();
            }
            h.push_back(*it);
        }
        h.pop_back();
    };
    half(p.begin(), p.end());
    half(p.rbegin(), p.rend());
    QPolygonF out;
    for (const QPointF& q : h)
        out << q;
    return out;
}

// How much of a thing lies within that line around another one, 0 to 1.
double within(const QImage& thing, const QPolygonF& line)
{
    QImage area = empty(thing.size());
    {
        QPainter p(&area);
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        p.drawPolygon(line);
    }
    double all = 0, in = 0;
    for (int y = 0; y < thing.height(); ++y) {
        const uchar *t = thing.constScanLine(y), *a = area.constScanLine(y);
        for (int x = 0; x < thing.width(); ++x)
            if (t[x] > 127) {
                ++all;
                in += a[x] > 127;
            }
    }
    return all > 0 ? in / all : 0;
}

// What stands in front of a thing that goes away: the gap has to stop there, or it takes a bite out of it (a dog in front of
// a bicycle lost an eye). The model is asked what is right beside the thing, at a few places all around. In front is what
// reaches further into the thing's space than the thing reaches into its own; walls and floors are never that.
QImage inFront(const QImage& picture, const QImage& thing, const AiMake::Runner& run)
{
    const int side = std::max(picture.width(), picture.height());
    const QImage close = SelectOps::expand(SelectOps::threshold(thing, 24), std::max(3, side / 110)), beyond = SelectOps::expand(close, std::max(2, side / 90));
    std::vector<QPointF> beside;
    const int step = std::max(1, side / 400);
    for (int y = 0; y < thing.height(); y += step)
        for (int x = 0; x < thing.width(); x += step)
            if (beyond.constScanLine(y)[x] > 127 && close.constScanLine(y)[x] < 128)
                beside.emplace_back(x, y);
    const QPolygonF around = hull(thing);
    double size = 0;
    for (int y = 0; y < thing.height(); ++y)
        size += double(std::count_if(thing.constScanLine(y), thing.constScanLine(y) + thing.width(), [](uchar v) { return v > 127; }));
    QImage front = empty(thing.size()), known = empty(thing.size());
    std::vector<double> away(beside.size(), 1e9);
    for (int i = 0, asked = 0; i < 80 && asked < 20 && !beside.empty() && !around.isEmpty(); ++i) {
        const size_t k = size_t(std::max_element(away.begin(), away.end()) - away.begin()); // as far as possible from the places before
        const QPointF at = beside[k];
        if (away[k] <= 0)
            break;
        for (size_t j = 0; j < beside.size(); ++j)
            away[j] = std::min(away[j], QLineF(at, beside[j]).length());
        if (known.constScanLine(int(at.y()))[int(at.x())] > 127)
            continue;
        ++asked;
        QString problem;
        const QImage other = outline(picture, {at}, QRect(), run, &problem);
        if (!problem.isEmpty())
            break;
        if (other.isNull())
            continue;
        unite(known, other);
        double same = 0, all = 0;
        for (int y = 0; y < other.height(); ++y) {
            const uchar *o = other.constScanLine(y), *t = thing.constScanLine(y);
            for (int x = 0; x < other.width(); ++x)
                if (o[x] > 127) {
                    ++all;
                    same += t[x] > 127;
                }
        }
        const double reaches = within(other, around);
        // (Small scraps are more likely left-over bits of the thing itself.)
        if (all > 0.1 * size && same < 0.1 * all && all < 0.4 * double(other.width()) * other.height() && reaches > 0.2 && reaches > 1.5 * within(thing, hull(other)))
            unite(front, other);
    }
    return front;
}

} // namespace

QList<QRect> crossedOut(const QList<Mark>& marks, const QSize& size)
{
    QList<QRect> out;
    const int least = std::max(4, std::max(size.width(), size.height()) / 100);
    for (const Mark& m : marks) {
        if (m.kind != Mark::Remove || m.line.isEmpty())
            continue;
        QRect r = m.line.boundingRect().toAlignedRect();
        // (a single straight line has hardly any height or width)
        r.adjust(-std::max(0, least - r.width() / 2), -std::max(0, least - r.height() / 2), std::max(0, least - r.width() / 2), std::max(0, least - r.height() / 2));
        for (int i = 0; i < out.size();) {
            const QRect both = out[i] & r;
            const double small = std::min(double(out[i].width()) * out[i].height(), double(r.width()) * r.height());
            if (double(both.width()) * both.height() > small * 0.4) { // the other line of the same X
                r |= out.takeAt(i);
                i = 0;
            } else {
                ++i;
            }
        }
        out << r;
    }
    for (QRect& r : out)
        r &= QRect(QPoint(), size);
    out.removeIf([](const QRect& r) { return r.isEmpty(); });
    return out;
}

QString colorWord(const QColor& c)
{
    const int h = c.hsvHue(), s = c.hsvSaturation(), v = c.value();
    if (v < 50)
        return "black";
    if (h < 0 || s < 40)
        return v > 215 ? "white" : "gray";
    if (h < 14 || h >= 345)
        return s < 130 && v > 180 ? "pink" : "red";
    if (h < 42)
        return v < 165 ? "brown" : "orange";
    if (h < 70)
        return "yellow";
    if (h < 165)
        return "green";
    if (h < 200)
        return "turquoise";
    if (h < 255)
        return "blue";
    return h < 295 ? "purple" : "pink";
}

QImage recolored(const QImage& pictureIn, const QImage& mask, const QColor& color)
{
    QImage out = pictureIn.convertToFormat(QImage::Format_ARGB32);
    auto light = [](QRgb c) { return 0.299 * qRed(c) + 0.587 * qGreen(c) + 0.114 * qBlue(c); };
    std::array<qint64, 256> hist{};
    qint64 n = 0;
    for (int y = 0; y < out.height(); ++y) {
        const QRgb* p = reinterpret_cast<const QRgb*>(out.constScanLine(y));
        const uchar* m = mask.constScanLine(y);
        for (int x = 0; x < out.width(); ++x)
            if (m[x] > 127) {
                ++hist[size_t(std::clamp(int(light(p[x])), 0, 255))];
                ++n;
            }
    }
    if (!n)
        return out;
    int middle = 0;
    for (qint64 sum = 0; middle < 255 && (sum += hist[size_t(middle)]) <= n / 2;)
        ++middle;
    // The thing's middle tone becomes the color. Darker places are that color in shadow, lighter ones go towards white,
    // the more they stand out: on a white car hardly anything does.
    const double mid = std::max(12, middle);
    double sum[3] = {0, 0, 0};
    for (int y = 0; y < out.height(); ++y) {
        const QRgb* p = reinterpret_cast<const QRgb*>(out.constScanLine(y));
        const uchar* m = mask.constScanLine(y);
        for (int x = 0; x < out.width(); ++x)
            if (m[x] > 127 && std::abs(light(p[x]) - mid) < mid * 0.25 + 4) {
                sum[0] += qRed(p[x]);
                sum[1] += qGreen(p[x]);
                sum[2] += qBlue(p[x]);
            }
    }
    const double all = std::max(1.0, sum[0] + sum[1] + sum[2]);
    // On something white or gray, what is much darker is another part (windows, tires) and keeps most of its own color.
    const bool plain = (std::max({sum[0], sum[1], sum[2]}) - std::min({sum[0], sum[1], sum[2]})) / all < 0.07;
    const int c[3] = {color.red(), color.green(), color.blue()};
    for (int y = 0; y < out.height(); ++y) {
        QRgb* p = reinterpret_cast<QRgb*>(out.scanLine(y));
        const uchar* m = mask.constScanLine(y);
        for (int x = 0; x < out.width(); ++x) {
            if (!m[x])
                continue;
            const double l = light(p[x]), k = m[x] / 255.0 * (plain ? smoothstep(0.2, 0.6, l / mid) : 1);
            const int old[3] = {qRed(p[x]), qGreen(p[x]), qBlue(p[x])};
            int now[3];
            for (int i = 0; i < 3; ++i) {
                const double v = l <= mid ? c[i] * l / mid : c[i] + (255 - c[i]) * std::min(1.0, (l - mid) / 200);
                now[i] = std::clamp(int(std::lround(old[i] * (1 - k) + v * k)), 0, 255);
            }
            p[x] = qRgba(now[0], now[1], now[2], qAlpha(p[x]));
        }
    }
    return out;
}

Draft draft(const QImage& pictureIn, const QList<Mark>& marks, const AiMake::Runner& run, QString* why)
{
    const QImage original = pictureIn.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const QSize size = original.size();
    const int side = std::max(size.width(), size.height());
    Draft d;
    d.touched = empty(size);
    QImage pic = original, gone = empty(size), front = empty(size);
    // What is under a scribble. A hand slips over the edge easily, and one place outside spoils the outline: so the model is
    // asked about a few places in different ways (it looks at the picture only once), and the best answer counts.
    auto under = [&](const QPolygonF& line, QString* problem) {
        const QList<QPointF> many = along(line, 40);
        const QPointF mid = line.boundingRect().center();
        const QPointF centre = *std::min_element(many.begin(), many.end(), [mid](QPointF a, QPointF b) { return QLineF(a, mid).length() < QLineF(b, mid).length(); });
        QImage best;
        double most = 0;
        for (const QList<QPointF>& at : {QList<QPointF>{centre}, along(line, 3), along(line, 5)}) {
            const QImage m = outline(original, at, QRect(), run, problem);
            if (!problem->isEmpty())
                return QImage();
            if (const double v = m.isNull() ? 0 : fits(m, line); v > most) {
                most = v;
                best = m;
            }
        }
        return best.isNull() ? best : touching(best, line);
    };
    // All outlines come from the original, so that the marks don't depend on each other.
    struct Piece {
        QImage mask;
        QPoint by;
    };
    QList<Piece> pieces;
    for (const Mark& m : marks) {
        if (m.line.isEmpty() || (m.kind != Mark::Move && m.kind != Mark::Color))
            continue;
        const bool move = m.kind == Mark::Move;
        QString problem;
        const QImage thing = move ? outline(original, {m.line.first()}, QRect(), run, &problem) : under(m.line, &problem);
        if (thing.isNull()) {
            *why = !problem.isEmpty() ? problem
                   : move             ? "It isn't clear what the arrow should move. Start it in the middle of the thing."
                                      : "It isn't clear what should get the new color. Scribble over the middle of the thing.";
            return {};
        }
        if (move) {
            pieces << Piece{thing, (m.line.last() - m.line.first()).toPoint()};
            unite(gone, thing);
            unite(front, inFront(original, thing, run));
        } else {
            // Fur and hair at the rim get the color too. (Not for a move: they would bring bits of the old background along.)
            const QImage fine = Matting::detectEdges(original, thing, std::max(3.0, side / 90.0), true, QImage());
            pic = recolored(pic, fine, m.color).convertToFormat(QImage::Format_ARGB32_Premultiplied);
            mark(d.touched, fine);
        }
    }
    for (const QRect& box : crossedOut(marks, size)) {
        QString problem;
        const QImage thing = outline(original, {}, box, run, &problem);
        if (thing.isNull() && !problem.isEmpty()) {
            *why = problem;
            return {};
        }
        if (!thing.isNull()) {
            unite(gone, thing);
            unite(front, inFront(original, thing, run));
        } else { // nothing with an outline there: what is inside the mark
            QPainter p(&gone);
            p.fillRect(box, Qt::white);
        }
    }
    if (!boundsOf(gone).isEmpty()) {
        const QImage clean = pieces.isEmpty() ? QImage() : Matting::decontaminate(pic, gone, 1).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QImage hole = SelectOps::expand(SelectOps::threshold(gone, 24), std::max(3, side / 110));
        // Wider around the foot of what moves: its shadow on the floor would grow into a stain. Only there: a wide hole
        // everywhere would eat into whatever is near.
        for (const Piece& piece : std::as_const(pieces)) {
            QImage foot = SelectOps::expand(SelectOps::threshold(piece.mask, 24), std::max(3, side / 60));
            const QRect r = boundsOf(piece.mask);
            for (int y = 0, from = r.bottom() - r.height() / 3; y < std::min(from, foot.height()); ++y)
                memset(foot.scanLine(y), 0, size_t(foot.width()));
            unite(hole, foot);
        }
        for (int y = 0; y < hole.height(); ++y) {
            uchar* h = hole.scanLine(y);
            const uchar *f = front.constScanLine(y), *g = gone.constScanLine(y);
            for (int x = 0; x < hole.width(); ++x)
                if (f[x] > 127 && g[x] < 128)
                    h[x] = 0;
        }
        const AiResult r = run(AiCatalog::kInpaint, pic.convertToFormat(QImage::Format_RGBA8888), hole, {}, {});
        if (!r.ok || r.image.isNull()) {
            *why = r.error.isEmpty() ? QString("The gap couldn't be filled.") : r.error;
            return {};
        }
        const QRect to = r.rect.isEmpty() ? pic.rect() : r.rect;
        const QImage fill = r.image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        {
            QPainter p(&pic);
            p.drawImage(to.topLeft(), fill);
        }
        mark(d.touched, fill.convertToFormat(QImage::Format_Alpha8), to.topLeft());
        d.filled = SelectOps::feather(hole, std::max(1.0, side / 400.0));
        for (const Piece& piece : std::as_const(pieces)) {
            QImage cut = clean, alpha = piece.mask;
            alpha.reinterpretAsFormat(QImage::Format_Alpha8);
            {
                QPainter p(&cut);
                p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
                p.drawImage(0, 0, alpha);
            }
            QPainter p(&pic);
            p.drawImage(piece.by, cut);
            p.end();
            mark(d.touched, piece.mask, piece.by);
            QImage off = empty(size); // what stands there now keeps its own fine pixels
            {
                QPainter o(&off);
                o.drawImage(piece.by, piece.mask);
            }
            for (int y = 0; y < size.height(); ++y) {
                uchar* f = d.filled.scanLine(y);
                const uchar* s = off.constScanLine(y);
                for (int x = 0; x < size.width(); ++x)
                    f[x] = std::min<int>(f[x], 255 - s[x]);
            }
        }
    }
    for (const Mark& m : marks)
        if (m.kind == Mark::Draw && !m.line.isEmpty())
            d.drawing << m;
    d.moved = !pieces.isEmpty();
    if (d.drawing.isEmpty() && boundsOf(d.touched).isEmpty()) {
        *why = "Draw on the picture first.";
        return {};
    }
    d.picture = pic;
    return d;
}

static AiEdit::Patch patchOf(const QImage& picture, const QImage& touched)
{
    const QRect used = boundsOf(touched);
    if (used.isEmpty())
        return {};
    QImage out = picture.copy(used).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < out.height(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        const uchar* t = touched.constScanLine(used.y() + y) + used.x();
        for (int x = 0; x < out.width(); ++x)
            if (!t[x])
                o[x] = 0;
    }
    return {out, used};
}

// Paints the rough drawing on and says where it is.
static void paintDrawing(const Draft& d, QImage& picture, QImage& where)
{
    for (const Mark& m : d.drawing) {
        QPainter p(&picture);
        p.setRenderHint(QPainter::Antialiasing);
        stroke(p, m.line, m.color, m.width);
        QPainter t(&where);
        stroke(t, m.line, Qt::white, m.width + 2);
    }
}

AiEdit::Patch asPatch(const Draft& d)
{
    QImage picture = d.picture, touched = d.touched;
    paintDrawing(d, picture, touched);
    return patchOf(picture, touched);
}

static const char* const kStays = "Everything stays exactly where it is, with the same size and pose.";

// (A new color is never mentioned: told of "the green car", the model put a second, huge one into the picture.)
QString gapSentence(const Draft& d)
{
    return QString("Finish this rough photo montage so that it looks like one real photo. %1Repair smudged and unfinished places in the background: where something was taken away, the clean surface goes on, without stains or leftover shadows. ")
               .arg(d.moved ? "The thing that was pasted in gets natural edges and a natural shadow. " : "")
           + kStays;
}

// The wording matters (tried): told to turn a "sketch" into a real thing, the model wiped it off; "replace the red paint with a red ball" works.
QString drawingSentence(const Draft& d, const QString& what)
{
    QStringList colors;
    for (const Mark& m : d.drawing)
        if (const QString word = colorWord(m.color); !colors.contains(word))
            colors << word;
    const QString last = colors.isEmpty() ? QString() : colors.takeLast();
    return QString("Replace the %1 paint with %2, photorealistic, in the same place and of the same size. ")
               .arg(colors.isEmpty() ? last : colors.join(", ") + " and " + last, what.isEmpty() ? QString("the real thing that it shows") : what)
           + kStays;
}

// One round: the model works on `picture` around `where`; what it changed there goes into the picture and is added to `where`.
static bool improve(QImage& picture, QImage& where, AiMake::Wish w, const AiMake::Runner& run, QString* why)
{
    const QRect all = picture.rect(), used = boundsOf(where);
    // Only around the marks: in a big photo the AI then sees them larger, and nothing far away changes.
    const int more = std::max(24, std::max(used.width(), used.height()) / 4);
    const QRect near = used.adjusted(-more, -more, more, more) & all;
    if (double(near.width()) * near.height() < 0.6 * all.width() * all.height()) {
        QImage limit = empty(all.size());
        {
            QPainter p(&limit);
            p.fillRect(near, Qt::white);
        }
        w.limit = SelectOps::feather(limit, more / 4.0);
    }
    const AiEdit::Patch p = AiMake::describeChange(picture, w, run, why);
    if (p.image.isNull())
        return false;
    // What it changed around the marks stays (a shadow, the repaired floor). Elsewhere it wasn't asked to: once it painted a tower red.
    QImage alpha = p.image.convertToFormat(QImage::Format_Alpha8);
    alpha.reinterpretAsFormat(QImage::Format_Grayscale8);
    const QImage change = touching(alpha, [&](const std::function<void(int, int)>& take) {
        for (int y = 0; y < p.rect.height(); ++y) {
            const uchar* t = where.constScanLine(p.rect.y() + y) + p.rect.x();
            for (int x = 0; x < p.rect.width(); ++x)
                if (t[x])
                    take(x, y);
        }
    }, 1);
    QImage patch = p.image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < patch.height(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(patch.scanLine(y));
        const uchar* c = change.constScanLine(y);
        for (int x = 0; x < patch.width(); ++x)
            if (!c[x])
                o[x] = 0;
    }
    {
        QPainter q(&picture);
        q.drawImage(p.rect.topLeft(), patch);
    }
    mark(where, change, p.rect.topLeft());
    return true;
}

AiEdit::Patch finish(const Draft& d, const Finish& f, const AiMake::Runner& run, QString* why)
{
    QImage picture = d.picture, touched = d.touched;
    AiMake::Wish w;
    w.size = f.size;
    w.seed = f.seed;
    if (f.gaps && !d.filled.isNull()) {
        w.prompt = gapSentence(d);
        w.always = d.filled; // the model saw the whole scene and fills a gap better: left halfway, a faint shadow stayed on the floor
        QString problem;
        if (!improve(picture, touched, w, run, &problem) && problem != AiMake::kNothingChanged) { // (nothing to improve is fine)
            *why = problem;
            return {};
        }
    }
    if (!d.drawing.isEmpty()) {
        QImage where = empty(picture.size());
        paintDrawing(d, picture, where);
        w.prompt = drawingSentence(d, f.drawing);
        w.always = QImage();
        QString problem;
        if (!improve(picture, where, w, run, &problem)) {
            *why = problem == AiMake::kNothingChanged ? "The AI left your drawing as it is. Write what it shows in other words, or draw it a little clearer." : problem;
            return {};
        }
        mark(touched, where);
    }
    return patchOf(picture, touched);
}

void paint(QPainter& p, const QList<Mark>& marks, const std::function<QPointF(QPointF)>& toView, double scale)
{
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(Qt::NoBrush);
    for (const Mark& m : marks) {
        QPolygonF line;
        for (const QPointF& at : m.line)
            line << toView(at);
        if (line.isEmpty())
            continue;
        if (m.kind == Mark::Draw) {
            stroke(p, line, m.color, m.width * scale);
        } else if (m.kind == Mark::Color) {
            QColor c = m.color;
            c.setAlpha(190);
            stroke(p, line, c, m.width * scale);
        } else {
            QPainterPath path;
            path.addPolygon(line);
            if (m.kind == Mark::Move) {
                // The head points where the last bit of the line goes, not where the hand trembled at the end.
                const QPointF tip = line.last();
                QPointF from = line.first();
                for (qsizetype i = line.size() - 1; i >= 0; --i)
                    if (QLineF(line[i], tip).length() > 24) {
                        from = line[i];
                        break;
                    }
                QLineF side(tip, from);
                if (side.length() > 0.5) {
                    side.setLength(18);
                    const double a = side.angle();
                    for (const double turn : {-32.0, 32.0}) {
                        side.setAngle(a + turn);
                        path.moveTo(tip);
                        path.lineTo(side.p2());
                    }
                }
            }
            for (const auto& [c, width] : {std::pair(QColor(0, 0, 0, 150), 7.0), std::pair(m.kind == Mark::Move ? QColor(70, 170, 255) : QColor(255, 70, 70), 4.0)}) {
                p.setPen(QPen(c, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                p.drawPath(path);
            }
            if (m.kind == Mark::Move) { // where it takes hold
                p.setPen(QPen(QColor(0, 0, 0, 150), 1.5));
                p.setBrush(QColor(70, 170, 255));
                p.drawEllipse(line.first(), 5, 5);
                p.setBrush(Qt::NoBrush);
            }
        }
    }
}

} // namespace AiDraw
