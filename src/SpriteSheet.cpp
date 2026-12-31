#include "SpriteSheet.h"

#include "ExportFiles.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>
#include <QXmlStreamWriter>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace SpriteSheet {
namespace {

int power(int v)
{
    int p = 1;
    while (p < v)
        p *= 2;
    return p;
}

// Puts rectangles into a strip `width` wide, each as high up as it goes (a skyline). Returns the height used, or -1.
int skyline(const std::vector<QSize>& sizes, const std::vector<int>& order, int width, std::vector<QPoint>& at)
{
    struct Step {
        int x, y, w;
    };
    std::vector<Step> line{{0, 0, width}};
    int height = 0;
    for (int i : order) {
        const QSize s = sizes[size_t(i)];
        if (s.width() > width)
            return -1;
        int bestY = INT_MAX, bestX = 0, bestAt = -1;
        for (size_t k = 0; k < line.size(); ++k) {
            const int x = line[k].x;
            if (x + s.width() > width)
                break;
            int y = 0;
            for (size_t j = k; j < line.size() && line[j].x < x + s.width(); ++j)
                y = std::max(y, line[j].y);
            if (y < bestY) {
                bestY = y;
                bestX = x;
                bestAt = int(k);
            }
        }
        if (bestAt < 0)
            return -1;
        at[size_t(i)] = {bestX, bestY};
        height = std::max(height, bestY + s.height());
        // The line now runs over the new one.
        std::vector<Step> next;
        const int right = bestX + s.width();
        for (const Step& st : line) {
            const int end = st.x + st.w;
            if (end <= bestX || st.x >= right) {
                next.push_back(st);
                continue;
            }
            if (st.x < bestX)
                next.push_back({st.x, st.y, bestX - st.x});
            if (next.empty() || next.back().x != bestX || next.back().w != s.width())
                next.push_back({bestX, bestY + s.height(), s.width()});
            if (end > right)
                next.push_back({right, st.y, end - right});
        }
        line.clear();
        for (const Step& st : next) {
            if (!line.empty() && line.back().y == st.y && line.back().x + line.back().w == st.x)
                line.back().w += st.w;
            else
                line.push_back(st);
        }
    }
    return height;
}

} // namespace

Sheet pack(const std::vector<Sprite>& sprites, const QJsonObject& s)
{
    Sheet out;
    if (sprites.empty())
        return out;
    const int gap = s.value("gap").toInt(2), edge = s.value("edge").toInt(0);
    const bool lines = s.value("order").toInt() == 2, rows = lines || s.value("order").toInt() == 1, trim = s.value("trim").toBool(true) && !rows;
    const bool pow2 = s.value("power").toBool(), square = s.value("square").toBool();
    std::vector<QImage> images;
    std::vector<QSize> sizes;
    for (const Sprite& sp : sprites) {
        QImage img = sp.image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        Place p;
        p.name = sp.name;
        p.full = img.size();
        p.animation = sp.animation;
        p.fps = sp.fps;
        p.backAndForth = sp.backAndForth;
        p.once = sp.once;
        if (trim) {
            QRect r = ExportFiles::visibleRect(img);
            if (r.isEmpty())
                r = QRect(0, 0, 1, 1);
            p.trimmed = r.topLeft();
            img = img.copy(r);
        }
        images.push_back(img);
        sizes.push_back(img.size() + QSize(gap + 2 * edge, gap + 2 * edge)); // the gap is on the right and below
        out.places.push_back(p);
    }
    std::vector<QPoint> at(images.size());
    int width = 0, height = 0;
    if (rows) {
        QSize cell;
        for (const QSize& z : sizes)
            cell = cell.expandedTo(z);
        const int n = int(images.size());
        int columns = s.value("columns").toInt();
        if (columns <= 0)
            columns = std::max(1, int(std::ceil(std::sqrt(double(n) * cell.height() / cell.width()))));
        columns = std::min(columns, n);
        int x = 0, y = 0, widest = 0;
        for (int i = 0; i < n; ++i) {
            const bool next = lines ? i > 0 && sprites[size_t(i)].animation != sprites[size_t(i) - 1].animation : x == columns;
            if (next) {
                x = 0;
                ++y;
            }
            at[size_t(i)] = {x * cell.width(), y * cell.height()};
            widest = std::max(widest, ++x);
        }
        width = widest * cell.width();
        height = (y + 1) * cell.height();
        // Every picture gets a whole cell, so that a game can count them off.
        for (size_t i = 0; i < images.size(); ++i) {
            const QSize want(cell.width() - gap - 2 * edge, cell.height() - gap - 2 * edge);
            if (images[i].size() != want) {
                QImage wide(want, QImage::Format_ARGB32_Premultiplied);
                wide.fill(Qt::transparent);
                QPainter p(&wide);
                p.drawImage(0, 0, images[i]);
                p.end();
                images[i] = wide;
                out.places[i].full = want;
            }
        }
    } else {
        std::vector<int> order(images.size());
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
            const QSize x = sizes[size_t(a)], y = sizes[size_t(b)];
            return x.height() != y.height() ? x.height() > y.height() : x.width() > y.width();
        });
        double area = 0;
        int widest = 0;
        for (const QSize& z : sizes) {
            area += double(z.width()) * z.height();
            widest = std::max(widest, z.width());
        }
        // Tries several widths and keeps the smallest sheet.
        double best = 1e30;
        std::vector<QPoint> trial(images.size());
        for (double k = 0.7; k < 2.6; k *= pow2 ? 1.4 : 1.06) {
            int w = std::max(widest, int(std::sqrt(area) * k));
            if (pow2)
                w = power(w - gap) + gap;
            const int h = skyline(sizes, order, w, trial);
            if (h < 0)
                continue;
            int right = 0;
            for (size_t i = 0; i < trial.size(); ++i)
                right = std::max(right, trial[i].x() + sizes[i].width());
            double cw = pow2 ? power(right - gap) : right, ch = pow2 ? power(h - gap) : h;
            if (square)
                cw = ch = std::max(cw, ch);
            const double cost = cw * ch * (1 + 0.04 * std::abs(std::log(cw / ch)));
            if (cost < best) {
                best = cost;
                at = trial;
                width = right;
                height = h;
            }
        }
    }
    width -= gap;
    height -= gap;
    if (pow2) {
        width = power(width);
        height = power(height);
    }
    if (square)
        width = height = std::max(width, height);
    if (width < 1 || height < 1 || double(width) * height > 4e8)
        return {};
    out.image = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
    out.image.fill(Qt::transparent);
    QPainter p(&out.image);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    for (size_t i = 0; i < images.size(); ++i) {
        const QImage& img = images[i];
        const QPoint o = at[i] + QPoint(edge, edge);
        const int w = img.width(), h = img.height();
        if (edge > 0) { // the outermost pixels go on around it: no seams when a game draws it smaller
            p.drawImage(QRect(o.x() - edge, o.y(), edge, h), img, QRect(0, 0, 1, h));
            p.drawImage(QRect(o.x() + w, o.y(), edge, h), img, QRect(w - 1, 0, 1, h));
            p.drawImage(QRect(o.x(), o.y() - edge, w, edge), img, QRect(0, 0, w, 1));
            p.drawImage(QRect(o.x(), o.y() + h, w, edge), img, QRect(0, h - 1, w, 1));
        }
        p.drawImage(o, img);
        out.places[i].at = QRect(o, img.size());
    }
    return out;
}

QByteArray list(const Sheet& sheet, const QString& format, const QString& file)
{
    if (format == "css") {
        QByteArray css = "/* <span class=\"sprite sprite-name\"></span> */\n.sprite { display: inline-block; background: url(\"" + file.toUtf8() + "\") no-repeat; }\n";
        for (const Place& p : sheet.places) {
            QString n;
            for (QChar c : p.name.toLower())
                n += c.isLetterOrNumber() ? c : QChar('-');
            css += QString(".sprite-%1 { width: %2px; height: %3px; background-position: -%4px -%5px; }\n").arg(n).arg(p.at.width()).arg(p.at.height())
                       .arg(p.at.x()).arg(p.at.y()).toUtf8();
        }
        return css;
    }
    if (format == "xml") {
        QByteArray xml;
        QXmlStreamWriter w(&xml);
        w.setAutoFormatting(true);
        w.writeStartDocument();
        w.writeStartElement("TextureAtlas");
        w.writeAttribute("imagePath", file);
        for (const Place& p : sheet.places) {
            w.writeEmptyElement("SubTexture");
            w.writeAttribute("name", p.name);
            w.writeAttribute("x", QString::number(p.at.x()));
            w.writeAttribute("y", QString::number(p.at.y()));
            w.writeAttribute("width", QString::number(p.at.width()));
            w.writeAttribute("height", QString::number(p.at.height()));
            if (p.full != p.at.size()) {
                w.writeAttribute("frameX", QString::number(-p.trimmed.x()));
                w.writeAttribute("frameY", QString::number(-p.trimmed.y()));
                w.writeAttribute("frameWidth", QString::number(p.full.width()));
                w.writeAttribute("frameHeight", QString::number(p.full.height()));
            }
        }
        w.writeEndElement();
        w.writeEndDocument();
        return xml;
    }
    auto rect = [](const QRect& r) { return QJsonObject{{"x", r.x()}, {"y", r.y()}, {"w", r.width()}, {"h", r.height()}}; };
    QJsonArray frames, tags;
    for (size_t i = 0; i < sheet.places.size(); ++i) {
        const Place& p = sheet.places[i];
        QJsonObject f{{"filename", p.name}, {"frame", rect(p.at)}, {"rotated", false}, {"trimmed", p.full != p.at.size()},
                              {"spriteSourceSize", rect(QRect(p.trimmed, p.at.size()))},
                              {"sourceSize", QJsonObject{{"w", p.full.width()}, {"h", p.full.height()}}}};
        if (p.fps > 0) // as Aseprite writes it: milliseconds for each frame, and a "tag" for each animation
            f["duration"] = int(std::lround(1000.0 / p.fps));
        frames << f;
        if (p.animation.isEmpty())
            continue;
        if (i > 0 && sheet.places[i - 1].animation == p.animation) {
            QJsonObject t = tags.last().toObject();
            t["to"] = int(i);
            tags.replace(tags.size() - 1, t);
        } else {
            QJsonObject t{{"name", p.animation}, {"from", int(i)}, {"to", int(i)}, {"direction", p.backAndForth ? "pingpong" : "forward"}};
            if (p.once)
                t["repeat"] = "1";
            tags << t;
        }
    }
    QJsonObject meta{{"app", "PhotoEditorPlus"}, {"image", file}, {"format", "RGBA8888"},
                           {"size", QJsonObject{{"w", sheet.image.width()}, {"h", sheet.image.height()}}}, {"scale", "1"}};
    if (!tags.isEmpty())
        meta["frameTags"] = tags;
    return QJsonDocument(QJsonObject{{"frames", frames}, {"meta", meta}}).toJson();
}

std::vector<QRect> grid(const QImage& sheet, QSize cell, int margin, int gap, bool skipEmpty)
{
    std::vector<QRect> out;
    if (cell.width() < 1 || cell.height() < 1)
        return out;
    const QImage img = sheet.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    for (int y = margin; y + cell.height() <= sheet.height(); y += cell.height() + gap)
        for (int x = margin; x + cell.width() <= sheet.width(); x += cell.width() + gap) {
            const QRect r(QPoint(x, y), cell);
            if (!skipEmpty || !ExportFiles::visibleRect(img.copy(r)).isEmpty())
                out.push_back(r);
            if (out.size() > 20000)
                return out;
        }
    return out;
}

QImage withoutBackground(const QImage& sheet)
{
    QImage img = sheet.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int w = img.width(), h = img.height();
    if (w < 2 || h < 2)
        return img;
    const QRgb c[4] = {img.pixel(0, 0), img.pixel(w - 1, 0), img.pixel(0, h - 1), img.pixel(w - 1, h - 1)};
    if (qAlpha(c[0]) < 255 || c[0] != c[1] || c[0] != c[2] || c[0] != c[3])
        return img;
    for (int y = 0; y < h; ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < w; ++x)
            if (std::abs(qRed(o[x]) - qRed(c[0])) + std::abs(qGreen(o[x]) - qGreen(c[0])) + std::abs(qBlue(o[x]) - qBlue(c[0])) < 10)
                o[x] = 0;
    }
    return img;
}

std::vector<QRect> pieces(const QImage& sheet, int gap, int smallest)
{
    const QImage img = sheet.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int w = img.width(), h = img.height();
    // Runs of visible pixels in each row, joined with the ones above.
    struct Run {
        int from, to, group;
    };
    std::vector<int> parent;
    std::vector<QRect> box;
    auto top = [&](int i) {
        while (parent[size_t(i)] != i)
            i = parent[size_t(i)] = parent[size_t(parent[size_t(i)])];
        return i;
    };
    auto join = [&](int a, int b) {
        a = top(a);
        b = top(b);
        if (a != b) {
            parent[size_t(b)] = a;
            box[size_t(a)] = box[size_t(a)].united(box[size_t(b)]);
        }
        return a;
    };
    std::vector<Run> above;
    for (int y = 0; y < h; ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        std::vector<Run> now;
        for (int x = 0; x < w; ++x) {
            if (qAlpha(s[x]) < 8)
                continue;
            const int from = x;
            while (x + 1 < w && qAlpha(s[x + 1]) >= 8)
                ++x;
            now.push_back({from, x, int(parent.size())});
            parent.push_back(int(parent.size()));
            box.push_back(QRect(from, y, x - from + 1, 1));
        }
        size_t a = 0;
        for (Run& r : now) {
            while (a < above.size() && above[a].to < r.from - 1)
                ++a;
            for (size_t k = a; k < above.size() && above[k].from <= r.to + 1; ++k)
                r.group = join(above[k].group, r.group);
        }
        above = now;
    }
    std::vector<QRect> out;
    for (size_t i = 0; i < parent.size(); ++i)
        if (parent[i] == int(i))
            out.push_back(box[i]);
    // Pieces close together are one picture (a sword beside a hand, an i and its dot).
    for (bool more = true; more && out.size() < 4000;) {
        more = false;
        for (size_t i = 0; i < out.size(); ++i)
            for (size_t k = i + 1; k < out.size();) {
                if (out[i].adjusted(-gap, -gap, gap, gap).intersects(out[k])) {
                    out[i] = out[i].united(out[k]);
                    out[k] = out.back();
                    out.pop_back();
                    more = true;
                } else {
                    ++k;
                }
            }
    }
    out.erase(std::remove_if(out.begin(), out.end(), [&](const QRect& r) { return r.width() * r.height() < smallest; }), out.end());
    // Reading order: rows from the top, each from the left.
    std::sort(out.begin(), out.end(), [](const QRect& a, const QRect& b) { return a.top() < b.top(); });
    for (size_t i = 0; i < out.size();) {
        size_t end = i + 1;
        const int middle = out[i].center().y();
        while (end < out.size() && out[end].top() <= middle)
            ++end;
        std::sort(out.begin() + long(i), out.begin() + long(end), [](const QRect& a, const QRect& b) { return a.left() < b.left(); });
        i = end;
    }
    return out;
}

std::vector<std::vector<QRect>> rows(const std::vector<QRect>& all)
{
    std::vector<std::vector<QRect>> out;
    int middle = 0;
    for (const QRect& r : all) {
        // The first piece of a row says how far down it goes, as in pieces().
        if (out.empty() || r.top() > middle || r.left() <= out.back().back().left()) {
            out.emplace_back();
            middle = r.center().y();
        }
        out.back().push_back(r);
    }
    return out;
}

} // namespace SpriteSheet
