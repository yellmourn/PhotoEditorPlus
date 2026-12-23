#include "Slices.h"

#include "Document.h"
#include "Layer.h"
#include "PsdDescriptor.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QSet>
#include <QtEndian>

#include <algorithm>
#include <cmath>

QJsonObject Slice::toJson() const
{
    QJsonObject o{{"id", id}, {"r", QJsonArray{rect.x(), rect.y(), rect.width(), rect.height()}}};
    auto put = [&](const char* k, const QString& v) {
        if (!v.isEmpty())
            o[QLatin1String(k)] = v;
    };
    put("name", name);
    put("url", url);
    put("target", target);
    put("msg", message);
    put("alt", alt);
    put("text", text);
    put("format", format);
    if (!image)
        o["noImage"] = true;
    if (background.isValid())
        o["bg"] = background.name(QColor::HexRgb);
    if (layer)
        o["link"] = QString::number(layer); // (this key follows the layers' new ids on open)
    if (quality)
        o["quality"] = quality;
    return o;
}

Slice Slice::fromJson(const QJsonObject& o)
{
    Slice s;
    s.id = o["id"].toInt();
    const QJsonArray r = o["r"].toArray();
    s.rect = QRect(r.at(0).toInt(), r.at(1).toInt(), r.at(2).toInt(), r.at(3).toInt());
    s.name = o["name"].toString();
    s.url = o["url"].toString();
    s.target = o["target"].toString();
    s.message = o["msg"].toString();
    s.alt = o["alt"].toString();
    s.text = o["text"].toString();
    s.format = o["format"].toString();
    s.image = !o["noImage"].toBool();
    if (o.contains("bg"))
        s.background = QColor(o["bg"].toString());
    s.layer = o["link"].toString().toULongLong();
    s.quality = std::clamp(o["quality"].toInt(), 0, 100);
    return s;
}

int SliceList::nextId() const
{
    int n = 1;
    for (const Slice& s : items)
        n = std::max(n, s.id + 1);
    return n;
}

int SliceList::indexOf(int id) const
{
    for (size_t i = 0; i < items.size(); ++i)
        if (items[i].id == id)
            return int(i);
    return -1;
}

QJsonObject SliceList::toJson() const
{
    QJsonArray a;
    for (const Slice& s : items)
        a.append(s.toJson());
    return {{"items", a}};
}

SliceList SliceList::fromJson(const QJsonObject& o)
{
    SliceList l;
    for (const QJsonValue& v : o["items"].toArray())
        l.items.push_back(Slice::fromJson(v.toObject()));
    return l;
}

namespace Slices {

SliceList list(const Document* doc)
{
    return doc->root()->slices ? *doc->root()->slices : SliceList();
}

void set(Document* doc, const SliceList& l, const QString& historyName)
{
    doc->root()->slices = std::make_shared<const SliceList>(l);
    if (!historyName.isEmpty())
        doc->commit(historyName);
}

QRect rect(const Document* doc, const Slice& s)
{
    QRect r = s.rect;
    if (s.layer)
        if (const Layer* l = doc->findLayer(s.layer))
            r = l->contentBounds();
    return r.intersected(QRect(QPoint(0, 0), doc->size()));
}

std::vector<Cell> cells(const Document* doc)
{
    const SliceList l = list(doc);
    std::vector<QRect> rects;
    std::vector<int> xs{0, doc->width()}, ys{0, doc->height()};
    for (const Slice& s : l.items) {
        const QRect r = rect(doc, s);
        rects.push_back(r);
        if (r.isEmpty())
            continue;
        xs.insert(xs.end(), {r.left(), r.left() + r.width()});
        ys.insert(ys.end(), {r.top(), r.top() + r.height()});
    }
    for (auto* v : {&xs, &ys}) {
        std::sort(v->begin(), v->end());
        v->erase(std::unique(v->begin(), v->end()), v->end());
    }
    // A grid of all the edges; every square belongs to the topmost slice over it.
    const int w = int(xs.size()) - 1, h = int(ys.size()) - 1;
    std::vector<int> owner(size_t(w) * size_t(h), -1);
    for (size_t i = 0; i < rects.size(); ++i)
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                if (rects[i].contains(xs[size_t(x)], ys[size_t(y)]))
                    owner[size_t(y) * size_t(w) + size_t(x)] = int(i);
    // Joined into as few rectangles as it takes: to the right first, then down.
    std::vector<bool> used(owner.size(), false);
    std::vector<Cell> out;
    auto at = [&](int x, int y) { return size_t(y) * size_t(w) + size_t(x); };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (used[at(x, y)])
                continue;
            const int who = owner[at(x, y)];
            int x2 = x + 1, y2 = y + 1;
            while (x2 < w && owner[at(x2, y)] == who && !used[at(x2, y)])
                ++x2;
            auto rowFree = [&](int row) {
                for (int c = x; c < x2; ++c)
                    if (owner[at(c, row)] != who || used[at(c, row)])
                        return false;
                return true;
            };
            while (y2 < h && rowFree(y2))
                ++y2;
            for (int r = y; r < y2; ++r)
                for (int c = x; c < x2; ++c)
                    used[at(c, r)] = true;
            out.push_back({QRect(xs[size_t(x)], ys[size_t(y)], xs[size_t(x2)] - xs[size_t(x)], ys[size_t(y2)] - ys[size_t(y)]),
                           who < 0 ? -1 : l.items[size_t(who)].id, 0});
        }
    std::stable_sort(out.begin(), out.end(), [](const Cell& a, const Cell& b) {
        return a.rect.top() != b.rect.top() ? a.rect.top() < b.rect.top() : a.rect.left() < b.rect.left();
    });
    for (size_t i = 0; i < out.size(); ++i)
        out[i].number = int(i) + 1;
    return out;
}

void divide(SliceList& l, int id, const QRect& r, int down, int across)
{
    const int at = l.indexOf(id);
    if (at < 0 || r.isEmpty())
        return;
    down = std::clamp(down, 1, r.height());
    across = std::clamp(across, 1, r.width());
    const Slice from = l.items[size_t(at)];
    std::vector<Slice> parts;
    int next = l.nextId();
    for (int y = 0; y < down; ++y)
        for (int x = 0; x < across; ++x) {
            Slice s = from;
            const int x0 = r.left() + r.width() * x / across, x1 = r.left() + r.width() * (x + 1) / across;
            const int y0 = r.top() + r.height() * y / down, y1 = r.top() + r.height() * (y + 1) / down;
            s.rect = QRect(x0, y0, x1 - x0, y1 - y0);
            s.layer = 0;
            if (!parts.empty())
                s.id = next++;
            if (!s.name.isEmpty())
                s.name += QString("-%1").arg(parts.size() + 1);
            parts.push_back(s);
        }
    l.items.erase(l.items.begin() + at);
    l.items.insert(l.items.begin() + at, parts.begin(), parts.end());
}

SliceList fromGuides(const Document* doc)
{
    std::vector<int> xs{0, doc->width()}, ys{0, doc->height()};
    for (const Guide& g : doc->guides()) {
        const int p = int(std::lround(g.pos));
        if (g.vertical ? p > 0 && p < doc->width() : p > 0 && p < doc->height())
            (g.vertical ? xs : ys).push_back(p);
    }
    for (auto* v : {&xs, &ys}) {
        std::sort(v->begin(), v->end());
        v->erase(std::unique(v->begin(), v->end()), v->end());
    }
    SliceList l;
    for (size_t y = 0; y + 1 < ys.size(); ++y)
        for (size_t x = 0; x + 1 < xs.size(); ++x) {
            Slice s;
            s.id = l.nextId();
            s.rect = QRect(xs[x], ys[y], xs[x + 1] - xs[x], ys[y + 1] - ys[y]);
            l.items.push_back(s);
        }
    return l;
}

QString html(const Document* doc, const std::vector<Cell>& all, const std::vector<QString>& files, const WebOptions& o)
{
    const SliceList l = list(doc);
    auto esc = [](const QString& s) { return s.toHtmlEscaped(); };
    // What goes into one cell.
    auto content = [&](size_t i, bool table) {
        const Cell& c = all[i];
        const int at = l.indexOf(c.slice);
        const Slice s = at >= 0 ? l.items[size_t(at)] : Slice();
        if (!s.image)
            return s.text;
        if (files[i].isEmpty())
            return QString();
        QString img = QString("<img src=\"%1\" width=\"%2\" height=\"%3\" alt=\"%4\"").arg(esc(files[i])).arg(c.rect.width())
                          .arg(c.rect.height()).arg(esc(s.alt));
        if (!s.message.isEmpty() && s.message != s.alt)
            img += QString(" title=\"%1\"").arg(esc(s.message));
        img += table ? " style=\"display:block;border:0\">" : ">";
        if (s.url.isEmpty())
            return img;
        QString a = "<a href=\"" + esc(s.url) + "\"";
        if (!s.target.isEmpty())
            a += " target=\"" + esc(s.target) + "\"" + (s.target == "_blank" ? " rel=\"noopener\"" : "");
        return a + ">" + img + "</a>";
    };
    auto background = [&](size_t i) {
        const int at = l.indexOf(all[i].slice);
        return at >= 0 && l.items[size_t(at)].background.isValid() ? l.items[size_t(at)].background.name() : QString();
    };
    QString body;
    if (o.table) {
        std::vector<int> xs{0, doc->width()}, ys{0, doc->height()};
        for (const Cell& c : all) {
            xs.insert(xs.end(), {c.rect.left(), c.rect.left() + c.rect.width()});
            ys.insert(ys.end(), {c.rect.top(), c.rect.top() + c.rect.height()});
        }
        for (auto* v : {&xs, &ys}) {
            std::sort(v->begin(), v->end());
            v->erase(std::unique(v->begin(), v->end()), v->end());
        }
        auto index = [](const std::vector<int>& v, int p) { return int(std::lower_bound(v.begin(), v.end(), p) - v.begin()); };
        std::vector<bool> taken((xs.size() - 1) * (ys.size() - 1), false);
        body = QString("<table width=\"%1\" border=\"0\" cellpadding=\"0\" cellspacing=\"0\" style=\"border-collapse:collapse;table-layout:fixed\">\n<colgroup>")
                   .arg(doc->width());
        for (size_t x = 0; x + 1 < xs.size(); ++x)
            body += QString("<col width=\"%1\">").arg(xs[x + 1] - xs[x]);
        body += "</colgroup>\n";
        for (size_t y = 0; y + 1 < ys.size(); ++y) {
            body += "<tr>";
            for (size_t x = 0; x + 1 < xs.size(); ++x) {
                const size_t spot = y * (xs.size() - 1) + x;
                if (taken[spot])
                    continue;
                const auto it = std::find_if(all.begin(), all.end(), [&](const Cell& c) { return c.rect.topLeft() == QPoint(xs[x], ys[y]); });
                if (it == all.end()) { // not exported: an empty cell
                    body += QString("<td height=\"%1\"></td>").arg(ys[y + 1] - ys[y]);
                    continue;
                }
                const size_t i = size_t(it - all.begin());
                const int cols = index(xs, it->rect.left() + it->rect.width()) - int(x), rows = index(ys, it->rect.top() + it->rect.height()) - int(y);
                for (int r = 0; r < rows; ++r)
                    for (int c = 0; c < cols; ++c)
                        taken[(y + size_t(r)) * (xs.size() - 1) + x + size_t(c)] = true;
                body += "<td";
                if (cols > 1)
                    body += QString(" colspan=\"%1\"").arg(cols);
                if (rows > 1)
                    body += QString(" rowspan=\"%1\"").arg(rows);
                body += QString(" width=\"%1\" height=\"%2\" valign=\"top\"").arg(it->rect.width()).arg(it->rect.height());
                if (const QString b = background(i); !b.isEmpty())
                    body += " bgcolor=\"" + b + "\"";
                body += ">" + content(i, true) + "</td>";
            }
            body += "</tr>\n";
        }
        body += "</table>\n";
    } else {
        body = "<div class=\"page\">\n";
        for (size_t i = 0; i < all.size(); ++i) {
            const QRect& r = all[i].rect;
            const QString in = content(i, false), b = background(i);
            if (in.isEmpty() && b.isEmpty())
                continue;
            body += QString("  <div class=\"slice\" style=\"left:%1px;top:%2px;width:%3px;height:%4px%5\">%6</div>\n")
                        .arg(r.left()).arg(r.top()).arg(r.width()).arg(r.height())
                        .arg(b.isEmpty() ? QString() : ";background:" + b, in);
        }
        body += "</div>\n";
    }
    QString head = "<!DOCTYPE html>\n<html>\n<head>\n<meta charset=\"utf-8\">\n"
                   "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n<title>" + esc(o.title) + "</title>\n";
    head += "<style>\nbody { margin: 0; }\n";
    if (!o.table)
        head += QString(".page { position: relative; width: %1px; height: %2px; }\n"
                        ".slice { position: absolute; overflow: hidden; }\n"
                        ".slice img { display: block; border: 0; }\n").arg(doc->width()).arg(doc->height());
    return head + "</style>\n</head>\n<body>\n" + body + "</body>\n</html>\n";
}

QStringList exportWeb(const Document* doc, const QImage& page, const WebOptions& o, const Writer& write, QString* why)
{
    QStringList written;
    const SliceList l = list(doc);
    std::vector<Cell> use;
    for (const Cell& c : cells(doc))
        if (o.which == 0 || (o.which == 1 && c.slice >= 0) || (o.which == 2 && o.selected.contains(c.slice)))
            use.push_back(c);
    const QDir dir(o.folder);
    const bool sub = o.html && !o.imageFolder.isEmpty();
    if (!dir.mkpath(sub ? o.imageFolder : ".")) {
        if (why)
            *why = "The folder can't be created.";
        return written;
    }
    auto safe = [](QString n) {
        for (QChar& c : n)
            if (c < QChar(32) || QString("\\/:*?\"<>|#%& ").contains(c))
                c = QChar(0x5f);
        return n;
    };
    QSet<QString> names;
    std::vector<QString> files;
    for (const Cell& c : use) {
        const int at = l.indexOf(c.slice);
        const Slice s = at >= 0 ? l.items[size_t(at)] : Slice();
        if (!s.image) {
            files.emplace_back();
            continue;
        }
        QString name = safe(s.name.isEmpty() ? QString("%1_%2").arg(o.base).arg(c.number, 2, 10, QChar('0')) : s.name);
        while (names.contains(name.toLower()))
            name += "_" + QString::number(c.number);
        names.insert(name.toLower());
        const QString file = (sub ? o.imageFolder + "/" : QString()) + name + "." + (s.format.isEmpty() ? o.format : s.format);
        QString bad;
        if (!write(page.copy(c.rect), dir.filePath(file), s.quality ? s.quality : o.quality, &bad)) {
            if (why)
                *why = file + ": " + bad;
            return written;
        }
        written << dir.filePath(file);
        files.push_back(file);
    }
    if (o.html) {
        QFile f(dir.filePath(o.base + ".html"));
        if (!f.open(QIODevice::WriteOnly) || f.write(html(doc, use, files, o).toUtf8()) < 0) {
            if (why)
                *why = f.fileName() + ": " + f.errorString();
            return written;
        }
        written << f.fileName();
    }
    return written;
}

// ------------------------------------------------------------------ Photoshop's slices

namespace {
struct Out {
    QByteArray d;
    void u32(quint32 v) { const quint32 b = qToBigEndian(v); d.append(reinterpret_cast<const char*>(&b), 4); }
    void i32(int v) { u32(quint32(v)); }
    void text(const QString& s)
    {
        u32(quint32(s.size() + 1));
        for (QChar c : s) {
            d.append(char(c.unicode() >> 8));
            d.append(char(c.unicode() & 255));
        }
        d.append(2, '\0');
    }
};

struct In {
    const QByteArray& d;
    int pos = 0;
    bool bad = false;
    quint32 u32()
    {
        if (pos + 4 > d.size()) {
            bad = true;
            return 0;
        }
        const quint32 v = qFromBigEndian<quint32>(reinterpret_cast<const uchar*>(d.constData() + pos));
        pos += 4;
        return v;
    }
    int u8()
    {
        if (pos >= d.size()) {
            bad = true;
            return 0;
        }
        return uchar(d[pos++]);
    }
    QString text()
    {
        const quint32 n = u32();
        if (bad || n > quint32(d.size() - pos) / 2) {
            bad = true;
            return {};
        }
        QString s;
        for (quint32 i = 0; i < n; ++i, pos += 2)
            s += QChar(ushort((uchar(d[pos]) << 8) | uchar(d[pos + 1])));
        while (s.endsWith(QChar(0)))
            s.chop(1);
        return s;
    }
};
} // namespace

QByteArray toPsd(const Document& doc)
{
    const SliceList l = list(&doc);
    Out o;
    o.u32(6);
    o.i32(0);
    o.i32(0);
    o.i32(doc.height());
    o.i32(doc.width());
    o.text(doc.displayName());
    o.u32(quint32(l.items.size()));
    for (const Slice& s : l.items) {
        const QRect r = rect(&doc, s);
        o.u32(quint32(s.id));
        o.u32(0);                 // group
        o.u32(2);                 // made by the user
        o.text(s.name);
        o.u32(s.image ? 1 : 0);
        o.i32(r.left());
        o.i32(r.top());
        o.i32(r.left() + r.width());
        o.i32(r.top() + r.height());
        o.text(s.url);
        o.text(s.target);
        o.text(s.message);
        o.text(s.alt);
        o.d.append(char(1));      // the text is HTML
        o.text(s.text);
        o.u32(0);
        o.u32(0);
        const QColor b = s.background;
        for (int v : {b.isValid() ? 255 : 0, b.isValid() ? b.red() : 0, b.isValid() ? b.green() : 0, b.isValid() ? b.blue() : 0})
            o.d.append(char(v));
    }
    return o.d;
}

bool fromPsd(const QByteArray& data, const QSize& size, SliceList* out)
{
    In in{data};
    const quint32 version = in.u32();
    out->items.clear();
    const QRect canvas(QPoint(0, 0), size);
    if (version == 6) {
        in.pos += 16;
        in.text();
        const quint32 n = in.u32();
        for (quint32 i = 0; i < n && !in.bad; ++i) {
            Slice s;
            s.id = int(in.u32());
            in.u32();
            const quint32 origin = in.u32();
            if (origin == 1)
                in.u32(); // its layer
            s.name = in.text();
            s.image = in.u32() == 1;
            const int left = int(in.u32()), top = int(in.u32()), right = int(in.u32()), bottom = int(in.u32());
            s.rect = QRect(left, top, right - left, bottom - top);
            s.url = in.text();
            s.target = in.text();
            s.message = in.text();
            s.alt = in.text();
            in.u8();
            s.text = in.text();
            in.u32();
            in.u32();
            const int a = in.u8(), r = in.u8(), g = in.u8(), b = in.u8();
            if (a)
                s.background = QColor(r, g, b);
            if (!in.bad && origin != 0 && s.rect.intersects(canvas))
                out->items.push_back(s);
        }
        return !in.bad;
    }
    if (version == 7 || version == 8) {
        PsdDescReader r{data, 4};
        r.u32(); // descriptor version
        const QVariantMap m = r.descriptor();
        for (const QVariant& v : m.value("slices").toList()) {
            const QVariantMap sm = v.toMap(), b = sm.value("bounds").toMap();
            Slice s;
            s.id = sm.value("sliceID").toInt();
            s.name = sm.value("Nm  ").toString();
            s.rect = QRect(QPoint(b.value("Left").toInt(), b.value("Top ").toInt()),
                           QPoint(b.value("Rght").toInt() - 1, b.value("Btom").toInt() - 1));
            s.url = sm.value("url").toString();
            s.target = sm.value("null").toString();
            s.message = sm.value("Msge").toString();
            s.alt = sm.value("altTag").toString();
            s.text = sm.value("cellText").toString();
            s.image = !sm.value("Type").toString().startsWith("noImage");
            if (sm.value("origin").toString() != "autoGenerated" && s.rect.intersects(canvas))
                out->items.push_back(s);
        }
        return true;
    }
    return false;
}

} // namespace Slices
