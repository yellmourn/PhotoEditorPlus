#include "Lessons.h"

#include "Audio.h"
#include "Document.h"
#include "PhotoLibrary.h"
#include "SafeFile.h"
#include "minecraft/AddonFiles.h"
#include "model/ModelDoc.h"
#include "model/ModelImport.h"
#include "model/ModelUnwrap.h"
#include "Tools.h"
#include "VectorPath.h"

#include <QBuffer>
#include <QDir>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPath>
#include <QRandomGenerator>
#include <QSettings>

#include <cmath>

namespace {

QList<LessonStep> stepsOf(const QJsonArray& a)
{
    QList<LessonStep> out;
    for (const QJsonValue& v : a) {
        const QJsonArray s = v.toArray();
        out << LessonStep{s[0].toString(), s[1].toString(), s[2].toString()};
    }
    return out;
}

struct Data {
    QList<Lesson> lessons, tools;

    Data()
    {
        QFile f(":/lessons/lessons.json");
        if (!f.open(QIODevice::ReadOnly))
            return;
        const QJsonObject all = QJsonDocument::fromJson(f.readAll()).object();
        for (const QJsonValue& v : all["lessons"].toArray()) {
            const QJsonObject o = v.toObject();
            lessons << Lesson{o["id"].toString(), o["title"].toString(), o["about"].toString(), o["picture"].toString(),
                              {}, o["minutes"].toInt(), stepsOf(o["steps"].toArray()), o["group"].toString(), o["files"].toString()};
        }
        const QJsonObject byName = all["tools"].toObject();
        auto add = [&](const QString& name) {
            const QJsonObject o = byName[name].toObject();
            if (o.isEmpty())
                return;
            Lesson l{"tool:" + name, name, o["about"].toString(), o["picture"].toString(), name, 1, stepsOf(o["steps"].toArray()), {}, {}};
            const QString start = o["start"].toString();
            if (start.isEmpty())
                l.steps.prepend({"Pick the {tool:" + name + "} in the tool bar{key:" + name + "}.", "tool:" + name, "tool:" + name});
            else
                l.steps.prepend({"Choose {menu:" + start + "}.", "menu:" + start, "viewtool:" + name});
            tools << l;
        };
        for (const ToolGroup& g : defaultToolGroups())
            for (const ToolVariant& v : g.items)
                add(v.name);
        for (const char* n : {"Free Transform", "Puppet Warp", "Cage Warp", "Relight"})
            add(n);
    }
};

const Data& data()
{
    static const Data d;
    return d;
}

// ------------------------------------------------------------------ practice pictures

constexpr int kW = 1200, kH = 800;

QImage canvas(const QColor& c)
{
    QImage img(kW, kH, QImage::Format_ARGB32_Premultiplied);
    img.fill(c);
    return img;
}

void cloud(QPainter& p, QPointF at, double s)
{
    QPainterPath c;
    c.setFillRule(Qt::WindingFill);
    c.addEllipse(at, 70 * s, 26 * s);
    c.addEllipse(at + QPointF(-30, -20) * s, 34 * s, 30 * s);
    c.addEllipse(at + QPointF(18, -28) * s, 42 * s, 38 * s);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(255, 255, 255, 235));
    p.drawPath(c.simplified());
}

void balloon(QPainter& p, QPointF at, double r, bool cool = false)
{
    p.setPen(QPen(QColor(90, 60, 40), 3));
    p.drawLine(at + QPointF(-r * 0.45, r * 0.85), at + QPointF(-r * 0.2, r * 1.5));
    p.drawLine(at + QPointF(r * 0.45, r * 0.85), at + QPointF(r * 0.2, r * 1.5));
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(120, 78, 44));
    p.drawRoundedRect(QRectF(at.x() - r * 0.25, at.y() + r * 1.48, r * 0.5, r * 0.34), 5, 5);
    QPainterPath b(at + QPointF(0, r * 1.1));
    b.cubicTo(at + QPointF(-r * 0.5, r * 0.85), at + QPointF(-r, r * 0.45), at + QPointF(-r, -r * 0.05));
    b.cubicTo(at + QPointF(-r, -r * 0.65), at + QPointF(-r * 0.55, -r), at + QPointF(0, -r));
    b.cubicTo(at + QPointF(r * 0.55, -r), at + QPointF(r, -r * 0.65), at + QPointF(r, -r * 0.05));
    b.cubicTo(at + QPointF(r, r * 0.45), at + QPointF(r * 0.5, r * 0.85), at + QPointF(0, r * 1.1));
    QRadialGradient g(at + QPointF(r * 0.35, -r * 0.4), r * 1.9);
    g.setColorAt(0, cool ? QColor(214, 74, 96) : QColor(246, 92, 66));
    g.setColorAt(1, cool ? QColor(96, 20, 60) : QColor(150, 22, 26));
    p.setBrush(g);
    p.drawPath(b);
}

// A summer landscape. The extras are there to be repaired: specks and a power line.
QImage scene(bool withBalloon, bool withFaults, bool overcast = false, int scale = 1)
{
    QImage img = scale == 1 ? canvas(Qt::white) : canvas(Qt::white).scaled(kW * scale, kH * scale);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(scale, scale);
    QLinearGradient sky(0, 0, 0, 560);
    sky.setColorAt(0, QColor(74, 140, 210));
    sky.setColorAt(1, QColor(196, 226, 244));
    if (overcast)
        sky.setStops({{0, QColor(204, 207, 211)}, {1, QColor(226, 228, 230)}});
    p.fillRect(img.rect(), sky);
    p.setPen(Qt::NoPen);
    if (!overcast) {
        QRadialGradient glow(QPointF(1010, 130), 220);
        glow.setColorAt(0, QColor(255, 246, 200, 190));
        glow.setColorAt(1, QColor(255, 246, 200, 0));
        p.fillRect(img.rect(), glow);
        p.setBrush(QColor(255, 236, 140));
        p.drawEllipse(QPointF(1010, 130), 58, 58);
    }
    if (withFaults) {
        cloud(p, {230, 150}, 1.0);
        cloud(p, {860, 270}, 0.8);
    }
    auto hill = [&](double base, double high, double shift, const QColor& top, const QColor& bottom) {
        QPainterPath h(QPointF(0, kH));
        for (int x = 0; x <= kW; x += 10)
            h.lineTo(x, base - high * std::sin(x * 0.0042 + shift) - high * 0.3 * std::sin(x * 0.011 + shift * 2));
        h.lineTo(kW, kH);
        QLinearGradient g(0, base - high, 0, kH);
        g.setColorAt(0, top);
        g.setColorAt(1, bottom);
        p.fillPath(h, g);
    };
    hill(500, 60, 0.6, QColor(120, 160, 170), QColor(110, 150, 130));
    hill(580, 40, 2.4, QColor(116, 172, 84), QColor(52, 112, 48));
    for (const QPointF& t : {QPointF(120, 610), QPointF(190, 636), QPointF(1040, 600), QPointF(1110, 628), QPointF(980, 640)}) {
        p.setBrush(QColor(96, 66, 42));
        p.drawRect(QRectF(t.x() - 6, t.y(), 12, 42));
        p.setBrush(QColor(34, 96, 52));
        p.drawPolygon(QPolygonF({t + QPointF(0, -92), t + QPointF(40, 8), t + QPointF(-40, 8)}));
        p.setBrush(QColor(52, 122, 62));
        p.drawPolygon(QPolygonF({t + QPointF(0, -92), t + QPointF(40, 8), t + QPointF(8, 8)}));
    }
    const QRectF wall(420, 540, 210, 130);
    p.setBrush(QColor(236, 222, 196));
    p.drawRect(wall);
    p.setBrush(QColor(154, 62, 48));
    p.drawPolygon(QPolygonF({{396, 546}, {525, 452}, {654, 546}}));
    p.setBrush(QColor(92, 60, 44));
    p.drawRect(QRectF(502, 596, 46, 74));
    p.setBrush(QColor(110, 160, 190));
    p.drawRect(QRectF(444, 580, 38, 36));
    p.drawRect(QRectF(568, 580, 38, 36));
    if (withBalloon)
        balloon(p, {720, 200}, 84);
    if (withFaults) {
        p.setPen(QPen(QColor(48, 52, 60), 3));
        p.setBrush(Qt::NoBrush);
        QPainterPath wire(QPointF(0, 48));
        wire.quadTo(QPointF(600, 104), QPointF(kW, 34));
        p.drawPath(wire);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(60, 70, 84));
        for (const QPointF& s : {QPointF(380, 210), QPointF(520, 300), QPointF(130, 330), QPointF(1090, 330)})
            p.drawEllipse(s, 7, 6);
    }
    p.end();
    // A little grain, so that repairs have something to match.
    QRandomGenerator rng(7);
    for (int y = 0; y < img.height(); ++y) {
        QRgb* row = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            const int n = int(rng.bounded(9)) - 4;
            row[x] = qRgb(qBound(0, qRed(row[x]) + n, 255), qBound(0, qGreen(row[x]) + n, 255), qBound(0, qBlue(row[x]) + n, 255));
        }
    }
    return img;
}

// A street by the water after sunset: lamps, lit windows and the last light in the sky.
QImage evening()
{
    QImage img = canvas(Qt::black);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    QLinearGradient sky(0, 0, 0, 500);
    sky.setColorAt(0, QColor(22, 28, 66));
    sky.setColorAt(0.6, QColor(112, 66, 104));
    sky.setColorAt(1, QColor(214, 122, 78));
    p.fillRect(QRect(0, 0, kW, 520), sky);
    auto shine = [&p](QPointF at, double r, QColor c, double strength) {
        QRadialGradient g(at, r);
        c.setAlphaF(strength);
        g.setColorAt(0, c);
        c.setAlphaF(strength * 0.25);
        g.setColorAt(0.35, c);
        c.setAlphaF(0);
        g.setColorAt(1, c);
        p.setBrush(g);
        p.drawEllipse(at, r, r);
    };
    shine({330, 480}, 330, QColor(255, 196, 110), 0.9);
    p.setBrush(QColor(255, 250, 226));
    p.drawEllipse(QPointF(330, 478), 34, 34);
    quint32 n = 7;
    auto random = [&n](int below) { n = n * 1664525u + 1013904223u; return int((n >> 8) % quint32(below)); };
    for (int x = 470; x < kW; x += 104) { // houses
        const int top = 210 + random(150);
        p.setBrush(QColor(24 + random(14), 22 + random(12), 40 + random(16)));
        p.drawRect(x, top, 98, 520 - top);
        for (int y = top + 22; y < 480; y += 42)
            for (int k = 0; k < 3; ++k)
                if (random(3)) {
                    p.setBrush(random(4) ? QColor(255, 226, 150) : QColor(255, 246, 214));
                    p.drawRect(x + 13 + k * 27, y, 16, 22);
                }
    }
    QLinearGradient water(0, 520, 0, kH);
    water.setColorAt(0, QColor(128, 78, 82));
    water.setColorAt(1, QColor(18, 20, 44));
    p.fillRect(QRect(0, 520, kW, kH - 520), water);
    for (int i = 0; i < 90; ++i) { // the sun and the lamps in the water
        const int y = 528 + random(240), w = 18 + random(60);
        p.setBrush(QColor(255, 224, 160, 60 + random(150)));
        p.drawRoundedRect(QRectF(330 - w / 2. + random(70) - 35, y, w, 3), 1.5, 1.5);
    }
    p.setBrush(QColor(16, 15, 26));
    p.drawRect(0, 506, kW, 18);
    for (int x = 90; x < kW; x += 254) {
        p.setBrush(QColor(12, 12, 20));
        p.drawRect(x - 3, 330, 6, 190);
        shine({double(x), 322}, 96, QColor(255, 214, 140), 0.75);
        p.setBrush(QColor(255, 253, 240));
        p.drawEllipse(QPointF(x, 322), 13, 13);
        for (int i = 0; i < 16; ++i) {
            const int y = 530 + random(170), w = 8 + random(24);
            p.setBrush(QColor(255, 226, 160, 50 + random(120)));
            p.drawRoundedRect(QRectF(x - w / 2. + random(16) - 8, y, w, 3), 1.5, 1.5);
        }
    }
    return img;
}

QImage dull()
{
    QImage img = scene(true, false);
    for (int y = 0; y < kH; ++y) {
        QRgb* row = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < kW; ++x) {
            const int g = qGray(row[x]);
            auto flat = [&](int v) { return int(76 + (g + (v - g) * 0.45) * 0.44); };
            row[x] = qRgb(flat(qRed(row[x])), flat(qGreen(row[x])), flat(qBlue(row[x])));
        }
    }
    return img;
}

QImage face()
{
    QImage img = canvas(QColor(70, 78, 96));
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(58, 38, 30));
    p.drawEllipse(QPointF(600, 380), 290, 330);
    p.setBrush(QColor(52, 104, 140));
    p.drawEllipse(QPointF(600, 900), 420, 220);
    QRadialGradient skin(QPointF(560, 330), 380);
    skin.setColorAt(0, QColor(250, 214, 186));
    skin.setColorAt(1, QColor(214, 158, 124));
    p.setBrush(skin);
    p.drawEllipse(QPointF(600, 430), 220, 280);
    p.setBrush(QColor(58, 38, 30));
    p.drawChord(QRectF(380, 130, 440, 300), 20 * 16, 140 * 16);
    for (double x : {512.0, 688.0}) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(250, 250, 250));
        p.drawEllipse(QPointF(x, 410), 56, 34);
        p.setBrush(QColor(84, 116, 92));
        p.drawEllipse(QPointF(x, 410), 32, 32);
        QRadialGradient red(QPointF(x, 410), 20);
        red.setColorAt(0, QColor(255, 48, 40));
        red.setColorAt(1, QColor(190, 16, 20));
        p.setBrush(red);
        p.drawEllipse(QPointF(x, 410), 19, 19);
        p.setBrush(QColor(255, 255, 255, 230));
        p.drawEllipse(QPointF(x + 9, 401), 5, 5);
    }
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(58, 38, 30), 12, Qt::SolidLine, Qt::RoundCap));
    p.drawArc(QRectF(452, 330, 120, 60), 40 * 16, 100 * 16);
    p.drawArc(QRectF(628, 330, 120, 60), 40 * 16, 100 * 16);
    p.setPen(QPen(QColor(178, 110, 84), 7, Qt::SolidLine, Qt::RoundCap));
    p.drawArc(QRectF(570, 470, 60, 40), 200 * 16, 140 * 16);
    p.setPen(QPen(QColor(176, 62, 62), 13, Qt::SolidLine, Qt::RoundCap));
    p.drawArc(QRectF(520, 500, 160, 100), 205 * 16, 130 * 16);
    p.setPen(Qt::NoPen); // pimples, to be healed
    for (const QPointF& s : {QPointF(560, 300), QPointF(645, 282), QPointF(480, 520), QPointF(735, 500), QPointF(610, 640)}) {
        QRadialGradient spot(s, 9);
        spot.setColorAt(0, QColor(196, 62, 54));
        spot.setColorAt(0.55, QColor(206, 88, 74, 190));
        spot.setColorAt(1, QColor(214, 110, 90, 0));
        p.setBrush(spot);
        p.drawEllipse(s, 9, 9);
    }
    return img;
}

// A print from an old album: brown, faded and scratched, with a stain and a worn edge.
QImage oldPhoto()
{
    QImage img = scene(true, false);
    for (int y = 0; y < kH; ++y) {
        QRgb* row = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < kW; ++x) {
            const double g = 70 + qGray(row[x]) * 0.5;
            row[x] = qRgb(int(g * 1.08 + 8), int(g * 0.94 + 4), int(g * 0.74));
        }
    }
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    QRadialGradient stain(QPointF(880, 380), 60);
    stain.setColorAt(0, QColor(96, 62, 30, 150));
    stain.setColorAt(0.8, QColor(96, 62, 30, 170));
    stain.setColorAt(1, QColor(96, 62, 30, 0));
    p.setPen(Qt::NoPen);
    p.setBrush(stain);
    p.drawEllipse(QPointF(880, 380), 60, 60);
    QRandomGenerator rng(11);
    p.setBrush(Qt::NoBrush);
    const QColor white(248, 242, 228);
    for (int i = 0; i < 7; ++i) {
        const QPointF a(80 + rng.bounded(1000), 40 + rng.bounded(300)), b = a + QPointF(rng.bounded(240) - 120, 160 + rng.bounded(260));
        QPainterPath scratch(a);
        scratch.quadTo((a + b) / 2 + QPointF(rng.bounded(50) - 25, 0), b);
        p.setPen(QPen(white, 1.5 + rng.bounded(20) / 10.0, Qt::SolidLine, Qt::RoundCap));
        p.drawPath(scratch);
    }
    p.setPen(Qt::NoPen);
    p.setBrush(white);
    for (int i = 0; i < 70; ++i)
        p.drawEllipse(QPointF(rng.bounded(kW), rng.bounded(kH)), 1.5 + rng.bounded(20) / 10.0, 1.5 + rng.bounded(20) / 10.0);
    // The edge is uneven.
    QPainterPath edge, inside(QPointF(26, 26));
    edge.addRect(img.rect());
    for (int x = 26; x < kW - 26; x += 24)
        inside.lineTo(x, 22 + rng.bounded(10));
    for (int y = 26; y < kH - 26; y += 24)
        inside.lineTo(kW - 22 - rng.bounded(10), y);
    for (int x = kW - 26; x > 26; x -= 24)
        inside.lineTo(x, kH - 22 - rng.bounded(10));
    for (int y = kH - 26; y > 26; y -= 24)
        inside.lineTo(22 + rng.bounded(10), y);
    inside.closeSubpath();
    p.setBrush(QColor(236, 226, 204));
    p.drawPath(edge.subtracted(inside));
    return img;
}

// A mushroom for a game, only its outline: the coloring is the lesson.
QImage pixels()
{
    static const char* const rows[] = {
        "..........############..........", "........##............##........", "......##................##......", ".....#....................#.....",
        "....#......................#....", "...#........................#...", "..#..........................#..", "..#..........................#..",
        ".#............................#.", ".#............................#.", ".#............................#.", ".#............................#.",
        "..#..........................#..", "...##......................##...", ".....######################.....", ".........#............#.........",
        ".........#............#.........", ".........#............#.........", ".........#............#.........", "........#..............#........",
        "........#..............#........", "........#..............#........", ".........##..........##.........", "...........##########..........."};
    QImage img(32, 32, QImage::Format_ARGB32_Premultiplied);
    img.fill(QColor(247, 242, 228)); // like the outline, a color of the palette Adventure 16
    for (int y = 0; y < 24; ++y)
        for (int x = 0; x < 32; ++x)
            if (rows[y][x] == '#')
                img.setPixelColor(x, y + 4, QColor(22, 20, 31));
    return img;
}

// A slime for a game, by itself on a see-through canvas of 32 x 32.
QImage slime()
{
    QImage img(32, 32, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    const QColor line(22, 60, 40), body(92, 190, 106), light(170, 230, 150);
    for (int y = 0; y < 14; ++y) {
        const int half = y < 1 ? 4 : y < 2 ? 6 : y < 4 ? 8 : y < 7 ? 9 : 10;
        const int inner = y < 1 ? -1 : (y < 2 ? 4 : y < 4 ? 7 : y < 7 ? 8 : 9) - (y == 2 ? 1 : 0);
        for (int x = -half; x < half; ++x)
            img.setPixelColor(16 + x, 16 + y, y == 13 || x < -inner || x >= inner ? line : body);
    }
    for (const QPoint& p : {QPoint(10, 19), QPoint(11, 18), QPoint(12, 18), QPoint(10, 20)})
        img.setPixelColor(p, light);
    for (int y = 21; y < 24; ++y)
        for (int x : {12, 19})
            img.setPixelColor(x, y, line);
    return img;
}

// A poster on a wall, seen from the side.
// A logo as people get it: too small, now enlarged and blurry.
QImage logo()
{
    QImage small(kW / 4, kH / 4, QImage::Format_ARGB32_Premultiplied);
    small.fill(Qt::white);
    QPainter p(&small);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(24, 84, 130));
    p.drawEllipse(QPointF(150, 76), 58, 58);
    p.setBrush(QColor(250, 190, 40));
    p.drawEllipse(QPointF(166, 58), 17, 17);
    p.setBrush(QColor(238, 108, 62));
    QPainterPath hills(QPointF(100, 104));
    hills.cubicTo(116, 74, 130, 74, 146, 94);
    hills.cubicTo(160, 78, 178, 78, 200, 104);
    hills.cubicTo(180, 144, 120, 144, 100, 104);
    p.drawPath(hills);
    QFont f = p.font();
    f.setPixelSize(30);
    f.setBold(true);
    p.setFont(f);
    p.setPen(QColor(24, 84, 130));
    p.drawText(QRect(0, 142, kW / 4, 46), Qt::AlignCenter, "SUNHILL");
    p.end();
    return small.scaled(kW, kH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

QImage sign()
{
    QImage poster(500, 640, QImage::Format_ARGB32_Premultiplied);
    poster.fill(QColor(246, 240, 224));
    {
        QPainter p(&poster);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(QRect(0, 0, 500, 150), QColor(28, 92, 126));
        QFont f = p.font();
        f.setPixelSize(84);
        f.setBold(true);
        p.setFont(f);
        p.setPen(Qt::white);
        p.drawText(QRect(0, 0, 500, 150), Qt::AlignCenter, "SUMMER");
        p.setPen(Qt::NoPen);
        balloon(p, {250, 330}, 110);
        f.setPixelSize(38);
        p.setFont(f);
        p.setPen(QColor(60, 60, 60));
        p.drawText(QRect(0, 555, 500, 70), Qt::AlignCenter, "Balloon festival");
    }
    QImage img = canvas(QColor(170, 130, 108));
    QPainter p(&img);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    p.setPen(QPen(QColor(204, 184, 164), 4));
    for (int y = 0, row = 0; y < kH; y += 50, ++row) {
        p.drawLine(0, y, kW, y);
        for (int x = (row % 2) * 60; x < kW; x += 120)
            p.drawLine(x, y, x, y + 50);
    }
    QTransform t;
    QTransform::quadToQuad(QPolygonF({{0, 0}, {500, 0}, {500, 640}, {0, 640}}), QPolygonF({{360, 100}, {830, 190}, {800, 640}, {330, 730}}), t);
    p.setTransform(t);
    p.drawImage(0, 0, poster);
    return img;
}

// A fish in black lines. Its outline has a small gap on purpose.
QImage lines()
{
    QImage img = canvas(Qt::white);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(Qt::black, 7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    QPainterPath body(QPointF(330, 408));
    body.cubicTo(420, 220, 690, 220, 800, 390);
    body.lineTo(930, 280);
    body.cubicTo(900, 380, 900, 440, 930, 540);
    body.lineTo(800, 430);
    body.cubicTo(690, 600, 430, 600, 332, 424); // stops just before the start
    p.drawPath(body);
    p.drawArc(QRectF(420, 300, 90, 220), -80 * 16, 160 * 16);
    p.drawEllipse(QPointF(430, 380), 20, 20);
    p.setBrush(Qt::black);
    p.drawEllipse(QPointF(425, 380), 7, 7);
    p.setBrush(Qt::NoBrush);
    QPainterPath fin(QPointF(580, 266));
    fin.cubicTo(600, 180, 700, 190, 720, 306);
    p.drawPath(fin);
    QPainterPath water(QPointF(0, 120));
    for (int x = 0; x < kW; x += 150)
        water.quadTo(QPointF(x + 75, (x / 150) % 2 ? 150 : 90), QPointF(x + 150, 120));
    p.drawPath(water);
    QPainterPath ground(QPointF(0, 700));
    ground.cubicTo(300, 640, 700, 740, kW, 680);
    p.drawPath(ground);
    for (int i = 0; i < 3; ++i)
        p.drawEllipse(QPointF(250 - i * 26, 330 - i * 60), 12 + i * 5, 12 + i * 5);
    return img;
}

// ------------------------------------------------------------------ for lessons with practice files

QImage graded(QImage img, const std::function<QRgb(int r, int g, int b, QPoint at)>& f)
{
    for (int y = 0; y < img.height(); ++y) {
        QRgb* row = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < img.width(); ++x)
            row[x] = f(qRed(row[x]), qGreen(row[x]), qBlue(row[x]), {x, y});
    }
    return img;
}

int byte(double v) { return qBound(0, int(std::lround(v)), 255); }

// The landscape in the morning (0), at noon (1) and in the evening (2), with the balloon somewhere else.
QImage daytime(int when, QPointF at)
{
    QImage img = scene(false, false);
    {
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        cloud(p, {when == 1 ? 260.0 : 420.0, 150}, 1.1);
        balloon(p, at, 84);
    }
    if (when == 1)
        return img;
    return graded(img, [when](int r, int g, int b, QPoint) {
        return when == 0 ? qRgb(byte(40 + r * 0.82), byte(34 + g * 0.76), byte(44 + b * 0.74)) : qRgb(byte(24 + r * 0.86), byte(g * 0.56), byte(26 + b * 0.5));
    });
}

struct Photo {
    QString name;
    QImage image;
};

// Photos for a collage, a template and the photo browser. One is blurry on purpose.
QList<Photo> photos()
{
    const QImage day = daytime(1, {720, 210});
    return {{"Balloon", day},
            {"Balloon blurry", day.scaled(kW / 14, kH / 14, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).scaled(kW, kH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)},
            {"Early morning", daytime(0, {330, 260})},
            {"Festival poster", sign()},
            {"Gray day", scene(true, false, true)},
            {"Portrait", face().copy(300, 0, 600, 800)},
            {"Sunset", daytime(2, {860, 260})}};
}

// Three photos that overlap, and one view taken dark, normal and bright.
QList<Photo> wide()
{
    const QImage all = scene(true, false, false, 2);
    QList<Photo> out;
    const QRect parts[3] = {{0, 60, 1040, 1440}, {680, 90, 1040, 1440}, {1360, 40, 1040, 1440}};
    for (int i = 0; i < 3; ++i)
        out << Photo{QString("Wide view %1").arg(i + 1), all.copy(parts[i])};
    // The sky is much brighter than the land: no single photo shows both.
    const QImage day = scene(true, false);
    const char* const names[3] = {"Light 1 dark", "Light 2 normal", "Light 3 bright"};
    const double light[3] = {0.75, 1.5, 3.4};
    for (int i = 0; i < 3; ++i)
        out << Photo{names[i], graded(day, [k = light[i]](int r, int g, int b, QPoint at) {
                        const double hill = 500 - 60 * std::sin(at.x() * 0.0042 + 0.6) - 18 * std::sin(at.x() * 0.011 + 1.2); // as in scene()
                        const double land = at.y() < hill ? 1 : 0.28;
                        return qRgb(byte(r * k * land), byte(g * k * land), byte(b * k * land));
                    })};
    return out;
}

// Three people in front of the landscape, for "Best Faces".
struct Someone {
    QPointF at;             // middle of the face
    QColor skin, hair, shirt;
    bool longHair = false, awake = true, smiles = true;
};

QList<Someone> people(int shot)
{
    QList<Someone> all{{{330, 360}, QColor(246, 206, 176), QColor(112, 58, 30), QColor(214, 92, 72), true},
                       {{590, 300}, QColor(150, 98, 66), QColor(34, 26, 24), QColor(70, 120, 176)},
                       {{850, 370}, QColor(236, 188, 150), QColor(222, 180, 92), QColor(92, 150, 96), true}};
    // In every shot somebody blinks or looks glum. They move a little, and so does the camera.
    all[0].awake = shot != 0;
    all[1].awake = shot != 1;
    all[1].smiles = shot != 1;
    all[2].awake = shot != 2;
    all[2].smiles = shot == 1;
    const QPointF camera[3] = {{0, 0}, {-6, 4}, {5, -3}};
    for (int i = 0; i < 3; ++i)
        all[i].at += camera[shot] + QPointF(((i + shot) % 3 - 1) * 3, ((i * 2 + shot) % 3 - 1) * 2);
    return all;
}

QList<Photo> group()
{
    QList<Photo> out;
    const QImage back = scene(false, false);
    for (int shot = 0; shot < 3; ++shot) {
        const QPointF camera[3] = {{0, 0}, {-6, 4}, {5, -3}};
        QImage img = back;
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.drawImage(camera[shot], back);
        const QList<Someone> all = people(shot);
        for (int i = 0; i < all.size(); ++i) {
            const Someone& s = all[i];
            p.save();
            p.translate(s.at);
            p.setPen(Qt::NoPen);
            p.setBrush(s.hair);
            if (s.longHair)
                p.drawRoundedRect(QRectF(-72, -70, 144, 190), 62, 62);
            p.setBrush(s.shirt);
            p.drawRoundedRect(QRectF(-124, 104, 248, 640), 74, 74);
            p.setBrush(s.skin.darker(112));
            p.drawRoundedRect(QRectF(-24, 50, 48, 76), 20, 20);
            QRadialGradient skin(QPointF(-14, -20), 120);
            skin.setColorAt(0, s.skin.lighter(106));
            skin.setColorAt(1, s.skin.darker(116));
            p.setBrush(skin);
            p.drawEllipse(QPointF(0, 0), 56, 70);
            p.setBrush(s.hair);
            p.drawChord(QRectF(-62, -80, 124, 96), 12 * 16, 156 * 16);
            for (const double x : {-25.0, 25.0}) {
                if (s.awake) {
                    p.setPen(Qt::NoPen);
                    p.setBrush(Qt::white);
                    p.drawEllipse(QPointF(x, -8), 13, 9);
                    p.setBrush(QColor(52, 60, 74));
                    p.drawEllipse(QPointF(x, -8), 6.5, 6.5);
                } else {
                    p.setPen(QPen(s.skin.darker(210), 3.4, Qt::SolidLine, Qt::RoundCap));
                    p.setBrush(Qt::NoBrush);
                    p.drawArc(QRectF(x - 13, -16, 26, 14), 200 * 16, 140 * 16);
                }
                p.setPen(QPen(s.hair, 4, Qt::SolidLine, Qt::RoundCap));
                p.setBrush(Qt::NoBrush);
                p.drawArc(QRectF(x - 15, -30, 30, 16), 40 * 16, 100 * 16);
            }
            p.setPen(QPen(s.skin.darker(140), 3, Qt::SolidLine, Qt::RoundCap));
            p.drawArc(QRectF(-9, 6, 18, 13), 200 * 16, 140 * 16);
            if (s.smiles) {
                QPainterPath mouth(QPointF(-22, 30));
                mouth.quadTo(0, 60, 22, 30);
                mouth.quadTo(0, 37, -22, 30);
                p.setPen(QPen(QColor(160, 54, 56), 3));
                p.setBrush(QColor(255, 250, 246));
                p.drawPath(mouth);
            } else {
                p.setPen(QPen(QColor(150, 66, 62), 4.5, Qt::SolidLine, Qt::RoundCap));
                p.drawLine(QPointF(-14, 40), QPointF(14, 40));
            }
            p.restore();
        }
        p.end();
        out << Photo{QString("Group %1").arg(shot + 1), img};
    }
    return out;
}

// Photos as prints on a table.
QImage prints(const QList<Photo>& all)
{
    QImage img = canvas(QColor(96, 74, 58));
    QPainter p(&img);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const int n = int(all.size()), columns = n > 3 ? 4 : n, rows = (n + columns - 1) / columns;
    const double w = double(kW) / columns, h = double(kH) / rows;
    for (int i = 0; i < n; ++i) {
        const int row = i / columns, inRow = row == rows - 1 ? n - row * columns : columns;
        const QSizeF s = QSizeF(all[i].image.size()).scaled(w * 0.8, h * 0.78, Qt::KeepAspectRatio);
        p.save();
        p.translate(kW / 2.0 + (i % columns - (inRow - 1) / 2.0) * w, (row + 0.5) * h);
        p.rotate((i * 5) % 9 - 4);
        const QRectF r(-s.width() / 2, -s.height() / 2, s.width(), s.height());
        p.fillRect(r.adjusted(-6, -4, 14, 16), QColor(0, 0, 0, 70));
        p.fillRect(r.adjusted(-10, -10, 10, 10), QColor(250, 248, 242));
        p.drawImage(r, all[i].image.scaled(s.toSize() * 2, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
        p.restore();
    }
    return img;
}

// ---- squares of 16 x 16 pixels

QImage square(const QColor& ground, int seed, int specks, const QColor& speck)
{
    QImage t(16, 16, QImage::Format_ARGB32_Premultiplied);
    t.fill(ground);
    QRandomGenerator rng{quint32(seed)};
    for (int i = 0; i < specks; ++i)
        t.setPixelColor(int(rng.bounded(16)), int(rng.bounded(16)), speck);
    return t;
}

// A small level of a jumping game, made of 20 x 12 squares.
QImage level()
{
    const QColor sky(126, 200, 236);
    QHash<QChar, QImage> t;
    t['.'] = square(sky, 1, 0, sky);
    t['d'] = square(QColor(142, 92, 56), 3, 26, QColor(116, 72, 44));
    t['g'] = square(QColor(142, 92, 56), 5, 18, QColor(116, 72, 44));
    t['w'] = square(QColor(44, 110, 190), 7, 0, sky);
    t['b'] = square(QColor(178, 84, 62), 9, 0, sky);
    t['c'] = t['f'] = t['l'] = t['r'] = t['.'];
    auto draw = [&](QChar which, const std::function<void(QPainter&)>& f) {
        QPainter p(&t[which]);
        f(p);
    };
    draw('g', [](QPainter& p) {
        p.fillRect(0, 0, 16, 4, QColor(88, 176, 72));
        p.fillRect(0, 0, 16, 1, QColor(140, 212, 100));
        for (int x = 1; x < 16; x += 4)
            p.fillRect(x, 4, 2, 2, QColor(88, 176, 72));
    });
    draw('w', [](QPainter& p) {
        for (int x = 0; x < 16; x += 8) {
            p.fillRect(x, 3, 4, 1, QColor(130, 190, 236));
            p.fillRect(x + 4, 10, 4, 1, QColor(90, 154, 220));
        }
    });
    draw('b', [](QPainter& p) {
        const QColor gap(110, 50, 40);
        for (int y = 3; y < 16; y += 4)
            p.fillRect(0, y, 16, 1, gap);
        for (int y = 0; y < 16; y += 4)
            p.fillRect(y % 8 ? 11 : 3, y, 1, 3, gap);
    });
    draw('c', [](QPainter& p) {
        p.fillRect(5, 3, 6, 10, QColor(250, 200, 50));
        p.fillRect(4, 5, 8, 6, QColor(250, 200, 50));
        p.fillRect(7, 5, 2, 6, QColor(206, 140, 24));
    });
    draw('f', [](QPainter& p) {
        p.fillRect(7, 9, 2, 7, QColor(56, 140, 60));
        p.fillRect(4, 5, 8, 3, QColor(232, 72, 96));
        p.fillRect(6, 3, 4, 7, QColor(232, 72, 96));
        p.fillRect(7, 5, 2, 3, QColor(255, 226, 90));
    });
    draw('l', [](QPainter& p) { p.fillRect(4, 6, 12, 6, Qt::white); });
    draw('r', [](QPainter& p) { p.fillRect(0, 4, 11, 8, Qt::white); });
    static const char* const rows[12] = {"....................", "..lr..........lr....", "....................", "........ccc.........", "....................", "........bbb.........",
                                         "....................", ".f............f.....", "gggg.........ggggg..", "dddd.........ddddd..", "ddddwwwwwwwwwdddddww", "ddddwwwwwwwwwdddddww"};
    QImage img(320, 192, QImage::Format_ARGB32_Premultiplied);
    QPainter p(&img);
    for (int y = 0; y < 12; ++y)
        for (int x = 0; x < 20; ++x)
            p.drawImage(x * 16, y * 16, t[QLatin1Char(rows[y][x])]);
    return img;
}

// The sides (or the top) of a wooden crate for Minecraft.
QImage crateTexture(bool top)
{
    QImage t = square(QColor(176, 126, 74), top ? 21 : 22, 30, QColor(160, 110, 62));
    QPainter p(&t);
    const QColor dark(104, 70, 40), edge(134, 92, 52);
    if (top) {
        p.fillRect(3, 3, 10, 10, QColor(150, 28, 52));
        for (int y = 3; y < 13; y += 3)
            for (int x = 3; x < 13; x += 3) {
                p.fillRect(x, y, 2, 2, QColor(204, 48, 72));
                t.setPixelColor(x, y, QColor(246, 128, 140));
            }
    } else {
        for (int y = 4; y < 15; y += 4)
            p.fillRect(1, y, 14, 1, dark);
    }
    p.setPen(edge);
    p.drawRect(0, 0, 15, 15);
    p.drawRect(1, 1, 13, 13);
    for (const QPoint& c : {QPoint(1, 1), QPoint(14, 1), QPoint(1, 14), QPoint(14, 14)})
        p.fillRect(QRect(c, QSize(1, 1)), dark);
    return t;
}

QImage crate()
{
    QImage img = canvas(QColor(118, 178, 216));
    QPainter p(&img);
    p.fillRect(0, 560, kW, kH - 560, QColor(96, 158, 74));
    const double a = 230, h = 260;
    const QPointF m(600, 390); // the corner in front, at the top
    const QPolygonF faces[3] = {QPolygonF({m + QPointF(0, -a), m + QPointF(a, -a / 2), m, m + QPointF(-a, -a / 2)}),
                                QPolygonF({m + QPointF(-a, -a / 2), m, m + QPointF(0, h), m + QPointF(-a, h - a / 2)}),
                                QPolygonF({m, m + QPointF(a, -a / 2), m + QPointF(a, h - a / 2), m + QPointF(0, h)})};
    for (int i = 0; i < 3; ++i) {
        QImage t = crateTexture(i == 0);
        QPainter q(&t);
        q.fillRect(t.rect(), QColor(0, 0, 0, i * 34)); // light from above
        q.end();
        QTransform turn;
        QTransform::quadToQuad(QPolygonF({{0, 0}, {16, 0}, {16, 16}, {0, 16}}), faces[i], turn);
        p.setTransform(turn);
        p.drawImage(0, 0, t);
    }
    return img;
}

// Five seconds of a small tune for the film.
bool tune(const QString& file)
{
    std::vector<float> s(size_t(Audio::kRate) * 2 * 5, 0.f);
    static const double notes[] = {392, 523.25, 659.25, 783.99, 659.25, 587.33, 698.46, 587.33, 523.25, 659.25, 523.25, 392, 440, 493.88, 523.25, 523.25};
    for (size_t n = 0; n < std::size(notes); ++n)
        for (size_t i = 0; i < size_t(Audio::kRate) * 3 / 2; ++i) {
            const size_t at = size_t(double(n) * 0.29 * Audio::kRate) + i;
            if (at * 2 + 1 >= s.size())
                break;
            const double t = double(i) / Audio::kRate, w = 2 * 3.14159265358979 * notes[n] * t;
            const double v = 0.2 * std::min(1.0, t * 200) * std::exp(-3.6 * t) * (std::sin(w) + 0.4 * std::sin(2 * w) + 0.15 * std::sin(3 * w));
            s[at * 2] += float(v);
            s[at * 2 + 1] += float(v);
        }
    for (size_t i = 0; i < size_t(Audio::kRate) * 2 / 5; ++i) // no click at the end
        s[s.size() - 1 - i] *= float(i) / (Audio::kRate * 2 / 5);
    return Audio::writeWav(file, s, nullptr);
}

// A block of our own for Minecraft (Bedrock): a crate of berries.
QByteArray addon()
{
    auto png = [](const QImage& i) {
        QByteArray b;
        QBuffer to(&b);
        to.open(QIODevice::WriteOnly);
        i.save(&to, "PNG");
        return b;
    };
    QMap<QString, QByteArray> looks, rules;
    looks["manifest.json"] = R"({
  "format_version": 2,
  "header": { "name": "Berry Crate Textures", "description": "Practice addon of PhotoEditorPlus", "uuid": "5d0c4a52-3f0e-4c39-9a53-6f0b7c1d2e01", "version": [1, 0, 0], "min_engine_version": [1, 21, 0] },
  "modules": [ { "type": "resources", "uuid": "5d0c4a52-3f0e-4c39-9a53-6f0b7c1d2e02", "version": [1, 0, 0] } ]
}
)";
    looks["pack_icon.png"] = png(crateTexture(true).scaled(128, 128));
    looks["texts/en_US.lang"] = "tile.practice:berry_crate.name=Berry Crate\n";
    looks["textures/terrain_texture.json"] = R"({
  "resource_pack_name": "practice",
  "texture_name": "atlas.terrain",
  "texture_data": {
    "practice_crate_side": { "textures": "textures/blocks/berry_crate_side" },
    "practice_crate_top": { "textures": "textures/blocks/berry_crate_top" }
  }
}
)";
    looks["textures/blocks/berry_crate_side.png"] = png(crateTexture(false));
    looks["textures/blocks/berry_crate_top.png"] = png(crateTexture(true));
    rules["manifest.json"] = R"({
  "format_version": 2,
  "header": { "name": "Berry Crate", "description": "Practice addon of PhotoEditorPlus", "uuid": "5d0c4a52-3f0e-4c39-9a53-6f0b7c1d2e03", "version": [1, 0, 0], "min_engine_version": [1, 21, 0] },
  "modules": [ { "type": "data", "uuid": "5d0c4a52-3f0e-4c39-9a53-6f0b7c1d2e04", "version": [1, 0, 0] } ],
  "dependencies": [ { "uuid": "5d0c4a52-3f0e-4c39-9a53-6f0b7c1d2e01", "version": [1, 0, 0] } ]
}
)";
    rules["blocks/berry_crate.json"] = R"({
  "format_version": "1.21.0",
  "minecraft:block": {
    "description": { "identifier": "practice:berry_crate", "menu_category": { "category": "construction" } },
    "components": {
      "minecraft:geometry": "minecraft:geometry.full_block",
      "minecraft:material_instances": {
        "*": { "texture": "practice_crate_side", "render_method": "opaque" },
        "up": { "texture": "practice_crate_top", "render_method": "opaque" }
      }
    }
  }
}
)";
    return AddonFiles::makeZip({{"textures.mcpack", AddonFiles::makeZip(looks)}, {"block.mcpack", AddonFiles::makeZip(rules)}});
}

} // namespace

namespace Lessons {

const QList<Lesson>& lessons() { return data().lessons; }
const QList<Lesson>& tools() { return data().tools; }

const Lesson* find(const QString& id)
{
    for (const QList<Lesson>* list : {&data().lessons, &data().tools})
        for (const Lesson& l : *list)
            if (l.id == id)
                return &l;
    return nullptr;
}

const Lesson* forTool(const QString& name)
{
    return find("tool:" + name);
}

QStringList pictures()
{
    return {"scene", "overcast", "dull", "layers", "face", "old", "sign", "logo", "lines", "shape", "pixels", "sprite", "blank", "robot",
            "prints", "wide", "film", "tiles", "crate", "evening"};
}

// The robot of the lesson about 3D models, with a texture layout where every spot is used only once.
static std::unique_ptr<Document> robot()
{
    QTemporaryDir dir;
    const QString file = dir.filePath("Robot.glb");
    if (!dir.isValid() || !QFile::copy(":/lessons/robot.glb", file))
        return nullptr;
    const std::shared_ptr<Model3d> model = ModelImport::read(file, nullptr);
    QSet<int> all;
    for (int i = 0; model && i < model->materials.size(); ++i)
        all << i;
    if (!model || !ModelUnwrap::unwrap(*model, all, 1024))
        return nullptr;
    for (Model3d::Material& m : model->materials)
        m.maps = {};
    ModelDoc::Options options;
    options.size = 1024;
    std::unique_ptr<Document> doc(ModelDoc::create(model, options));
    if (doc)
        doc->setUntitledName("Practice robot");
    return doc;
}

std::unique_ptr<Document> practice(const QString& picture)
{
    if (picture == "robot")
        if (std::unique_ptr<Document> d = robot())
            return d;
    if (picture == "sprite") {
        auto doc = std::make_unique<Document>(QSize(32, 32));
        doc->setUntitledName("Practice sprite");
        auto l = Layer::createPixelLayer("Slime", slime());
        doc->root()->addChild(l);
        doc->setActiveLayer(l.get());
        doc->refresh();
        return doc;
    }
    QImage back = picture == "scene"    ? scene(true, true)
                  : picture == "overcast" ? scene(true, false, true)
                  : picture == "dull"   ? dull()
                  : picture == "layers" ? scene(false, false)
                  : picture == "face"   ? face()
                  : picture == "old"    ? oldPhoto()
                  : picture == "pixels" ? pixels()
                  : picture == "sign"   ? sign()
                  : picture == "logo"   ? logo()
                  : picture == "lines"  ? lines()
                  : picture == "prints" ? prints(photos())
                  : picture == "wide"   ? prints(wide().mid(0, 3))
                  : picture == "film"   ? daytime(2, {330, 330})
                  : picture == "tiles"  ? level()
                  : picture == "crate"  ? crate()
                  : picture == "evening" ? evening()
                                        : canvas(Qt::white);
    auto doc = std::make_unique<Document>(back);
    doc->setUntitledName("Practice picture");
    doc->root()->children.front()->name = picture == "layers" ? "Landscape" : doc->root()->children.front()->name;
    if (picture == "layers") {
        QImage c(240, 130, QImage::Format_ARGB32_Premultiplied), b(180, 260, QImage::Format_ARGB32_Premultiplied);
        c.fill(Qt::transparent);
        b.fill(Qt::transparent);
        {
            QPainter p(&c);
            p.setRenderHint(QPainter::Antialiasing);
            cloud(p, {110, 88}, 1.3);
            QPainter q(&b);
            q.setRenderHint(QPainter::Antialiasing);
            balloon(q, {90, 96}, 84, true);
        }
        doc->root()->addChild(Layer::createPixelLayer("Cloud", c, {190, 120}));
        auto top = Layer::createPixelLayer("Balloon", b, {620, 110});
        doc->root()->addChild(top);
        doc->setActiveLayer(top.get());
        doc->refresh(QRect(QPoint(), doc->size()));
    } else if (picture == "film") {
        doc->root()->children.front()->name = "Evening";
        doc->root()->addChild(Layer::createPixelLayer("Noon", daytime(1, {600, 200})));
        auto top = Layer::createPixelLayer("Morning", daytime(0, {880, 330}));
        doc->root()->addChild(top);
        doc->setActiveLayer(top.get());
        doc->refresh(QRect(QPoint(), doc->size()));
    } else if (picture == "shape") {
        ShapeData d;
        QPainterPath p;
        p.addPolygon(QPolygonF({{600, 160}, {860, 350}, {760, 650}, {440, 650}, {340, 350}, {600, 160}}));
        p.closeSubpath();
        d.path = VectorPath::fromPainterPath(p);
        d.fill.color = QColor(58, 130, 200);
        auto l = Layer::createPixelLayer("Shape", QImage());
        l->shape = std::make_shared<ShapeData>(d);
        Shapes::render(l.get(), d, doc->size());
        doc->root()->addChild(l);
        doc->setActiveLayer(l.get());
        doc->refresh(QRect(QPoint(), doc->size()));
    }
    return doc;
}

QStringList fileSets() { return {"photos", "wide", "group", "film", "addon"}; }

QString practiceFolder(const QString& set)
{
    const QString name = set == "photos" ? "Practice Photos" : set == "wide" ? "Photos to Combine" : set == "group" ? "Group Photos" : set == "film" ? "Practice Sound" : set == "addon" ? "Practice Addon" : "";
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/Lessons/" + name;
    if (name.isEmpty() || !QDir().mkpath(dir))
        return {};
    bool ok = true;
    for (const QString& f : QDir(dir).entryList(QDir::Files)) // stars from the last time
        PhotoLibrary::Marks::get().removed(dir + "/" + f);
    if (set == "film")
        ok = tune(dir + "/Practice Tune.wav");
    else if (set == "addon")
        ok = SafeFile::write(dir + "/Berry Crate.mcaddon", addon());
    else
        for (const Photo& p : set == "photos" ? photos() : set == "group" ? group() : wide())
            ok = SafeFile::save(p.image, dir + "/" + p.name + ".jpg", "JPG", 92) && ok;
    return ok ? dir : QString();
}

std::vector<GroupShot::Face> practiceFaces(const QString& path)
{
    const QFileInfo f(path);
    const int shot = f.completeBaseName().right(1).toInt() - 1;
    if (f.dir().dirName() != "Group Photos" || !f.fileName().startsWith("Group ") || shot < 0 || shot > 2 || !f.absolutePath().contains("/Lessons/"))
        return {};
    std::vector<GroupShot::Face> out;
    for (const Someone& s : people(shot)) {
        const QPointF c = s.at;
        GroupShot::Face face = GroupShot::faceOf(QRectF(c.x() - 58, c.y() - 72, 116, 144), {c + QPointF(-25, -8), c + QPointF(25, -8), c + QPointF(0, 16), c + QPointF(-22, 38), c + QPointF(22, 38)}, {});
        face.measured = true;
        face.open = s.awake ? 0.32 : 0.03;
        face.smile = s.smiles ? 1.1 : 0.8;
        out.push_back(face);
    }
    return out;
}

bool isDone(const QString& id) { return QSettings().value("lessons/done").toStringList().contains(id); }

void setDone(const QString& id)
{
    QSettings s;
    QStringList l = s.value("lessons/done").toStringList();
    if (!l.contains(id)) {
        l << id;
        s.setValue("lessons/done", l);
    }
}

} // namespace Lessons
