// Checks for the photo helpers (portraits, sorting a shoot, fog, repair, negatives), print and share, textures and
// pixel art, and the drawing and motion tools that came with them.
#include "DepthTools.h"
#include "FilmNegative.h"
#include "FilterUtil.h"
#include "Collage.h"
#include "GroupShot.h"
#include "Lithophane.h"
#include "CraftPattern.h"
#include "Pages.h"
#include "Mockup.h"
#include "model/ModelImport.h"
#include "Watermark.h"
#include "Filters.h"
#include "PixelArt.h"
#include "SpriteAnim.h"
#include "SpriteSheet.h"
#include "panels/SpritePanel.h"
#include "TextureSet.h"
#include "dialogs/GameDialogs.h"
#include "panels/PixelArtPanel.h"
#include "tools/TileTool.h"
#include "QrCode.h"
#include "CanvasView.h"
#include "Document.h"
#include "PsdFormat.h"
#include "dialogs/CraftDialog.h"
#include "dialogs/GrabDialogs.h"
#include "dialogs/HidePrivateDialog.h"
#include "dialogs/GroupShotDialog.h"
#include "dialogs/LithophaneDialog.h"
#include "dialogs/PhoneHdrDialog.h"
#include "Channels.h"
#include "ColorProfiles.h"
#include "ExifData.h"
#include "HighBit.h"
#include "PhotoInfo.h"
#include "dialogs/MockupDialog.h"
#include "dialogs/ShareDialogs.h"
#include "dialogs/StickerDialog.h"
#include "ExportFiles.h"
#include "ImageOps.h"
#include "Lessons.h"
#include "MainWindow.h"
#include "PhotoInfo.h"
#include "PhotoRepair.h"
#include "PhotoSort.h"
#include "Theme.h"
#include "Portrait.h"
#include "dialogs/MaskCanvas.h"
#include "dialogs/PhotoHelpers.h"
#include "dialogs/PhotoSortDialog.h"
#include "MotionChecks.h"
#include "PaperChecks.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "ai/AiMake.h"

#include <QApplication>
#include <QBuffer>
#include <QComboBox>
#include <QFileInfo>
#include <QPushButton>
#include <QTreeWidget>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QDir>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QListWidget>
#include <QPainter>
#include <QTemporaryDir>
#include <QSet>
#include <QTextStream>
#include <QtTest/QTest>

#include <cmath>
#include <random>
#include <set>
#include <unordered_set>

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
    static void group();
    static void fog();
    static void negative();
    static void repair();
    static void photoWindows();
    static void mockups();
    static void lithophane();
    static void phoneHdr();
    static void craft();
    static void craftWindow();
    static void hide();
    static void qr();
    static void share();
    static void stickers();
    static void textures();
    static void sprites();
    static void animations();
    static void pixels();
    static void tiles();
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

// A design with a frame, a circle and words, to see where it ends up.
QImage poster(int w, int h)
{
    QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    QLinearGradient g(0, 0, w, h);
    g.setColorAt(0, QColor(240, 110, 70));
    g.setColorAt(1, QColor(70, 60, 160));
    p.setBrush(g);
    p.setPen(Qt::NoPen);
    p.drawRoundedRect(QRectF(0, 0, w, h), w * 0.06, w * 0.06);
    p.setBrush(QColor(255, 225, 120));
    p.drawEllipse(QPointF(w * 0.5, h * 0.42), std::min(w, h) * 0.24, std::min(w, h) * 0.24);
    QFont f("Inter");
    f.setBold(true);
    f.setPixelSize(int(std::min(w, h) * 0.17));
    p.setFont(f);
    p.setPen(Qt::white);
    p.drawText(QRectF(0, h * 0.68, w, h * 0.25), Qt::AlignCenter, "SUMMER");
    return img;
}

void MakerChecks::mockups()
{
    const QImage design = poster(900, 1100);
    for (const Mockup::Kind& k : Mockup::kinds()) {
        QElapsedTimer t;
        t.start();
        const QJsonObject set{{"kind", k.id}, {"color", k.color}};
        const auto frame = Mockup::shape(set, 900.0 / 1100, QSize(800, 600), 2);
        const qint64 t1 = t.restart();
        const Mockup::Result r = Mockup::color(*frame, design, set);
        QTextStream(stdout) << k.id << " " << t1 << " + " << t.elapsed() << " ms\n";
        QImage both = r.object;
        { QPainter p(&both); p.drawImage(0, 0, r.design); }
        shot(both, QString("mockup-") + k.id);
        int inked = 0;
        for (int y = 0; y < 600; y += 5)
            for (int x = 0; x < 800; x += 5)
                inked += qAlpha(r.design.pixel(x, y)) > 128;
        CHECK(inked > 1200 && inked < 14000);
        CHECK(qAlpha(r.design.pixel(3, 3)) == 0);
    }
}

// HDR photos for phones. PEP_HDR_FILES=<dir> keeps the files, to look at them with other programs.
void MakerChecks::phoneHdr()
{
    QTemporaryDir tmp;
    const QString own = qEnvironmentVariable("PEP_HDR_FILES");
    if (!own.isEmpty())
        QDir().mkpath(own);
    const QDir dir(own.isEmpty() ? tmp.path() : own);
    auto bytes = [](const QString& path) {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    };
    // Brightness (1 = white) in the middle of an area, as an HDR screen shows the file.
    auto lit = [&](const QString& path, const QRect& r, int c = 1) {
        const QImage f = UltraHdr::shown(QImage(path), UltraHdr::read(bytes(path)));
        return double(reinterpret_cast<const float*>(f.constScanLine(r.center().y()))[r.center().x() * 4 + c]);
    };
    auto close = [](double a, double b, double by) { return std::abs(a - b) <= by; };

    // Grey steps, white and a strong red.
    QImage img(2000, 1200, QImage::Format_RGB32);
    img.fill(QColor(60, 60, 60));
    const QRect white(1500, 100, 300, 300), pale(1100, 100, 300, 300), mid(700, 100, 300, 300), red(300, 100, 300, 300), white2(1500, 700, 300, 300);
    {
        QPainter p(&img);
        p.fillRect(white, Qt::white);
        p.fillRect(white2, Qt::white);
        p.fillRect(pale, QColor(225, 225, 225));
        p.fillRect(mid, QColor(150, 150, 150));
        p.fillRect(red, QColor(255, 20, 20));
    }
    Document doc(img);
    UltraHdr::Photo photo = UltraHdr::of(doc);
    CHECK(photo.deep.isNull() && photo.kept.isNull() && photo.selection.isNull() && ColorProfiles::isSrgb(photo.icc));
    QJsonObject v{{"source", "glow"}, {"times", 4.}, {"start", 75}};
    const int size = UltraHdr::mapSize(img.size());
    UltraHdr::GainMap g = UltraHdr::make(photo, v, size);
    CHECK(g.map.size() == QSize(1000, 600) && g.map.isGrayscale() && close(g.full, 2, 0.01));
    std::vector<PsdKeep::Resource> info = PhotoInfo::withDetails({}, [] { PhotoInfo::Details d; d.author = "Someone"; d.title = "Steps"; return d; }());
    QString error;
    const QString file = dir.filePath("steps.jpg");
    CHECK(UltraHdr::save(photo, g, file, {92, 0, 240, info}, &error));
    // Older programs see the same photo, with its notes.
    const QImage plain(file);
    CHECK(plain.size() == img.size() && close(qRed(plain.pixel(mid.center())), 150, 2) && qRed(plain.pixel(white.center())) >= 254);
    CHECK(close(plain.dotsPerMeterX(), 240 / 0.0254, 40));
    CHECK(PhotoInfo::details(PhotoInfo::read(file)).author == "Someone" && PhotoInfo::details(PhotoInfo::read(file)).title == "Steps");
    CHECK(ColorProfiles::isSrgb(ColorProfiles::readEmbedded(file)));
    const UltraHdr::GainMap back = UltraHdr::read(bytes(file));
    CHECK(back.map.size() == g.map.size() && close(back.full, g.full, 1e-4) && close(back.max[0], g.max[0], 1e-4) && close(back.offsetHdr[2], 1 / 64., 1e-5));
    CHECK(close(lit(file, white), 4, 0.1) && close(lit(file, mid), 0.305, 0.02) && lit(file, pale) > 0.95 && lit(file, pale) < 1.4 && lit(file, red, 0) < 1.1);
    // The same from the notes for Android 14 alone (without the ISO ones).
    QByteArray xmpOnly = bytes(file);
    xmpOnly.replace("urn:iso:std:iso:ts", "urn:xxx:std:iso:ts");
    const UltraHdr::GainMap other = UltraHdr::read(xmpOnly);
    CHECK(close(other.full, back.full, 1e-4) && close(other.max[0], back.max[0], 1e-4) && other.map == back.map);
    CHECK(UltraHdr::read(bytes(file).left(3000)).isNull() && UltraHdr::read({}).isNull());

    v["colored"] = true;
    CHECK(UltraHdr::save(photo, UltraHdr::make(photo, v, size), dir.filePath("colored.jpg"), {92, 0, 72, {}}, &error) && lit(dir.filePath("colored.jpg"), red, 0) > 3.8);
    // Only inside a selection.
    QImage sel(img.size(), QImage::Format_Grayscale8);
    sel.fill(0);
    {
        QPainter p(&sel);
        p.fillRect(white.adjusted(-40, -40, 40, 40), Qt::white);
    }
    doc.setSelection(sel);
    photo = UltraHdr::of(doc);
    v = {{"source", "glow"}, {"times", 8.}, {"start", 75}, {"inside", true}};
    const QString inside = dir.filePath("inside.jpg");
    CHECK(UltraHdr::save(photo, UltraHdr::make(photo, v, size), inside, {90, 1000, 72, {}}, &error) && QImage(inside).size() == QSize(1000, 600));
    CHECK(close(lit(inside, QRect(white.topLeft() / 2, white.size() / 2)), 8, 0.3) && close(lit(inside, QRect(white2.topLeft() / 2, white2.size() / 2)), 1, 0.03));
    // Nothing bright: no glow.
    QImage dark(300, 200, QImage::Format_RGB32);
    dark.fill(QColor(90, 80, 70));
    CHECK(!UltraHdr::make(UltraHdr::of(Document(dark)), {{"source", "glow"}, {"start", 75}, {"times", 4}}, 300).glows());

    // Opening such a photo keeps the glow for the next time, as long as the picture is still the same one.
    std::unique_ptr<Document> opened(Document::load(file, &error));
    CHECK(opened && !UltraHdr::of(*opened).kept.isNull());
    CHECK(opened->root()->psdKeep && !PhotoInfo::xmp(opened->root()->psdKeep->resources).contains("hdrgm") && !PhotoInfo::xmp(opened->root()->psdKeep->resources).contains("GainMap"));
    CHECK(opened->save(dir.filePath("plain.jpg"), 90, &error, true) && !UltraHdr::looksLike(bytes(dir.filePath("plain.jpg"))));
    photo = UltraHdr::of(*opened);
    const QString again = dir.filePath("again.jpg");
    CHECK(UltraHdr::save(photo, UltraHdr::make(photo, {{"source", "kept"}}, size), again, {92, 0, 72, opened->root()->psdKeep->resources}, &error));
    CHECK(close(lit(again, white), 4, 0.1) && PhotoInfo::details(PhotoInfo::read(again)).title == "Steps" && bytes(again).count("<Container:Directory") == 1);
    ImageOps::flipCanvas(opened.get(), true);
    CHECK(UltraHdr::of(*opened).kept.isNull());

    // A file made with Google's own library, taken with the phone held upright: the light at the top left comes out top right.
    const QString google = QString(PEP_FIXTURES) + "/files/google-ultrahdr.jpg";
    opened.reset(Document::load(google, &error));
    CHECK(opened && opened->size() == QSize(160, 240));
    if (opened) {
        photo = UltraHdr::of(*opened);
        const QImage f = UltraHdr::shown(photo.sdr, photo.kept);
        auto at = [&](int x, int y) { return double(reinterpret_cast<const float*>(f.constScanLine(y))[x * 4 + 1]); };
        CHECK(close(at(119, 50), 4, 0.3) && close(at(40, 200), 0.2, 0.03) && close(at(40, 50), 0.2, 0.03));
    }

    // 32 bits: real values above white, every color with its own glow.
    QImage deep(1200, 800, QImage::Format_RGBA32FPx4_Premultiplied);
    const float lights[4][3] = {{0.2f, 0.2f, 0.2f}, {3, 3, 3}, {4, 1.5f, 0.1f}, {40, 40, 40}}; // linear
    for (int y = 0; y < 800; ++y)
        for (int x = 0; x < 1200; ++x) {
            float* f = reinterpret_cast<float*>(deep.scanLine(y)) + x * 4;
            for (int c = 0; c < 3; ++c)
                f[c] = HighBit::fromLinear(lights[x / 300][c]);
            f[3] = 1;
        }
    auto wide = [](Document& d, const QImage& px) {
        HighBit::setHi(d.root()->children.front().get(), px, 32);
        ColorSetup cs = Channels::setup(&d);
        cs.depth = 32;
        d.root()->colorSetup = std::make_shared<const ColorSetup>(cs);
        d.refresh();
    };
    Document hdr(QImage(1200, 800, QImage::Format_RGB32));
    wide(hdr, deep.copy(0, 0, 900, 800).copy(0, 0, 1200, 800)); // (the last part empty)
    photo = UltraHdr::of(hdr);
    CHECK(!photo.deep.isNull());
    const QString range = dir.filePath("range.jpg");
    CHECK(UltraHdr::save(photo, UltraHdr::make(photo, {{"source", "range"}, {"times", 8.}}, 1200), range, {95, 0, 72, {}}, &error));
    auto strip = [](int i) { return QRect(i * 300, 200, 300, 300); };
    CHECK(close(lit(range, strip(1)), 3, 0.15) && close(lit(range, strip(2), 0), 4, 0.25) && close(lit(range, strip(2), 1), 1.5, 0.12) && lit(range, strip(2), 2) < 0.16);
    CHECK(close(lit(range, strip(0)), 0.2, 0.02));
    wide(hdr, deep); // far too bright for the screen: squeezed, in order
    photo = UltraHdr::of(hdr);
    CHECK(UltraHdr::save(photo, UltraHdr::make(photo, {{"source", "range"}, {"times", 8.}}, 1200), range, {95, 0, 72, {}}, &error));
    CHECK(close(lit(range, strip(3)), 8, 0.4) && lit(range, strip(1)) > 1.8 && lit(range, strip(1)) < 3);

    // Other color profiles become Display P3.
    Document adobe(img);
    ColorSetup cs = Channels::setup(&adobe);
    cs.icc = ColorProfiles::builtinRgb("adobergb");
    adobe.root()->colorSetup = std::make_shared<const ColorSetup>(cs);
    photo = UltraHdr::of(adobe);
    CHECK(ColorProfiles::sameColors(photo.icc, ColorProfiles::builtinRgb("p3")) && !photo.ownColors);
    CHECK(UltraHdr::save(photo, UltraHdr::make(photo, v, size), dir.filePath("p3.jpg"), {92, 0, 72, {}}, &error));

    // The window.
    const std::unique_ptr<Document> night = Lessons::practice("evening");
    QSettings().remove("dialogs/phonehdr");
    PhoneHdrDialog d(UltraHdr::of(*night), {}, 72, dir.path(), "evening");
    d.show();
    for (int look = 0; look < 3; ++look) {
        d.set("look", look);
        d.waitForTest();
        shot(d.grab().toImage(), QString("window-phonehdr-%1").arg(look));
        shot(d.canvas()->picture(), QString("phonehdr-%1").arg(look));
    }
    CHECK(d.save(dir.filePath("evening.jpg"), &error) && UltraHdr::read(bytes(dir.filePath("evening.jpg"))).glows());
    PhoneHdrDialog none(UltraHdr::of(Document(dark)), {}, 72, dir.path(), "dark");
    none.waitForTest();
    CHECK(!none.save(dir.filePath("dark.jpg"), &error) && !QFile::exists(dir.filePath("dark.jpg")));

    // A large photo doesn't take long.
    QImage large = scene(6000, 4000);
    Document big(large);
    QElapsedTimer t;
    t.start();
    photo = UltraHdr::of(big);
    g = UltraHdr::make(photo, {{"source", "glow"}, {"times", 4}, {"start", 60}}, UltraHdr::mapSize(large.size()));
    const qint64 made = t.elapsed();
    CHECK(UltraHdr::save(photo, g, dir.filePath("large.jpg"), {92, 0, 72, {}}, &error));
    QTextStream(stdout) << "  24 megapixels: worked out in " << made << " ms, saved after " << t.elapsed() << " ms\n";
}

void MakerChecks::lithophane()
{
    using namespace Lithophane;
    // What a slicer needs: every edge belongs to exactly two triangles that run around it in opposite directions.
    auto closed = [](const Mesh& m) {
        std::unordered_set<quint64> edges;
        edges.reserve(m.triangles.size() * 3);
        for (const auto& t : m.triangles)
            for (int i = 0; i < 3; ++i) {
                if (m.points[t[i]] == m.points[t[(i + 1) % 3]] || !edges.insert(quint64(t[i]) << 32 | t[(i + 1) % 3]).second)
                    return false;
            }
        for (const quint64 e : edges)
            if (!edges.count(e << 32 | e >> 32))
                return false;
        return true;
    };
    // Dark on the left, light on the right, see-through (= white) in one corner.
    QImage steps(300, 200, QImage::Format_ARGB32_Premultiplied);
    steps.fill(Qt::black);
    {
        QPainter p(&steps);
        p.fillRect(100, 0, 100, 200, QColor(188, 188, 188)); // half as much light as white
        p.fillRect(200, 0, 100, 200, Qt::white);
        p.setCompositionMode(QPainter::CompositionMode_Clear);
        p.fillRect(250, 0, 50, 50, Qt::white);
    }
    for (const char* shape : {"flat", "curved", "lamp"})
        for (int frame : {0, 4})
            for (int more = 0; more < 2; ++more) {
                const Settings s = Settings::from({{"shape", shape}, {"width", 60}, {"across", 40}, {"frame", frame}, {"foot", more > 0}, {"lying", true}, {"curve", more ? 180 : 60},
                                                   {"detail", more ? 1 : 2}, {"sharpen", more ? 100 : 0}, {"smooth", more ? 50 : 0}});
                const Mesh m = build(steps, s);
                CHECK(closed(m));
                CHECK(m.volume > 1 && m.volume < 60);
                if (s.shape == Lamp)
                    CHECK(m.size[0] < 40.01 && m.size[0] > (frame ? 39.9 : 35.5) && m.size[2] < 40.01);
                else if (s.shape == Flat)
                    CHECK(std::abs(m.size[0] - 60) < 0.01);
            }
    const Settings s = Settings::from({{"shape", "flat"}, {"width", 60}, {"frame", 0}, {"foot", false}, {"sharpen", 0}});
    // As much light as in the photo, on top of the little that always comes through.
    CHECK(std::abs(thickness(1, s) - 0.8) < 1e-9 && std::abs(thickness(0, s) - 3) < 1e-9);
    const double least = light(3, s);
    CHECK(least > 0.02 && least < 0.12 && std::abs((light(thickness(0.5, s), s) - least) / (1 - least) - 0.5) < 1e-6);
    const Mesh m = build(steps, s);
    CHECK(std::abs(m.size[1] - 40) < 0.01 && std::abs(m.size[2] - 3) < 0.01);
    auto deep = [&](double x, double y) { // of the front at this place
        double best = 1e9, z = 0;
        for (size_t i = 0; i < m.places.size(); ++i) {
            const double d = std::hypot(m.points[i][0] - x, m.points[i][1] - y);
            if (d < best) {
                best = d;
                z = m.points[i][2];
            }
        }
        return z;
    };
    CHECK(std::abs(deep(-20, 20) - 3) < 0.01 && std::abs(deep(20, 20) - 0.8) < 0.01 && std::abs(deep(25, 35) - 0.8) < 0.01);
    CHECK(std::abs(deep(0, 20) - thickness(0.503, s)) < 0.03);
    CHECK(std::abs(m.volume - (3 + 0.8 + thickness(0.503, s)) * 20 * 40 / 1000) < 0.05);

    // A pale photo uses all of the plastic, unless it shouldn't.
    QImage pale(300, 200, QImage::Format_RGB32);
    pale.fill(QColor(120, 120, 120));
    QPainter(&pale).fillRect(0, 0, 150, 200, QColor(160, 160, 160));
    for (const bool on : {true, false}) {
        const Mesh q = build(pale, Settings::from({{"width", 60}, {"frame", 0}, {"foot", false}, {"sharpen", 0}, {"stretch", on}}));
        CHECK(on ? std::abs(q.size[2] - 3) < 0.01 : q.size[2] < 2.5);
    }

    // Other programs read the files, with the same size and standing up.
    QTemporaryDir dir;
    const QImage photo = scene(900, 600);
    for (const char* ending : {"stl", "3mf"})
        for (const char* shape : {"flat", "lamp"}) {
            const Settings one = Settings::from({{"shape", shape}, {"width", 60}, {"across", 50}, {"detail", 2}});
            const Mesh made = build(photo, one);
            const QString path = dir.filePath(QString("%1.%2").arg(shape, ending));
            QFile f(path);
            CHECK(f.open(QIODevice::WriteOnly));
            f.write(file(made, one, ending));
            f.close();
            QString why;
            const auto back = ModelImport::read(path, &why);
            CHECK(back != nullptr);
            if (!back)
                continue;
            CHECK(back->triangles.size() == qsizetype(made.triangles.size()));
            QVector3D size = back->high - back->low;
            // (Our reader may stand it up: height is y or z.)
            const QList<double> got = {size.x(), std::max(size.y(), size.z())};
            CHECK(std::abs(got[0] / got[1] - made.size[0] / std::max(made.size[1], made.size[2])) < 0.02);
        }

    // The preview: the light side glows, from the front it isn't mirrored, and the lamp has no gap at its seam.
    const Preview flat(steps, Settings::from({{"shape", "flat"}, {"frame", 0}, {"foot", false}}));
    const QImage lit = flat.draw(0, 0, true, QSize(600, 400));
    CHECK(brightness(lit, QRectF(80, 150, 60, 60)) < 90 && brightness(lit, QRectF(450, 180, 60, 60)) > 200);
    shot(lit, "lithophane-steps");
    for (const char* shape : {"flat", "curved", "lamp"}) {
        QElapsedTimer t;
        t.start();
        const Preview p(photo, Settings::from({{"shape", shape}}));
        const qint64 made = t.restart();
        const QImage on = p.draw(shape == QString("lamp") ? 160 : -20, 10, true, QSize(1300, 1000));
        QTextStream(stdout) << "  lithophane " << shape << ": preview " << made << " ms, turned " << t.elapsed() << " ms\n";
        shot(on, QString("lithophane-") + shape);
        shot(p.draw(-20, 10, false, QSize(1300, 1000)), QString("lithophane-%1-off").arg(shape));
    }

    // The window.
    LithophaneDialog d(photo, dir.path(), "photo");
    d.show();
    QTest::qWait(60);
    for (const char* shape : {"flat", "curved", "lamp"}) {
        d.set("shape", shape);
        d.waitForTest();
        shot(d.grab().toImage(), QString("window-lithophane-") + shape);
    }
    d.set("shape", "flat");
    d.set("thick", 2.4);
    d.waitForTest();
    CHECK(std::abs(d.num("thick") - 2.4) < 1e-9);
    const QImage before = d.canvas()->picture();
    emit d.canvas()->pressed(QPointF(300, 300), {});
    emit d.canvas()->dragged(QPointF(500, 300));
    d.waitForTest();
    CHECK(d.canvas()->picture() != before);
    QString why;
    QElapsedTimer t;
    t.start();
    CHECK(d.save(dir.filePath("full.3mf"), &why) && why.isEmpty() && QFileInfo(dir.filePath("full.3mf")).size() > 100000);
    QTextStream(stdout) << "  lithophane saved in " << t.elapsed() << " ms, " << QFileInfo(dir.filePath("full.3mf")).size() / 1024 << " KB\n";
    CHECK(!d.save(dir.filePath("no/such/folder.stl"), &why) && !why.isEmpty());
    // Real files for a real slicer.
    if (const QString out = qEnvironmentVariable("PEP_LITHOPHANE_FILES"); !out.isEmpty()) {
        QDir().mkpath(out);
        for (const char* shape : {"flat", "curved", "lamp"}) {
            d.set("shape", shape);
            CHECK(d.save(out + "/" + shape + ".stl", &why) && d.save(out + "/" + shape + ".3mf", &why));
        }
    }
}

void MakerChecks::qr()
{
    // (Codes in every size and look were read back with another program, zxing.)
    const Qr::Code c = Qr::encode("https://example.com/a?b=1", 1);
    CHECK(c.size == 25 && c.at(0, 0) && c.at(6, 6) && !c.at(7, 7) && c.at(8, c.size - 8));
    CHECK(Qr::encode(QByteArray(2953, 'x'), 0).size == 177 && Qr::encode(QByteArray(2954, 'x'), 0).size == 0);
    CHECK(Qr::content({{"kind", 1}, {"network", "My;Net"}, {"password", "a:b"}}) == "WIFI:T:WPA;S:My\\;Net;P:a\\:b;;");
    CHECK(Qr::content({{"kind", 2}, {"name", "Ann Lee"}, {"phone", "123"}}).contains("N:Lee;Ann;;;"));
    int i = 0;
    for (const QByteArray& t : {QByteArray("https://example.com/a?b=1"), QByteArray("Gr\xC3\xBC\xC3\x9F" "e"), QByteArray(300, 'a'), QByteArray(1200, 'Q')})
        for (int style = 0; style < 3; ++style)
            shot(Qr::draw(Qr::encode(t, 1), {{"style", style}, {"dark", "#103060"}}, 1200), QString("qr-%1-%2").arg(i++ / 3).arg(style));
    QImage logo(80, 80, QImage::Format_ARGB32);
    logo.fill(Qt::red);
    QByteArray png;
    QBuffer b(&png);
    b.open(QIODevice::WriteOnly);
    logo.save(&b, "PNG");
    shot(Qr::draw(Qr::encode("https://example.com/a?b=1", 3), {{"style", 1}, {"logo", QString::fromLatin1(png.toBase64())}}, 800), "qr-logo");
}

void MakerChecks::share()
{
    // Watermark: where it should be, and nowhere else.
    QImage gray(600, 400, QImage::Format_ARGB32_Premultiplied);
    gray.fill(QColor(100, 100, 100));
    QImage w = Watermark::apply(gray, {{"text", "ME"}, {"font", "Inter"}, {"size", 20}, {"opacity", 80}, {"place", 8}, {"margin", 5}});
    CHECK(w.copy(0, 0, 300, 400) == gray.copy(0, 0, 300, 400) && w.copy(400, 250, 200, 150) != gray.copy(400, 250, 200, 150));
    w = Watermark::apply(gray, {{"text", "SAMPLE"}, {"font", "Inter"}, {"size", 25}, {"opacity", 40}, {"place", 9}, {"angle", -30}});
    CHECK(w.copy(0, 0, 200, 200) != gray.copy(0, 0, 200, 200) && w.copy(400, 200, 200, 200) != gray.copy(400, 200, 200, 200));
    shot(w, "watermark-all");

    // Layouts cover the page without gaps or overlaps.
    for (int n = 1; n <= 9; ++n)
        for (const Collage::Layout& l : Collage::layouts(n, {}, 1.5, 1)) {
            CHECK(int(l.cells.size()) == n);
            double area = 0;
            for (const QRectF& r : l.cells)
                area += r.width() * r.height();
            if (l.angles.empty())
                CHECK(std::abs(area - 1) < 1e-6);
        }
    // Prints: 2 x 2 inch on 4 x 6 paper = 6 without margin.
    CHECK(Collage::fits({101.6, 152.4}, 0, 0, {50.8, 50.8}) == 6);
    std::vector<Collage::Print> list;
    for (int i = 0; i < 9; ++i)
        list.push_back({0, {50.8, 50.8}});
    list.push_back({1, {127, 177.8}});
    list.push_back({2, {88.9, 63.5}});
    const auto pages = Collage::pack({215.9, 279.4}, 6, 2, list);
    size_t placed = 0;
    for (const auto& p : pages) {
        placed += p.size();
        for (size_t a = 0; a < p.size(); ++a) {
            CHECK(QRectF(5.9, 5.9, 204.1, 267.6).contains(p[a].rect));
            for (size_t b = 0; b < a; ++b)
                CHECK(!p[a].rect.adjusted(0.1, 0.1, -0.1, -0.1).intersects(p[b].rect));
        }
    }
    CHECK(placed == list.size() && pages.size() == 2);

    auto look = [](PreviewDialog& d, const QString& name) {
        d.show();
        QTest::qWait(60);
        d.waitForTest();
        shot(d.grab().toImage(), "window-" + name);
    };
    MainWindow win;
    win.resize(1300, 850);
    {
        WatermarkDialog d(scene(1200, 800), true);
        look(d, "watermark");
        QrDialog q({});
        q.set("text", "https://example.com");
        look(q, "qr");
        CHECK(q.picture(300).width() == 300);
        MockupDialog m(poster(800, 1000), {});
        look(m, "mockup");
    }
    QTemporaryDir dir;
    QStringList files;
    for (int i = 0; i < 5; ++i) {
        files << dir.filePath(QString("photo%1.png").arg(i));
        const QImage s = scene(i % 2 ? 900 : 600, i % 2 ? 600 : 800, i + 1);
        s.save(files.last());
    }
    {
        CollageDialog d;
        d.addPhotos(files);
        look(d, "collage");
        const auto pieces = d.pieces();
        CHECK(pieces.size() == 5 && d.layoutCount() >= 8 && d.pixels() == QSize(2048, 2048));
        QRect all;
        for (const auto& p : pieces) {
            CHECK(!p.mask.isNull() && QRect(p.at.toPoint(), p.image.size()).adjusted(-1, -1, 1, 1).contains(QRect(p.maskAt, p.mask.size())));
            all |= QRect(p.maskAt, p.mask.size());
        }
        CHECK(all.width() > 1900 && all.height() > 1900);
    }
    {
        const QString photo = qEnvironmentVariable("PEP_MAKER_FACE");
        PrintLayoutDialog d([](const QImage&) { return QRectF(0.35, 0.1, 0.3, 0.35); });
        d.addPhotos({photo.isEmpty() ? files[0] : photo});
        look(d, "print-id");
        const auto one = d.sheets();
        CHECK(one.size() == 1 && one[0].size() == QSize(2550, 3300));
        d.addPhotos({files[1], files[2]});
        d.setSize(1, "4 x 6 in");
        d.setSize(2, "Wallet 2.5 x 3.5 in");
        look(d, "print-mixed");
        CHECK(d.sheetCount() >= 1);
        shot(d.sheets()[0].scaled(850, 1100, Qt::IgnoreAspectRatio, Qt::SmoothTransformation), "print-sheet");
    }
    // A QR code stays a QR code in a PSD, moves, and asks before it's painted on.
    auto* doc = Document::createBlank(400, 300, Qt::white, 72, "t", &win);
    win.addDocument(doc, true);
    const QImage code = Qr::draw(Qr::encode("abc", 1), {}, 100);
    win.placeRecipe(nullptr, code, {50, 60}, {{"kind", "qr"}, {"text", "abc"}}, "QR Code", "QR Code");
    CHECK(doc->activeLayer()->recipe && doc->activeLayer()->offset == QPoint(50, 60));
    QString why;
    CHECK(doc->save(dir.filePath("a.psd"), 90, &why, true));
    const std::unique_ptr<Document> back(Document::load(dir.filePath("a.psd"), &why));
    CHECK(back && back->activeLayer() && back->root()->children.back()->recipe && back->root()->children.back()->recipe->value("text").toString() == "abc");
    doc->undo();
    CHECK(doc->root()->children.size() == 1);

    // Pictures from a camera's stream.
    QByteArray stream = QByteArray("\xFF\xD8" "abc\xFF\xD9", 7) + QByteArray("\xFF\xD8" "de\xFF\xD9", 6) + QByteArray("\xFF\xD8x", 3);
    CHECK(Grab::lastJpeg(stream) == QByteArray("\xFF\xD8" "de\xFF\xD9", 6) && stream.size() == 3);
    if (!QStandardPaths::findExecutable("ffmpeg").isEmpty()) {
        qputenv("PEP_TEST_CAMERA", "1");
        WebcamDialog c(true);
        c.show();
        c.waitForTest();
        c.takeNow();
        CHECK(c.photo().size() == QSize(1280, 720));
        shot(c.grab().toImage(), "window-webcam");
        qunsetenv("PEP_TEST_CAMERA");
    }
    CHECK(!Grab::screens().isNull());
}

void MakerChecks::stickers()
{
    using Sticker::Look;
    auto blank = [](int w, int h) {
        QImage i(w, h, QImage::Format_ARGB32_Premultiplied);
        i.fill(Qt::transparent);
        return i;
    };
    auto paint = [](QImage& i, const std::function<void(QPainter&)>& f) {
        QPainter p(&i);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        f(p);
    };
    auto near_ = [](double a, double b, double by) { return std::abs(a - b) <= by; };
    // How far the cut line is from the picture: every point of it, in millimeters.
    auto distances = [](const Sticker::Cut& c, const QImage& art) {
        const double k = 10;
        QImage m((c.size * k).toSize() + QSize(2, 2), QImage::Format_ARGB32_Premultiplied);
        m.fill(Qt::transparent);
        {
            QPainter p(&m);
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.scale(k, k);
            p.drawImage(c.art, art);
        }
        std::vector<QPointF> solid;
        for (int y = 0; y < m.height(); ++y)
            for (int x = 0; x < m.width(); ++x)
                if (qAlpha(m.pixel(x, y)) > 60)
                    solid.push_back(QPointF(x + 0.5, y + 0.5) / k);
        double least = 1e9, most = 0;
        const QPainterPath line = c.area();
        for (int i = 0; i < 200; ++i) {
            const QPointF q = line.pointAtPercent(i / 200.0);
            double d = 1e9;
            for (const QPointF& s : solid)
                d = std::min(d, std::hypot(s.x() - q.x(), s.y() - q.y()));
            least = std::min(least, d);
            most = std::max(most, d);
        }
        return std::pair(least, most);
    };

    // A circle: size, border and a smooth line.
    QImage dot = blank(500, 400);
    paint(dot, [](QPainter& p) { p.setBrush(QColor(200, 60, 40)); p.drawEllipse(QRectF(150, 100, 200, 200)); });
    Look look;
    QElapsedTimer clock;
    clock.start();
    Sticker::Cut c = Sticker::cut(dot, look, 50);
    QTextStream(stdout) << "  one cut line: " << clock.elapsed() << " ms\n";
    CHECK(near_(c.size.width(), 50, 0.2) && near_(c.size.height(), 50, 0.2) && c.path.subs.size() == 1 && c.path.subs[0].closed && c.path.subs[0].pts.size() <= 12);
    QTextStream(stdout) << "  circle: " << c.size.width() << " x " << c.size.height() << ", " << c.path.subs.size() << " lines, " << (c.isEmpty() ? 0 : c.path.subs[0].pts.size()) << " points\n";
    auto d = distances(c, dot);
    CHECK(near_(d.first, 3, 0.25) && near_(d.second, 3, 0.25));
    // A star: the line stays at the border's distance or further (in its smooth corners), never closer.
    QImage star = blank(600, 600);
    paint(star, [](QPainter& p) { p.setBrush(QColor(250, 190, 40)); p.drawPath(Shapes::polygon({40, 40, 520, 520}, 5, 45).toPainterPath()); });
    for (const double border : {1.0, 3.0, 6.0}) {
        look.border = border;
        c = Sticker::cut(star, look, 75);
        d = distances(c, star);
        CHECK(near_(std::max(c.size.width(), c.size.height()), 75, 0.01) && d.first > border - 0.3 && d.second < border + 4);
    }
    look.border = 0;
    c = Sticker::cut(star, look, 75);
    CHECK(!c.isEmpty() && distances(c, star).first < 0.3);
    look = Look();
    // Loose parts: one sticker, or one for each.
    QImage two = blank(900, 300);
    paint(two, [](QPainter& p) { p.setBrush(Qt::blue); p.drawEllipse(QRectF(20, 50, 200, 200)); p.drawRect(QRectF(600, 80, 250, 150)); p.drawRect(QRectF(400, 5, 1, 1)); });
    CHECK(Sticker::cut(two, look, 100).path.subs.size() == 1);
    look.onePiece = false;
    CHECK(Sticker::cut(two, look, 100).path.subs.size() == 2); // the speck doesn't count
    // A ring, with and without its hole.
    QImage ring = blank(600, 600);
    paint(ring, [](QPainter& p) { p.setPen(QPen(Qt::darkGreen, 60)); p.setBrush(Qt::NoBrush); p.drawEllipse(QRectF(50, 50, 500, 500)); });
    look = Look();
    CHECK(Sticker::cut(ring, look, 80).path.subs.size() == 1);
    look.holes = true;
    c = Sticker::cut(ring, look, 80);
    CHECK(c.path.subs.size() == 2 && !c.area().contains(QPointF(40, 40)) && c.area().contains(QPointF(5, 40)));
    CHECK(qAlpha(Sticker::draw(ring, c, look, 5).pixel(200, 200)) == 0);
    look = Look();
    // The other shapes: a drawing is inside, a photo fills it.
    look.shape = Look::Circle;
    c = Sticker::cut(star, look, 60);
    CHECK(near_(c.size.width(), 60, 0.01) && near_(c.size.height(), 60, 0.01) && c.clip.isEmpty() && distances(c, star).first > 2.8);
    const QImage photo = scene(600, 400).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    c = Sticker::cut(photo, look, 60);
    QImage done = Sticker::draw(photo, c, look, 10);
    CHECK(done.size() == QSize(600, 600) && qAlpha(done.pixel(5, 5)) == 0 && done.pixel(300, 15) == qRgb(255, 255, 255) && done.pixel(300, 300) != qRgb(255, 255, 255));
    look.shape = Look::Rounded;
    c = Sticker::cut(photo, look, 60);
    CHECK(near_(c.size.height(), 54 * 400 / 600.0 + 6, 0.05));

    // A plain background goes away, a photo's doesn't.
    QImage onWhite(500, 400, QImage::Format_ARGB32_Premultiplied);
    onWhite.fill(QColor(252, 252, 250));
    paint(onWhite, [](QPainter& p) { p.setBrush(QColor(20, 90, 160)); p.drawEllipse(QRectF(100, 100, 300, 200)); p.setBrush(QColor(252, 252, 250)); p.drawEllipse(QRectF(220, 170, 60, 60)); });
    const QImage cutOut = Sticker::withoutPlainBackground(onWhite);
    CHECK(!cutOut.isNull() && qAlpha(cutOut.pixel(5, 5)) == 0 && qAlpha(cutOut.pixel(150, 200)) == 255 && qAlpha(cutOut.pixel(250, 200)) == 255);
    CHECK(Sticker::withoutPlainBackground(photo).isNull() && Sticker::withoutPlainBackground(star).isNull());

    // Sheets: nothing overlaps, everything is on the paper, and there's no room for one more.
    const QSizeF area(189, 252);
    auto sheets = Sticker::arrange(area, 0, 3, {{{50, 50}, 0}});
    CHECK(sheets.size() == 1 && sheets[0].size() == 12);
    sheets = Sticker::arrange(area, 0, 3, {{{50, 40}, 0}, {{30, 60}, 0}, {{70, 70}, 2}});
    std::vector<int> n(3, 0);
    CHECK(sheets.size() == 1);
    for (size_t a = 0; a < sheets[0].size(); ++a) {
        ++n[size_t(sheets[0][a].item)];
        CHECK(QRectF(-0.01, -0.01, area.width() + 0.02, area.height() + 0.02).contains(sheets[0][a].rect));
        for (size_t b = 0; b < a; ++b)
            CHECK(!sheets[0][a].rect.adjusted(-1.4, -1.4, 1.4, 1.4).intersects(sheets[0][b].rect.adjusted(-1.4, -1.4, 1.4, 1.4)));
    }
    CHECK(n[2] == 2 && n[0] >= 4 && n[1] >= 4 && std::abs(n[0] - n[1]) <= 6);
    CHECK(Sticker::arrange(area, 0, 3, {{{50, 50}, 30}}).size() == 3);
    CHECK(Sticker::arrange(area, 0, 3, {{{500, 50}, 0}}).empty());

    // Files: the size is right, and what a reader finds in them is where the stickers are.
    look = Look();
    c = Sticker::cut(star, look, 75);
    VectorPath line = c.path;
    line.translate({20, 30});
    const QByteArray svg = Sticker::svg({line, line}, QRectF(0, 0, 215.9, 279.4));
    CHECK(svg.contains("width=\"8.5in\" height=\"11in\" viewBox=\"0 0 612 792\"") && svg.count("<path") == 2 && !svg.contains("transform"));
    const QByteArray dxf = Sticker::dxf({line}, QRectF(0, 0, 215.9, 279.4));
    double x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9;
    const QList<QByteArray> rows = dxf.mid(dxf.indexOf("LWPOLYLINE")).replace("\r", "").split('\n');
    for (int i = 1; i + 1 < rows.size() && rows[i + 1] != "ENDSEC"; i += 2) {
        if (rows[i] == "10") {
            x0 = std::min(x0, rows[i + 1].toDouble());
            x1 = std::max(x1, rows[i + 1].toDouble());
        } else if (rows[i] == "20") {
            y0 = std::min(y0, rows[i + 1].toDouble());
            y1 = std::max(y1, rows[i + 1].toDouble());
        }
    }
    CHECK(near_(x0, 20, 0.05) && near_(x1 - x0, c.size.width(), 0.05) && near_(y1, 279.4 - 30, 0.05) && near_(y1 - y0, c.size.height(), 0.05));

    // The window.
    QSettings().remove("dialogs/stickers");
    QTemporaryDir dir;
    auto look_ = [](StickerDialog& w, const QString& name) {
        w.waitForTest();
        shot(w.grab().toImage(), "window-stickers-" + name);
    };
    {
        StickerDialog w({}, {});
        w.set("units", 1);
        w.show();
        w.addPicture(onWhite, "Badge");
        look_(w, "one");
        CHECK(w.stickerCount() == 1 && w.sheetCount() == 1 && near_(w.cutOf(0).size.width(), 75, 0.01));
        w.addPicture(star, "Star");
        w.addPicture(photo, "Photo");
        w.setSize(1, 50);
        look_(w, "three");
        QString why;
        QStringList files = w.saveFiles(dir.filePath("a"), &why);
        CHECK(files.size() == 1);
        // Cricut: only the stickers, on nothing, at 300 dpi, and no larger than it can cut.
        const QImage png(files.value(0));
        CHECK(!png.isNull() && near_(png.dotsPerMeterX() * 0.0254, 300, 0.5) && png.width() <= 7.44 * 300 + 1 && png.height() <= 9.94 * 300 + 1);
        CHECK(ExportFiles::visibleRect(png.convertToFormat(QImage::Format_ARGB32)).size().width() >= png.width() - 2);
        const auto one = w.sheets();
        // Cut line and picture agree: just inside it is border, just outside nothing.
        int inside = 0, outside = 0;
        const QImage flat = one[0].flat();
        for (const VectorPath& l : one[0].lines) {
            QPainterPath p;
            for (int i = 0; i < int(l.subs.size()); ++i)
                p.addPath(l.outline(i));
            const QRectF b = p.boundingRect();
            for (int i = 0; i < 100; ++i) {
                const QPointF q = p.pointAtPercent(i / 100.0), to = QLineF(q, b.center()).unitVector().p2() - q;
                const QPoint a = (q + to * 5).toPoint(), z = (q - to * 5).toPoint();
                inside += qAlpha(flat.rect().contains(a) ? flat.pixel(a) : 0) == 255;
                outside += qAlpha(flat.rect().contains(z) ? flat.pixel(z) : 0) == 0;
            }
        }
        CHECK(inside > int(one[0].lines.size()) * 97 && outside > int(one[0].lines.size()) * 97);
        shot(flat.scaledToWidth(1100, Qt::SmoothTransformation), "stickers-cricut-sheet");
        w.set("paper", 5); // 12 x 12: not for a Cricut
        w.waitForTest();
        CHECK(w.sheetCount() == 0 && !w.okButton()->isEnabled());
        w.set("machine", int(Sticker::Machine::Other));
        w.set("paper", 1);
        w.set("color", "#ffd23f");
        w.setCopies(0, 9);
        w.setCopies(1, 9);
        w.setCopies(2, 12);
        look_(w, "other");
        CHECK(w.sheetCount() >= 2);
        files = w.saveFiles(dir.filePath("b"), &why);
        CHECK(files.size() == 4 * w.sheetCount() && files == w.fileNames(dir.filePath("b")));
        for (const QString& f : files)
            CHECK(QFileInfo(f).size() > 500);
        CHECK(QImage(files.value(0)).size() == QSize(2481, 3508));
        if (const QString keep = qEnvironmentVariable("PEP_MAKER_SHOTS"); !keep.isEmpty())
            for (const QString& f : files) {
                QFile::remove(keep + "/" + QFileInfo(f).fileName());
                QFile::copy(f, keep + "/" + QFileInfo(f).fileName());
            }
        // Nobody can save over the user's file by surprise, and a folder that isn't there says so.
        CHECK(w.saveFiles(dir.filePath("no/such/b"), &why).isEmpty() && !why.isEmpty());
    }
    { // A logo on white: its letters stay together with the rest.
        StickerDialog w({}, {});
        w.show();
        w.addPicture(Lessons::practice("logo")->composite8(), "Logo");
        w.addPicture(two, "Two parts");
        look_(w, "logo");
        CHECK(w.cutOf(0).path.subs.size() == 1 && w.cutOf(1).path.subs.size() == 1);
    }
    // From the open picture: its layers, and the finished sheet as a document.
    MainWindow win;
    win.resize(1300, 850);
    win.show();
    win.addDocument(Lessons::practice("layers").release(), true);
    int step = 0;
    QTimer t;
    QObject::connect(&t, &QTimer::timeout, [&] {
        auto* w = qobject_cast<StickerDialog*>(QApplication::activeModalWidget());
        if (!w || step)
            return;
        ++step;
        CHECK(w->stickerCount() == 1);
        for (auto* b : w->findChildren<QPushButton*>())
            if (b->text() == "Each Layer Is a Sticker")
                b->click();
        w->set("machine", int(Sticker::Machine::ByHand));
        look_(*w, "layers");
        CHECK(w->stickerCount() == 2 && w->m_items[1].name == "Balloon");
        w->accept();
    });
    t.start(50);
    win.makerCommand("stickers");
    CHECK(step == 1);
    Document* made = win.currentView()->document();
    CHECK(made->size() == QSize(2550, 3300) && near_(made->dpi(), 300, 0.1) && made->root()->children.size() > 3);
    CHECK(made->root()->children.back()->name == "Cut Lines" && made->root()->children.back()->visible && made->root()->children.back()->shape);
    shot(made->composite8().scaledToWidth(1000, Qt::SmoothTransformation), "stickers-by-hand");
    QSettings().remove("dialogs/stickers");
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
    CHECK(d.chosen(-1).contains(files[1]) && d.chosen(1).size() >= (photo.isEmpty() ? 1 : 2)); // the drawn scenes are all alike
}

namespace {
// Bricks, photographed in uneven light.
QImage bricks(int w, int h)
{
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(QColor(150, 146, 138));
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    std::mt19937 rnd{7};
    const int bw = w / 6, bh = h / 10;
    for (int y = -1; y < 11; ++y)
        for (int x = -1; x < 7; ++x) {
            const int k = int(rnd() % 40);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(150 + k, 75 + k / 2, 55 + k / 3));
            p.drawRoundedRect(QRectF(x * bw + (y % 2 ? bw / 2 : 0) + 4, y * bh + 4, bw - 8, bh - 8), 6, 6);
        }
    for (int i = 0; i < 9000; ++i) {
        const int k = int(rnd() % 60);
        p.setBrush(QColor(k, k, k, 60));
        p.drawEllipse(QPointF(rnd() % unsigned(w), rnd() % unsigned(h)), 1.0 + k % 3, 1.0 + k % 3);
    }
    QLinearGradient sun(0, 0, w, h * 0.4);
    sun.setColorAt(0, QColor(0, 0, 0, 0));
    sun.setColorAt(1, QColor(0, 0, 0, 130));
    p.fillRect(img.rect(), sun);
    return img;
}

// How much neighbors differ across the seam between the right and the left edge, next to how much they do elsewhere.
double seam(const QImage& img)
{
    double across = 0, inside = 0;
    const int w = img.width();
    for (int y = 0; y < img.height(); ++y) {
        across += std::abs(qGray(img.pixel(w - 1, y)) - qGray(img.pixel(0, y)));
        inside += std::abs(qGray(img.pixel(w / 3, y)) - qGray(img.pixel(w / 3 + 1, y))) + std::abs(qGray(img.pixel(w / 2, y)) - qGray(img.pixel(w / 2 + 1, y)));
    }
    return across / std::max(1.0, inside / 2);
}

void drag(CanvasView& v, const std::vector<QPointF>& way, Qt::KeyboardModifiers mods = Qt::NoModifier)
{
    ToolEvent e;
    e.modifiers = mods;
    e.button = Qt::LeftButton;
    e.buttons = Qt::LeftButton;
    e.pos = way.front();
    Tool* t = v.currentTool();
    t->press(e);
    for (const QPointF& p : way) {
        e.pos = p;
        t->move(e);
    }
    t->release(e);
}
} // namespace

void MakerChecks::textures()
{
    const QImage photo = bricks(900, 700);
    QJsonObject s = TextureSet::defaults();
    const TextureSet::Maps m = TextureSet::make(photo, s);
    CHECK(m.color.size() == photo.size() && m.normal.size() == photo.size() && m.height.format() == QImage::Format_Grayscale16);
    CHECK(seam(m.color) < 2.2 && seam(photo) > 3);
    // The uneven light is mostly gone.
    CHECK(std::abs(brightness(m.color, {0, 200, 200, 300}) - brightness(m.color, {600, 200, 200, 300})) <
          std::abs(brightness(photo, {0, 200, 200, 300}) - brightness(photo, {600, 200, 200, 300})) * 0.6);
    // Normals: up on average, of length one, and green the other way round for DirectX.
    double sum[3] = {0, 0, 0};
    bool one = true;
    for (int y = 0; y < m.normal.height(); y += 3)
        for (int x = 0; x < m.normal.width(); x += 3) {
            const QRgb c = m.normal.pixel(x, y);
            const double v[3] = {qRed(c) / 127.5 - 1, qGreen(c) / 127.5 - 1, qBlue(c) / 127.5 - 1};
            one = one && std::abs(std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) - 1) < 0.03;
            for (int k = 0; k < 3; ++k)
                sum[k] += v[k];
        }
    CHECK(one && std::abs(sum[0]) < sum[2] * 0.03 && std::abs(sum[1]) < sum[2] * 0.03);
    s["directx"] = true;
    const TextureSet::Maps dx = TextureSet::make(photo, s);
    CHECK(std::abs(qGreen(dx.normal.pixel(300, 300)) + qGreen(m.normal.pixel(300, 300)) - 256) < 3);
    // A bump: its left side leans left, its top leans up (more green, as OpenGL has it).
    {
        QImage bump(256, 256, QImage::Format_RGB32);
        for (int y = 0; y < 256; ++y)
            for (int x = 0; x < 256; ++x) {
                const int g = int(60 + 150 * std::exp(-(double(x - 128) * (x - 128) + double(y - 128) * (y - 128)) / 700));
                bump.setPixel(x, y, qRgb(g, g, g));
            }
        const TextureSet::Maps b = TextureSet::make(bump, {{"tile", false}, {"even", 0}});
        CHECK(qRed(b.normal.pixel(108, 128)) < 115 && qRed(b.normal.pixel(148, 128)) > 140);
        CHECK(qGreen(b.normal.pixel(128, 108)) > 140 && qGreen(b.normal.pixel(128, 148)) < 115);
    }
    // Metal by its color.
    {
        QImage two(200, 100, QImage::Format_RGB32);
        two.fill(QColor(176, 180, 184));
        QPainter p(&two);
        p.fillRect(100, 0, 100, 100, QColor(140, 60, 30));
        p.end();
        const TextureSet::Maps t = TextureSet::make(two, {{"tile", false}, {"even", 0}, {"metal", 2}});
        CHECK(qGray(t.metal.pixel(40, 50)) > 240 && qGray(t.metal.pixel(160, 50)) < 15);
    }
    CHECK(TextureSet::files(m, "files").size() == 6 && TextureSet::files(m, "unreal").size() == 4);
    {
        const auto f = TextureSet::files(m, "godot");
        const QRgb orm = f[2].image.pixel(50, 60);
        CHECK(qRed(orm) == qGray(m.shade.pixel(50, 60)) && qGreen(orm) == qGray(m.rough.pixel(50, 60)));
        const auto u = TextureSet::files(m, "unity");
        CHECK(qAlpha(u[2].image.pixel(50, 60)) == 255 - qGray(m.rough.pixel(50, 60)));
    }
    s["size"] = 512;
    CHECK(TextureSet::make(photo, s).color.size() == QSize(512, 512));
    s["metal"] = 1;
    s["rough"] = 25;
    shot(TextureSet::overview(m, QSize(1100, 800)), "texture-maps");
    QImage all(1500, 1000, QImage::Format_RGB32);
    QPainter p(&all);
    const TextureSet::Maps shiny = TextureSet::make(photo, s);
    for (int i = 0; i < 3; ++i) {
        p.drawImage(i * 500, 0, TextureSet::lit(m, i, -0.5, 1.5, QSize(500, 500)));
        p.drawImage(i * 500, 500, TextureSet::lit(shiny, i, 0.5, 1.5, QSize(500, 500)));
    }
    p.end();
    shot(all, "texture-lit");
    CHECK(brightness(all, {200, 180, 100, 100}) > brightness(all, {0, 0, 60, 60}) + 20);
    TextureSetDialog d(photo);
    d.show();
    d.waitForTest();
    shot(d.grab().toImage(), "window-textures");
    CHECK(d.result().color.width() == photo.width());
}

void MakerChecks::sprites()
{
    std::vector<SpriteSheet::Sprite> list;
    std::mt19937 rnd{3};
    for (int i = 0; i < 24; ++i) {
        QImage img(64 + int(rnd() % 60), 48 + int(rnd() % 80), QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.setBrush(QColor::fromHsv(i * 15, 180, 230));
        p.drawEllipse(img.rect().adjusted(6, 6, -8, -10));
        list.push_back({QString("thing_%1").arg(i), img});
    }
    for (int way = 0; way < 4; ++way) {
        const QJsonObject s{{"order", way == 1 ? 1 : 0}, {"gap", 3}, {"edge", way == 2 ? 2 : 0}, {"trim", way != 3}, {"power", way == 2}, {"square", way == 2}};
        const SpriteSheet::Sheet sheet = SpriteSheet::pack(list, s);
        CHECK(sheet.places.size() == list.size());
        double area = 0;
        for (size_t i = 0; i < list.size(); ++i) {
            const SpriteSheet::Place& a = sheet.places[i];
            CHECK(sheet.image.rect().contains(a.at));
            area += a.at.width() * a.at.height();
            for (size_t k = i + 1; k < list.size(); ++k)
                CHECK(!a.at.adjusted(-1, -1, 1, 1).intersects(sheet.places[k].at));
            // What is on the sheet is the picture itself.
            const QImage was = list[i].image.copy(QRect(a.trimmed, a.at.size()));
            CHECK(sheet.image.copy(a.at) == was);
        }
        if (way == 0)
            CHECK(area > 0.75 * sheet.image.width() * sheet.image.height());
        if (way == 2)
            CHECK(sheet.image.width() == sheet.image.height() && (sheet.image.width() & (sheet.image.width() - 1)) == 0);
        if (way == 0) {
            const QByteArray json = SpriteSheet::list(sheet, "json", "a.png"), xml = SpriteSheet::list(sheet, "xml", "a.png"), css = SpriteSheet::list(sheet, "css", "a.png");
            CHECK(json.contains("\"thing_5\"") && xml.contains("name=\"thing_5\"") && css.contains(".sprite-thing-5 "));
            // And back again.
            const auto parts = SpriteSheet::pieces(sheet.image, 0);
            CHECK(parts.size() == list.size());
            shot(sheet.image, "sprites");
            QImage onColor(sheet.image.size(), QImage::Format_ARGB32_Premultiplied);
            onColor.fill(QColor(255, 0, 255));
            QPainter p(&onColor);
            p.drawImage(0, 0, sheet.image);
            p.end();
            CHECK(SpriteSheet::pieces(SpriteSheet::withoutBackground(onColor), 0).size() == list.size());
        }
        if (way == 1) {
            const QSize cell = sheet.places[0].at.size();
            CHECK(SpriteSheet::grid(sheet.image, cell, 0, 3, true).size() == list.size());
            SpriteSplitDialog d(sheet.image);
            d.set("how", 1);
            d.set("w", cell.width());
            d.set("h", cell.height());
            d.set("space", 3);
            d.show();
            d.waitForTest();
            shot(d.grab().toImage(), "window-split");
            CHECK(d.result().size() == list.size() && d.result()[4] == sheet.image.copy(sheet.places[4].at));
        }
    }
    SpritePackDialog d({{"Layers of this picture", list}});
    d.show();
    d.waitForTest();
    shot(d.grab().toImage(), "window-sprites");
    CHECK(d.result().places.size() == list.size());
}

void MakerChecks::pixels()
{
    // Lines without corners: never three squares in an L.
    std::vector<QPointF> at;
    PixelArt::Line line;
    line.begin({2.5, 2.5}, false, &at);
    for (int i = 0; i < 60; ++i)
        line.to({2.5 + i * 0.7, 2.5 + 14 * std::sin(i * 0.12) * std::sin(i * 0.12) + i * 0.2}, &at);
    line.end(&at);
    for (size_t i = 2; i < at.size(); ++i) {
        const QPointF d = at[i] - at[i - 2];
        CHECK(!(std::abs(d.x()) == 1 && std::abs(d.y()) == 1));
        CHECK(std::max(std::abs(at[i].x() - at[i - 1].x()), std::abs(at[i].y() - at[i - 1].y())) == 1);
    }
    // Palette files: written and read again; a picture's own colors.
    QTemporaryDir dir;
    std::vector<QRgb> back;
    QString why;
    const auto& warm = PixelArt::palettes()[2].colors;
    CHECK(PixelArt::writePalette(dir.filePath("p.gpl"), warm) && PixelArt::readPalette(dir.filePath("p.gpl"), &back, &why) && back == warm);
    auto file = [&](const char* name, const QByteArray& data) {
        QFile f(dir.filePath(name));
        (void)f.open(QIODevice::WriteOnly);
        f.write(data);
        f.close();
        return PixelArt::readPalette(dir.filePath(name), &back, &why);
    };
    CHECK(file("a.hex", "ff0000\n00ff00\r\n") && back == std::vector<QRgb>({0xffff0000, 0xff00ff00}));
    CHECK(file("a.pal", "JASC-PAL\r\n0100\r\n2\r\n10 20 30\r\n40 50 60\r\n") && back == std::vector<QRgb>({qRgb(10, 20, 30), qRgb(40, 50, 60)}));
    CHECK(!file("a.txt", "hello") && !why.isEmpty());

    // In the program: a locked palette holds for painting and for filters.
    MainWindow w;
    Document* d = Document::createBlank(64, 48, Qt::white, 72, "Pixels", &w);
    w.addDocument(d, true);
    CanvasView* v = w.currentView();
    d->addLayer("Drawing");
    w.pixelCommand("palette:2");
    w.pixelCommand("lock");
    CHECK(PixelArt::of(d).lock && PixelArt::of(d).palette == warm);
    w.m_settings.foreground = QColor(200, 70, 90);
    w.m_settings.pixelPerfect = true;
    v->setTool(ToolId::Pencil);
    drag(*v, {{5.2, 5.2}, {20.5, 9.5}, {30.5, 30.5}});
    auto onlyPalette = [&](const QImage& img) {
        int n = 0;
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x) {
                const QRgb c = img.pixel(x, y);
                if (qAlpha(c) == 0)
                    continue;
                if (qAlpha(c) != 255 || std::find(warm.begin(), warm.end(), c) == warm.end())
                    return 0;
                ++n;
            }
        return n;
    };
    const int n = onlyPalette(d->activeLayer()->image);
    CHECK(n >= 34 && n <= 40); // one square per step, no corners
    w.m_settings.brush = {14, 0, 60, 100};
    v->setTool(ToolId::Brush);
    drag(*v, {{10, 30}, {40, 20}});
    CHECK(onlyPalette(d->activeLayer()->image) > n + 100);
    d->undo();
    CHECK(onlyPalette(d->activeLayer()->image) == n);
    w.pixelCommand("lock");
    drag(*v, {{10, 30}, {40, 20}});
    CHECK(onlyPalette(d->activeLayer()->image) == 0);
    w.pixelCommand("snap");
    CHECK(onlyPalette(d->activeLayer()->image) > n + 100);
    // Saved and opened again.
    QString err;
    CHECK(d->save(dir.filePath("p.psd"), 90, &err));
    std::unique_ptr<Document> again(Document::load(dir.filePath("p.psd"), &err));
    CHECK(again && PixelArt::of(again.get()).palette == warm);
    // The filter.
    QImage pic = scene(400, 300).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    Filters::Context ctx;
    Filters::run("pixelArt", pic, {{"cell", 5}, {"colors", 12}, {"dither", 40}, {"contrast", 20}}, ctx);
    CHECK(PixelArt::colorsOf(pic, 100).size() <= 12 && pic.pixel(200, 200) == pic.pixel(204, 204));
    shot(pic, "pixel-filter");
}

void MakerChecks::tiles()
{
    MainWindow w;
    w.resize(1400, 900);
    Document* d = Document::createBlank(160, 128, Qt::white, 72, "Tiles", &w);
    w.addDocument(d, true);
    CanvasView* v = w.currentView();
    // A small world drawn from four kinds of squares, one of them mirrored.
    const auto cell = [](int kind) {
        QImage t(16, 16, QImage::Format_ARGB32_Premultiplied);
        t.fill(kind == 0 ? QColor(110, 190, 230) : kind == 1 ? QColor(90, 160, 70) : QColor(120, 80, 50));
        QPainter p(&t);
        if (kind == 1)
            p.fillRect(0, 0, 16, 4, QColor(140, 210, 90));
        if (kind >= 2)
            p.fillRect(3, 5, 4, 3, QColor(170, 120, 80));
        p.end();
        if (kind == 3)
            t = t.mirrored(true, false);
        return t;
    };
    QImage world(160, 128, QImage::Format_ARGB32_Premultiplied);
    {
        QPainter p(&world);
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 10; ++x)
                p.drawImage(x * 16, y * 16, cell(y < 4 ? 0 : y == 4 ? 1 : (x + y) % 2 ? 2 : 3));
    }
    d->insertLayer(Layer::createPixelLayer("World", world));
    d->commit("World");
    w.pixelCommand("tileCut");
    CHECK(PixelArt::of(d).tiles.size() == 3); // the mirrored one is the same tile
    Layer* l = d->activeLayer();
    CHECK(PixelArt::isMap(l) && l->image == world);
    CHECK(PixelArt::mapOf(l).at(3, 6) & PixelArt::FlipH || PixelArt::mapOf(l).at(4, 6) & PixelArt::FlipH);
    // Turning: four turns are none, and it matches a picture turned by Qt.
    {
        QImage odd = cell(2);
        QPainter(&odd).fillRect(10, 1, 5, 2, Qt::red);
        PixelArt::Data one;
        one.tiles = {odd};
        for (quint32 start : {1u, 1u | PixelArt::FlipH, 1u | PixelArt::Swap, 1u | PixelArt::Swap | PixelArt::FlipV}) {
            const quint32 r = PixelArt::turned(start, 'r');
            CHECK(PixelArt::tile(one, r) == PixelArt::tile(one, start).transformed(QTransform().rotate(90)));
            CHECK(PixelArt::turned(PixelArt::turned(PixelArt::turned(r, 'r'), 'r'), 'r') == start);
            CHECK(PixelArt::tile(one, PixelArt::turned(start, 'h')) == PixelArt::tile(one, start).mirrored(true, false));
        }
    }
    // Painting on one place changes all of its copies, the mirrored ones mirrored.
    w.m_settings.foreground = Qt::red;
    v->setTool(ToolId::Pencil);
    drag(*v, {{2 * 16 + 3.5, 6 * 16 + 12.5}});
    l = d->activeLayer();
    int red = 0;
    for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 160; ++x)
            red += l->image.pixel(x, y) == qRgb(255, 0, 0);
    CHECK(red == 30);
    CHECK(PixelArt::of(d).tiles.size() == 3 && l->image == PixelArt::picture(PixelArt::of(d), PixelArt::mapOf(l)));
    d->undo();
    CHECK(d->activeLayer()->image == world && PixelArt::of(d).tiles.size() == 3);
    // Only one place.
    w.pixelCommand("together");
    drag(*v, {{2 * 16 + 3.5, 6 * 16 + 12.5}});
    CHECK(PixelArt::of(d).tiles.size() == 4);
    w.pixelCommand("together");
    // The tool: stamp, rectangle, fill, pick, erase.
    v->setTool(ToolId::TileMap);
    w.m_settings.tiles = {2};
    w.m_settings.tilesWide = 1;
    drag(*v, {{8, 8}, {60, 8}});
    auto at = [&](int x, int y) { return PixelArt::mapOf(d->activeLayer()).at(x, y); };
    CHECK(at(0, 0) == 2 && at(3, 0) == 2 && at(4, 0) != 2);
    CHECK(d->activeLayer()->image.pixel(40, 1) == qRgb(140, 210, 90));
    drag(*v, {{100, 20}, {140, 50}}, Qt::ShiftModifier);
    CHECK(at(6, 1) == 2 && at(8, 3) == 2 && at(9, 3) != 2);
    drag(*v, {{6 * 16 + 4, 4 * 16 + 4}, {8 * 16 + 4, 5 * 16 + 4}}, Qt::AltModifier);
    CHECK(w.m_settings.tilesWide == 3 && w.m_settings.tiles.size() == 6);
    w.pixelCommand("turn:r");
    CHECK(w.m_settings.tilesWide == 2);
    w.m_settings.tiles = {3};
    w.m_settings.tilesWide = 1;
    w.m_settings.tileMode = 1;
    drag(*v, {{8, 40}});
    CHECK(at(0, 2) == 3 && at(5, 3) == 3);
    w.m_settings.tileMode = 2;
    drag(*v, {{8, 40}});
    CHECK(at(0, 2) == 0 && qAlpha(d->activeLayer()->image.pixel(8, 40)) == 0);
    w.m_settings.tileMode = 0;
    // Painting where no tile is makes a new one.
    v->setTool(ToolId::Pencil);
    drag(*v, {{8, 40}});
    CHECK(PixelArt::of(d).tiles.size() == 5 && at(0, 2) == 5);
    // Files for games, and a round trip through a PSD.
    QTemporaryDir dir;
    QString why;
    CHECK(PixelArt::exportMap(d, dir.filePath("m.tmx"), &why).size() == 2 && PixelArt::exportMap(d, dir.filePath("m.json"), &why).size() == 2
          && PixelArt::exportMap(d, dir.filePath("m.csv"), &why).size() == 2);
    CHECK(d->save(dir.filePath("t.psd"), 90, &why));
    std::unique_ptr<Document> back(Document::load(dir.filePath("t.psd"), &why));
    CHECK(back && PixelArt::of(back.get()).tiles == PixelArt::of(d).tiles);
    if (back) {
        const Layer* bl = back->root()->children.back().get();
        CHECK(PixelArt::isMap(bl) && PixelArt::mapOf(bl).cells == PixelArt::mapOf(d->activeLayer()).cells && bl->image == d->activeLayer()->image);
    }
    w.pixelCommand("tileCopy");
    const size_t n = PixelArt::of(d).tiles.size();
    const QImage before = d->activeLayer()->image;
    w.pixelCommand("tileClean");
    CHECK(PixelArt::of(d).tiles.size() < n && d->activeLayer()->image == before);
    CHECK(d->activeLayer()->image == PixelArt::picture(PixelArt::of(d), PixelArt::mapOf(d->activeLayer())));
    w.show();
    w.pixelCommand("palette:3");
    w.showPanel(w.libraryDock("Pixel Art"));
    v->setTool(ToolId::TileMap);
    v->fitOnScreen();
    ToolEvent e;
    e.pos = {70, 30};
    v->currentTool()->move(e);
    QTest::qWait(400);
    shot(w.grab().toImage(), "window-tiles");
}

// Sprite Animation: frames as layers, the one before faded behind, playing, and the sheet with every animation.
void MakerChecks::animations()
{
    MainWindow w;
    w.resize(1500, 950);
    auto blob = [](const QColor& c, const QRect& r) {
        QImage img(32, 32, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.fillRect(r, c);
        p.end();
        return img;
    };
    Document* d = Document::createBlank(32, 32, QColor(40, 60, 90), 72, "Hero", &w);
    w.addDocument(d, true);
    w.show();
    CanvasView* v = w.currentView();
    CHECK(!Sprites::has(d));
    const std::vector<QColor> colors{Qt::red, Qt::green, Qt::blue};
    for (int i = 0; i < 3; ++i)
        d->root()->addChild(Layer::createPixelLayer(QString("Layer %1").arg(i + 1), blob(colors[size_t(i)], QRect(4 + 6 * i, 10, 8, 12))));
    d->setActiveLayer(d->root()->children.back().get());
    d->commit("Layers");
    // Layers become frames; the Background stays behind them.
    w.spriteCommand("layers");
    auto cur = [&] { return Sprites::current(d); };
    CHECK(d->root()->children.size() == 2 && d->root()->children[0]->isBackground && Sprites::frames(cur().anim).size() == 3 && cur().frame == 2);
    CHECK(d->image().pixelColor(18, 14) == QColor(Qt::blue) && d->image().pixelColor(6, 14) == QColor(40, 60, 90));
    // Going to another frame shows only that one and is no history step; its layer is the active one.
    const int steps = d->historyIndex();
    w.spriteCommand("next");
    CHECK(cur().frame == 0 && d->historyIndex() == steps && d->image().pixelColor(6, 14) == QColor(Qt::red) && d->image().pixelColor(18, 14) == QColor(40, 60, 90));
    CHECK(d->activeLayer() == cur().anim->children[0].get());
    // A click on another frame's layer does the same.
    d->setActiveLayer(cur().anim->children[1].get());
    CHECK(cur().frame == 1 && d->image().pixelColor(13, 14) == QColor(Qt::green) && !cur().anim->children[0]->visible);
    // The faded one before: only where the frame itself has nothing, and never in the picture.
    Sprites::setBehind({1, 0, 50});
    CHECK(Sprites::showsBehind(d));
    const QImage ghost = Sprites::behindPart(d, QRect(2, 2, 28, 28));
    CHECK(ghost.size() == QSize(28, 28) && std::abs(ghost.pixelColor(4, 12).alpha() - 128) < 3 && ghost.pixelColor(4, 12).red() > 250);
    CHECK(ghost.pixelColor(9, 12).alpha() == 0 && ghost.pixelColor(20, 12).alpha() == 0); // covered by the frame; the next frame isn't asked for
    Sprites::setBehind({0, 1, 50});
    CHECK(Sprites::behindPart(d, QRect(0, 0, 32, 32)).pixelColor(20, 14).blue() > 250);
    Sprites::setBehind({1, 0, 35});
    v->fitOnScreen();
    w.spriteCommand("panel");
    QTest::qWait(300);
    auto onScreen = [&](double x, double y) {
        const QImage s = v->viewport()->grab().toImage();
        return s.pixelColor((v->imageToView(QPointF(x, y)) * s.devicePixelRatio()).toPoint());
    };
    const QColor faded = onScreen(6.5, 14.5);
    CHECK(faded.red() > 80 && faded.red() < 160 && d->composite8().pixelColor(6, 14) == QColor(40, 60, 90));
    CHECK(onScreen(13.5, 14.5).green() > 250);
    // New, copied, moved and deleted frames, one step each.
    w.spriteCommand("new");
    CHECK(cur().frame == 2 && cur().anim->children.size() == 4 && Sprites::isEmpty(cur().anim->children[2].get()) && cur().anim->children[3]->name != "Frame 3");
    // Drawing goes into this frame only; the eraser of undo takes it back without leaving the frame.
    const quint64 fresh = d->activeLayer()->id();
    w.spriteCommand("previous");
    w.spriteCommand("next");
    d->activeLayer()->image.fill(Qt::yellow);
    d->commit("Draw");
    CHECK(cur().anim->children[1]->image.pixelColor(13, 14) == QColor(Qt::green));
    w.spriteCommand("previous");
    d->undo();
    CHECK(cur().frame == 2 && Sprites::isEmpty(d->findLayer(fresh)) && !cur().anim->children[1]->visible && cur().anim->children[2]->visible);
    d->redo();
    CHECK(!Sprites::isEmpty(d->findLayer(fresh)));
    w.spriteCommand("move:2:0");
    CHECK(cur().frame == 0 && cur().anim->children[0]->id() == fresh && cur().anim->children[0]->name == "Frame 1");
    QTest::qWait(150);
    w.spriteCommand("delete");
    CHECK(cur().anim->children.size() == 3 && !d->findLayer(fresh) && cur().frame == 0 && cur().anim->visible);
    w.spriteCommand("count:5");
    CHECK(cur().anim->children.size() == 5);
    w.spriteCommand("count:3"); // (only empty ones: no question)
    CHECK(cur().anim->children.size() == 3);
    w.spriteCommand("speed:8");
    CHECK(Sprites::speed(cur().anim) == 8);
    // A lock holds.
    cur().anim->locks = Layer::LockAll;
    w.spriteCommand("new");
    w.spriteCommand("speed:20");
    CHECK(cur().anim->children.size() == 3 && Sprites::speed(cur().anim) == 8);
    cur().anim->locks = 0;
    // The second animation, with more frames than the first.
    Sprites::rename(d, "Walk");
    w.spriteCommand("start");
    Sprites::rename(d, "Jump");
    for (int i = 0; i < 4; ++i) {
        d->activeLayer()->image = blob(QColor(200, 40 * i, 90), QRect(8, 20 - 4 * i, 12, 8));
        d->commit("Draw");
        if (i < 3)
            w.spriteCommand("new");
    }
    w.spriteCommand("way:1");
    CHECK(Sprites::all(d).size() == 2 && cur().anim->name == "Jump" && cur().anim->children.size() == 4 && !Sprites::all(d)[0]->visible);
    // Playing.
    CHECK(Sprites::frameAt(5, 4, Sprites::Loop) == 1 && Sprites::frameAt(4, 4, Sprites::BackAndForth) == 2 && Sprites::frameAt(6, 4, Sprites::BackAndForth) == 0 && Sprites::frameAt(4, 4, Sprites::Once) == -1);
    w.spriteCommand("speed:30");
    QTest::qWait(150);
    SpritePanel* panel = w.m_spritePanel;
    const QImage canvas = d->image();
    w.spriteCommand("play");
    std::set<int> seen;
    QElapsedTimer t;
    for (t.start(); t.elapsed() < 600;) {
        QTest::qWait(10);
        seen.insert(panel->shownFrame());
    }
    CHECK(panel->playing() && seen.size() == 4 && d->image() == canvas);
    // Only the selected frames play.
    auto* strip = panel->findChild<QListWidget*>();
    CHECK(strip->count() == 4);
    strip->clearSelection();
    strip->item(1)->setSelected(true);
    strip->item(2)->setSelected(true);
    QTest::qWait(100);
    seen.clear();
    for (t.restart(); t.elapsed() < 400;) {
        QTest::qWait(10);
        seen.insert(panel->shownFrame());
    }
    CHECK((seen == std::set<int>{1, 2}));
    w.spriteCommand("play");
    CHECK(!panel->playing());
    shot(w.grab().toImage(), "window-animations");
    // The sheet: a row for each animation, frames in order, nothing of the backdrop or the faded frames.
    const auto list = Sprites::forSheet(d);
    CHECK(list.size() == 7 && list[0].name == "Walk_01" && list[3].name == "Jump_01");
    const SpriteSheet::Sheet sheet = SpriteSheet::pack(list, {{"order", 2}, {"gap", 0}, {"trim", true}});
    CHECK(sheet.image.size() == QSize(128, 64) && sheet.places[2].at == QRect(64, 0, 32, 32) && sheet.places[3].at == QRect(0, 32, 32, 32));
    CHECK(sheet.image.pixelColor(6, 14) == QColor(Qt::red) && sheet.image.pixelColor(0, 0).alpha() == 0 && sheet.image.pixelColor(100, 14).alpha() == 0);
    CHECK(sheet.image.copy(96, 32, 32, 32) == blob(QColor(200, 120, 90), QRect(8, 8, 12, 8)));
    const QJsonObject json = QJsonDocument::fromJson(SpriteSheet::list(sheet, "json", "a.png")).object();
    const QJsonArray tags = json["meta"].toObject()["frameTags"].toArray();
    CHECK(tags.size() == 2 && tags[1].toObject()["name"].toString() == "Jump" && tags[1].toObject()["from"].toInt() == 3 && tags[1].toObject()["to"].toInt() == 6 && tags[1].toObject()["direction"].toString() == "pingpong");
    CHECK(json["frames"].toArray()[0].toObject()["duration"].toInt() == 125 && json["frames"].toArray()[3].toObject()["duration"].toInt() == 33);
    CHECK(!SpriteSheet::list(SpriteSheet::pack({{"a", list[0].image}}, {}), "json", "a.png").contains("frameTags"));
    {
        SpritePackDialog dlg({{"All animations", list}, {"Layers of this picture", {}}});
        dlg.show();
        dlg.waitForTest();
        CHECK(dlg.result().image == sheet.image);
        shot(dlg.grab().toImage(), "window-animation-sheet");
    }
    // Kept in a PSD.
    QTemporaryDir dir;
    QString why;
    CHECK(d->save(dir.filePath("s.psd"), 90, &why));
    std::unique_ptr<Document> back(Document::load(dir.filePath("s.psd"), &why));
    CHECK(back && Sprites::all(back.get()).size() == 2 && Sprites::speed(Sprites::all(back.get())[0]) == 8 && Sprites::way(Sprites::all(back.get())[1]) == Sprites::BackAndForth);
    if (back)
        CHECK(SpriteSheet::pack(Sprites::forSheet(back.get()), {{"order", 2}, {"gap", 0}}).image == sheet.image);
    // And back from the sheet: every row is an animation again.
    SpriteSplitDialog split(sheet.image);
    split.setAll({{"how", 1}, {"w", 32}, {"h", 32}, {"margin", 0}, {"space", 0}, {"skip", true}, {"goal", 3}, {"rows", 0}, {"speed", 10}});
    const auto rows = split.animations();
    CHECK(split.goal() == SpriteSplitDialog::Sprites && rows.size() == 2 && rows[0].size() == 3 && rows[1].size() == 4);
    std::unique_ptr<Document> again(Sprites::make(rows, 10));
    CHECK(again && SpriteSheet::pack(Sprites::forSheet(again.get()), {{"order", 2}, {"gap", 0}}).image == sheet.image && Sprites::speed(Sprites::all(again.get())[0]) == 10);
    split.set("rows", 1);
    CHECK(split.animations().size() == 1 && split.animations()[0].size() == 7);
    // The order on the sheet, a copy, some frames by themselves, and taking animations away.
    w.spriteCommand("up");
    CHECK(Sprites::all(d)[0]->name == "Jump" && cur().anim->name == "Jump");
    CHECK(Sprites::fromFrames(d, {1, 3}) && cur().anim->children.size() == 2 && Sprites::all(d).size() == 3);
    CHECK(Sprites::duplicate(d) && Sprites::all(d).size() == 4);
    for (int i = 0; i < 4; ++i)
        w.spriteCommand("remove");
    CHECK(!Sprites::has(d) && d->root()->children.size() == 1 && d->image().pixelColor(6, 14) == QColor(40, 60, 90));
    d->undo();
    CHECK(Sprites::all(d).size() == 1);
}

// Paint by number, coloring pages, cross-stitch charts. PEP_CRAFT_PHOTOS=<a,b> = real photos to look at (with PEP_MAKER_SHOTS).
void MakerChecks::craft()
{
    using namespace Craft;
    const QImage photo = scene(1200, 800);
    auto count = [](const QImage& img, const std::function<bool(QRgb)>& is) {
        int n = 0;
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x)
                n += is(img.pixel(x, y));
        return n;
    };

    // Every number stands in an area of its color, and the areas leave no gaps.
    const PatternPtr paint = make(photo, {{"kind", 0}, {"paper", 1}, {"colors", 16}, {"smallest", 5}});
    CHECK(paint && paint->pages == 1 && paint->paper == QSizeF(297, 210));
    CHECK(paint->inks.size() > 5 && paint->inks.size() <= 16 && paint->areas >= int(paint->inks.size()));
    CHECK(int(paint->m_numbers.size()) >= paint->areas);
    for (const auto& n : paint->m_numbers)
        CHECK(paint->m_fills[size_t(n.ink)].contains(n.at) && n.height > 0.9 && paint->m_picture.contains(n.at));
    for (size_t i = 0; i < paint->m_numbers.size(); ++i)
        for (size_t j = 0; j < paint->m_fills.size(); ++j)
            CHECK(int(j) == paint->m_numbers[i].ink || !paint->m_fills[j].contains(paint->m_numbers[i].at));
    const QImage done = paint->finished(900);
    CHECK(count(done, [](QRgb c) { return c == qRgb(255, 255, 255); }) < 30);
    double share = 0;
    for (const Ink& i : paint->inks)
        share += i.share;
    CHECK(std::abs(share - 1) < 0.001);
    // Fewer details when the smallest area is larger; many colors get a page of their own.
    CHECK(make(photo, {{"kind", 0}, {"paper", 1}, {"colors", 16}, {"smallest", 15}})->areas < paint->areas);
    CHECK(make(photo, {{"kind", 0}, {"paper", 1}, {"colors", 16}, {"key", 1}})->pages == 2);
    CHECK(make(photo, {{"kind", 0}, {"paper", 4}, {"colors", 48}, {"smallest", 2}})->pages == 2);

    // What was cut out stays empty.
    QImage cut(600, 600, QImage::Format_ARGB32_Premultiplied);
    cut.fill(Qt::transparent);
    {
        QPainter p(&cut);
        p.setRenderHint(QPainter::Antialiasing);
        p.setBrush(QColor(200, 40, 40));
        p.drawEllipse(100, 100, 400, 400);
        p.setBrush(QColor(40, 60, 200));
        p.drawEllipse(220, 220, 160, 160);
    }
    const PatternPtr hole = make(cut, {{"kind", 0}, {"paper", 1}, {"colors", 4}});
    CHECK(hole->finished(600).pixel(20, 20) == qRgb(255, 255, 255) && qRed(hole->finished(600).pixel(150, 300)) > 150);
    CHECK(hole->areas <= 4);

    // Coloring pages: lines on white, and more of them with more detail.
    auto dark = [&](const PatternPtr& p) { return count(p->render(0, 100), [](QRgb c) { return qGray(c) < 128; }); };
    const int few = dark(make(photo, {{"kind", 1}, {"paper", 1}, {"detail", 10}})), many = dark(make(photo, {{"kind", 1}, {"paper", 1}, {"detail", 90}}));
    CHECK(few > 500 && many > few && many < 1169 * 827 / 3);
    CHECK(dark(make(photo, {{"kind", 1}, {"paper", 1}, {"style", 1}})) > 500);
    QImage plain(300, 300, QImage::Format_RGB32);
    plain.fill(QColor(120, 160, 90));
    for (int kind = 0; kind < 3; ++kind)
        for (int style = 0; style < 2; ++style) {
            const PatternPtr p = make(plain, {{"kind", kind}, {"style", style}});
            CHECK(p && !p->render(0, 50).isNull());
        }
    QImage tiny(3, 200, QImage::Format_RGB32), none(50, 50, QImage::Format_ARGB32_Premultiplied);
    tiny.fill(Qt::red);
    none.fill(Qt::transparent);
    for (int kind = 0; kind < 3; ++kind) {
        CHECK(make(tiny, {{"kind", kind}}) != nullptr);
        make(none, {{"kind", kind}}); // (must not crash)
    }

    // Cross-stitch: real threads, each once, all stitches counted, every one on exactly one chart page.
    CHECK(threads().size() > 400);
    const PatternPtr cross = make(photo, {{"kind", 2}, {"paper", 1}, {"stitches", 150}, {"threads", 30}, {"title", "Hills"}});
    CHECK(cross && cross->stitches == QSize(150, 100) && cross->inks.size() > 10 && cross->inks.size() <= 30);
    int all = 0;
    QSet<QString> codes;
    for (const Ink& i : cross->inks) {
        all += i.stitches;
        codes.insert(i.code);
    }
    CHECK(all == 150 * 100 && codes.size() == int(cross->inks.size()));
    CHECK(std::abs(cross->finishedMm.width() - 150 / 14.0 * 25.4) < 0.01);
    CHECK(cross->m_perPage.width() * cross->m_sheets.width() >= 150 && cross->m_perPage.height() * cross->m_sheets.height() >= 100);
    CHECK(cross->pages == 1 + cross->keyPages() + cross->m_sheets.width() * cross->m_sheets.height());
    CHECK(make(photo, {{"kind", 2}, {"stitches", 300}, {"square", 60}})->pages <= kMostPages + 3);
    // About 1800 to 2400 stitches from one skein at 14 count with two strands.
    CHECK(skeinsFor(1700, 14, 2) == 1 && skeinsFor(2500, 14, 2) == 2);
    // No two symbols look alike, and each stays inside its square.
    std::vector<QImage> signs;
    for (int i = 0; i < kMostThreads; ++i) {
        QImage img(24, 24, QImage::Format_Grayscale8);
        img.fill(255);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(12, 12);
        p.scale(24, 24);
        p.fillPath(symbol(i), Qt::black);
        p.end();
        CHECK(QRectF(-0.5, -0.5, 1, 1).contains(symbol(i).boundingRect()));
        for (size_t j = 0; j < signs.size(); ++j) {
            double d = 0;
            for (int y = 0; y < 24; ++y)
                for (int x = 0; x < 24; ++x)
                    d += std::abs(qGray(img.pixel(x, y)) - qGray(signs[j].pixel(x, y))) / 255.0;
            if (d < 14)
                QTextStream(stdout) << "symbols " << j << " and " << i << " differ by only " << d << "\n";
            CHECK(d >= 14);
        }
        signs.push_back(img);
    }
    QTemporaryDir dir;
    for (const PatternPtr& p : {paint, cross}) {
        QString why;
        CHECK(p->writePdf(dir.filePath("a.pdf"), &why));
        QFile f(dir.filePath("a.pdf"));
        CHECK(f.open(QIODevice::ReadOnly));
        const QByteArray data = f.readAll();
        CHECK(data.startsWith("%PDF") && data.contains("/Count " + QByteArray::number(p->pages)));
    }

    int n = 0;
    for (const QString& file : qEnvironmentVariable("PEP_CRAFT_PHOTOS").split(',', Qt::SkipEmptyParts)) {
        const QImage img(file);
        ++n;
        const QString out = qEnvironmentVariable("PEP_MAKER_SHOTS");
        auto look = [&](const QString& name, QJsonObject set) {
            set["paper"] = 1;
            set["title"] = "Test";
            QElapsedTimer t;
            t.start();
            const PatternPtr p = make(img, set);
            const int ms = int(t.elapsed());
            const QString id = QString("craft%1-%2").arg(n).arg(name);
            for (int i = 0; i < std::min(p->pages, 4); ++i)
                shot(p->render(i, 150), id + (i ? QString("-p%1").arg(i + 1) : QString()));
            if (const QImage f = p->finished(1200); !f.isNull())
                shot(f, id + "-done");
            if (!out.isEmpty())
                p->writePdf(out + "/" + id + ".pdf", nullptr);
            QTextStream(stdout) << id << ": " << ms << " ms, " << p->inks.size() << " colors, " << p->areas << " areas, " << p->pages << " pages\n";
        };
        look("paint", {{"kind", 0}});
        look("paint-easy", {{"kind", 0}, {"colors", 10}, {"smallest", 12}});
        look("paint-fine", {{"kind", 0}, {"colors", 36}, {"smallest", 3}, {"smooth", 25}});
        look("lines", {{"kind", 1}});
        look("lines-few", {{"kind", 1}, {"detail", 10}, {"thick", 12}});
        look("lines-many", {{"kind", 1}, {"detail", 90}, {"thick", 4}});
        look("shapes", {{"kind", 1}, {"style", 1}});
        look("cross", {{"kind", 2}});
    }
}

void MakerChecks::craftWindow()
{
    QTemporaryDir dir;
    const QString photo = qEnvironmentVariable("PEP_CRAFT_PHOTOS").split(',').value(0);
    const QImage pic = photo.isEmpty() ? scene(1200, 800) : QImage(photo);
    CraftDialog d(pic, "Hills", dir.path());
    d.show();
    for (int kind = 0; kind < 3; ++kind) {
        d.set("kind", kind);
        QTest::qWait(60);
        d.waitForTest();
        shot(d.grab().toImage(), QString("window-craft-%1").arg(kind));
        CHECK(d.pattern() && !d.canvas()->picture().isNull());
    }
    CHECK(d.pattern()->pages > 1);
    const QImage first = d.canvas()->picture();
    d.showPage(d.pattern()->pages - 1);
    d.waitForTest();
    CHECK(d.num("page") == d.pattern()->pages - 1 && d.canvas()->picture() != first);
    d.showPage(99);
    CHECK(d.num("page") == d.pattern()->pages - 1);
    CHECK(d.savePdf(dir.filePath("hills.pdf")) && QFileInfo(dir.filePath("hills.pdf")).size() > 10000);

    MainWindow w;
    w.resize(1300, 850);
    w.show();
    const Craft::PatternPtr cross = d.pattern();
    w.placePattern(*cross, d.kindName());
    Document* doc = w.currentView()->document();
    CHECK(Pages::count(doc) == cross->pages && Pages::current(doc) == 0 && doc->root()->children.size() >= 3 && doc->isModified());
    d.set("kind", 0);
    d.waitForTest();
    w.placePattern(*d.pattern(), d.kindName());
    doc = w.currentView()->document();
    QStringList names;
    for (const auto& l : doc->root()->children)
        names << l->name;
    CHECK(names.contains("Outlines") && names.contains("Numbers") && names.contains("Colors") && doc->dpi() == 300);
    QTest::qWait(300);
    shot(w.grab().toImage(), "window-craft-document");
}

// Hide Private Things. PEP_HIDE_PHOTOS=<a,b> = real photos through the real AI (with PEP_MAKER_SHOTS).
void MakerChecks::hide()
{
    using namespace Privacy;
    CHECK(looksPrivate("Call +1 (555) 010-4477") && looksPrivate("jane.doe@example.com") && looksPrivate("No. 4929 1234 5678 9012") && looksPrivate("DE12 5001 0517 0648 4898 90"));
    CHECK(!looksPrivate("Bakery") && !looksPrivate("Open 9:00 - 18:00") && !looksPrivate("$ 1299.00") && !looksPrivate("Route 66"));
    auto box = [](Kind kind, const QRectF& r, const QString& text = {}, bool on = true) { return Thing{kind, {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()}, text, 1, on}; };

    // The same words seen twice, and the words on a plate.
    QList<Thing> some{box(Face, {10, 10, 50, 60}), box(Plate, {300, 300, 100, 30}), box(Words, {305, 303, 88, 22}, "AB 123"), box(Words, {100, 200, 80, 20}, "Main Str"),
                      box(Words, {100, 200, 130, 21}, "Main Street"), box(Words, {400, 50, 90, 20}, "Hotel")};
    tidy(&some);
    CHECK(some.size() == 4 && some[2].text == "Hotel" && some[3].text == "Main Street");

    // Covered means covered: no pixel of the place shows, the rest is untouched, and the letters are gone.
    QImage words(900, 300, QImage::Format_ARGB32_Premultiplied);
    words.fill(QColor(230, 225, 210));
    {
        QPainter p(&words);
        p.setPen(QColor(20, 30, 60));
        QFont f("DejaVu Sans");
        f.setPixelSize(60);
        p.setFont(f);
        p.drawText(QRect(100, 100, 700, 100), Qt::AlignCenter, "Secret 5550104477");
    }
    const Thing line = box(Words, {110, 115, 680, 70}, "Secret");
    auto applied = [](const QImage& on, const Cover& c) {
        QImage out = on;
        QPainter p(&out);
        p.drawImage(c.rect.topLeft(), c.image);
        p.end();
        return out;
    };
    // The largest jump between two neighbors in the place: letters have large ones.
    auto jump = [](const QImage& img, const QRect& r) {
        int most = 0;
        for (int y = r.top(); y < r.bottom(); ++y)
            for (int x = r.left(); x < r.right(); ++x)
                most = std::max(most, std::abs(qGray(img.pixel(x, y)) - qGray(img.pixel(x + 1, y))));
        return most;
    };
    CHECK(jump(words, {120, 120, 660, 60}) > 90);
    for (const Style style : {Blur, Pixels, Solid})
        for (const int strength : {0, 50, 100}) {
            const Cover c = cover(words, line, {style, strength, QColor(200, 30, 30), 7});
            const QImage out = applied(words, c);
            CHECK(!c.image.isNull() && words.rect().contains(c.rect) && c.rect.contains(QRect(110, 115, 680, 70)));
            for (const QPoint at : {QPoint(112, 117), QPoint(450, 150), QPoint(786, 182)})
                CHECK(qAlpha(c.image.pixel(at - c.rect.topLeft())) == 255);
            CHECK(out.pixel(20, 20) == words.pixel(20, 20) && out.pixel(450, 260) == words.pixel(450, 260));
            CHECK(jump(out, {120, 120, 660, 60}) < (style == Blur ? 12 : 80));
            if (style == Solid)
                CHECK(out.pixelColor(450, 150) == QColor(200, 30, 30));
            shot(out, QString("hide-words-%1-%2").arg(int(style)).arg(strength));
        }
    CHECK(cover(words, line, {Blur, 50, Qt::black, 1}).image != cover(words, line, {Blur, 50, Qt::black, 2}).image);
    CHECK(cover(words, box(Own, {-500, -500, 100, 100}), {}).image.isNull());
    CHECK(!cover(words, box(Own, {880, 280, 400, 400}), {}).image.isNull()); // over the edge

    // The window, with a stand-in for the AI.
    const QImage pic = scene(1200, 800);
    QList<Kind> asked;
    auto fake = [&](Kind kind, const QImage&, QList<Thing>* out, QString*) {
        asked << kind;
        if (kind == Face)
            *out = {box(Face, {200, 200, 120, 150}), box(Face, {700, 250, 100, 130})};
        else if (kind == Plate)
            *out = {box(Plate, {500, 600, 160, 40})};
        else
            *out = {box(Words, {900, 100, 200, 40}, "Bakery", false), box(Words, {900, 160, 200, 40}, "555 010 4477")};
        return true;
    };
    QSettings().remove("hidePrivate");
    {
        HidePrivateDialog d(pic, nullptr, fake);
        d.show();
        for (int i = 0; i < 50 && (asked.size() < 3 || d.isLooking()); ++i)
            QTest::qWait(20);
        auto* list = d.findChild<QTreeWidget*>("found");
        CHECK(asked == QList<Kind>({Face, Plate, Words}) && list && list->topLevelItemCount() == 3 && d.hidden() == 4);
        auto alphaAt = [&](int x, int y) {
            const Cover c = d.result();
            return c.rect.contains(x, y) ? qAlpha(c.image.pixel(QPoint(x, y) - c.rect.topLeft())) : 0;
        };
        CHECK(alphaAt(260, 270) == 255 && alphaAt(580, 620) == 255 && alphaAt(1000, 120) == 0 && alphaAt(1000, 180) == 255);
        auto click = [&](QPointF at) {
            emit d.canvas()->pressed(at, Qt::NoModifier);
            emit d.canvas()->released(at);
        };
        click({260, 270}); // shown again
        click({1000, 120});
        CHECK(d.hidden() == 4 && alphaAt(260, 270) == 0 && alphaAt(1000, 120) == 255);
        emit d.canvas()->pressed({50, 500}, Qt::NoModifier);
        emit d.canvas()->dragged({250, 700});
        emit d.canvas()->released({250, 700});
        CHECK(list->topLevelItemCount() == 4 && d.hidden() == 5 && alphaAt(150, 600) == 255);
        QTest::qWait(100);
        shot(d.grab().toImage(), "window-hide");
        list->topLevelItem(0)->setCheckState(0, Qt::Checked); // all faces
        CHECK(d.hidden() == 6);
        list->topLevelItem(2)->setCheckState(0, Qt::Unchecked);
        CHECK(d.hidden() == 4 && alphaAt(1000, 180) == 0);
        d.findChild<QComboBox*>("style")->setCurrentIndex(Solid);
        const Cover c = d.result();
        CHECK(c.image.pixelColor(QPoint(150, 600) - c.rect.topLeft()) == QColor(Qt::black));
        d.reject();
    }

    // The command: a layer on top, the photo as it was, one history step, and no small copies left in the photo's notes.
    MainWindow w;
    auto* doc = new Document(pic, &w);
    const QByteArray note = "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\"><rdf:Description rdf:about=\"\" "
                            "xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\" xmlns:xmpGImg=\"http://ns.adobe.com/xap/1.0/g/img/\" xmp:CreatorTool=\"Camera\"><xmp:Thumbnails><rdf:Alt><rdf:li "
                            "rdf:parseType=\"Resource\"><xmpGImg:image>SMALLCOPY</xmpGImg:image></rdf:li></rdf:Alt></xmp:Thumbnails></rdf:Description></rdf:RDF></x:xmpmeta>";
    auto keep = std::make_shared<PsdKeep>();
    keep->resources.push_back({PhotoInfo::kXmp, {}, note});
    keep->resources.push_back({1036, {}, "SMALLCOPY"});
    doc->root()->psdKeep = keep;
    doc->commit("Notes");
    w.addDocument(doc, true);
    const size_t layers = doc->root()->children.size();
    QTimer::singleShot(250, [&] {
        auto* d = qobject_cast<HidePrivateDialog*>(QApplication::activeModalWidget());
        CHECK(d);
        if (!d)
            return;
        emit d->canvas()->pressed({300, 300}, Qt::NoModifier);
        emit d->canvas()->dragged({600, 500});
        emit d->canvas()->released({600, 500});
        d->accept();
    });
    w.makerCommand("hide");
    CHECK(doc->root()->children.size() == layers + 1 && doc->root()->children.back()->name == "Hidden" && doc->composite8().pixel(450, 400) != pic.pixel(450, 400));
    CHECK(doc->composite8().pixel(900, 700) == pic.pixel(900, 700) && doc->root()->children.front()->image.pixel(450, 400) == pic.pixel(450, 400));
    bool small = false, camera = false;
    for (const auto& r : doc->root()->psdKeep->resources) {
        small = small || r.data.contains("SMALLCOPY");
        camera = camera || r.data.contains("Camera");
    }
    CHECK(!small && camera);
    doc->undo();
    CHECK(doc->root()->children.size() == layers && doc->root()->psdKeep->resources.size() == 2);
    QSettings().remove("hidePrivate");

    for (const QString& file : qEnvironmentVariable("PEP_HIDE_PHOTOS").split(',', Qt::SkipEmptyParts)) {
        const QImage photo = QImage(file).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        HidePrivateDialog d(photo);
        d.show();
        QElapsedTimer t;
        t.start();
        QTest::qWait(50);
        while (d.isLooking())
            QTest::qWait(20);
        QTextStream(stdout) << QFileInfo(file).fileName() << " " << photo.width() << " x " << photo.height() << ": " << t.elapsed() << " ms, " << d.hidden() << " hidden\n";
        QTest::qWait(100);
        shot(d.grab().toImage(), "hide-" + QFileInfo(file).completeBaseName());
    }
}

// Best faces for group photos. PEP_GROUP_PHOTOS=<a,b,c> tries real photos (with the PEP_AI_* settings).
void MakerChecks::group()
{
    const QString dir = Lessons::practiceFolder("group");
    QStringList files;
    std::vector<GroupShot::Shot> shots;
    std::vector<QImage> photos;
    for (int i = 1; i < 4; ++i) {
        files << QString("%1/Group %2.jpg").arg(dir).arg(i);
        photos.push_back(QImage(files.back()).convertToFormat(QImage::Format_ARGB32_Premultiplied));
        shots.push_back(GroupShot::makeShot(files.back(), photos.back(), Lessons::practiceFaces(files.back())));
    }
    // How the camera moved, and who is who, even when a photo lists its faces in another order.
    const QTransform moved = GroupShot::camera(shots[1], shots[0]);
    CHECK(QLineF(moved.map(QPointF(600, 400)), QPointF(606, 396)).length() < 3);
    std::swap(shots[1].faces[0], shots[1].faces[2]);
    const auto who = GroupShot::people(shots);
    CHECK(who.size() == 3);
    if (who.size() != 3)
        return;
    CHECK(who[0].face == std::vector<int>({0, 2, 0}) && who[2].face == std::vector<int>({2, 0, 2}));
    for (const auto& p : who)
        GroupShot::judge(shots, p);
    CHECK(shots[0].faces[0].why.contains("Eyes closed") && shots[1].faces[2].score > shots[0].faces[0].score + 20 && shots[2].faces[0].why.isEmpty());
    // Open eyes for the first person; the photo they come from is darker.
    auto level = [](const QImage& img, const QRect& r) {
        double sum = 0;
        for (int y = r.top(); y <= r.bottom(); ++y)
            for (int x = r.left(); x <= r.right(); ++x)
                sum += qGray(img.pixel(x, y));
        return sum / (r.width() * r.height());
    };
    QImage dark = photos[1];
    for (int y = 0; y < dark.height(); ++y)
        for (int x = 0; x < dark.width(); ++x) {
            const QRgb c = dark.pixel(x, y);
            dark.setPixel(x, y, qRgb(qRed(c) * 7 / 10, qGreen(c) * 7 / 10, qBlue(c) * 8 / 10));
        }
    const GroupShot::Face &here = shots[0].faces[0], &there = shots[1].faces[2];
    const std::vector<GroupShot::Face> others{shots[0].faces[1], shots[0].faces[2]}, othersThere{shots[1].faces[0], shots[1].faces[1]};
    for (const QImage* from : {&photos[1], &dark}) {
        const GroupShot::Swap s = GroupShot::swap(photos[0], here, others, *from, there, othersThere, moved, {});
        CHECK(s.error.isEmpty() && !s.image.isNull() && s.misfit < GroupShot::kPoor);
        QImage out = photos[0];
        GroupShot::put(out, s);
        shot(out, from == &dark ? "group-from-dark" : "group-swapped");
        const QPoint c = here.box.center().toPoint(), t = there.box.center().toPoint();
        // The white of the eye is there, the cheek is as bright as before, and nobody else changed.
        CHECK(std::fabs(level(out, QRect(c + QPoint(-30, -20), QSize(60, 24))) - level(photos[1], QRect(t + QPoint(-30, -20), QSize(60, 24)))) < 14);
        CHECK(std::fabs(level(out, QRect(c + QPoint(-7, -26), QSize(14, 12))) - level(photos[0], QRect(c + QPoint(-7, -26), QSize(14, 12)))) < 9);
        CHECK(out.copy(500, 0, 700, 800) == photos[0].copy(500, 0, 700, 800));
    }
    // A face at the edge of the other photo can't be used.
    const QImage cut = photos[1].copy(there.box.center().toPoint().x(), 0, 1200 - there.box.center().toPoint().x(), 800);
    GroupShot::Face half = there;
    half.box.translate(-(photos[1].width() - cut.width()), 0);
    half.marks.oval.translate(-(photos[1].width() - cut.width()), 0);
    for (QPointF& p : half.marks.points)
        p.rx() -= photos[1].width() - cut.width();
    CHECK(GroupShot::swap(photos[0], here, others, cut, half, {}, QTransform::fromTranslate(photos[1].width() - cut.width(), 0) * moved, {}).image.isNull());
    // A face somebody drew around is found in the other photos.
    const GroupShot::Face byHand = GroupShot::faceByHand(shots[0].faces[1].box);
    const GroupShot::Face found = GroupShot::follow(shots[0], byHand, shots[2], GroupShot::camera(shots[0], shots[2]));
    CHECK(QLineF(found.box.center(), shots[2].faces[1].box.center()).length() < 8);

    // The window: with faces found by themselves, and with none.
    const auto load = [](const QString& path, QString*) { return GroupShotDialog::Photo{path, QFileInfo(path).completeBaseName(), QImage(path).convertToFormat(QImage::Format_ARGB32_Premultiplied)}; };
    {
        GroupShotDialog d(load, [](const GroupShotDialog::Photo& p, QString*) { return Lessons::practiceFaces(p.path); });
        CHECK(d.addPhotos(files) && d.people() == 3);
        d.show();
        d.waitForTest();
        // Only faces with open eyes are left.
        const bool awake[3][3] = {{false, true, true}, {true, false, true}, {true, true, false}}; // person, photo
        for (int i = 0; i < 3; ++i)
            CHECK(awake[i][d.chosen(i)]);
        shot(d.grab().toImage(), "window-group");
        const int main = d.mainPhoto(), other = (main + 1) % 3;
        QTest::mouseClick(d.table()->viewport(), Qt::LeftButton, {}, d.table()->cellRect(2, other).center());
        d.waitForTest();
        CHECK(d.chosen(2) == other && !d.parts().empty());
        QTest::mouseClick(d.table()->viewport(), Qt::LeftButton, {}, d.table()->headRect(other).center());
        d.waitForTest();
        CHECK(d.mainPhoto() == other && d.chosen(2) == other && d.canvas()->picture().size() == QSize(1200, 800));
        emit d.table()->leaveOut((other + 1) % 3);
        d.waitForTest();
        CHECK(d.photos().size() == 2 && d.people() == 3 && d.chosen(0) < 2);
        CHECK(d.addPhotos(files) && d.photos().size() == 3);
        d.waitForTest();
    }
    {
        GroupShotDialog d(load, {});
        CHECK(d.addPhotos(files) && d.people() == 0);
        d.show();
        d.markFace(shots[0].faces[0].box);
        CHECK(d.people() == 1);
        d.pick(0, 1);
        d.waitForTest();
        CHECK(d.parts().size() == 1);
        shot(d.grab().toImage(), "window-group-by-hand");
        CHECK(!d.addPhotos({}) || d.photos().size() == 3);
    }
    const QStringList real = qEnvironmentVariable("PEP_GROUP_PHOTOS").split(',', Qt::SkipEmptyParts);
    if (real.size() > 1) {
        MainWindow w;
        w.resize(1400, 900);
        w.show();
        QTimer t;
        QObject::connect(&t, &QTimer::timeout, &w, [&] {
            auto* d = qobject_cast<GroupShotDialog*>(QApplication::activeModalWidget());
            if (!d)
                return;
            t.stop();
            d->waitForTest();
            if (d->parts().empty())
                d->pick(0, d->mainPhoto() ? 0 : 1);
            d->waitForTest();
            QTest::qWait(200);
            shot(d->grab().toImage(), "window-group-real");
            shot(d->canvas()->picture(), "group-real");
            d->accept();
        });
        t.start(100);
        w.groupPhoto(real);
        QTest::qWait(200);
        shot(w.grab().toImage(), "window-group-document");
        CHECK(w.currentView() && w.currentView()->document()->root()->children.size() > 1);
        if (w.currentView())
            shot(w.currentView()->document()->composite8(), "group-real-document");
    }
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
    part("group", MakerChecks::group);
    part("fog", MakerChecks::fog);
    part("negative", MakerChecks::negative);
    part("repair", MakerChecks::repair);
    part("mockups", MakerChecks::mockups);
    part("lithophane", MakerChecks::lithophane);
    part("phonehdr", MakerChecks::phoneHdr);
    part("craft", MakerChecks::craft);
    part("craftwindow", MakerChecks::craftWindow);
    part("hide", MakerChecks::hide);
    part("qr", MakerChecks::qr);
    part("share", MakerChecks::share);
    part("stickers", MakerChecks::stickers);
    part("textures", MakerChecks::textures);
    part("sprites", MakerChecks::sprites);
    part("animations", MakerChecks::animations);
    part("pixels", MakerChecks::pixels);
    part("tiles", MakerChecks::tiles);
    part("photowindows", MakerChecks::photoWindows);
    return s_failed + PaperCheck::run() + MotionChecks::run();
}
