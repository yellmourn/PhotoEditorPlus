#include "Lessons.h"

#include "Document.h"
#include "model/ModelDoc.h"
#include "model/ModelImport.h"
#include "model/ModelUnwrap.h"
#include "Tools.h"
#include "VectorPath.h"

#include <QSet>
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
                              {}, o["minutes"].toInt(), stepsOf(o["steps"].toArray()), o["group"].toString()};
        }
        const QJsonObject byName = all["tools"].toObject();
        auto add = [&](const QString& name) {
            const QJsonObject o = byName[name].toObject();
            if (o.isEmpty())
                return;
            Lesson l{"tool:" + name, name, o["about"].toString(), o["picture"].toString(), name, 1, stepsOf(o["steps"].toArray()), {}};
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
QImage scene(bool withBalloon, bool withFaults, bool overcast = false)
{
    QImage img = canvas(Qt::white);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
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
    for (int y = 0; y < kH; ++y) {
        QRgb* row = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < kW; ++x) {
            const int n = int(rng.bounded(9)) - 4;
            row[x] = qRgb(qBound(0, qRed(row[x]) + n, 255), qBound(0, qGreen(row[x]) + n, 255), qBound(0, qBlue(row[x]) + n, 255));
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
    return {"scene", "overcast", "dull", "layers", "face", "old", "sign", "logo", "lines", "shape", "pixels", "blank", "robot"};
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
