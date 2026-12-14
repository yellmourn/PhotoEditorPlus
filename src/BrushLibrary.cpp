#include "BrushLibrary.h"

#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QRandomGenerator>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>

namespace {

QString userDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/brushes";
}

QImage grayCanvas(int size)
{
    QImage img(size, size, QImage::Format_Grayscale8);
    img.fill(0);
    return img;
}

// A few sampled tips drawn by the app so there's more than round brushes out of the box.
QImage chalkTip()
{
    QImage img = grayCanvas(64);
    QRandomGenerator rng(17);
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) {
            const double d = std::hypot(x - 31.5, y - 31.5) / 31.0;
            if (d < 1.0 && rng.bounded(100) < int(85 * (1 - d * d)))
                img.scanLine(y)[x] = uchar(150 + rng.bounded(105));
        }
    return img;
}

QImage spatterTip()
{
    QImage img = grayCanvas(64);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    QRandomGenerator rng(5);
    for (int i = 0; i < 40; ++i) {
        const double a = rng.generateDouble() * 6.283, r = std::sqrt(rng.generateDouble()) * 28;
        const double s = 1 + rng.generateDouble() * 4 * (1 - r / 30);
        p.setBrush(QColor(255, 255, 255));
        p.drawEllipse(QPointF(32 + std::cos(a) * r, 32 + std::sin(a) * r), s, s);
    }
    return img;
}

QImage grassTip()
{
    QImage img = grayCanvas(64);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    QRandomGenerator rng(9);
    for (int i = 0; i < 9; ++i) {
        const double x = 10 + rng.generateDouble() * 44;
        QPainterPath path;
        path.moveTo(x - 2, 63);
        path.quadTo(x + (rng.generateDouble() - 0.5) * 20, 30, x + (rng.generateDouble() - 0.5) * 24, 4 + rng.generateDouble() * 16);
        path.quadTo(x + 1, 40, x + 2, 63);
        p.fillPath(path, Qt::white);
    }
    return img;
}

QImage starTip()
{
    QImage img = grayCanvas(64);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    QPolygonF poly;
    for (int i = 0; i < 10; ++i) {
        const double r = i % 2 ? 12 : 30, a = -1.5708 + i * 3.14159 / 5;
        poly << QPointF(32 + std::cos(a) * r, 32 + std::sin(a) * r);
    }
    p.setPen(Qt::NoPen);
    p.setBrush(Qt::white);
    p.drawPolygon(poly);
    return img;
}

QImage dryTip()
{
    QImage img = grayCanvas(64);
    QRandomGenerator rng(23);
    // Bristle streaks across an ellipse.
    for (int k = 0; k < 26; ++k) {
        const int y = 8 + int(rng.bounded(48));
        const int v = 160 + int(rng.bounded(95));
        for (int x = 2; x < 62; ++x) {
            const double e = std::pow((x - 32) / 30.0, 2) + std::pow((y - 32) / 26.0, 2);
            if (e < 1)
                img.scanLine(y)[x] = uchar(v * (1 - e * 0.5));
        }
    }
    return img;
}

std::vector<BrushPreset> builtIns()
{
    std::vector<BrushPreset> v;
    for (int s : {1, 3, 5, 9, 13, 19})
        v.push_back({QString("Hard Round %1").arg(s), {}, s, 100});
    for (int s : {5, 9, 13, 17, 21, 27, 35, 45, 65, 100, 200, 300})
        v.push_back({QString("Soft Round %1").arg(s), {}, s, 0});
    v.push_back({"Airbrush Soft", {}, 60, 0, 0, 100, 10});
    v.push_back({"Calligraphy Flat", {}, 20, 100, 45, 25, 10});
    v.push_back({"Chalk", chalkTip(), 40, 100, 0, 100, 25});
    v.push_back({"Spatter", spatterTip(), 50, 100, 0, 100, 30});
    v.push_back({"Grass", grassTip(), 60, 100, 0, 100, 40});
    v.push_back({"Star", starTip(), 40, 100, 0, 100, 60});
    v.push_back({"Dry Brush", dryTip(), 45, 100, 0, 100, 15});
    return v;
}

// ---- .abr reading

struct Reader {
    QDataStream& in;
    qint16 s16() { qint16 v = 0; in >> v; return v; }
    qint32 s32() { qint32 v = 0; in >> v; return v; }
    quint8 u8() { quint8 v = 0; in >> v; return v; }
};

bool readSampleData(Reader& r, QIODevice& dev, int width, int height, int depth, bool rle, QImage* out)
{
    if (width <= 0 || height <= 0 || width > 8000 || height > 8000)
        return false;
    const int bytes = std::max(1, depth / 8);
    const int rowBytes = width * bytes;
    QByteArray data(rowBytes * height, 0);
    if (!rle) {
        if (dev.read(data.data(), data.size()) != data.size())
            return false;
    } else {
        std::vector<qint16> lens(static_cast<size_t>(height));
        for (int i = 0; i < height; ++i)
            lens[size_t(i)] = r.s16();
        char* p = data.data();
        char* end = p + data.size();
        for (int i = 0; i < height; ++i) {
            int j = 0;
            while (j < quint16(lens[size_t(i)])) {
                int n = qint8(r.u8());
                ++j;
                if (n < 0) {
                    if (n == -128)
                        continue;
                    n = -n + 1;
                    const char ch = char(r.u8());
                    ++j;
                    for (int c = 0; c < n && p < end; ++c)
                        *p++ = ch;
                } else {
                    for (int c = 0; c < n + 1; ++c, ++j) {
                        const char ch = char(r.u8());
                        if (p < end)
                            *p++ = ch;
                    }
                }
            }
        }
    }
    QImage img(width, height, QImage::Format_Grayscale8);
    for (int y = 0; y < height; ++y) {
        uchar* o = img.scanLine(y);
        const uchar* s = reinterpret_cast<const uchar*>(data.constData()) + size_t(y) * rowBytes;
        for (int x = 0; x < width; ++x)
            o[x] = s[x * bytes]; // high byte for 16-bit tips
    }
    *out = img;
    return true;
}

} // namespace

BrushLibrary* BrushLibrary::instance()
{
    static BrushLibrary* lib = new BrushLibrary;
    return lib;
}

BrushLibrary::BrushLibrary()
{
    m_presets = builtIns();
    QFile f(userDir() + "/brushes.json");
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonArray arr = QJsonDocument::fromJson(f.readAll()).array();
    for (const auto& v : arr) {
        const QJsonObject o = v.toObject();
        BrushPreset p;
        p.name = o["name"].toString();
        p.size = o["size"].toInt(30);
        p.hardness = o["hardness"].toInt(100);
        p.angle = o["angle"].toInt();
        p.roundness = o["roundness"].toInt(100);
        p.spacing = o["spacing"].toInt(25);
        p.builtIn = false;
        const QString tip = o["tip"].toString();
        if (!tip.isEmpty())
            p.tip = QImage(userDir() + "/" + tip).convertToFormat(QImage::Format_Grayscale8);
        m_presets.push_back(p);
    }
}

void BrushLibrary::saveUser()
{
    QDir().mkpath(userDir());
    QJsonArray arr;
    int n = 0;
    for (const BrushPreset& p : m_presets) {
        if (p.builtIn)
            continue;
        QJsonObject o;
        o["name"] = p.name;
        o["size"] = p.size;
        o["hardness"] = p.hardness;
        o["angle"] = p.angle;
        o["roundness"] = p.roundness;
        o["spacing"] = p.spacing;
        if (!p.tip.isNull()) {
            const QString file = QString("tip%1.png").arg(n++);
            p.tip.save(userDir() + "/" + file);
            o["tip"] = file;
        }
        arr.append(o);
    }
    QFile f(userDir() + "/brushes.json");
    if (f.open(QIODevice::WriteOnly))
        f.write(QJsonDocument(arr).toJson());
    emit changed();
}

int BrushLibrary::add(const BrushPreset& p)
{
    BrushPreset c = p;
    c.builtIn = false;
    m_presets.push_back(c);
    saveUser();
    return int(m_presets.size()) - 1;
}

void BrushLibrary::remove(int index)
{
    if (index < 0 || index >= int(m_presets.size()) || m_presets[size_t(index)].builtIn)
        return;
    m_presets.erase(m_presets.begin() + index);
    saveUser();
}

void BrushLibrary::rename(int index, const QString& name)
{
    if (index < 0 || index >= int(m_presets.size()) || m_presets[size_t(index)].builtIn)
        return;
    m_presets[size_t(index)].name = name;
    saveUser();
}

int BrushLibrary::importAbr(const QString& path, QString* error)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = f.errorString();
        return 0;
    }
    QDataStream in(&f);
    in.setByteOrder(QDataStream::BigEndian);
    Reader r{in};
    const int version = r.s16();
    const QString base = QFileInfo(path).completeBaseName();
    std::vector<BrushPreset> found;
    auto addTip = [&](const QImage& tip, int spacing) {
        BrushPreset p;
        p.name = QString("%1 %2").arg(base).arg(found.size() + 1);
        p.tip = tip;
        p.size = std::max(tip.width(), tip.height());
        p.spacing = spacing > 0 ? std::clamp(spacing, 1, 1000) : 25;
        found.push_back(p);
    };

    if (version == 1 || version == 2) {
        const int count = r.s16();
        for (int i = 0; i < count && !in.atEnd(); ++i) {
            const int type = r.s16();
            const qint32 size = r.s32();
            const qint64 next = f.pos() + size;
            if (type == 2) {
                r.s32(); // misc
                const int spacing = r.s16();
                if (version == 2) {
                    const qint32 len = r.s32();
                    f.seek(f.pos() + qint64(len) * 2);
                }
                r.u8(); // anti-aliasing
                for (int k = 0; k < 4; ++k)
                    r.s16();
                const qint32 top = r.s32(), left = r.s32(), bottom = r.s32(), right = r.s32();
                const int depth = r.s16();
                const bool rle = r.u8() != 0;
                QImage tip;
                if (readSampleData(r, f, right - left, bottom - top, depth, rle, &tip))
                    addTip(tip, spacing);
            }
            f.seek(next);
        }
    } else if (version >= 6) {
        const int sub = r.s16();
        // Find the "samp" section.
        while (!in.atEnd()) {
            char sig[4], key[4];
            if (in.readRawData(sig, 4) != 4 || in.readRawData(key, 4) != 4)
                break;
            const quint32 len = quint32(r.s32());
            if (QByteArray(sig, 4) != "8BIM")
                break;
            const qint64 sectionEnd = f.pos() + len;
            if (QByteArray(key, 4) != "samp") {
                f.seek(sectionEnd);
                continue;
            }
            while (f.pos() < sectionEnd - 4) {
                const qint32 brushLen = r.s32();
                qint64 padded = brushLen;
                while (padded % 4)
                    ++padded;
                const qint64 next = f.pos() + padded;
                // Skip the brush's id and some unused values.
                f.seek(f.pos() + (sub == 1 ? 47 : 301));
                const qint32 top = r.s32(), left = r.s32(), bottom = r.s32(), right = r.s32();
                const int depth = r.s16();
                const bool rle = r.u8() != 0;
                QImage tip;
                if (readSampleData(r, f, right - left, bottom - top, depth, rle, &tip))
                    addTip(tip, 25);
                f.seek(next);
            }
            break;
        }
    } else {
        if (error) *error = QString("Unsupported brush file version (%1).").arg(version);
        return 0;
    }
    if (found.empty()) {
        if (error) *error = "No sampled brushes were found in this file. Brushes made only from settings can't be imported yet.";
        return 0;
    }
    for (BrushPreset& p : found) {
        p.builtIn = false;
        m_presets.push_back(p);
    }
    saveUser();
    return int(found.size());
}

QImage BrushLibrary::thumbnail(const BrushPreset& p, int size)
{
    QImage img(size, size, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter g(&img);
    g.setRenderHint(QPainter::Antialiasing);
    g.setRenderHint(QPainter::SmoothPixmapTransform);
    if (p.tip.isNull()) {
        const double r = std::clamp(p.size / 2.0, 1.5, size / 2.0 - 2);
        QRadialGradient grad(QPointF(size / 2.0, size / 2.0), r);
        grad.setColorAt(0, QColor(230, 230, 230));
        grad.setColorAt(std::clamp(p.hardness / 100.0, 0.0, 0.99), QColor(230, 230, 230));
        grad.setColorAt(1, QColor(230, 230, 230, 0));
        g.translate(size / 2.0, size / 2.0);
        g.rotate(-p.angle);
        g.scale(1, p.roundness / 100.0);
        g.translate(-size / 2.0, -size / 2.0);
        g.setPen(Qt::NoPen);
        g.setBrush(grad);
        g.drawEllipse(QPointF(size / 2.0, size / 2.0), r, r);
    } else {
        const QImage scaled = p.tip.scaled(size - 4, size - 4, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QImage a(scaled.size(), QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < scaled.height(); ++y) {
            const uchar* s = scaled.constScanLine(y);
            QRgb* o = reinterpret_cast<QRgb*>(a.scanLine(y));
            for (int x = 0; x < scaled.width(); ++x) {
                const int v = s[x] * 230 / 255;
                o[x] = qRgba(v, v, v, s[x]);
            }
        }
        g.drawImage((size - a.width()) / 2, (size - a.height()) / 2, a);
    }
    return img;
}
