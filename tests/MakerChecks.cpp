// Checks for the photo helpers (portraits, sorting a shoot, fog, repair, negatives), print and share, textures and
// pixel art, and the drawing and motion tools that came with them.
#include "DepthTools.h"
#include "FilmNegative.h"
#include "FilterUtil.h"
#include "MainWindow.h"
#include "PhotoRepair.h"
#include "PhotoSort.h"
#include "Theme.h"
#include "Portrait.h"
#include "dialogs/MaskCanvas.h"
#include "dialogs/PhotoHelpers.h"
#include "dialogs/PhotoSortDialog.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "ai/AiMake.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QPainter>
#include <QTemporaryDir>
#include <QTextStream>
#include <QtTest/QTest>

#include <cmath>
#include <random>

namespace {
int s_failed = 0;

void check(bool ok, const char* what, int line)
{
    if (ok)
        return;
    ++s_failed;
    QTextStream(stdout) << "FAILED (maker, line " << line << "): " << what << "\n";
}
#define CHECK(x) check((x), #x, __LINE__)

void shot(const QImage& img, const QString& name)
{
    const QString dir = qEnvironmentVariable("PEP_MAKER_SHOTS");
    if (dir.isEmpty())
        return;
    QDir().mkpath(dir);
    img.save(dir + "/" + name + ".png");
}

double brightness(const QImage& img, const QRectF& r)
{
    const QRect a = r.toAlignedRect() & img.rect();
    double s = 0;
    for (int y = a.top(); y <= a.bottom(); ++y)
        for (int x = a.left(); x <= a.right(); ++x)
            s += qGray(img.pixel(x, y));
    return s / std::max(1, a.width() * a.height());
}

// A made-up "photo": hills, sky and detail with a little noise.
QImage scene(int w, int h, int seed = 1)
{
    QImage img(w, h, QImage::Format_RGB32);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    QLinearGradient sky(0, 0, 0, h * 0.6);
    sky.setColorAt(0, QColor(80, 130, 200));
    sky.setColorAt(1, QColor(220, 225, 230));
    p.fillRect(img.rect(), sky);
    std::mt19937 rnd{unsigned(seed)};
    for (int l = 0; l < 4; ++l) {
        QPainterPath hill;
        hill.moveTo(0, h);
        for (int x = 0; x <= w; x += 8)
            hill.lineTo(x, h * (0.45 + 0.13 * l) + std::sin(x * 0.01 * (l + 1) + seed + l * 2) * h * 0.05);
        hill.lineTo(w, h);
        p.fillPath(hill, QColor(120 - l * 25, 140 - l * 20, 100 - l * 20));
    }
    for (int i = 0; i < 120; ++i) {
        const double x = rnd() % unsigned(w), y = h * 0.65 + rnd() % unsigned(h / 3);
        p.fillRect(QRectF(x, y, 3, 12), QColor(int(rnd() % 90), 60 + int(rnd() % 90), 40));
        p.fillRect(QRectF(x + 1, y - 4, 6, 6), QColor(150 + int(rnd() % 100), int(rnd() % 120), 40));
    }
    p.end();
    for (int y = 0; y < h; ++y) {
        QRgb* l = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const int n = int(rnd() % 9) - 4;
            l[x] = qRgb(std::clamp(qRed(l[x]) + n, 0, 255), std::clamp(qGreen(l[x]) + n, 0, 255), std::clamp(qBlue(l[x]) + n, 0, 255));
        }
    }
    return img;
}

} // namespace

class MakerChecks
{
public:
    static void portrait();
    static void sorting();
    static void fog();
    static void negative();
    static void repair();
    static void photoWindows();
};

void MakerChecks::portrait()
{
    // Five points alone (no AI): everything is where it should be, and only the face changes.
    QImage img(400, 500, QImage::Format_ARGB32_Premultiplied);
    img.fill(QColor(90, 110, 130));
    const std::array<QPointF, 5> pts{QPointF(150, 200), QPointF(250, 200), QPointF(200, 260), QPointF(165, 310), QPointF(235, 310)};
    {
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(214, 170, 145));
        p.drawEllipse(QPointF(200, 250), 120, 165);
        p.setBrush(QColor(190, 185, 160));
        p.drawEllipse(QRectF(168, 303, 64, 16));
        for (int i = 0; i < 2; ++i) {
            p.setBrush(QColor(215, 205, 200));
            p.drawEllipse(pts[size_t(i)], 20, 8);
            p.setBrush(QColor(80, 60, 45));
            p.drawEllipse(pts[size_t(i)], 7, 7);
        }
        p.setBrush(QColor(170, 90, 80));
        p.drawEllipse(QPointF(140, 270), 4, 4);
    }
    const Portrait::Marks m = Portrait::fromPoints(pts);
    CHECK(m.eye[0].boundingRect().contains(pts[0]) && m.lips.boundingRect().contains(QPointF(200, 310)) && !m.exact);
    const auto spots = Portrait::findSpots(img, m, 60);
    CHECK(!spots.empty() && std::hypot(spots[0].at.x() - 140, spots[0].at.y() - 270) < 6);
    const QImage out = Portrait::retouch(img, m, {{"blemishes", 60}, {"teeth", 80}, {"whites", 60}});
    CHECK(out.size() == img.size() && out.pixel(5, 5) == img.pixel(5, 5) && out.pixel(390, 480) == img.pixel(390, 480));
    CHECK(qGreen(out.pixel(140, 270)) > 145);
    const QImage kept = Portrait::retouch(img, m, {{"blemishes", 60}}, {QPointF(141, 270)});
    CHECK(qGreen(kept.pixel(140, 270)) < 100);
    CHECK(Portrait::retouch(img, m, {}) == img);
    shot(out, "portrait-drawn");

    const QString photo = qEnvironmentVariable("PEP_MAKER_FACE");
    if (photo.isEmpty() || !AiClient::hasTask(AiCatalog::kFaces))
        return;
    QImage face(photo);
    face = face.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    AiMake::Quiet quiet;
    QString why;
    const auto faces = AiMake::findFaces(face, quiet.runner(), &why, true);
    if (!why.isEmpty())
        QTextStream(stdout) << "faces: " << why << "\n";
    CHECK(!faces.isEmpty() && faces[0].mesh.size() == 478);
    if (faces.isEmpty())
        return;
    const Portrait::Marks real = Portrait::fromMesh(faces[0].mesh, faces[0].points);
    CHECK(real.exact && real.open[0] > 0.15 && real.open[1] > 0.15);
    QImage lines = face;
    {
        QPainter p(&lines);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(Qt::green, 1));
        for (const QPolygonF& g : {real.eye[0], real.eye[1], real.lips, real.mouth, real.oval, real.brow[0], real.brow[1]})
            p.drawPolygon(g);
        for (int i = 0; i < 2; ++i)
            p.drawEllipse(real.iris[size_t(i)], real.irisSize, real.irisSize);
    }
    QElapsedTimer t;
    t.start();
    const QImage better = Portrait::retouch(face, real, {{"teeth", 70}, {"whites", 60}, {"iris", 60}, {"circles", 70}, {"shine", 70}, {"blemishes", 50}, {"skin", 40}});
    QTextStream(stdout) << "retouch " << t.elapsed() << " ms\n";
    const QRect a = real.area() & face.rect();
    QImage sheet(a.width() * 3, a.height(), QImage::Format_RGB32);
    QPainter p(&sheet);
    p.drawImage(0, 0, face, a.x(), a.y(), a.width(), a.height());
    p.drawImage(a.width(), 0, better, a.x(), a.y(), a.width(), a.height());
    p.drawImage(a.width() * 2, 0, lines, a.x(), a.y(), a.width(), a.height());
    p.end();
    shot(sheet, "portrait-real");
}

void MakerChecks::sorting()
{
    std::vector<PhotoSort::Shot> shots;
    const QDateTime t0(QDate(2026, 6, 1), QTime(12, 0));
    auto soft = [](const QImage& i, int k) { return i.scaled(i.width() / k, i.height() / k, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).scaled(i.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation); };
    const QImage a = scene(960, 640, 1), b = [] { QImage i = scene(960, 640, 5); QPainter p(&i); p.fillRect(80, 60, 300, 520, QColor(200, 90, 60)); for (int k = 0; k < 40; ++k) p.fillRect(90 + k % 5 * 58, 80 + k / 5 * 60, 40, 40, QColor(40, 40, 60)); return i; }();
    // The same scene again: moved a little.
    QImage a2(a.size(), a.format());
    { QPainter p(&a2); p.drawImage(QRect(-8, -5, 980, 653), a); }
    shots.push_back(PhotoSort::look("1.jpg", a, t0));
    shots.push_back(PhotoSort::look("2.jpg", soft(a2, 5), t0.addSecs(3)));
    shots.push_back(PhotoSort::look("3.jpg", b, t0.addSecs(600)));
    shots.push_back(PhotoSort::look("4.jpg", soft(b, 6), t0.addSecs(3000)));
    QImage dark(a.size(), a.format());
    dark.fill(QColor(4, 4, 6));
    shots.push_back(PhotoSort::look("5.jpg", dark, t0.addSecs(9000)));
    for (const auto& s : shots)
        QTextStream(stdout) << s.path << " sharp " << s.sharp << "\n";
    PhotoSort::judge(shots, {});
    CHECK(shots[0].group == shots[1].group && shots[2].group != shots[0].group);
    CHECK(shots[0].best && shots[0].verdict == 1 && shots[1].verdict == -1 && shots[1].why.contains("Blurry"));
    CHECK(shots[2].verdict == 1 && shots[4].verdict == -1);
    PhotoSort::Rules all;
    all.similar = false;
    all.blurry = 0;
    all.exposure = false;
    PhotoSort::judge(shots, all);
    CHECK(shots[1].verdict == 1 && shots[4].verdict == 1);
}

void MakerChecks::fog()
{
    const QImage pic = scene(900, 600);
    const QImage depth = DepthTools::flatGround(pic.size(), 0.45).scaled(pic.size());
    CHECK(qGray(depth.pixel(450, 590)) > 220 && qGray(depth.pixel(450, 100)) < 10);
    QElapsedTimer t;
    t.start();
    const QImage f = DepthTools::fog(pic, depth, {{"density", 70}, {"start", 10}, {"low", 30}, {"horizon", 45}, {"patches", 40}, {"size", 50}, {"glow", 30}, {"color", "#d8dde4"}, {"seed", 3}});
    QTextStream(stdout) << "fog " << t.elapsed() << " ms\n";
    CHECK(f.size() == pic.size() && qAlpha(f.pixel(450, 290)) > qAlpha(f.pixel(450, 590)) + 40);
    QImage both = pic;
    { QPainter p(&both); p.drawImage(0, 0, f); }
    shot(both, "fog");
    const QImage r = DepthTools::range(depth, 0, 30, 10);
    CHECK(qGray(r.pixel(450, 595)) > 240 && qGray(r.pixel(450, 100)) == 0);
}

void MakerChecks::negative()
{
    // A color negative made from a picture: each layer of dye the other way round, through orange film.
    const QImage pic = scene(700, 480);
    QImage neg(pic.width() + 80, pic.height() + 80, QImage::Format_RGB32);
    const double base[3] = {0.86, 0.52, 0.34};
    neg.fill(QColor::fromRgbF(float(base[0]), float(base[1]), float(base[2])));
    for (int y = 0; y < pic.height(); ++y)
        for (int x = 0; x < pic.width(); ++x) {
            const QColor c(pic.pixel(x, y));
            const double v[3] = {c.redF(), c.greenF(), c.blueF()};
            int o[3];
            for (int i = 0; i < 3; ++i) {
                const double density = 0.12 + 1.1 * v[i] * (i == 2 ? 1.1 : 1);
                o[i] = int(std::pow(std::pow(base[i], 2.2) * std::pow(10, -density * 0.8), 1 / 2.2) * 255);
            }
            neg.setPixel(x + 40, y + 40, qRgb(o[0], o[1], o[2]));
        }
    CHECK(FilmNegative::looksLikeOne(neg) && !FilmNegative::looksLikeOne(pic));
    const QColor found = FilmNegative::findBase(neg);
    CHECK(std::abs(found.redF() - base[0]) < 0.05 && std::abs(found.blueF() - base[2]) < 0.05);
    const QJsonObject set = FilmNegative::measured(neg, {{"kind", 0}, {"base", found.name()}});
    auto f = Filters::util::toF(neg.convertToFormat(QImage::Format_ARGB32_Premultiplied));
    FilmNegative::run(f, set);
    QImage out = neg.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    Filters::util::fromF(f, out);
    shot(neg, "negative-before");
    shot(out, "negative-after");
    // The sky is blue again, and brighter than the hills.
    const QColor sky(out.pixel(390, 80)), hill(out.pixel(390, 440));
    CHECK(sky.blue() > sky.red() + 25);
    CHECK(sky.lightness() > hill.lightness() + 25);
}

void MakerChecks::repair()
{
    const QImage pic = scene(1200, 800, 2);
    QImage old = pic.copy();
    {
        QPainter p(&old);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(245, 242, 235), 2.4));
        p.drawLine(QPointF(200, 0), QPointF(260, 800));
        p.drawPolyline(QPolygonF{QPointF(700, 60), QPointF(820, 260), QPointF(800, 520), QPointF(900, 760)});
        p.setPen(QPen(QColor(20, 18, 16), 2));
        p.drawLine(QPointF(1000, 100), QPointF(1100, 420));
        std::mt19937 rnd{4};
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(240, 240, 235));
        for (int i = 0; i < 40; ++i)
            p.drawEllipse(QPointF(rnd() % 1200, rnd() % 800), 2.5, 2);
    }
    QElapsedTimer t;
    t.start();
    const QImage mask = PhotoRepair::findDamage(old, 55, 6, true, true);
    const qint64 t1 = t.restart();
    CHECK(mask.size() == old.size());
    int hits = 0, asked = 0;
    for (int y = 10; y < 790; y += 10) {
        ++asked;
        hits += qGray(mask.pixel(int(200 + 60.0 * y / 800), y)) > 127;
    }
    QImage wide;
    const QImage fixed = PhotoRepair::fillNarrow(old, mask, PhotoRepair::narrowReach(old.size()), &wide);
    QTextStream(stdout) << "repair: found " << hits << "/" << asked << ", " << t1 << " + " << t.elapsed() << " ms\n";
    CHECK(hits > asked * 0.85);
    double before = 0, after = 0;
    int marked = 0;
    for (int y = 0; y < 800; y += 2)
        for (int x = 0; x < 1200; x += 2) {
            before += std::abs(qGray(old.pixel(x, y)) - qGray(pic.pixel(x, y)));
            after += std::abs(qGray(fixed.pixel(x, y)) - qGray(pic.pixel(x, y)));
            marked += qGray(mask.pixel(x, y)) > 127;
        }
    CHECK(after < before * 0.6);
    QTextStream(stdout) << "error " << before << " -> " << after << ", marked " << marked * 100.0 / 240000 << " %\n";
    shot(old, "repair-before");
    shot(mask, "repair-mask");
    shot(fixed, "repair-after");
    QImage faded = pic.copy();
    for (int y = 0; y < 800; ++y)
        for (int x = 0; x < 1200; ++x) {
            const QRgb c = pic.pixel(x, y);
            faded.setPixel(x, y, qRgb(110 + qRed(c) * 110 / 255, 90 + qGreen(c) * 100 / 255, 70 + qBlue(c) * 80 / 255));
        }
    const QImage fresh = PhotoRepair::unfade(faded, 100, {});
    CHECK(brightness(fresh, QRectF(0, 700, 1200, 90)) < brightness(faded, QRectF(0, 700, 1200, 90)) - 20);
    shot(faded, "unfade-before");
    shot(fresh, "unfade-after");
}

void MakerChecks::photoWindows()
{
    auto look = [](PreviewDialog& d, const QString& name) {
        d.show();
        QTest::qWait(80);
        d.waitForTest();
        shot(d.grab().toImage(), "window-" + name);
    };
    const QString photo = qEnvironmentVariable("PEP_MAKER_FACE");
    const QImage face = photo.isEmpty() ? scene(700, 500) : QImage(photo).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    std::vector<Portrait::Marks> marks;
    if (!photo.isEmpty() && AiClient::hasTask(AiCatalog::kFaces)) {
        AiMake::Quiet quiet;
        QString why;
        for (const auto& f : AiMake::findFaces(face, quiet.runner(), &why, true))
            marks.push_back(Portrait::fromMesh(f.mesh, f.points));
    }
    {
        PortraitDialog d(face, marks);
        look(d, "portrait");
        QRect r;
        if (!marks.empty())
            CHECK(!d.result(&r).isNull() && face.rect().contains(r) && r.width() < face.width());
        d.accept();
    }
    {
        PortraitDialog d(face, {}); // by hand
        look(d, "portrait-hand");
    }
    const QImage pic = scene(1200, 800);
    {
        FogDialog d(pic, [](const QString&, QWidget*, QString* why) { *why = "Cancelled."; return QImage(); }, false);
        look(d, "fog");
        CHECK(d.result().size() == pic.size() && qAlpha(d.result().pixel(600, 380)) > 40);
    }
    {
        QImage old = pic;
        QPainter p(&old);
        p.setPen(QPen(Qt::white, 3));
        p.drawLine(300, 0, 340, 800);
        p.end();
        RepairDialog d(old);
        look(d, "repair");
        CHECK(qGray(d.damage().pixel(320, 400)) > 0);
        MainWindow w;
        QString why;
        const QImage fixed = w.repaired(old, d.damage(), 0, &why);
        CHECK(qAlpha(fixed.pixel(320, 400)) == 255 && qAlpha(fixed.pixel(600, 100)) == 0);
        CHECK(std::abs(qGray(fixed.pixel(320, 400)) - qGray(pic.pixel(320, 400))) < 25);
    }
    {
        QImage neg = pic;
        neg.invertPixels();
        NegativeDialog d(neg, {});
        look(d, "negative");
        const QJsonObject p = d.params();
        CHECK(p.contains("low") && p.contains("base"));
        NegativeDialog again(neg, p);
        CHECK(again.params() == p);
    }
    QTemporaryDir dir;
    QStringList files;
    for (int i = 0; i < 5; ++i) {
        QImage s = scene(1200, 800, i < 3 ? 1 : 9);
        if (i >= 3)
            s = s.mirrored(true, false);
        if (i == 1)
            s = s.scaled(200, 133, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).scaled(1200, 800, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        files << dir.filePath(QString("IMG_%1.jpg").arg(100 + i));
        s.save(files.last(), nullptr, 95);
    }
    if (!photo.isEmpty())
        files << photo;
    PhotoSortDialog d;
    d.setPhotos(files);
    d.show();
    d.waitForTest();
    shot(d.grab().toImage(), "window-sort");
    CHECK(int(d.shots().size()) == files.size());
    CHECK(d.chosen(-1).contains(files[1]) && d.chosen(1).size() >= 2);
}

int runMakerChecks()
{
    s_failed = 0;
    if (qEnvironmentVariableIsSet("PEP_MAKER_SHOTS"))
        Theme::apply(*qApp);
    const QStringList only = qEnvironmentVariable("PEP_MAKER").split(',', Qt::SkipEmptyParts);
    auto part = [&](const char* name, void (*fn)()) {
        if (!only.isEmpty() && !only.contains(name))
            return;
        QElapsedTimer t;
        t.start();
        fn();
        QTextStream(stdout) << "maker " << name << ": " << t.elapsed() << " ms\n";
    };
    part("portrait", MakerChecks::portrait);
    part("sorting", MakerChecks::sorting);
    part("fog", MakerChecks::fog);
    part("negative", MakerChecks::negative);
    part("repair", MakerChecks::repair);
    part("photowindows", MakerChecks::photoWindows);
    return s_failed;
}
