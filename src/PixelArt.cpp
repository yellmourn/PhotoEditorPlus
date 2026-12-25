#include "PixelArt.h"

#include "Channels.h"
#include "Document.h"
#include "Layer.h"
#include "SafeFile.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPainter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QXmlStreamWriter>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>

namespace PixelArt {
namespace {

void forEach(Layer* g, const std::function<void(Layer*)>& fn)
{
    for (const auto& c : g->children) {
        fn(c.get());
        forEach(c.get(), fn);
    }
}

void forEach(const Layer* g, const std::function<void(const Layer*)>& fn)
{
    for (const auto& c : g->children) {
        fn(c.get());
        forEach(static_cast<const Layer*>(c.get()), fn);
    }
}

const Layer* findIn(const Layer* g, quint64 id)
{
    for (const auto& c : g->children) {
        if (c->id() == id)
            return c.get();
        if (const Layer* f = findIn(c.get(), id))
            return f;
    }
    return nullptr;
}

bool empty(const QImage& img)
{
    for (int y = 0; y < img.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < img.width(); ++x)
            if (qAlpha(s[x]))
                return false;
    }
    return true;
}

// Where a pixel of a turned tile comes from in the tile itself.
QPoint source(int x, int y, int w, int h, quint32 cell)
{
    if (cell & FlipV)
        y = h - 1 - y;
    if (cell & FlipH)
        x = w - 1 - x;
    if (cell & Swap)
        std::swap(x, y);
    return {x, y};
}

bool same(const QImage& a, const QImage& b)
{
    if (a.size() != b.size())
        return false;
    for (int y = 0; y < a.height(); ++y)
        if (std::memcmp(a.constScanLine(y), b.constScanLine(y), size_t(a.width()) * 4) != 0)
            return false;
    return true;
}

// The smallest rectangle around the pixels that differ (images of the same size and format).
QRect difference(const QImage& a, const QImage& b)
{
    int top = -1, bottom = -1, left = a.width(), right = -1;
    for (int y = 0; y < a.height(); ++y) {
        const QRgb *p = reinterpret_cast<const QRgb*>(a.constScanLine(y)), *q = reinterpret_cast<const QRgb*>(b.constScanLine(y));
        if (std::memcmp(p, q, size_t(a.width()) * 4) == 0)
            continue;
        if (top < 0)
            top = y;
        bottom = y;
        int x = 0;
        while (x < left && p[x] == q[x])
            ++x;
        left = std::min(left, x);
        x = a.width() - 1;
        while (x > right && p[x] == q[x])
            --x;
        right = std::max(right, x);
    }
    return top < 0 ? QRect() : QRect(QPoint(left, top), QPoint(right, bottom));
}

// Plain pixels that can take other colors (not type, shapes, smart objects...).
bool plain(const Layer* l)
{
    return !l->isGroup && !l->isSpecial() && !l->text && !l->smart && !l->shape && !l->fill && !l->adjustment && !l->cloneOf && !l->masterOf
        && (!l->recipe || isMap(l)) && !l->image.isNull() && l->image.format() == QImage::Format_ARGB32_Premultiplied;
}

} // namespace

// ------------------------------------------------------------------ the document's part

QJsonObject Data::toJson() const
{
    QJsonArray colors;
    for (QRgb c : palette)
        colors << QColor(c).name();
    QJsonObject o{{"palette", colors}, {"lock", lock}, {"hard", hard}, {"tileW", tile.width()}, {"tileH", tile.height()}, {"together", together}};
    if (!tiles.empty()) {
        QByteArray png;
        QBuffer b(&png);
        b.open(QIODevice::WriteOnly);
        sheet(*this, 16).convertToFormat(QImage::Format_ARGB32).save(&b, "PNG");
        o["count"] = int(tiles.size());
        o["tiles"] = QString::fromLatin1(png.toBase64());
    }
    return o;
}

Data Data::fromJson(const QJsonObject& o)
{
    Data d;
    for (const QJsonValue& v : o.value("palette").toArray())
        d.palette.push_back(QColor(v.toString()).rgb());
    d.lock = o.value("lock").toBool();
    d.hard = o.value("hard").toBool(true);
    d.together = o.value("together").toBool(true);
    d.tile = QSize(std::clamp(o.value("tileW").toInt(16), 1, 1024), std::clamp(o.value("tileH").toInt(16), 1, 1024));
    QImage s;
    s.loadFromData(QByteArray::fromBase64(o.value("tiles").toString().toLatin1()), "PNG");
    s = s.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int n = o.value("count").toInt();
    for (int i = 0; i < n; ++i) {
        const QRect r(QPoint(i % 16 * d.tile.width(), i / 16 * d.tile.height()), d.tile);
        if (!s.rect().contains(r))
            break;
        d.tiles.push_back(s.copy(r));
    }
    return d;
}

const Data& of(const Document* doc)
{
    static const Data none;
    return doc && doc->root()->pixelArt ? *doc->root()->pixelArt : none;
}

void set(Document* doc, const Data& d) { doc->root()->pixelArt = std::make_shared<const Data>(d); }

// ------------------------------------------------------------------ palettes

const std::vector<Palette>& palettes()
{
    auto make = [](const char* name, std::initializer_list<unsigned> v) {
        Palette p{QString::fromLatin1(name), {}};
        for (unsigned c : v)
            p.colors.push_back(QRgb(0xff000000u | c));
        return p;
    };
    static const std::vector<Palette> list = {
        make("Four Greens", {0x0f380f, 0x306230, 0x8bac0f, 0x9bbc0f}),
        make("Four Grays", {0x000000, 0x555555, 0xaaaaaa, 0xffffff}),
        make("Dusk 8", {0x1b1429, 0x3f2c5f, 0x7c3a72, 0xc2505f, 0xee8557, 0xf9c66f, 0xfff3c4, 0x5f8f9f}),
        make("Forest 8", {0x14211b, 0x27462f, 0x4b7a3c, 0x8fb74a, 0xe3dc7b, 0xa2683b, 0x5c3a2a, 0xf7f3e0}),
        make("Old PC 16", {0x000000, 0x0000aa, 0x00aa00, 0x00aaaa, 0xaa0000, 0xaa00aa, 0xaa5500, 0xaaaaaa, 0x555555, 0x5555ff, 0x55ff55, 0x55ffff, 0xff5555,
                           0xff55ff, 0xffff55, 0xffffff}),
        make("Adventure 16", {0x16141f, 0x4a3b52, 0x86707c, 0xc7b9ae, 0xf7f2e4, 0x7a2f35, 0xc94a3d, 0xf08d46, 0xf7d35e, 0x9bc24c, 0x3f8f4d, 0x23555a, 0x2f4f9f, 0x4b8fd8,
                              0x93d7e8, 0xc06fa6}),
        make("Bright 32", {0x000000, 0x2b2b3a, 0x595a70, 0x8f93a8, 0xc7cbd6, 0xffffff, 0x3a1520, 0x7b1f33, 0xc62f3f, 0xf0625a, 0xf99f8c, 0x5a2f1c, 0x96562c, 0xcf8740, 0xf2bd6b, 0xfbe6a8,
                           0x7a6a12, 0xc7b11f, 0xf5e65a, 0x1c4021, 0x2f7a35, 0x62b548, 0xb0e07a, 0x123b45, 0x1d7480, 0x3fb7b4, 0xa0ece0, 0x1c2566, 0x3450b8, 0x5f93ee, 0x6a2c8c, 0xc46fd6})};
    return list;
}

std::vector<QRgb> colorsOf(const QImage& img, int most)
{
    QHash<QRgb, int> seen;
    const QImage a = img.convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < a.height() && seen.size() <= most; ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(a.constScanLine(y));
        for (int x = 0; x < a.width(); ++x)
            if (qAlpha(s[x]) > 127)
                ++seen[s[x] | 0xff000000u];
    }
    std::vector<QRgb> out;
    if (seen.size() <= most) {
        for (auto it = seen.cbegin(); it != seen.cend(); ++it)
            out.push_back(it.key());
    } else {
        QImage solid = a; // the empty places take a color that is there anyway
        QRgb some = 0;
        for (int y = 0; y < solid.height(); ++y) {
            QRgb* s = reinterpret_cast<QRgb*>(solid.scanLine(y));
            for (int x = 0; x < solid.width(); ++x) {
                if (qAlpha(s[x]) > 127)
                    some = s[x] | 0xff000000u;
                else if (some)
                    s[x] = some;
            }
        }
        out = Channels::buildPalette(solid, 2, most);
        for (QRgb& c : out)
            c |= 0xff000000u;
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
    }
    // Grays first, then around the color wheel, dark to light.
    std::sort(out.begin(), out.end(), [](QRgb a, QRgb b) {
        const QColor x(a), y(b);
        auto key = [](const QColor& c) { return c.hsvSaturation() < 25 ? -1 : c.hsvHue() / 30; };
        const int kx = key(x), ky = key(y);
        return kx != ky ? kx < ky : qGray(a) != qGray(b) ? qGray(a) < qGray(b) : a < b;
    });
    return out;
}

bool readPalette(const QString& path, std::vector<QRgb>* colors, QString* why)
{
    colors->clear();
    const QString kind = QFileInfo(path).suffix().toLower();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        *why = "The file could not be opened.";
        return false;
    }
    if (kind == "act") {
        const QByteArray d = f.read(772);
        int n = d.size() >= 772 ? (uchar(d[768]) << 8 | uchar(d[769])) : int(d.size()) / 3;
        n = std::clamp(n, 0, std::min(256, int(d.size()) / 3));
        for (int i = 0; i < n; ++i)
            colors->push_back(qRgb(uchar(d[i * 3]), uchar(d[i * 3 + 1]), uchar(d[i * 3 + 2])));
    } else if (kind == "aco") {
        const QByteArray d = f.read(1 << 20);
        auto u16 = [&](qsizetype at) { return at + 1 < d.size() ? uchar(d[at]) << 8 | uchar(d[at + 1]) : 0; };
        for (int i = 0; i < u16(2); ++i)
            if (u16(4 + i * 10) == 0)
                colors->push_back(qRgb(u16(6 + i * 10) >> 8, u16(8 + i * 10) >> 8, u16(10 + i * 10) >> 8));
    } else if (kind == "gpl" || kind == "pal" || kind == "hex" || kind == "txt") {
        const QByteArray all = f.read(1 << 20);
        if (all.startsWith("RIFF")) { // Microsoft's palette files
            const qsizetype at = all.indexOf("data");
            const int n = at > 0 && at + 12 <= all.size() ? uchar(all[at + 10]) | uchar(all[at + 11]) << 8 : 0;
            for (int i = 0; i < n && at + 15 + i * 4 < all.size(); ++i)
                colors->push_back(qRgb(uchar(all[at + 12 + i * 4]), uchar(all[at + 13 + i * 4]), uchar(all[at + 14 + i * 4])));
        } else {
            static const QRegularExpression numbers("^\\s*(\\d{1,3})[\\s,]+(\\d{1,3})[\\s,]+(\\d{1,3})\\b"), hex("^\\s*(?:#|0x|;?FF)?([0-9a-fA-F]{6})\\b");
            for (const QString& line : QString::fromUtf8(all).split('\n')) {
                auto m = numbers.match(line);
                if (m.hasMatch()) {
                    colors->push_back(qRgb(std::min(255, m.captured(1).toInt()), std::min(255, m.captured(2).toInt()), std::min(255, m.captured(3).toInt())));
                    continue;
                }
                m = hex.match(line);
                if (m.hasMatch())
                    colors->push_back(QRgb(0xff000000u | m.captured(1).toUInt(nullptr, 16)));
            }
        }
    } else {
        const QImage img(path);
        if (!img.isNull())
            *colors = colorsOf(img, 256);
    }
    if (colors->size() > 256)
        colors->resize(256);
    if (colors->empty())
        *why = "There are no colors in this file.";
    return !colors->empty();
}

bool writePalette(const QString& path, const std::vector<QRgb>& colors)
{
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    QByteArray out = "GIMP Palette\nName: " + QFileInfo(path).completeBaseName().toUtf8() + "\nColumns: 8\n#\n";
    for (QRgb c : colors)
        out += QString("%1 %2 %3\t%4\n").arg(qRed(c), 3).arg(qGreen(c), 3).arg(qBlue(c), 3).arg(QColor(c).name().mid(1)).toUtf8();
    f.write(out);
    return f.commit();
}

QRgb nearest(QRgb c, const std::vector<QRgb>& palette)
{
    QRgb best = c | 0xff000000u;
    int least = INT_MAX;
    for (QRgb p : palette) {
        // Differences as the eye weighs them, more or less.
        const int mean = (qRed(c) + qRed(p)) / 2, r = qRed(c) - qRed(p), g = qGreen(c) - qGreen(p), b = qBlue(c) - qBlue(p);
        const int d = ((512 + mean) * r * r >> 8) + 4 * g * g + ((767 - mean) * b * b >> 8);
        if (d < least) {
            least = d;
            best = p;
        }
    }
    return best;
}

bool snap(QImage& img, const QRect& rect, const std::vector<QRgb>& palette, bool hard)
{
    const QRect r = rect & img.rect();
    if (palette.empty() || r.isEmpty())
        return false;
    bool any = false;
    QHash<QRgb, QRgb> known;
    for (QRgb c : palette)
        known.insert(c | 0xff000000u, c | 0xff000000u);
    for (int y = r.top(); y <= r.bottom(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = r.left(); x <= r.right(); ++x) {
            const int a = qAlpha(o[x]);
            if (a == 0)
                continue;
            if (hard && a < 128) {
                o[x] = 0;
                any = true;
                continue;
            }
            const QRgb c = a == 255 ? o[x] : (qUnpremultiply(o[x]) | 0xff000000u);
            auto it = known.constFind(c);
            if (it == known.constEnd()) {
                if (known.size() > 200000)
                    known.clear();
                it = known.insert(c, nearest(c, palette));
            }
            const QRgb to = hard || a == 255 ? *it : qPremultiply(qRgba(qRed(*it), qGreen(*it), qBlue(*it), a));
            if (to != o[x]) {
                o[x] = to;
                any = true;
            }
        }
    }
    return any;
}

// ------------------------------------------------------------------ lines without corners

QPoint Line::cell(const QPointF& p) const
{
    return m_even ? QPoint(int(std::floor(p.x() + 0.5)), int(std::floor(p.y() + 0.5))) : QPoint(int(std::floor(p.x())), int(std::floor(p.y())));
}

QPointF Line::middle(const QPoint& c) const { return m_even ? QPointF(c) : QPointF(c) + QPointF(0.5, 0.5); }

void Line::begin(const QPointF& p, bool even, std::vector<QPointF>* dabs)
{
    m_even = even;
    m_waiting = false;
    m_last = m_done = cell(p);
    dabs->push_back(middle(m_done));
}

void Line::add(const QPoint& c, std::vector<QPointF>* dabs)
{
    if (m_waiting) {
        const QPoint d = c - m_done;
        // The waiting square is the corner of an L: the step goes straight across instead.
        const bool corner = std::abs(d.x()) == 1 && std::abs(d.y()) == 1;
        if (!corner) {
            dabs->push_back(middle(m_wait));
            m_done = m_wait;
        }
    }
    m_wait = c;
    m_waiting = c != m_done;
}

void Line::to(const QPointF& p, std::vector<QPointF>* dabs)
{
    const QPoint target = cell(p);
    int x = m_last.x(), y = m_last.y();
    const int dx = std::abs(target.x() - x), dy = -std::abs(target.y() - y), sx = x < target.x() ? 1 : -1, sy = y < target.y() ? 1 : -1;
    int err = dx + dy;
    while (x != target.x() || y != target.y()) {
        const int twice = 2 * err;
        if (twice >= dy) {
            err += dy;
            x += sx;
        }
        if (twice <= dx) {
            err += dx;
            y += sy;
        }
        add({x, y}, dabs);
    }
    m_last = target;
}

void Line::end(std::vector<QPointF>* dabs)
{
    if (m_waiting)
        dabs->push_back(middle(m_wait));
    m_waiting = false;
}

// ------------------------------------------------------------------ tile maps

bool isMap(const Layer* l) { return l && l->recipe && l->recipe->value("kind").toString() == "tiles"; }

Map mapOf(const Layer* l)
{
    Map m;
    if (!isMap(l))
        return m;
    m.w = std::clamp(l->recipe->value("w").toInt(), 0, 100000);
    m.h = std::clamp(l->recipe->value("h").toInt(), 0, 100000);
    const QByteArray raw = qUncompress(QByteArray::fromBase64(l->recipe->value("map").toString().toLatin1()));
    if (size_t(raw.size()) != size_t(m.w) * size_t(m.h) * 4)
        return {};
    m.cells.resize(size_t(m.w) * m.h);
    for (size_t i = 0; i < m.cells.size(); ++i) {
        const uchar* p = reinterpret_cast<const uchar*>(raw.constData()) + i * 4;
        m.cells[i] = quint32(p[0]) | quint32(p[1]) << 8 | quint32(p[2]) << 16 | quint32(p[3]) << 24;
    }
    return m;
}

namespace {
QByteArray bytesOf(const Map& m)
{
    QByteArray raw(qsizetype(m.cells.size()) * 4, '\0');
    for (size_t i = 0; i < m.cells.size(); ++i)
        for (int k = 0; k < 4; ++k)
            raw[qsizetype(i) * 4 + k] = char(m.cells[i] >> (8 * k) & 255);
    return raw;
}
} // namespace

void setMap(Layer* l, const Map& m)
{
    l->recipe = std::make_shared<const QJsonObject>(QJsonObject{{"kind", "tiles"}, {"w", m.w}, {"h", m.h}, {"map", QString::fromLatin1(qCompress(bytesOf(m)).toBase64())}});
}

QImage tile(const Data& d, quint32 cell)
{
    const quint32 i = cell & Index;
    if (i == 0 || i > d.tiles.size())
        return {};
    const QImage& t = d.tiles[i - 1];
    if (!(cell & (FlipH | FlipV | Swap)))
        return t;
    QImage out(t.size(), t.format());
    for (int y = 0; y < t.height(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < t.width(); ++x) {
            const QPoint s = source(x, y, t.width(), t.height(), cell);
            o[x] = t.rect().contains(s) ? reinterpret_cast<const QRgb*>(t.constScanLine(s.y()))[s.x()] : 0;
        }
    }
    return out;
}

quint32 turned(quint32 cell, char how)
{
    if (!(cell & Index))
        return cell;
    if (how == 'h')
        return cell ^ FlipH;
    if (how == 'v')
        return cell ^ FlipV;
    // To the right: rows become columns. In terms of the three marks:
    const bool h = cell & FlipH, v = cell & FlipV, s = cell & Swap;
    return (cell & Index) | (!v ? quint32(FlipH) : 0u) | (h ? quint32(FlipV) : 0u) | (!s ? quint32(Swap) : 0u);
}

void paintCell(QImage& img, const Data& d, int x, int y, quint32 cell)
{
    const QImage t = tile(d, cell);
    const int w = d.tile.width(), h = d.tile.height();
    for (int row = 0; row < h; ++row) {
        const int py = y * h + row;
        if (py < 0 || py >= img.height() || x < 0 || (x + 1) * w > img.width())
            continue;
        QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(py)) + x * w;
        if (t.isNull())
            std::memset(o, 0, size_t(w) * 4);
        else
            std::memcpy(o, t.constScanLine(row), size_t(w) * 4);
    }
}

QImage picture(const Data& d, const Map& m)
{
    if (m.w < 1 || m.h < 1)
        return {};
    QImage img(m.w * d.tile.width(), m.h * d.tile.height(), QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x)
            if (m.at(x, y))
                paintCell(img, d, x, y, m.at(x, y));
    return img;
}

LayerPtr newMap(const Document* doc, const QString& name)
{
    const Data& d = of(doc);
    Map m;
    m.w = (doc->width() + d.tile.width() - 1) / d.tile.width();
    m.h = (doc->height() + d.tile.height() - 1) / d.tile.height();
    m.cells.assign(size_t(m.w) * m.h, 0);
    LayerPtr l = Layer::createPixelLayer(name, picture(d, m));
    setMap(l.get(), m);
    return l;
}

quint32 find(const Data& d, const QImage& img, bool turnedToo)
{
    const bool square = d.tile.width() == d.tile.height();
    const quint32 ways[8] = {0, FlipH, FlipV, FlipH | FlipV, Swap, Swap | FlipH, Swap | FlipV, Swap | FlipH | FlipV};
    for (size_t i = 0; i < d.tiles.size(); ++i)
        if (same(d.tiles[i], img))
            return quint32(i + 1);
    for (size_t i = 0; turnedToo && i < d.tiles.size(); ++i)
        for (int k = 1; k < (square ? 8 : 4); ++k)
            if (same(tile(d, quint32(i + 1) | ways[k]), img))
                return quint32(i + 1) | ways[k];
    return 0;
}

Map cut(const QImage& picture, Data& d, bool turnedToo)
{
    const QImage img = picture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    Map m;
    const int w = d.tile.width(), h = d.tile.height();
    m.w = (img.width() + w - 1) / w;
    m.h = (img.height() + h - 1) / h;
    m.cells.assign(size_t(m.w) * m.h, 0);
    // By their looks, so that large pictures don't compare every square with every tile.
    auto key = [](const QImage& t) {
        size_t s = 0;
        for (int y = 0; y < t.height(); ++y)
            s = qHashBits(t.constScanLine(y), size_t(t.width()) * 4, s);
        return s;
    };
    const quint32 ways[8] = {0, FlipH, FlipV, FlipH | FlipV, Swap, Swap | FlipH, Swap | FlipV, Swap | FlipH | FlipV};
    const int count = !turnedToo ? 1 : w == h ? 8 : 4;
    std::multimap<size_t, quint32> known;
    auto learn = [&](size_t i) {
        for (int k = 0; k < count; ++k) {
            const quint32 cell = quint32(i + 1) | ways[k];
            known.emplace(key(tile(d, cell)), cell);
        }
    };
    for (size_t i = 0; i < d.tiles.size(); ++i)
        learn(i);
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x) {
            const QImage t = img.copy(x * w, y * h, w, h);
            if (empty(t))
                continue;
            quint32 cell = 0;
            const auto range = known.equal_range(key(t));
            for (auto it = range.first; it != range.second && !cell; ++it)
                if (same(tile(d, it->second), t))
                    cell = it->second;
            if (!cell) {
                d.tiles.push_back(t);
                learn(d.tiles.size() - 1);
                cell = quint32(d.tiles.size());
            }
            m.cells[size_t(y) * m.w + x] = cell;
        }
    return m;
}

QImage sheet(const Data& d, int columns)
{
    const int n = std::max(1, int(d.tiles.size())), rows = (n + columns - 1) / columns;
    QImage img(columns * d.tile.width(), rows * d.tile.height(), QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    for (size_t i = 0; i < d.tiles.size(); ++i)
        paintCell(img, d, int(i) % columns, int(i) / columns, quint32(i + 1));
    return img;
}

QStringList exportMap(const Document* doc, const QString& path, QString* why)
{
    const Data& d = of(doc);
    std::vector<const Layer*> maps;
    forEach(static_cast<const Layer*>(doc->root()), [&](const Layer* l) {
        if (isMap(l))
            maps.push_back(l);
    });
    if (maps.empty()) {
        *why = "There is no tile layer in this document yet.";
        return {};
    }
    const QFileInfo info(path);
    QStringList written;
    auto write = [&](const QString& file, const QByteArray& data) {
        QSaveFile f(file);
        if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
            *why = QFileInfo(file).fileName() + " could not be written.";
            return false;
        }
        written << file;
        return true;
    };
    const QString kind = info.suffix().toLower();
    if (kind == "csv") { // one file per layer; tiles count from 0, -1 = empty, as most engines expect it
        for (size_t i = 0; i < maps.size(); ++i) {
            const Map m = mapOf(maps[i]);
            QByteArray out;
            for (int y = 0; y < m.h; ++y) {
                for (int x = 0; x < m.w; ++x)
                    out += (x ? "," : "") + QByteArray::number(int(m.at(x, y) & Index) - 1);
                out += '\n';
            }
            const QString file = maps.size() == 1 ? path : info.dir().filePath(QString("%1-%2.csv").arg(info.completeBaseName()).arg(i + 1));
            if (!write(file, out))
                return {};
        }
    }
    const int columns = std::min(16, std::max(1, int(d.tiles.size())));
    const QString png = info.completeBaseName() + "-tiles.png";
    const QImage tiles = sheet(d, columns);
    if (!SafeFile::save(tiles, info.dir().filePath(png))) {
        *why = png + " could not be written.";
        return {};
    }
    written << info.dir().filePath(png);
    if (kind == "csv")
        return written;
    const Map first = mapOf(maps[0]);
    if (kind == "json" || kind == "tmj") {
        QJsonArray layers;
        int id = 1;
        for (const Layer* l : maps) {
            const Map m = mapOf(l);
            QJsonArray cells;
            for (quint32 c : m.cells)
                cells << double(c);
            layers << QJsonObject{{"id", id++}, {"name", l->name}, {"type", "tilelayer"}, {"x", 0}, {"y", 0}, {"width", m.w}, {"height", m.h}, {"visible", l->visible},
                                  {"opacity", l->opacity / 255.0}, {"data", cells}};
        }
        const QJsonObject set{{"firstgid", 1}, {"name", info.completeBaseName()}, {"image", png}, {"imagewidth", tiles.width()}, {"imageheight", tiles.height()},
                              {"tilewidth", d.tile.width()}, {"tileheight", d.tile.height()}, {"columns", columns}, {"tilecount", int(d.tiles.size())}, {"margin", 0}, {"spacing", 0}};
        const QJsonObject o{{"type", "map"}, {"version", "1.10"}, {"orientation", "orthogonal"}, {"renderorder", "right-down"}, {"infinite", false}, {"width", first.w},
                            {"height", first.h}, {"tilewidth", d.tile.width()}, {"tileheight", d.tile.height()}, {"nextlayerid", id}, {"nextobjectid", 1}, {"layers", layers},
                            {"tilesets", QJsonArray{set}}};
        return write(path, QJsonDocument(o).toJson()) ? written : QStringList();
    }
    QByteArray xml;
    QXmlStreamWriter w(&xml);
    w.setAutoFormatting(true);
    w.setAutoFormattingIndent(1);
    auto number = [&](const char* name, int v) { w.writeAttribute(QLatin1String(name), QString::number(v)); };
    w.writeStartDocument();
    w.writeStartElement("map");
    w.writeAttribute("version", "1.10");
    w.writeAttribute("orientation", "orthogonal");
    w.writeAttribute("renderorder", "right-down");
    number("width", first.w);
    number("height", first.h);
    number("tilewidth", d.tile.width());
    number("tileheight", d.tile.height());
    w.writeAttribute("infinite", "0");
    number("nextlayerid", int(maps.size()) + 1);
    number("nextobjectid", 1);
    w.writeStartElement("tileset");
    number("firstgid", 1);
    w.writeAttribute("name", info.completeBaseName());
    number("tilewidth", d.tile.width());
    number("tileheight", d.tile.height());
    number("tilecount", int(d.tiles.size()));
    number("columns", columns);
    w.writeEmptyElement("image");
    w.writeAttribute("source", png);
    number("width", tiles.width());
    number("height", tiles.height());
    w.writeEndElement();
    int id = 1;
    for (const Layer* l : maps) {
        const Map m = mapOf(l);
        w.writeStartElement("layer");
        number("id", id++);
        w.writeAttribute("name", l->name);
        number("width", m.w);
        number("height", m.h);
        if (!l->visible)
            w.writeAttribute("visible", "0");
        if (l->opacity < 255)
            w.writeAttribute("opacity", QString::number(l->opacity / 255.0, 'g', 3));
        w.writeStartElement("data");
        w.writeAttribute("encoding", "csv");
        QString cells = "\n";
        for (int y = 0; y < m.h; ++y) {
            for (int x = 0; x < m.w; ++x)
                cells += QString::number(m.at(x, y)) + (y + 1 < m.h || x + 1 < m.w ? "," : "");
            cells += '\n';
        }
        w.writeCharacters(cells);
        w.writeEndElement();
        w.writeEndElement();
    }
    w.writeEndDocument();
    return write(path, xml) ? written : QStringList();
}

// ------------------------------------------------------------------ what a change does

bool watches(const Document* doc) { return doc->root()->pixelArt && (doc->root()->pixelArt->lock || !doc->root()->pixelArt->tiles.empty()); }

void afterChange(Document* doc, const Layer* before)
{
    if (!watches(doc) || !before)
        return;
    Data d = of(doc);
    const bool palette = d.lock && !d.palette.empty();
    if (before->colorSetup != doc->root()->colorSetup)
        return;
    // The palette first.
    if (palette)
        forEach(doc->root(), [&](Layer* l) {
            if (!plain(l) || l->isLocked(Layer::LockAll))
                return;
            const Layer* old = findIn(before, l->id());
            QRect r = l->image.rect();
            if (old && !old->image.isNull()) {
                if (old->image.cacheKey() == l->image.cacheKey())
                    return;
                if (old->image.size() == l->image.size() && old->image.format() == l->image.format() && old->offset == l->offset)
                    r = difference(old->image, l->image);
            }
            if (!r.isEmpty() && snap(l->image, r, d.palette, d.hard))
                l->hi = QImage();
        });
    // Then the tiles: what was painted goes into them, and from there to every other place that shows them.
    const Data old = d;
    const bool newTiles = before->pixelArt != doc->root()->pixelArt; // (the tiles panel did something itself)
    bool changed = false;
    forEach(doc->root(), [&](Layer* l) {
        if (!isMap(l))
            return;
        Map m = mapOf(l);
        const int w = old.tile.width(), h = old.tile.height();
        if (m.w < 1 || l->image.size() != QSize(m.w * w, m.h * h) || l->image.format() != QImage::Format_ARGB32_Premultiplied) {
            l->recipe.reset(); // it was scaled or cropped: an ordinary layer from now on
            return;
        }
        const Layer* was = findIn(before, l->id());
        if (newTiles || (was && was->recipe != l->recipe) || (was && was->image.cacheKey() == l->image.cacheKey()))
            return; // (the map changed: the picture already shows it)
        bool cells = false;
        for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x) {
                const QImage now = l->image.copy(x * w, y * h, w, h);
                quint32& cell = m.cells[size_t(y) * m.w + x];
                const QImage expected = tile(old, cell);
                if (expected.isNull() ? empty(now) : same(expected, now))
                    continue;
                if (!(cell & Index) || (cell & Index) > old.tiles.size() || !d.together) {
                    // A place without a tile, or one that shall have its own.
                    cell = find(d, now, true);
                    if (!cell && !empty(now)) {
                        d.tiles.push_back(now);
                        cell = quint32(d.tiles.size());
                    }
                    cells = changed = true;
                    continue;
                }
                QImage& t = d.tiles[(cell & Index) - 1];
                for (int py = 0; py < h; ++py) {
                    const QRgb *n = reinterpret_cast<const QRgb*>(now.constScanLine(py)), *e = reinterpret_cast<const QRgb*>(expected.constScanLine(py));
                    for (int px = 0; px < w; ++px)
                        if (n[px] != e[px]) {
                            const QPoint s = source(px, py, w, h, cell);
                            if (t.rect().contains(s))
                                reinterpret_cast<QRgb*>(t.scanLine(s.y()))[s.x()] = n[px];
                        }
                }
                changed = true;
            }
        if (cells)
            setMap(l, m);
    });
    if (!changed)
        return;
    set(doc, d);
    forEach(doc->root(), [&](Layer* l) {
        if (isMap(l) && !l->isLocked(Layer::LockAll)) {
            l->image = picture(d, mapOf(l));
            l->hi = QImage();
        }
    });
}

} // namespace PixelArt
