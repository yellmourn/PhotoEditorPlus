// Clip Studio Paint illustrations (.clip): a list of chunks with the pixels of every layer in packed 256 x 256 tiles, and
// a small SQLite database that says which layers there are.
#include "LayeredFiles.h"

#include "../Adjustments.h"
#include "../Document.h"
#include "../LayerStyle.h"
#include "../TextEngine.h"
#include "LayerPixels.h"
#include "SqliteFile.h"

#include <QFile>
#include <QFontDatabase>
#include <QtEndian>

#include <cmath>
#include <cstring>

namespace {

using Row = SqliteFile::Row;

struct Reading {
    const uchar* p;
    const uchar* end;
    bool ok = true;
    explicit Reading(const QByteArray& d)
        : p(reinterpret_cast<const uchar*>(d.constData())), end(p + d.size())
    {
    }
    bool more(qint64 n)
    {
        if (n < 0 || n > end - p)
            ok = false;
        return ok;
    }
    quint32 u32()
    {
        if (!more(4))
            return 0;
        p += 4;
        return qFromBigEndian<quint32>(p - 4);
    }
    int i32() { return int(u32()); }
    int u16()
    {
        if (!more(2))
            return 0;
        p += 2;
        return qFromBigEndian<quint16>(p - 2);
    }
    double real()
    {
        if (!more(8))
            return 0;
        p += 8;
        return qFromBigEndian<double>(p - 8);
    }
    QString name() // the number of letters, then UTF-16
    {
        const quint32 n = u32();
        if (n > 10000 || !more(qint64(n) * 2))
            return QString();
        QString s;
        for (quint32 i = 0; i < n; ++i, p += 2)
            s += QChar(qFromBigEndian<quint16>(p));
        return s;
    }
    QByteArray bytes(qint64 n)
    {
        if (!more(n))
            return QByteArray();
        p += n;
        return QByteArray(reinterpret_cast<const char*>(p - n), qsizetype(n));
    }
};

// A piece of zlib data that must unpack to exactly `want` bytes.
QByteArray unpack(const uchar* p, qint64 n, int want)
{
    QByteArray sized(4, '\0');
    qToBigEndian<quint32>(quint32(want), sized.data());
    sized.append(reinterpret_cast<const char*>(p), qsizetype(n));
    const QByteArray d = qUncompress(sized);
    return d.size() == want ? d : QByteArray();
}

struct Reader {
    QByteArray file, database;
    QHash<QByteArray, std::pair<qint64, qint64>> blocks; // id -> place in the file
    std::unique_ptr<SqliteFile> db;
    QHash<qint64, Row> layers, offscreens;
    QHash<qint64, qint64> mipmaps, infos;
    QSize size;
    double dpi = 72;
    QStringList notes;
    int steps = 0;

    void note(const QString& t)
    {
        if (!notes.contains(t))
            notes << t;
    }

    bool open(const QString& path, QString* error)
    {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) {
            *error = f.errorString();
            return false;
        }
        file = f.readAll();
        if (!file.startsWith("CSFCHUNK")) {
            *error = "This is not a Clip Studio Paint file.";
            return false;
        }
        const uchar* d = reinterpret_cast<const uchar*>(file.constData());
        for (qint64 at = 24; at + 16 <= file.size();) {
            if (memcmp(d + at, "CHNK", 4) != 0)
                break;
            const QByteArray kind(file.constData() + at + 4, 4);
            const quint64 n = qFromBigEndian<quint64>(d + at + 8);
            at += 16;
            const qint64 have = qint64(std::min<quint64>(n, quint64(file.size() - at)));
            if (kind == "SQLi") {
                database = file.mid(at, have);
            } else if (kind == "Exta" && have > 16) {
                const quint64 idSize = qFromBigEndian<quint64>(d + at);
                if (idSize > 0 && idSize < 200 && qint64(idSize) + 16 <= have) {
                    const qint64 start = at + 8 + qint64(idSize) + 8;
                    blocks.insert(file.mid(at + 8, qsizetype(idSize)), {start, have - 16 - qint64(idSize)});
                }
            }
            at += have;
        }
        db = std::make_unique<SqliteFile>(database);
        if (!db->isValid() || !db->has("Layer")) {
            *error = "This Clip Studio Paint file is damaged: its list of layers can't be read.";
            return false;
        }
        return true;
    }

    // One picture of the file: the layer's pixels (4 channels) or a mask (1 channel).
    struct Sheet {
        QImage image;  // ARGB32 premultiplied or Grayscale8
        bool filled = false; // what is outside it: white/solid instead of nothing
    };
    bool sheet(qint64 mipmap, bool mask, Sheet& out)
    {
        const Row row = offscreens.value(infos.value(mipmaps.value(mipmap)));
        const QByteArray attribute = row.value("Attribute").toByteArray(), id = row.value("BlockData").toByteArray();
        if (attribute.isEmpty())
            return false;
        Reading a(attribute);
        a.u32();
        a.u32();
        const quint32 more = a.u32();
        a.u32();
        if (a.name() != "Parameter")
            return false;
        const int w = a.i32(), h = a.i32(), across = a.i32(), down = a.i32();
        quint32 packing[16];
        for (quint32& v : packing)
            v = a.u32();
        a.name(); // "InitColor"
        a.u32();
        out.filled = a.u32() != 0;
        a.u32();
        a.u32();
        a.u32();
        QRgb start = out.filled ? qRgba(255, 255, 255, 255) : 0;
        Q_UNUSED(more);
        if (!a.ok || !LayerPixels::sane(QRect(0, 0, w, h)) || across < 1 || down < 1 || across > 2000 || down > 2000)
            return false;
        const bool color = packing[1] == 1 && packing[2] == 4;
        const bool oneBit = packing[8] == 32 || packing[8] == 1;
        const bool gray = !color && packing[1] + packing[2] == 2; // gray layers: alpha, then the gray
        if (!color && !gray && packing[1] + packing[2] != 1)
            return false;
        out.image = QImage(w, h, mask ? QImage::Format_Grayscale8 : QImage::Format_ARGB32_Premultiplied);
        if (out.image.isNull())
            return false;
        if (mask)
            out.image.fill(out.filled ? 255 : 0);
        else
            out.image.fill(start);
        const auto place = blocks.constFind(id);
        if (place == blocks.constEnd())
            return id.isEmpty();
        const uchar* d = reinterpret_cast<const uchar*>(file.constData()) + place->first;
        qint64 left = place->second;
        const auto word = [](const char* s) {
            QByteArray b;
            for (; *s; ++s)
                b.append('\0').append(*s);
            return b;
        };
        const QByteArray begin = word("BlockDataBeginChunk"), status = word("BlockStatus"), check = word("BlockCheckSum");
        int index = 0;
        while (left > 12) {
            const auto starts = [&](int at, const QByteArray& w2) { return left >= at + w2.size() && memcmp(d + at, w2.constData(), size_t(w2.size())) == 0; };
            qint64 n = 0;
            if (starts(8, begin)) {
                n = qFromBigEndian<quint32>(d);
                if (n < 8 + begin.size() + 20 || n > left)
                    break;
                const uchar* b = d + 8 + begin.size();
                const bool has = qFromBigEndian<quint32>(b + 16) == 1;
                const qint64 room = n - (8 + begin.size()) - 28;
                if (has && room > 0) {
                    const qint64 bytes = std::min<qint64>(room, qint64(qFromBigEndian<quint32>(b + 20)) - 4);
                    tile(out.image, index % across * 256, index / across * 256, b + 28, bytes, color, gray, oneBit, mask);
                }
                ++index;
            } else if (starts(4, status)) {
                n = 4 + status.size() + 12 + qint64(index) * 4;
            } else if (starts(4, check)) {
                n = 4 + check.size() + 12 + qint64(index) * 4;
            } else {
                break;
            }
            d += n;
            left -= n;
        }
        return index > 0;
    }

    void tile(QImage& img, int x0, int y0, const uchar* p, qint64 n, bool color, bool gray, bool oneBit, bool mask)
    {
        constexpr int k = 256 * 256;
        const int w = std::min(256, img.width() - x0), h = std::min(256, img.height() - y0);
        if (w <= 0 || h <= 0 || n <= 0)
            return;
        if (color) {
            const QByteArray d = unpack(p, n, 5 * k);
            if (d.isEmpty())
                return;
            const uchar *a = reinterpret_cast<const uchar*>(d.constData()), *c = a + k;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const int i = y * 256 + x;
                    if (mask)
                        img.scanLine(y0 + y)[x0 + x] = a[i];
                    else
                        reinterpret_cast<QRgb*>(img.scanLine(y0 + y))[x0 + x] = qPremultiply(qRgba(c[i * 4 + 2], c[i * 4 + 1], c[i * 4], a[i]));
                }
            return;
        }
        const int planes = gray ? 2 : 1;
        QByteArray d;
        bool bits = false;
        if (oneBit) {
            d = unpack(p, n, planes * k / 8);
            bits = !d.isEmpty();
        }
        if (d.isEmpty())
            d = unpack(p, n, planes * k);
        if (d.isEmpty() && !oneBit) {
            d = unpack(p, n, planes * k / 8);
            bits = !d.isEmpty();
        }
        if (d.isEmpty())
            return;
        const uchar* s = reinterpret_cast<const uchar*>(d.constData());
        const auto at = [&](int plane, int i) {
            return bits ? (s[plane * k / 8 + i / 8] >> (7 - i % 8) & 1 ? 255 : 0) : int(s[plane * k + i]);
        };
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int i = y * 256 + x;
                if (mask) {
                    img.scanLine(y0 + y)[x0 + x] = uchar(at(0, i));
                } else {
                    const int al = at(0, i), v = gray ? at(1, i) : 0;
                    reinterpret_cast<QRgb*>(img.scanLine(y0 + y))[x0 + x] = qPremultiply(qRgba(v, v, v, al));
                }
            }
    }

    AdjustmentPtr adjustment(const QByteArray& info, const QString& title)
    {
        Reading r(info);
        const int kind = r.i32();
        r.u32();
        auto a = std::make_shared<AdjustmentData>();
        const auto use = [&](AdjKind k) {
            a->kind = k;
            a->params = Adjustments::defaults(k);
        };
        switch (kind) {
        case 1:
            use(AdjKind::BrightnessContrast);
            a->params["brightness"] = r.i32();
            a->params["contrast"] = r.i32();
            a->params["legacy"] = true;
            break;
        case 2:
            use(AdjKind::Levels);
            for (const char* c : {"rgb", "r", "g", "b"}) {
                const int low = r.u16() >> 8, middle = r.u16() >> 8, high = r.u16() >> 8, outLow = r.u16() >> 8, outHigh = r.u16() >> 8;
                const double part = std::clamp(double(middle - low) / std::max(1, high - low), 0.01, 0.99);
                const double gamma = std::abs(part - 0.5) < 0.004 ? 1.0 : std::clamp(-std::log2(part), 0.1, 9.99);
                a->params[c] = QJsonArray{low, std::max(high, low + 1), std::round(gamma * 100) / 100, outLow, outHigh};
            }
            break;
        case 3: {
            use(AdjKind::Curves);
            const QByteArray all = r.bytes(std::min<qint64>(4 * 130, r.end - r.p));
            const char* names[] = {"rgb", "r", "g", "b"};
            for (int i = 0; i < 4; ++i) {
                Reading c(all.mid(i * 130, 130));
                const int n = c.u16();
                QJsonArray pts;
                int last = -1;
                for (int j = 0; j < n && j < 32 && c.ok; ++j) {
                    const int x = c.u16() / 257, y = c.u16() / 257;
                    if (x > last)
                        pts << x << y;
                    last = x;
                }
                if (pts.size() >= 4)
                    a->params[names[i]] = pts;
            }
            break;
        }
        case 4:
            use(AdjKind::HueSaturation);
            a->params["hue"] = std::clamp(r.i32(), -180, 180);
            a->params["saturation"] = std::clamp(r.i32(), -100, 100);
            a->params["lightness"] = std::clamp(r.i32(), -100, 100);
            break;
        case 5:
            use(AdjKind::ColorBalance);
            a->params["preserveLuminosity"] = r.i32() != 0;
            for (const char* t : {"shadows", "midtones", "highlights"}) {
                const int c = r.i32(), m = r.i32(), y = r.i32();
                a->params[t] = QJsonArray{std::clamp(c, -100, 100), std::clamp(m, -100, 100), std::clamp(y, -100, 100)};
            }
            break;
        case 6: use(AdjKind::Invert); break;
        case 7:
            use(AdjKind::Posterize);
            a->params["levels"] = std::clamp(r.i32(), 2, 255);
            break;
        case 8:
            use(AdjKind::Threshold);
            a->params["level"] = std::clamp(r.i32(), 1, 255);
            break;
        case 9: {
            use(AdjKind::GradientMap);
            r.u32();
            r.u32();
            r.u32();
            const int n = r.i32();
            r.u32();
            QList<std::pair<double, QColor>> stops;
            for (int i = 0; i < n && i < 1000 && r.ok; ++i) {
                const int red = int(r.u32() >> 24), green = int(r.u32() >> 24), blue = int(r.u32() >> 24);
                r.u32();
                r.u32();
                const double pos = r.u32() / 32768.0;
                r.bytes(qint64(r.u32()) * 16);
                stops << std::pair(pos, QColor(red, green, blue));
            }
            if (stops.size() < 2)
                return nullptr;
            std::stable_sort(stops.begin(), stops.end(), [](const auto& p, const auto& q) { return p.first < q.first; });
            a->params["color1"] = stops.first().second.name();
            a->params["color2"] = stops.last().second.name();
            if (stops.size() > 2)
                note("The gradient map “" + title + "” keeps only its first and last color.");
            break;
        }
        default: return nullptr;
        }
        return a;
    }

    // A layer of one color, or (false) one whose gradient was drawn into its pixels.
    static bool flatColor(const QByteArray& info, QColor* color)
    {
        const QByteArray mark = "GradationSettingAdd0001";
        QByteArray wide;
        for (const char c : mark)
            wide.append('\0').append(c);
        const qsizetype at = info.indexOf(wide);
        if (at < 0)
            return false;
        const QByteArray rest = info.mid(at + wide.size());
        Reading v(rest);
        v.u32();
        if (v.u32() != 1)
            return false;
        const int red = int(v.u32() >> 24), green = int(v.u32() >> 24), blue = int(v.u32() >> 24);
        *color = QColor(red, green, blue);
        return v.ok;
    }

    // The type of a text layer, to be edited here. The pixels stay the ones Clip Studio Paint drew until then.
    bool text(const Row& row, Layer* l)
    {
        const QByteArray words = row.value("TextLayerString").typeId() == QMetaType::QString ? row.value("TextLayerString").toString().toUtf8()
                                                                                             : row.value("TextLayerString").toByteArray();
        const QByteArray info = row.value("TextLayerAttributes").toByteArray();
        if (words.isEmpty() || info.isEmpty())
            return false;
        if (!row.value("TextLayerStringArray").toByteArray().isEmpty()) {
            note("The layer “" + l->name + "” holds several texts and came in as pixels.");
            return false;
        }
        struct Run {
            int from, length, flags, has;
            QColor color;
            double scale;
            QString font;
        };
        QList<Run> runs;
        QString font;
        double fontSize = 0, wide = 100;
        QColor color = Qt::black;
        QHash<QString, QString> families; // the name shown -> the name inside
        QList<std::array<int, 3>> aligns, underlined, struck;
        qint32 box[4] = {}, quad[8] = {};
        bool haveBox = false, haveQuad = false;
        const uchar *p = reinterpret_cast<const uchar*>(info.constData()), *end = p + info.size();
        while (end - p >= 8) {
            const quint32 id = qFromLittleEndian<quint32>(p), n = qFromLittleEndian<quint32>(p + 4);
            p += 8;
            if (n > quint64(end - p))
                break;
            const uchar *q = p, *stop = p + n;
            p += n;
            const auto i32 = [&]() -> qint32 {
                if (stop - q < 4) {
                    q = stop;
                    return 0;
                }
                q += 4;
                return qFromLittleEndian<qint32>(q - 4);
            };
            const auto u16 = [&]() -> int {
                if (stop - q < 2) {
                    q = stop;
                    return 0;
                }
                q += 2;
                return qFromLittleEndian<quint16>(q - 2);
            };
            if (id == 11) {
                const int count = i32();
                for (int i = 0; i < count && q < stop; ++i) {
                    Run r;
                    r.from = i32();
                    r.length = i32();
                    const qint32 bytes = i32();
                    const uchar* next = bytes >= 0 && bytes <= stop - q ? q + bytes : stop;
                    // (their count starts at the entry's third number)
                    if (next - q < 18)
                        break;
                    r.flags = *q++;
                    r.has = *q++;
                    const int red = u16(), green = u16(), blue = u16();
                    r.color = QColor(red / 257, green / 257, blue / 257);
                    r.scale = stop - q >= 8 ? qFromLittleEndian<double>(q) : 0;
                    q += std::min<qint64>(8, stop - q);
                    const int letters = u16();
                    for (int k = 0; k < letters && stop - q >= 2; ++k)
                        r.font += QChar(u16());
                    runs << r;
                    q = std::max(q, std::min(next - 8, stop));
                }
            } else if (id == 12 || id == 16 || id == 20) {
                const int count = i32();
                for (int i = 0; i < count && stop - q >= 14; ++i) {
                    const int from = i32(), length = i32();
                    i32();
                    const int v = q[0];
                    q += 2;
                    (id == 12 ? aligns : id == 16 ? underlined : struck) << std::array<int, 3>{from, length, v};
                }
            } else if (id == 31) {
                font = QString::fromUtf8(reinterpret_cast<const char*>(q), n);
            } else if (id == 32) {
                fontSize = i32() / 100.0;
            } else if (id == 26 && n >= 32) {
                wide = qFromLittleEndian<double>(q + 16);
            } else if (id == 34 && n >= 12) {
                const quint32 red = quint32(i32()), green = quint32(i32()), blue = quint32(i32());
                color = QColor(int(red >> 24), int(green >> 24), int(blue >> 24));
            } else if (id == 42 && n >= 16) {
                for (qint32& v : box)
                    v = i32();
                haveBox = true;
            } else if (id == 64 && n >= 32) {
                for (qint32& v : quad)
                    v = i32();
                haveQuad = true;
            } else if (id == 57) {
                const int count = u16();
                for (int i = 0; i < count && q < stop; ++i) {
                    const auto str = [&] {
                        const int k = std::min<int>(u16(), int(stop - q));
                        q += k;
                        return QString::fromUtf8(reinterpret_cast<const char*>(q - k), k);
                    };
                    const QString shown = str(), inside = str();
                    families.insert(shown, inside);
                }
            }
        }
        if (fontSize <= 0 || !haveBox || !haveQuad || box[2] <= box[0] || box[3] <= box[1])
            return false;
        TextData d;
        QString t = QString::fromUtf8(words);
        t.replace("\r\n", "\n").replace('\r', '\n');
        const QStringList installed = QFontDatabase::families();
        const auto setFont = [&](CharStyle& s, const QString& shown) {
            QString family = shown;
            for (const char* style : {" Bold Italic", " Bold", " Italic", " Regular"})
                if (!installed.contains(family) && family.endsWith(style)) {
                    s.style = QString(style).trimmed();
                    family.chop(int(strlen(style)));
                }
            s.family = family;
            s.psName = families.value(shown);
        };
        CharStyle base;
        setFont(base, font);
        base.size = fontSize;
        base.color = color;
        base.hScale = std::clamp(wide, 1.0, 1000.0);
        d.insert(0, t, base);
        for (const Run& r : runs) {
            const int from = std::clamp(r.from, 0, int(t.size())), to = std::clamp(r.from + r.length, from, int(t.size()));
            if (to > from)
                d.applyChar(from, to, [&](CharStyle& s) {
                    if (!r.font.isEmpty())
                        setFont(s, r.font);
                    if (r.has & 1)
                        s.color = r.color;
                    if ((r.has & 2) && r.scale > 0)
                        s.size = fontSize * r.scale / 100;
                    s.fauxBold = r.flags & 1;
                    s.fauxItalic = r.flags & 2;
                });
        }
        for (const auto& [list, underline] : {std::pair(&underlined, true), std::pair(&struck, false)})
            for (const auto& a : *list)
                if (const int from = std::clamp(a[0], 0, int(t.size())), to = std::clamp(a[0] + a[1], from, int(t.size())); to > from)
                    d.applyChar(from, to, [u = underline](CharStyle& s) { (u ? s.underline : s.strike) = true; });
        int align = 0, most = 0;
        for (const auto& a : aligns)
            if (a[1] > most)
                most = a[1], align = a[2];
        align = align == 2 ? 1 : align == 1 ? 2 : 0; // theirs: 0 left, 1 right, 2 center
        d.applyPara(0, int(t.size()), [align](ParaStyle& s) { s.align = align; });
        // From the upright box to where its corners are.
        const QPointF move(row.value("LayerOffsetX").toDouble(), row.value("LayerOffsetY").toDouble());
        const double w = box[2] - box[0], h = box[3] - box[1];
        const QPointF o(quad[0] / 100.0, quad[1] / 100.0), a(quad[2] / 100.0, quad[3] / 100.0), b(quad[6] / 100.0, quad[7] / 100.0);
        const QPointF ax = (a - o) / w, ay = (b - o) / h;
        double tall = 0;
        for (int i = 0; i < d.text.size() && d.text[i] != '\n'; ++i)
            tall = std::max(tall, d.styleAt(i + 1).size * dpi / 72);
        const QPointF start(align == 1 ? w / 2 : align == 2 ? w : 0, tall);
        const QPointF middle(box[0] + w / 2 + move.x(), box[1] + h / 2 + move.y());
        const QPointF at = middle + ax * (start.x() - w / 2) + ay * (start.y() - h / 2);
        d.transform = QTransform(ax.x(), ax.y(), ay.x(), ay.y(), at.x(), at.y());
        d.rasterOffset = l->offset;
        d.normalize();
        l->text = std::make_shared<const TextData>(d);
        return true;
    }

    LayerPtr build(const Row& row)
    {
        const QString title = row.value("LayerName").toString();
        const int folder = row.value("LayerFolder").toInt();
        const QPoint move(row.value("LayerOffsetX").toInt(), row.value("LayerOffsetY").toInt());
        LayerPtr l;
        if (folder & 1) {
            l = Layer::createGroup(title);
            l->expanded = !(folder & 16);
            children(l.get(), row.value("LayerFirstChildIndex").toLongLong());
        } else {
            l = Layer::createPixelLayer(title, QImage(), {});
            const QByteArray filter = row.value("FilterLayerInfo").toByteArray(), gradient = row.value("GradationFillInfo").toByteArray();
            QColor flat;
            if (row.value("DrawColorEnable").toInt()) {
                const auto c = [&](const char* k) { return int(quint32(row.value(k).toLongLong()) >> 24); };
                flat = QColor(c("DrawColorMainRed"), c("DrawColorMainGreen"), c("DrawColorMainBlue"));
            } else if (!gradient.isEmpty()) {
                flatColor(gradient, &flat);
            }
            const AdjustmentPtr adj = filter.isEmpty() ? nullptr : adjustment(filter, title);
            Sheet s;
            if (adj) {
                l->adjustment = adj;
            } else if (flat.isValid()) {
                auto f = std::make_shared<FillData>();
                f->color = flat;
                l->fill = f;
            } else {
                if (!filter.isEmpty())
                    note("The correction layer “" + title + "” has no counterpart here and does nothing.");
                if (sheet(row.value("LayerRenderMipmap").toLongLong(), false, s)) {
                    const QPoint at = move + QPoint(row.value("LayerRenderOffscrOffsetX").toInt(), row.value("LayerRenderOffscrOffsetY").toInt());
                    LayerPixels::set(l.get(), s.image, at, 8);
                } else {
                    if (filter.isEmpty() && row.value("LayerRenderMipmap").toLongLong())
                        note("The file holds no pixels for “" + title + "”. Open it in Clip Studio Paint and save it again.");
                    LayerPixels::set(l.get(), QImage(), move, 8);
                }
                text(row, l.get());
            }
        }
        const int shown = row.value("LayerVisibility").toInt();
        l->visible = shown & 1;
        l->opacity = std::clamp(int(row.value("LayerOpacity", 256).toInt() * 255 / 256.0 + 0.5), 0, 255);
        l->clipped = row.value("LayerClip").toInt() != 0;
        const int lock = row.value("LayerLock").toInt();
        l->locks = (lock & 1 ? int(Layer::LockAll) : 0) | (lock & 16 ? int(Layer::LockTransparency) : 0);
        static const QHash<int, BlendMode> modes = {{0, BlendMode::Normal}, {1, BlendMode::Darken}, {2, BlendMode::Multiply},
            {3, BlendMode::ColorBurn}, {4, BlendMode::LinearBurn}, {5, BlendMode::Subtract}, {6, BlendMode::DarkerColor},
            {7, BlendMode::Lighten}, {8, BlendMode::Screen}, {9, BlendMode::ColorDodge}, {10, BlendMode::ColorDodge},
            {11, BlendMode::LinearDodge}, {12, BlendMode::LinearDodge}, {13, BlendMode::LighterColor}, {14, BlendMode::Overlay},
            {15, BlendMode::SoftLight}, {16, BlendMode::HardLight}, {17, BlendMode::VividLight}, {18, BlendMode::LinearLight},
            {19, BlendMode::PinLight}, {20, BlendMode::HardMix}, {21, BlendMode::Difference}, {22, BlendMode::Exclusion},
            {23, BlendMode::Hue}, {24, BlendMode::Saturation}, {25, BlendMode::Color}, {26, BlendMode::Luminosity},
            {30, BlendMode::PassThrough}, {36, BlendMode::Divide}};
        l->blend = modes.value(row.value("LayerComposite").toInt(), BlendMode::Normal);
        if (l->blend == BlendMode::PassThrough && !l->isGroup)
            l->blend = BlendMode::Normal;
        if (row.value("LayerUsePaletteColor").toInt()) { // the nearest of our label colors
            static const QColor labels[] = {QColor(255, 0, 0), QColor(255, 128, 0), QColor(255, 255, 0), QColor(128, 255, 64),
                                            QColor(128, 128, 255), QColor(200, 128, 255), QColor(100, 100, 100)};
            const auto c = [&](const char* k) { return int(quint32(row.value(k).toLongLong()) >> 24); };
            const int r = c("LayerPaletteRed"), g = c("LayerPaletteGreen"), b = c("LayerPaletteBlue");
            int best = 1 << 30;
            for (int i = 0; i < 7; ++i) {
                const int far = (labels[i].red() - r) * (labels[i].red() - r) + (labels[i].green() - g) * (labels[i].green() - g) +
                                (labels[i].blue() - b) * (labels[i].blue() - b);
                if (far < best)
                    best = far, l->colorLabel = i + 1;
            }
        }
        Sheet m;
        if (row.value("LayerLayerMaskMipmap").toLongLong() && sheet(row.value("LayerLayerMaskMipmap").toLongLong(), true, m)) {
            l->mask.image = m.image;
            l->mask.offset = move + QPoint(row.value("LayerMaskOffsetX").toInt() + row.value("LayerMaskOffscrOffsetX").toInt(),
                                           row.value("LayerMaskOffsetY").toInt() + row.value("LayerMaskOffscrOffsetY").toInt());
            l->mask.defaultColor = m.filled ? 255 : 0;
            l->mask.enabled = shown & 2;
        }
        effects(row.value("LayerEffectInfo").toByteArray(), l.get());
        return l;
    }

    static void effects(const QByteArray& info, Layer* l)
    {
        const QByteArray name = "EffectEdge";
        QByteArray mark("\0\0\0\x0a", 4);
        for (const char c : name)
            mark.append('\0').append(c);
        const qsizetype at = info.indexOf(mark);
        if (at < 0)
            return;
        const QByteArray rest = info.mid(at + mark.size());
        Reading r(rest);
        const bool on = r.u32() != 0;
        const double thick = r.real();
        const int red = int(r.u32() >> 24), green = int(r.u32() >> 24), blue = int(r.u32() >> 24);
        if (!r.ok || !on || !(thick > 0 && thick < 1000))
            return;
        auto s = std::make_shared<LayerStyle>();
        s->stroke.on = true;
        s->stroke.size = std::max(1, int(thick + 0.5));
        s->stroke.fill.color = QColor(red, green, blue);
        l->style = s;
    }

    void children(Layer* into, qint64 first)
    {
        // Each layer names the one above it.
        for (qint64 id = first; id && layers.contains(id);) {
            if (++steps > 20000)
                return;
            const Row row = layers.take(id); // (taken, so a damaged file can't go round in circles)
            into->addChild(build(row));
            id = row.value("LayerNextIndex").toLongLong();
        }
    }
};

} // namespace

QImage LayeredFiles::previewClipStudio(const QString& path)
{
    Reader r;
    QString error;
    if (!r.open(path, &error))
        return QImage();
    for (const Row& row : r.db->rows("CanvasPreview"))
        if (const QImage img = QImage::fromData(row.value("ImageData").toByteArray()); !img.isNull())
            return img;
    return QImage();
}

Document* LayeredFiles::readClipStudio(const QString& path, QString* error, QObject* parent)
{
    Reader r;
    QString why;
    if (!r.open(path, &why)) {
        if (error)
            *error = why;
        return nullptr;
    }
    const QList<Row> canvases = r.db->rows("Canvas");
    if (canvases.isEmpty()) {
        if (error)
            *error = "This Clip Studio Paint file has no picture in it. (Comic projects are a folder: open one of the .clip pages in it.)";
        return nullptr;
    }
    const Row canvas = canvases.first();
    r.size = QSize(int(canvas.value("CanvasWidth").toDouble()), int(canvas.value("CanvasHeight").toDouble()));
    const double dpi = canvas.value("CanvasResolution").toDouble();
    if (dpi > 1 && dpi < 100000)
        r.dpi = dpi;
    if (!LayerPixels::sane(QRect(QPoint(0, 0), r.size))) {
        if (error)
            *error = "This Clip Studio Paint file is damaged (bad size).";
        return nullptr;
    }
    for (const Row& row : r.db->rows("Layer"))
        r.layers.insert(row.value("MainId").toLongLong(), row);
    for (const Row& row : r.db->rows("Offscreen"))
        r.offscreens.insert(row.value("MainId").toLongLong(), row);
    for (const Row& row : r.db->rows("Mipmap"))
        r.mipmaps.insert(row.value("MainId").toLongLong(), row.value("BaseMipmapInfo").toLongLong());
    for (const Row& row : r.db->rows("MipmapInfo"))
        r.infos.insert(row.value("MainId").toLongLong(), row.value("Offscreen").toLongLong());

    auto doc = std::make_unique<Document>(r.size, parent);
    doc->setDpi(r.dpi);
    r.children(doc->root(), r.layers.value(canvas.value("CanvasRootFolder").toLongLong()).value("LayerFirstChildIndex").toLongLong());
    if (doc->root()->children.empty()) {
        const QImage flat = previewClipStudio(path);
        if (flat.isNull()) {
            if (error)
                *error = "No layers could be read from this Clip Studio Paint file.";
            return nullptr;
        }
        doc->root()->addChild(Layer::createPixelLayer("Preview", flat.convertToFormat(QImage::Format_ARGB32_Premultiplied)));
        r.note("The layers can't be read, so only the preview in the file came in.");
    }
    if (canvases.size() > 1)
        r.note("This file holds several pictures, the first one was opened.");
    doc->setActiveLayer(doc->root()->children.back().get());
    doc->loadWarnings() << r.notes;
    doc->refresh();
    return doc.release();
}
