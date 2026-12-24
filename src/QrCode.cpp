#include "QrCode.h"

#include <QPainter>
#include <QPainterPath>
#include <QStringList>

#include <algorithm>
#include <array>
#include <cmath>

namespace Qr {
namespace {

// Error correction bytes per block and number of blocks, by safety and version (tables of the standard).
constexpr int kEcc[4][41] = {
    {0, 7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28, 28, 28, 30, 30, 26, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
    {0, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26, 26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28},
    {0, 13, 22, 18, 26, 18, 24, 18, 22, 20, 24, 28, 26, 24, 20, 30, 24, 28, 28, 26, 30, 28, 30, 30, 30, 30, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},
    {0, 17, 28, 22, 16, 22, 28, 26, 26, 24, 28, 24, 28, 22, 24, 24, 30, 28, 28, 26, 28, 30, 24, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30}};
constexpr int kBlocks[4][41] = {
    {0, 1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4, 6, 6, 6, 6, 7, 8, 8, 9, 9, 10, 12, 12, 12, 13, 14, 15, 16, 17, 18, 19, 19, 20, 21, 22, 24, 25},
    {0, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14, 16, 17, 17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49},
    {0, 1, 1, 2, 2, 4, 4, 6, 6, 8, 8, 8, 10, 12, 16, 12, 17, 16, 18, 21, 20, 23, 23, 25, 27, 29, 34, 34, 35, 38, 40, 43, 45, 48, 51, 53, 56, 59, 62, 65, 68},
    {0, 1, 1, 2, 4, 4, 4, 5, 6, 8, 8, 11, 11, 16, 16, 18, 16, 19, 21, 25, 25, 25, 34, 30, 32, 35, 37, 40, 42, 45, 48, 51, 54, 57, 60, 63, 66, 70, 74, 77, 81}};

int rawModules(int v)
{
    int n = (16 * v + 128) * v + 64;
    if (v >= 2) {
        const int a = v / 7 + 2;
        n -= (25 * a - 10) * a - 55;
        if (v >= 7)
            n -= 36;
    }
    return n;
}
int dataBytes(int v, int s) { return rawModules(v) / 8 - kEcc[s][v] * kBlocks[s][v]; }

std::vector<int> alignment(int v)
{
    if (v == 1)
        return {};
    const int n = v / 7 + 2, size = v * 4 + 17;
    const int step = v == 32 ? 26 : (v * 4 + n * 2 + 1) / (n * 2 - 2) * 2;
    std::vector<int> out(size_t(n), 6);
    for (int i = n - 1, p = size - 7; i >= 1; --i, p -= step)
        out[size_t(i)] = p;
    return out;
}

uchar times(int a, int b) // in the field GF(256) of QR codes
{
    int z = 0;
    for (int i = 7; i >= 0; --i) {
        z = (z << 1) ^ ((z >> 7) * 0x11D);
        z ^= ((b >> i) & 1) * a;
    }
    return uchar(z);
}

std::vector<uchar> divisor(int degree)
{
    std::vector<uchar> r(size_t(degree), 0);
    r.back() = 1;
    int root = 1;
    for (int i = 0; i < degree; ++i) {
        for (int j = 0; j < degree; ++j) {
            r[size_t(j)] = times(r[size_t(j)], root);
            if (j + 1 < degree)
                r[size_t(j)] ^= r[size_t(j) + 1];
        }
        root = times(root, 2);
    }
    return r;
}

std::vector<uchar> remainder(const std::vector<uchar>& data, const std::vector<uchar>& div)
{
    std::vector<uchar> r(div.size(), 0);
    for (uchar b : data) {
        const uchar f = b ^ r.front();
        r.erase(r.begin());
        r.push_back(0);
        for (size_t i = 0; i < r.size(); ++i)
            r[i] ^= times(div[i], f);
    }
    return r;
}

class Maker
{
public:
    Maker(int v, int s) : version(v), safety(s), n(v * 4 + 17), dark(size_t(n) * size_t(n), false), fixed(size_t(n) * size_t(n), false) {}
    void run(const std::vector<uchar>& words)
    {
        patterns();
        place(words);
        int best = 0, least = INT_MAX;
        for (int m = 0; m < 8; ++m) {
            mask(m);
            format(m);
            const int p = penalty();
            if (p < least) {
                least = p;
                best = m;
            }
            mask(m); // off again
        }
        mask(best);
        format(best);
    }
    int version, safety, n;
    std::vector<bool> dark, fixed;

private:
    bool get(int x, int y) const { return dark[size_t(y) * size_t(n) + size_t(x)]; }
    void put(int x, int y, bool on)
    {
        dark[size_t(y) * size_t(n) + size_t(x)] = on;
        fixed[size_t(y) * size_t(n) + size_t(x)] = true;
    }
    void patterns()
    {
        for (int i = 0; i < n; ++i) {
            put(6, i, i % 2 == 0);
            put(i, 6, i % 2 == 0);
        }
        for (const auto& [cx, cy] : {std::pair{3, 3}, {n - 4, 3}, {3, n - 4}})
            for (int dy = -4; dy <= 4; ++dy)
                for (int dx = -4; dx <= 4; ++dx) {
                    const int d = std::max(std::abs(dx), std::abs(dy)), x = cx + dx, y = cy + dy;
                    if (x >= 0 && y >= 0 && x < n && y < n)
                        put(x, y, d != 2 && d != 4);
                }
        const std::vector<int> a = alignment(version);
        const size_t k = a.size();
        for (size_t i = 0; i < k; ++i)
            for (size_t j = 0; j < k; ++j) {
                if ((i == 0 && j == 0) || (i == 0 && j == k - 1) || (i == k - 1 && j == 0))
                    continue;
                for (int dy = -2; dy <= 2; ++dy)
                    for (int dx = -2; dx <= 2; ++dx)
                        put(a[i] + dx, a[j] + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
            }
        format(0);
        if (version >= 7) {
            int rem = version;
            for (int i = 0; i < 12; ++i)
                rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
            const int bits = version << 12 | rem;
            for (int i = 0; i < 18; ++i) {
                const bool on = (bits >> i) & 1;
                put(n - 11 + i % 3, i / 3, on);
                put(i / 3, n - 11 + i % 3, on);
            }
        }
    }
    void format(int m)
    {
        constexpr int code[4] = {1, 0, 3, 2};
        const int data = code[safety] << 3 | m;
        int rem = data;
        for (int i = 0; i < 10; ++i)
            rem = (rem << 1) ^ ((rem >> 9) * 0x537);
        const int bits = (data << 10 | rem) ^ 0x5412;
        auto bit = [bits](int i) { return ((bits >> i) & 1) != 0; };
        for (int i = 0; i <= 5; ++i)
            put(8, i, bit(i));
        put(8, 7, bit(6));
        put(8, 8, bit(7));
        put(7, 8, bit(8));
        for (int i = 9; i < 15; ++i)
            put(14 - i, 8, bit(i));
        for (int i = 0; i < 8; ++i)
            put(n - 1 - i, 8, bit(i));
        for (int i = 8; i < 15; ++i)
            put(8, n - 15 + i, bit(i));
        put(8, n - 8, true);
    }
    void place(const std::vector<uchar>& words)
    {
        size_t i = 0;
        for (int right = n - 1; right >= 1; right -= 2) {
            if (right == 6)
                right = 5;
            for (int v = 0; v < n; ++v)
                for (int j = 0; j < 2; ++j) {
                    const int x = right - j;
                    const int y = ((right + 1) & 2) == 0 ? n - 1 - v : v;
                    if (!fixed[size_t(y) * size_t(n) + size_t(x)] && i < words.size() * 8) {
                        dark[size_t(y) * size_t(n) + size_t(x)] = (words[i >> 3] >> (7 - int(i & 7))) & 1;
                        ++i;
                    }
                }
        }
    }
    void mask(int m)
    {
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                if (fixed[size_t(y) * size_t(n) + size_t(x)])
                    continue;
                bool f = false;
                switch (m) {
                case 0: f = (x + y) % 2 == 0; break;
                case 1: f = y % 2 == 0; break;
                case 2: f = x % 3 == 0; break;
                case 3: f = (x + y) % 3 == 0; break;
                case 4: f = (x / 3 + y / 2) % 2 == 0; break;
                case 5: f = x * y % 2 + x * y % 3 == 0; break;
                case 6: f = (x * y % 2 + x * y % 3) % 2 == 0; break;
                default: f = ((x + y) % 2 + x * y % 3) % 2 == 0; break;
                }
                if (f)
                    dark[size_t(y) * size_t(n) + size_t(x)] = !dark[size_t(y) * size_t(n) + size_t(x)];
            }
    }
    int penalty() const
    {
        int sum = 0, count = 0;
        for (int pass = 0; pass < 2; ++pass)
            for (int a = 0; a < n; ++a) {
                int run = 0;
                bool last = false;
                unsigned bits = 0;
                for (int b = 0; b < n; ++b) {
                    const bool v = pass ? get(a, b) : get(b, a);
                    run = b && v == last ? run + 1 : 1;
                    last = v;
                    if (run == 5)
                        sum += 3;
                    else if (run > 5)
                        ++sum;
                    bits = ((bits << 1) | unsigned(v)) & 0x7FF;
                    if (b >= 10 && (bits == 0x5D0 || bits == 0x05D)) // looks like a corner square
                        sum += 40;
                    count += pass == 0 && v;
                }
            }
        for (int y = 0; y + 1 < n; ++y)
            for (int x = 0; x + 1 < n; ++x)
                if (get(x, y) == get(x + 1, y) && get(x, y) == get(x, y + 1) && get(x, y) == get(x + 1, y + 1))
                    sum += 3;
        return sum + int(std::abs(count * 20.0 / (n * n) - 10)) * 10;
    }
};

QString quoted(QString s) // Wi-Fi and contact fields: these characters have a meaning
{
    QString out;
    for (const QChar c : s) {
        if (QString("\\;,:\"").contains(c))
            out += '\\';
        out += c;
    }
    return out;
}

} // namespace

Code encode(const QByteArray& text, int safety)
{
    safety = std::clamp(safety, 0, 3);
    int v = 1;
    auto bitsFor = [&](int version) { return 4 + (version < 10 ? 8 : 16) + int(text.size()) * 8; };
    while (v <= 40 && bitsFor(v) > dataBytes(v, safety) * 8)
        ++v;
    if (v > 40)
        return {};
    // A safer code of the same size costs nothing.
    while (safety < 3 && bitsFor(v) <= dataBytes(v, safety + 1) * 8)
        ++safety;
    std::vector<bool> bits;
    auto add = [&](unsigned value, int n) {
        for (int i = n - 1; i >= 0; --i)
            bits.push_back((value >> i) & 1);
    };
    add(4, 4); // bytes (UTF-8, which every reader understands)
    add(unsigned(text.size()), v < 10 ? 8 : 16);
    for (char c : text)
        add(uchar(c), 8);
    const size_t room = size_t(dataBytes(v, safety)) * 8;
    add(0, int(std::min<size_t>(4, room - bits.size())));
    add(0, int((8 - bits.size() % 8) % 8));
    for (unsigned pad = 0xEC; bits.size() < room; pad ^= 0xEC ^ 0x11)
        add(pad, 8);
    std::vector<uchar> data(bits.size() / 8, 0);
    for (size_t i = 0; i < bits.size(); ++i)
        data[i >> 3] = uchar(data[i >> 3] | (bits[i] ? 1 << (7 - (i & 7)) : 0));

    // In blocks, each with its own correction bytes, then woven together.
    const int blocks = kBlocks[safety][v], ecc = kEcc[safety][v], raw = rawModules(v) / 8;
    const int shorter = blocks - raw % blocks, len = raw / blocks;
    const std::vector<uchar> div = divisor(ecc);
    std::vector<std::vector<uchar>> parts;
    size_t at = 0;
    for (int i = 0; i < blocks; ++i) {
        const int n = len - ecc + (i < shorter ? 0 : 1);
        std::vector<uchar> d(data.begin() + qsizetype(at), data.begin() + qsizetype(at) + n);
        at += size_t(n);
        const std::vector<uchar> e = remainder(d, div);
        if (i < shorter)
            d.push_back(0);
        d.insert(d.end(), e.begin(), e.end());
        parts.push_back(std::move(d));
    }
    std::vector<uchar> words;
    for (size_t i = 0; i < parts[0].size(); ++i)
        for (int j = 0; j < blocks; ++j)
            if (int(i) != len - ecc || j >= shorter)
                words.push_back(parts[size_t(j)][i]);
    Maker m(v, safety);
    m.run(words);
    return {m.n, m.dark};
}

QByteArray content(const QJsonObject& f)
{
    auto s = [&](const char* k) { return f.value(QLatin1String(k)).toString().trimmed(); };
    switch (f.value("kind").toInt()) {
    case 1: {
        const QString pass = f.value("password").toString();
        return QString("WIFI:T:%1;S:%2;%3%4;").arg(pass.isEmpty() ? "nopass" : "WPA", quoted(s("network")), pass.isEmpty() ? QString() : "P:" + quoted(pass) + ";",
                                                   f.value("hidden").toBool() ? "H:true;" : "").toUtf8();
    }
    case 2: {
        QStringList l{"BEGIN:VCARD", "VERSION:3.0"};
        const QString name = s("name");
        const qsizetype cut = name.lastIndexOf(' ');
        l << "N:" + (cut > 0 ? quoted(name.mid(cut + 1)) + ";" + quoted(name.left(cut)) : quoted(name)) + ";;;" << "FN:" + quoted(name);
        if (!s("company").isEmpty())
            l << "ORG:" + quoted(s("company"));
        if (!s("phone").isEmpty())
            l << "TEL:" + s("phone");
        if (!s("email").isEmpty())
            l << "EMAIL:" + s("email");
        if (!s("web").isEmpty())
            l << "URL:" + s("web");
        return (l << "END:VCARD").join("\r\n").toUtf8();
    }
    case 3: {
        QString t = "mailto:" + s("email");
        QStringList more;
        if (!s("subject").isEmpty())
            more << "subject=" + QString::fromLatin1(s("subject").toUtf8().toPercentEncoding());
        if (!s("message").isEmpty())
            more << "body=" + QString::fromLatin1(s("message").toUtf8().toPercentEncoding());
        return (t + (more.isEmpty() ? QString() : "?" + more.join('&'))).toUtf8();
    }
    case 4: return ("tel:" + s("phone").remove(' ')).toUtf8();
    case 5: return ("SMSTO:" + s("phone").remove(' ') + ":" + s("message")).toUtf8();
    default: break;
    }
    return s("text").toUtf8();
}

QImage draw(const Code& c, const QJsonObject& o, int px)
{
    if (!c.size || px < 8)
        return {};
    const int border = std::clamp(o.value("border").toInt(4), 0, 20);
    const double u = double(px) / (c.size + 2 * border);
    QImage img(px, px, QImage::Format_ARGB32_Premultiplied);
    const QColor light(o.value("light").toString("#ffffff")), ink(o.value("dark").toString("#000000"));
    img.fill(o.value("clear").toBool() ? QColor(Qt::transparent) : light);
    const int style = o.value("style").toInt();
    QPainter p(&img);
    p.setPen(Qt::NoPen);
    p.setBrush(ink);
    p.setRenderHint(QPainter::Antialiasing, style != 0);
    const QImage logo = QImage::fromData(QByteArray::fromBase64(o.value("logo").toString().toLatin1()));
    // The logo covers less than what the correction can restore.
    const int hole = logo.isNull() ? 0 : std::max(3, int(c.size * 0.24)) | 1;
    const int h0 = (c.size - hole) / 2, h1 = h0 + hole;
    auto corner = [&](int x, int y) { return (x < 7 && y < 7) || (x >= c.size - 7 && y < 7) || (x < 7 && y >= c.size - 7); };
    auto edge = [&](int i) { return (border + i) * u; };
    for (int y = 0; y < c.size; ++y)
        for (int x = 0; x < c.size; ++x) {
            if (!c.at(x, y) || (hole && x >= h0 && x < h1 && y >= h0 && y < h1))
                continue;
            if (style == 0) { // whole pixels, so neighbors touch without a seam
                const int l = int(std::lround(edge(x))), t = int(std::lround(edge(y)));
                p.drawRect(l, t, int(std::lround(edge(x + 1))) - l, int(std::lround(edge(y + 1))) - t);
            } else if (corner(x, y)) {
                continue;
            } else if (style == 1) {
                p.drawEllipse(QPointF(edge(x) + u / 2, edge(y) + u / 2), u * 0.44, u * 0.44);
            } else { // rounded where it ends, joined to its neighbors
                const QRectF r(edge(x), edge(y), u, u);
                QPainterPath s;
                s.addRoundedRect(r, u * 0.5, u * 0.5);
                p.drawPath(s);
                const double e = u * 0.02;
                if (c.at(x + 1, y))
                    p.drawRect(QRectF(r.center().x(), r.top(), u, u).adjusted(0, 0, e, 0));
                if (c.at(x, y + 1))
                    p.drawRect(QRectF(r.left(), r.center().y(), u, u).adjusted(0, 0, 0, e));
            }
        }
    if (style != 0)
        for (const auto& [x, y] : {std::pair{0, 0}, {c.size - 7, 0}, {0, c.size - 7}}) {
            const QRectF r(edge(x), edge(y), 7 * u, 7 * u);
            QPainterPath ring;
            ring.addRoundedRect(r, u * 2, u * 2);
            ring.addRoundedRect(r.adjusted(u, u, -u, -u), u * 1.3, u * 1.3);
            p.drawPath(ring);
            p.drawRoundedRect(r.adjusted(2 * u, 2 * u, -2 * u, -2 * u), style == 1 ? u * 1.5 : u, style == 1 ? u * 1.5 : u);
        }
    if (hole) {
        const QRectF room(edge(h0) + u * 0.5, edge(h0) + u * 0.5, (hole - 1) * u, (hole - 1) * u);
        const QSizeF s = QSizeF(logo.size()).scaled(room.size(), Qt::KeepAspectRatio);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(QRectF(room.center() - QPointF(s.width() / 2, s.height() / 2), s), logo.scaled(s.toSize().expandedTo(QSize(1, 1)), Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    }
    return img;
}

} // namespace Qr
