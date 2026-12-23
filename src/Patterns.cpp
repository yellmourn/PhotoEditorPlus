#include "Patterns.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QPainter>
#include <QPainterPath>
#include <QRandomGenerator>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>

namespace {

QString userDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/patterns";
}

QImage blank(int w, int h, const QColor& c)
{
    QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
    img.fill(c);
    return img;
}

QImage noiseTile(int size, int lo, int hi, quint32 seed, int blurPasses)
{
    QRandomGenerator rng(seed);
    QImage img = blank(size, size, Qt::white);
    std::vector<int> v(size_t(size) * size);
    for (int& x : v)
        x = lo + int(rng.bounded(hi - lo + 1));
    // Wrap-around blur keeps the tile seamless.
    for (int pass = 0; pass < blurPasses; ++pass) {
        std::vector<int> o(v.size());
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x) {
                int s = 0;
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx)
                        s += v[size_t((y + dy + size) % size) * size + (x + dx + size) % size];
                o[size_t(y) * size + x] = s / 9;
            }
        v.swap(o);
    }
    for (int y = 0; y < size; ++y) {
        QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < size; ++x) {
            const int g = std::clamp(v[size_t(y) * size + x], 0, 255);
            line[x] = qRgb(g, g, g);
        }
    }
    return img;
}

std::vector<Pattern> builtIns()
{
    std::vector<Pattern> out;
    {
        QImage img = blank(16, 16, Qt::white);
        QPainter p(&img);
        p.fillRect(0, 0, 8, 8, QColor(204, 204, 204));
        p.fillRect(8, 8, 8, 8, QColor(204, 204, 204));
        out.push_back({"Checkerboard", img});
    }
    {
        QImage img = blank(16, 16, Qt::white);
        QPainter p(&img);
        p.fillRect(0, 0, 16, 6, QColor(60, 60, 60));
        out.push_back({"Stripes", img});
    }
    {
        QImage img = blank(16, 16, Qt::white);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(50, 50, 50), 2));
        p.drawLine(QPointF(-4, 20), QPointF(20, -4));
        p.drawLine(QPointF(-4, 4), QPointF(4, -4));
        p.drawLine(QPointF(12, 20), QPointF(20, 12));
        out.push_back({"Diagonal Lines", img});
    }
    {
        QImage img = blank(20, 20, Qt::white);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(40, 40, 40));
        p.drawEllipse(QPointF(5, 5), 3, 3);
        p.drawEllipse(QPointF(15, 15), 3, 3);
        out.push_back({"Dots", img});
    }
    {
        QImage img = blank(32, 32, Qt::white);
        QPainter p(&img);
        p.setPen(QPen(QColor(120, 120, 120), 1));
        for (int i = 0; i < 32; i += 8) {
            p.drawLine(i, 0, i, 31);
            p.drawLine(0, i, 31, i);
        }
        out.push_back({"Grid", img});
    }
    {
        QImage img = blank(48, 24, QColor(170, 80, 60));
        QPainter p(&img);
        p.setPen(QPen(QColor(220, 215, 205), 2));
        p.drawLine(0, 0, 48, 0);
        p.drawLine(0, 12, 48, 12);
        p.drawLine(0, 0, 0, 12);
        p.drawLine(24, 0, 24, 12);
        p.drawLine(12, 12, 12, 24);
        p.drawLine(36, 12, 36, 24);
        out.push_back({"Bricks", img});
    }
    out.push_back({"Fine Noise", noiseTile(64, 60, 255, 7, 0)});
    out.push_back({"Paper Grain", noiseTile(128, 150, 255, 11, 1)});
    out.push_back({"Canvas", [] {
                       QImage img = noiseTile(64, 170, 255, 3, 1);
                       QPainter p(&img);
                       p.setPen(QPen(QColor(0, 0, 0, 40), 1));
                       for (int i = 0; i < 64; i += 3) {
                           p.drawLine(i, 0, i, 63);
                           p.drawLine(0, i, 63, i);
                       }
                       return img;
                   }()});
    out.push_back({"Clouds", noiseTile(128, 0, 255, 5, 6)});
    out.push_back({"Sand", noiseTile(96, 180, 240, 9, 0)});
    return out;
}

std::vector<Pattern>& library()
{
    static std::vector<Pattern> lib = [] {
        std::vector<Pattern> v = builtIns();
        QDir dir(userDir());
        for (const QString& f : dir.entryList({"*.png"}, QDir::Files, QDir::Name)) {
            QImage img(dir.filePath(f));
            if (!img.isNull())
                v.push_back({img.text("Name").isEmpty() ? QFileInfo(f).completeBaseName() : img.text("Name"),
                             img.convertToFormat(QImage::Format_ARGB32_Premultiplied), false, img.text("PatternId"), f});
        }
        return v;
    }();
    return lib;
}

} // namespace

namespace Patterns {

const std::vector<Pattern>& all() { return library(); }

const Pattern& at(int index)
{
    const auto& lib = library();
    return lib[size_t(std::clamp(index, 0, int(lib.size()) - 1))];
}

int latest()
{
    for (int i = int(library().size()) - 1; i >= 0; --i)
        if (!library()[size_t(i)].builtIn && library()[size_t(i)].id.isEmpty())
            return i;
    return -1;
}

int add(const QString& name, const QImage& image, const QString& id)
{
    const int have = id.isEmpty() ? -1 : find(id, {});
    if (have >= 0)
        return have;
    QDir().mkpath(userDir());
    QString base = name.isEmpty() ? QStringLiteral("Pattern") : name.left(80);
    base.replace(QRegularExpression(R"([\\/:*?"<>|\x00-\x1f])"), "_");
    QString file = base + ".png";
    for (int i = 2; QFile::exists(userDir() + "/" + file); ++i)
        file = base + QString(" %1.png").arg(i);
    const QString shown = QFileInfo(file).completeBaseName();
    QImage out = image;
    if (!id.isEmpty()) {
        out.setText("PatternId", id);
        out.setText("Name", name);
    }
    out.save(userDir() + "/" + file);
    library().push_back({id.isEmpty() ? shown : name, image.convertToFormat(QImage::Format_ARGB32_Premultiplied), false, id, file});
    return int(library().size()) - 1;
}

int find(const QString& id, const QString& name)
{
    const auto& lib = library();
    if (!id.isEmpty())
        for (size_t i = 0; i < lib.size(); ++i)
            if (lib[i].id == id)
                return int(i);
    if (!name.isEmpty())
        for (size_t i = 0; i < lib.size(); ++i)
            if (lib[i].name == name)
                return int(i);
    return -1;
}

void remove(int index)
{
    auto& lib = library();
    if (index < 0 || index >= int(lib.size()) || lib[size_t(index)].builtIn)
        return;
    QFile::remove(userDir() + "/" + lib[size_t(index)].file);
    lib.erase(lib.begin() + index);
}

QImage thumbnail(int index, int size)
{
    const QImage& src = at(index).image;
    QImage t(size, size, QImage::Format_ARGB32_Premultiplied);
    QPainter p(&t);
    p.fillRect(t.rect(), QBrush(src.width() > size * 2 ? src.scaled(size, size, Qt::KeepAspectRatioByExpanding,
                                                                     Qt::SmoothTransformation)
                                                       : src));
    return t;
}

float grayAt(int index, double x, double y, double scale)
{
    const QImage& img = at(index).image;
    const double s = std::max(0.01, scale);
    int px = int(std::floor(x / s)) % img.width();
    int py = int(std::floor(y / s)) % img.height();
    if (px < 0) px += img.width();
    if (py < 0) py += img.height();
    return qGray(img.pixel(px, py)) / 255.f;
}

} // namespace Patterns
