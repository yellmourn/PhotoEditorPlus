#include "Privacy.h"

#include "PhotoText.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"

#include <QJsonArray>
#include <QLineF>
#include <QPainter>
#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <cmath>
#include <random>
#include <vector>

namespace Privacy {
namespace {

QPolygonF corners(const QRectF& r) { return {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()}; }

double area(const QRectF& r) { return r.width() * r.height(); }

// The two sides of a four-cornered shape, on average.
QSizeF sides(const QPolygonF& q)
{
    if (q.size() < 4)
        return q.boundingRect().size();
    return {(QLineF(q[0], q[1]).length() + QLineF(q[3], q[2]).length()) / 2, (QLineF(q[0], q[3]).length() + QLineF(q[1], q[2]).length()) / 2};
}

// Moves every corner outwards, along both sides that meet there.
QPolygonF grown(const QPolygonF& q, double along, double down)
{
    if (q.size() < 4)
        return q;
    auto unit = [](const QPointF& d) {
        const double l = std::hypot(d.x(), d.y());
        return l > 0 ? d / l : QPointF();
    };
    const QPointF u = unit(q[1] - q[0] + q[2] - q[3]), v = unit(q[3] - q[0] + q[2] - q[1]);
    return {q[0] - u * along - v * down, q[1] + u * along - v * down, q[2] + u * along + v * down, q[3] - u * along + v * down};
}

const char* taskOf(Kind kind) { return kind == Face ? AiCatalog::kFaces : kind == Plate ? AiCatalog::kPlates : AiCatalog::kRead; }

// The reading model sees 1600 pixels at most. A large photo is also looked at in parts, or small print would be missed.
std::vector<QRect> readingParts(QSize s)
{
    std::vector<QRect> out{QRect(QPoint(), s)};
    const int longest = std::max(s.width(), s.height());
    if (longest < 2400)
        return out;
    const int size = std::max(2000, longest / 3);
    auto starts = [size](int all) {
        std::vector<int> at;
        const int n = all <= size ? 1 : int(std::ceil((all - size * 0.15) / (size * 0.85)));
        for (int i = 0; i < n; ++i)
            at.push_back(n == 1 ? 0 : int(std::lround(double(i) * (all - size) / (n - 1))));
        return at;
    };
    for (const int y : starts(s.height()))
        for (const int x : starts(s.width()))
            out.push_back(QRect(x, y, size, size) & out.front());
    return out;
}

// Two rounds of a running average: a soft edge.
void soften(QImage& m, int radius)
{
    if (radius < 1)
        return;
    const int w = m.width(), h = m.height(), n = 2 * radius + 1;
    std::vector<int> line(size_t(std::max(w, h)));
    auto run = [&](uchar* p, int count, qsizetype step) {
        for (int i = 0; i < count; ++i)
            line[size_t(i)] = p[i * step];
        int sum = 0;
        for (int i = -radius; i <= radius; ++i)
            sum += i >= 0 && i < count ? line[size_t(i)] : 0;
        for (int i = 0; i < count; ++i) {
            p[i * step] = uchar(sum / n);
            sum += (i + radius + 1 < count ? line[size_t(i + radius + 1)] : 0) - (i - radius >= 0 ? line[size_t(i - radius)] : 0);
        }
    };
    for (int round = 0; round < 2; ++round) {
        for (int y = 0; y < h; ++y)
            run(m.scanLine(y), w, 1);
        for (int x = 0; x < w; ++x)
            run(m.bits() + x, h, m.bytesPerLine());
    }
}

} // namespace

bool canFind(Kind kind) { return kind != Own && AiClient::hasTask(taskOf(kind)); }

bool find(Kind kind, const QImage& picture, const AiMake::Runner& run, QList<Thing>* out, QString* why)
{
    out->clear();
    const QImage rgba = picture.convertToFormat(QImage::Format_RGBA8888);
    if (kind != Words) {
        const AiResult r = run(taskOf(kind), rgba, QImage(), kind == Face ? QJsonObject{{"thorough", true}, {"minScore", 0.6}} : QJsonObject(), {});
        if (!r.ok) {
            *why = r.error;
            return false;
        }
        for (const QJsonValue& v : r.info.value(kind == Face ? "faces" : "plates").toArray()) {
            const QJsonArray b = v.toObject().value("box").toArray();
            if (b.size() == 4)
                out->append({kind, corners({b[0].toDouble(), b[1].toDouble(), b[2].toDouble(), b[3].toDouble()}), {}, v.toObject().value("score").toDouble(), true});
        }
        std::sort(out->begin(), out->end(), [](const Thing& a, const Thing& b) { return a.shape.boundingRect().center().x() < b.shape.boundingRect().center().x(); });
        return true;
    }
    for (const QRect& part : readingParts(picture.size())) {
        const AiResult r = run(taskOf(kind), part.size() == picture.size() ? rgba : rgba.copy(part), QImage(), {{"minScore", 0.5}}, {});
        if (!r.ok) {
            *why = r.error;
            return false;
        }
        for (const PhotoText::Line& l : PhotoText::linesFrom(r.info, part.topLeft()))
            out->append({Words, l.quad, l.text, l.score, looksPrivate(l.text)});
    }
    return true;
}

void tidy(QList<Thing>* things)
{
    QList<Thing> words, keep;
    for (const Thing& t : std::as_const(*things))
        (t.kind == Words ? words : keep).append(t);
    // Seen in two parts of a large photo: the longer one counts, it may be cut off in the other.
    std::stable_sort(words.begin(), words.end(), [](const Thing& a, const Thing& b) { return area(a.shape.boundingRect()) > area(b.shape.boundingRect()); });
    QList<Thing> lines;
    for (const Thing& w : std::as_const(words)) {
        const QRectF b = w.shape.boundingRect();
        auto covers = [&](const Thing& t, double share) { return area(t.shape.boundingRect() & b) > share * area(b); };
        // (a line over a plate counts as the plate, unless it is a much longer one)
        const bool plate = std::any_of(keep.cbegin(), keep.cend(), [&](const Thing& t) { return t.kind == Plate && covers(t, 0.5); });
        if (!plate && std::none_of(lines.cbegin(), lines.cend(), [&](const Thing& t) { return covers(t, 0.6); }))
            lines.append(w);
    }
    std::stable_sort(lines.begin(), lines.end(), [](const Thing& a, const Thing& b) { return a.shape.boundingRect().center().y() < b.shape.boundingRect().center().y(); });
    *things = keep + lines;
}

bool looksPrivate(const QString& text)
{
    static const QRegularExpression mail("[\\w.+-]+\\s?@\\s?[\\w-]+(\\.\\w+)*"), number("[+(]?\\d[\\d\\s().\\-/]*\\d"), price("^\\D{0,3}\\d+[.,]\\d{2}\\D{0,3}$"),
        account("\\b[A-Z]{2}\\d{2}(\\s?[A-Z0-9]{4}){3,}");
    if (mail.match(text).hasMatch() || account.match(text).hasMatch())
        return true;
    if (price.match(text).hasMatch())
        return false;
    // Phone, card, customer and passport numbers: seven digits or more in one go.
    for (auto it = number.globalMatch(text); it.hasNext();) {
        const QString n = it.next().captured();
        if (std::count_if(n.cbegin(), n.cend(), [](QChar c) { return c.isDigit(); }) >= 7)
            return true;
    }
    return false;
}

QPainterPath outline(const Thing& t)
{
    QPainterPath p;
    const QSizeF s = sides(t.shape);
    if (t.kind == Face) { // the box goes from the eyebrows to the chin: more room for forehead, ears and chin
        const QRectF b = t.shape.boundingRect();
        p.addEllipse(QPointF(b.center().x(), b.center().y() - b.height() * 0.04), b.width() * 0.68, b.height() * 0.68);
    } else if (t.kind == Own) {
        p.addPolygon(t.shape);
        p.closeSubpath();
    } else {
        const double more = s.height() * (t.kind == Plate ? 0.14 : 0.18);
        p.addPolygon(grown(t.shape, more, more));
        p.closeSubpath();
    }
    return p;
}

Cover cover(const QImage& pictureIn, const Thing& t, const Look& look)
{
    const QPainterPath path = outline(t);
    const QRectF bounds = path.boundingRect();
    const QSizeF s = t.kind == Face ? bounds.size() : sides(t.shape);
    const double small = std::max(1.0, std::min(s.width(), s.height())), feather = look.style == Blur ? std::clamp(small * 0.1, 1.5, 60.0) : 0;
    Cover c;
    c.rect = bounds.adjusted(-2 * feather - 2, -2 * feather - 2, 2 * feather + 2, 2 * feather + 2).toAlignedRect() & pictureIn.rect();
    if (c.rect.isEmpty())
        return {};
    const int w = c.rect.width(), h = c.rect.height();

    // Where: all of the shape, and for a blur a soft edge that begins outside of it.
    QImage where(w, h, QImage::Format_Grayscale8);
    where.fill(0);
    auto draw = [&](QImage& m, double wider) {
        QPainter p(&m);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(-c.rect.topLeft());
        p.setBrush(Qt::white);
        p.setPen(wider > 0 ? QPen(Qt::white, wider * 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin) : QPen(Qt::NoPen));
        p.drawPath(path);
    };
    draw(where, 0);
    if (feather > 0) {
        QImage soft(w, h, QImage::Format_Grayscale8);
        soft.fill(0);
        draw(soft, feather);
        soften(soft, std::max(1, int(feather / 2)));
        for (int y = 0; y < h; ++y) {
            uchar* a = where.scanLine(y);
            const uchar* b = soft.constScanLine(y);
            for (int x = 0; x < w; ++x)
                a[x] = std::max(a[x], b[x]);
        }
    }
    c.image = QImage(w, h, QImage::Format_ARGB32_Premultiplied);
    auto put = [](QRgb& to, double r, double g, double b, int a) {
        auto part = [a](double v) { return std::clamp(int(std::lround(v)), 0, 255) * a / 255; };
        to = qRgba(part(r), part(g), part(b), a);
    };
    if (look.style == Solid) {
        for (int y = 0; y < h; ++y) {
            const uchar* a = where.constScanLine(y);
            QRgb* o = reinterpret_cast<QRgb*>(c.image.scanLine(y));
            for (int x = 0; x < w; ++x)
                put(o[x], look.color.red(), look.color.green(), look.color.blue(), a[x]);
        }
        return c;
    }

    // A few colors for the whole thing: faces keep 9 to 3 of them from side to side, a line of words 2.6 to 0.9 from top to bottom. Each one
    // is an average from a slightly wrong place, a little off: enough that trying out letters until the pattern fits leads nowhere.
    const double k = std::clamp(look.strength, 0, 100) / 100.0;
    const double count = t.kind == Face ? 9 - 6 * k : t.kind == Own ? 4 - 2.8 * k : 2.6 - 1.7 * k;
    const double cell = std::max(4.0, small / count);
    std::mt19937 rnd(look.seed * 2654435761u + quint32(std::lround(bounds.x() * 31 + bounds.y() * 17)));
    auto some = [&rnd](double most) { return (double(rnd()) / 4294967295.0 * 2 - 1) * most; };
    const QImage from = pictureIn.copy(c.rect).convertToFormat(QImage::Format_ARGB32);
    const double left = -cell * (0.5 + 0.5 * std::abs(some(1))), top = -cell * (0.5 + 0.5 * std::abs(some(1)));
    const int cols = int(std::ceil((w - left) / cell)) + 1, rows = int(std::ceil((h - top) / cell)) + 1;
    std::vector<std::array<double, 3>> colors(size_t(cols) * rows);
    for (int j = 0; j < rows; ++j)
        for (int i = 0; i < cols; ++i) {
            const double cx = left + (i + 0.5) * cell + some(cell * 0.3), cy = top + (j + 0.5) * cell + some(cell * 0.3), r = cell * 0.7;
            const int x0 = std::clamp(int(cx - r), 0, w - 1), x1 = std::clamp(int(cx + r), x0, w - 1), y0 = std::clamp(int(cy - r), 0, h - 1), y1 = std::clamp(int(cy + r), y0, h - 1);
            double sum[4] = {0, 0, 0, 0};
            for (int y = y0; y <= y1; ++y) {
                const QRgb* p = reinterpret_cast<const QRgb*>(from.constScanLine(y));
                for (int x = x0; x <= x1; ++x) {
                    const double a = qAlpha(p[x]);
                    sum[0] += a * qRed(p[x]);
                    sum[1] += a * qGreen(p[x]);
                    sum[2] += a * qBlue(p[x]);
                    sum[3] += a;
                }
            }
            const double off = some(4);
            for (int n = 0; n < 3; ++n)
                colors[size_t(j) * cols + i][size_t(n)] = (sum[3] > 0 ? sum[n] / sum[3] : 128) + off + some(3);
        }
    auto color = [&](int i, int j) -> const std::array<double, 3>& { return colors[size_t(std::clamp(j, 0, rows - 1)) * cols + std::clamp(i, 0, cols - 1)]; };
    struct Near {
        int first;
        std::array<double, 4> share;
    };
    // Between the colors: a smooth curve through four of them.
    auto between = [cell](double at) {
        const double g = at / cell - 0.5, f = g - std::floor(g);
        return Near{int(std::floor(g)) - 1,
                    {(1 - f) * (1 - f) * (1 - f) / 6, (3 * f * f * f - 6 * f * f + 4) / 6, (-3 * f * f * f + 3 * f * f + 3 * f + 1) / 6, f * f * f / 6}};
    };
    std::vector<Near> across(static_cast<size_t>(w));
    for (int x = 0; x < w; ++x)
        across[size_t(x)] = between(x + 0.5 - left);
    for (int y = 0; y < h; ++y) {
        const uchar* a = where.constScanLine(y);
        const QRgb* p = reinterpret_cast<const QRgb*>(from.constScanLine(y));
        QRgb* o = reinterpret_cast<QRgb*>(c.image.scanLine(y));
        const Near v = between(y + 0.5 - top);
        const int row = int((y + 0.5 - top) / cell);
        for (int x = 0; x < w; ++x) {
            if (!a[x] || !qAlpha(p[x])) { // empty places stay empty
                o[x] = 0;
                continue;
            }
            if (look.style == Pixels) {
                const auto& one = color(int((x + 0.5 - left) / cell), row);
                put(o[x], one[0], one[1], one[2], a[x]);
                continue;
            }
            const Near& u = across[size_t(x)];
            double sum[3] = {0, 0, 0};
            for (int j = 0; j < 4; ++j)
                for (int i = 0; i < 4; ++i) {
                    const auto& one = color(u.first + i, v.first + j);
                    const double share = u.share[size_t(i)] * v.share[size_t(j)];
                    for (int n = 0; n < 3; ++n)
                        sum[n] += share * one[size_t(n)];
                }
            put(o[x], sum[0], sum[1], sum[2], a[x]);
        }
    }
    return c;
}

Cover together(const QList<Cover>& covers)
{
    Cover all;
    for (const Cover& c : covers)
        all.rect |= c.rect;
    if (all.rect.isEmpty())
        return {};
    all.image = QImage(all.rect.size(), QImage::Format_ARGB32_Premultiplied);
    all.image.fill(Qt::transparent);
    QPainter p(&all.image);
    for (const Cover& c : covers)
        if (!c.image.isNull())
            p.drawImage(c.rect.topLeft() - all.rect.topLeft(), c.image);
    return all;
}

} // namespace Privacy
