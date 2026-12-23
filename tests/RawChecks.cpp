// Self-checks for the Camera Raw additions: spots, fringes, straightening, Point Color, calibration,
// noise removal, subject masks. PEP_RAW_LAB=<folder of photos> also writes pictures to PEP_PHOTO_OUT.
#include "CameraRaw.h"
#include "Filters.h"
#include "LensBlur.h"
#include "CameraRawPrep.h"
#include "CameraRawPresets.h"
#include "dialogs/CameraRawDialog.h"

#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QJsonArray>
#include <QMouseEvent>
#include <QPainter>
#include <QTextStream>

#include <cmath>
#include <random>

namespace {

int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL RawChecks line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

QImage gradient(int w, int h)
{
    QImage i(w, h, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            i.setPixel(x, y, qRgb(60 + x * 120 / w, 90 + y * 100 / h, 150));
    return i;
}

double diff(const QImage& a, const QImage& b, QRect r = {})
{
    if (r.isNull())
        r = a.rect();
    const QImage p = a.convertToFormat(QImage::Format_ARGB32), q = b.convertToFormat(QImage::Format_ARGB32);
    double s = 0;
    for (int y = r.top(); y <= r.bottom(); ++y)
        for (int x = r.left(); x <= r.right(); ++x) {
            const QRgb u = p.pixel(x, y), v = q.pixel(x, y);
            s += std::abs(qRed(u) - qRed(v)) + std::abs(qGreen(u) - qGreen(v)) + std::abs(qBlue(u) - qBlue(v));
        }
    return s / (3.0 * r.width() * r.height());
}

void spots()
{
    const QImage clean = gradient(300, 200);
    QImage dirty = clean;
    {
        QPainter p(&dirty);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(20, 20, 20));
        p.drawEllipse(QPointF(100, 80), 6, 6);
        p.drawEllipse(QPointF(200, 140), 4, 4);
    }
    const QPointF at(100 / 300.0, 80 / 200.0);
    const double r = 9 / 300.0;
    const QPointF from = CameraRaw::findSpotSource(dirty, at, r, {});
    CHECK(std::hypot((from.x() - at.x()) * 300, (from.y() - at.y()) * 200) > 17);
    // Never copies from the other spot.
    CHECK(std::hypot(from.x() * 300 - 200, from.y() * 200 - 140) > 11);
    QJsonObject spot{{"x", at.x()}, {"y", at.y()}, {"sx", from.x()}, {"sy", from.y()}, {"r", r}, {"feather", 30}, {"opacity", 100}, {"type", "heal"}};
    const QJsonObject p{{"spots", QJsonArray{spot}}};
    CHECK(!CameraRaw::isIdentity(p) && CameraRaw::needsPrep(p));
    const QImage out = CameraRaw::develop(dirty, p);
    const QRect box(85, 65, 30, 30);
    CHECK(out.format() == dirty.format());
    CHECK(diff(dirty, clean, box) > 5);
    CHECK(diff(out, clean, box) < 1.0);
    CHECK(diff(out, dirty, QRect(180, 100, 60, 60)) == 0);
    // Healing follows the colours around the spot; cloning copies as is.
    spot["sx"] = 0.8;
    spot["sy"] = 0.2;
    CHECK(diff(CameraRaw::develop(dirty, QJsonObject{{"spots", QJsonArray{spot}}}), clean, box) < 1.5);
    spot["type"] = "clone";
    CHECK(diff(CameraRaw::develop(dirty, QJsonObject{{"spots", QJsonArray{spot}}}), clean, box) > 5);
    // The same at 16 bits, and in a half-size preview.
    const QImage deep = CameraRaw::develop(dirty.convertToFormat(QImage::Format_RGBA64_Premultiplied), p);
    CHECK(deep.depth() == 64 && diff(deep, clean, box) < 1.0);
    const QImage half = dirty.scaled(150, 100, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    CHECK(diff(CameraRaw::develop(half, p, 0.5, {}, QSize(300, 200)), out.scaled(150, 100, Qt::IgnoreAspectRatio, Qt::SmoothTransformation), QRect(42, 32, 16, 16)) < 1.5);
    const QImage vis = CameraRaw::visualizeSpots(dirty, 0.5);
    CHECK(qGray(vis.pixel(100, 80)) > 200 && qGray(vis.pixel(40, 40)) < 60);
}

void fringes()
{
    // White beside black with a purple line on the edge, and a purple thing away from any edge.
    QImage im(200, 100, QImage::Format_ARGB32_Premultiplied);
    im.fill(QColor(150, 90, 200));
    QPainter p(&im);
    p.fillRect(0, 0, 60, 100, Qt::white);
    p.fillRect(60, 0, 40, 100, QColor(20, 20, 20));
    p.fillRect(60, 0, 2, 100, QColor(120, 40, 190));
    p.end();
    const QImage o = CameraRaw::develop(im, QJsonObject{{"fringePurple", 15.0}});
    const QRgb e = o.pixel(60, 50);
    CHECK(qBlue(e) - qGreen(e) < 25);
    CHECK(o.pixel(160, 50) == im.pixel(160, 50));
    CHECK(o.pixel(20, 50) == im.pixel(20, 50));
}

// A wall of windows seen through a tilted camera.
QImage wall(const QTransform& t, QSize s)
{
    QImage im(s, QImage::Format_ARGB32_Premultiplied);
    im.fill(QColor(120, 140, 170));
    QPainter p(&im);
    p.setRenderHint(QPainter::Antialiasing);
    p.setTransform(t);
    p.fillRect(QRectF(100, 80, 600, 440), QColor(200, 190, 170));
    for (int i = 0; i < 6; ++i)
        for (int j = 0; j < 4; ++j)
            p.fillRect(QRectF(140 + i * 90, 110 + j * 100, 50, 60), QColor(50, 55, 70));
    return im;
}

double worstTilt(const QImage& im, bool vertical)
{
    double worst = 0;
    int n = 0;
    for (const QLineF& l : CameraRaw::findLines(im)) {
        const bool v = std::fabs(l.dy()) > std::fabs(l.dx());
        if (v != vertical)
            continue;
        const double a = v ? std::atan2(l.dx(), l.dy()) : std::atan2(l.dy(), l.dx());
        double d = a * 180 / 3.14159265;
        while (d > 90) d -= 180;
        while (d < -90) d += 180;
        // Lines along the picture's own border (blank corners) don't count.
        worst = std::max(worst, std::fabs(d));
        ++n;
    }
    return n < 5 ? 99 : worst;
}

void upright()
{
    const QSize s(800, 600);
    const QImage straight = wall(QTransform(), s);
    CHECK(worstTilt(straight, true) < 0.3);
    // Looking up at the wall, slightly turned.
    const QImage up = wall(CameraRaw::transformFor(QJsonObject{{"tVertical", 45}, {"tRotate", 3}, {"tFill", 0}, {"tScale", 80}}, s), s);
    CHECK(worstTilt(up, true) > 4);
    const auto lines = CameraRaw::findLines(up);
    CHECK(lines.size() > 30);
    for (const char* mode : {"vertical", "full"}) {
        QJsonObject p{{"upright", CameraRaw::solveUpright(mode, lines, s)}, {"tFill", 0}};
        const QImage o = CameraRaw::develop(up, p);
        const double t = worstTilt(o, true);
        if (t > 1.0)
            QTextStream(stdout) << mode << " leaves " << t << " degrees\n";
        CHECK(t < 1.0);
    }
    const QImage side = wall(CameraRaw::transformFor(QJsonObject{{"tVertical", 30}, {"tHorizontal", -40}, {"tFill", 0}, {"tScale", 75}}, s), s);
    const QJsonArray full = CameraRaw::solveUpright("full", CameraRaw::findLines(side), s);
    const QImage fixed = CameraRaw::develop(side, QJsonObject{{"upright", full}, {"tFill", 0}});
    if (worstTilt(fixed, false) >= 1.0 || worstTilt(fixed, true) >= 1.0) {
        QTextStream(stdout) << "full: " << worstTilt(side, false) << " -> " << worstTilt(fixed, false) << ", upright " << worstTilt(fixed, true) << "\n";
        side.save("/tmp/side.png");
        fixed.save("/tmp/fixed.png");
    }
    CHECK(worstTilt(side, false) > 4 && worstTilt(fixed, false) < 1.0 && worstTilt(fixed, true) < 1.0);
    // Level only turns.
    const QImage tilt = wall(CameraRaw::transformFor(QJsonObject{{"tRotate", 5}, {"tFill", 0}, {"tScale", 90}}, s), s);
    const QImage lev = CameraRaw::develop(tilt, QJsonObject{{"upright", CameraRaw::solveUpright("level", CameraRaw::findLines(tilt), s)}});
    CHECK(worstTilt(lev, false) < 0.4);
    // Filling the frame leaves no blank corners.
    QTextStream(stdout) << qAlpha(lev.pixel(0, 0)) << " " << qAlpha(lev.pixel(799, 0)) << " " << qAlpha(lev.pixel(0, 599)) << " " << qAlpha(lev.pixel(799, 599)) << "\n";
    CHECK(qAlpha(lev.pixel(0, 0)) == 255 && qAlpha(lev.pixel(799, 0)) == 255 && qAlpha(lev.pixel(0, 599)) == 255 && qAlpha(lev.pixel(799, 599)) == 255);
    // Two hand-drawn lines.
    const QTransform t = CameraRaw::transformFor(QJsonObject{{"tVertical", 45}, {"tFill", 0}, {"tScale", 80}}, s);
    const std::vector<QLineF> guides{QLineF(t.map(QPointF(100, 80)), t.map(QPointF(100, 520))), QLineF(t.map(QPointF(700, 80)), t.map(QPointF(700, 520)))};
    const QTransform g = CameraRaw::transformFor(QJsonObject{{"upright", CameraRaw::solveUpright("guided", guides, s)}, {"tFill", 0}}, s);
    for (const QLineF& l : guides)
        CHECK(std::fabs(g.map(l.p1()).x() - g.map(l.p2()).x()) < 1.0);
    CHECK(CameraRaw::solveUpright("auto", CameraRaw::findLines(gradient(300, 200)), QSize(300, 200)).isEmpty());
}

void colours()
{
    QImage im(90, 30, QImage::Format_ARGB32_Premultiplied);
    QPainter p(&im);
    p.fillRect(0, 0, 30, 30, QColor(200, 60, 50));
    p.fillRect(30, 0, 30, 30, QColor(60, 90, 200));
    p.fillRect(60, 0, 30, 30, QColor(128, 128, 128));
    p.end();
    const QJsonObject pc{{"r", 200 / 255.0}, {"g", 60 / 255.0}, {"b", 50 / 255.0}, {"hue", 60}, {"sat", 0}, {"lum", 0}, {"range", 40}};
    const QJsonObject pr{{"pointColors", QJsonArray{pc}}};
    CHECK(!CameraRaw::isIdentity(pr));
    const QImage o = CameraRaw::develop(im, pr);
    CHECK(qGreen(o.pixel(15, 15)) > 110);
    CHECK(o.pixel(45, 15) == im.pixel(45, 15) && o.pixel(75, 15) == im.pixel(75, 15));
    const QImage w = CameraRaw::pointWeights(im, pc);
    CHECK(qGray(w.pixel(15, 15)) == 255 && qGray(w.pixel(45, 15)) == 0);
    const QImage c = CameraRaw::develop(im, QJsonObject{{"calRedHue", 80.0}, {"calBlueSat", -50.0}});
    CHECK(diff(c, im, QRect(62, 2, 26, 26)) < 0.7);
    CHECK(qGreen(c.pixel(15, 15)) > qGreen(im.pixel(15, 15)) + 10);
    CHECK(qBlue(c.pixel(45, 15)) - qRed(c.pixel(45, 15)) < 125);
    CHECK(CameraRaw::isIdentity(QJsonObject{{"calRedHue", 0.0}, {"tScale", 100}, {"fringePurpleFrom", 250}}));
    CHECK(!CameraRaw::isIdentity(QJsonObject{{"lensVignette", 10}}));
}

void noise()
{
    const QImage clean = gradient(256, 256);
    QImage edge = clean, noisy;
    {
        QPainter p(&edge);
        p.fillRect(100, 60, 80, 120, QColor(230, 220, 60));
    }
    noisy = edge;
    std::mt19937 rng(3);
    std::normal_distribution<double> n(0, 12);
    for (int y = 0; y < 256; ++y)
        for (int x = 0; x < 256; ++x) {
            const QRgb q = edge.pixel(x, y);
            auto c = [&](int v) { return std::clamp(int(std::lround(v + n(rng))), 0, 255); };
            noisy.setPixel(x, y, qRgb(c(qRed(q)), c(qGreen(q)), c(qBlue(q))));
        }
    const double before = diff(noisy, edge), after = diff(CameraRaw::develop(noisy, QJsonObject{{"denoise", 80}}), edge);
    QTextStream(stdout) << "noise removal: error " << before << " -> " << after << "\n";
    CHECK(after < before * 0.4);
    // A clean version made earlier (by the AI) is used for exactly that picture.
    CameraRaw::setDenoised(noisy, edge);
    CHECK(CameraRaw::hasDenoised(noisy) && !CameraRaw::hasDenoised(edge));
    CHECK(diff(CameraRaw::develop(noisy, QJsonObject{{"denoise", 100}}), edge) < 0.1);
    CameraRaw::clearPrepCache();
    CHECK(!CameraRaw::hasDenoised(noisy));
}

void pictureMasks()
{
    QImage m(40, 20, QImage::Format_Grayscale8);
    m.fill(0);
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 20; ++x)
            m.scanLine(y)[x] = 255;
    QByteArray png;
    QBuffer b(&png);
    b.open(QIODevice::WriteOnly);
    m.save(&b, "PNG");
    const QJsonObject comp{{"type", "subject"}, {"op", "add"}, {"png", QString::fromLatin1(png.toBase64())}};
    const QImage im = gradient(400, 200);
    const QImage o = CameraRaw::develop(im, QJsonObject{{"masks", QJsonArray{QJsonObject{{"components", QJsonArray{comp}}, {"adj", QJsonObject{{"exposure", 1.0}}}}}}});
    CHECK(qGreen(o.pixel(60, 100)) > qGreen(im.pixel(60, 100)) + 30);
    CHECK(o.pixel(300, 100) == im.pixel(300, 100));
}

void presets()
{
    const QByteArray xmp = R"(<x:xmpmeta xmlns:x="adobe:ns:meta/"><rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">
      <rdf:Description rdf:about="" xmlns:crs="http://ns.adobe.com/camera-raw-settings/1.0/" crs:Exposure2012="+0.50" crs:Contrast2012="-10"
       crs:HueAdjustmentRed="12" crs:ConvertToGrayscale="False" crs:Temperature="5500">
       <crs:Name><rdf:Alt><rdf:li xml:lang="x-default">Test Look</rdf:li></rdf:Alt></crs:Name></rdf:Description></rdf:RDF></x:xmpmeta>)";
    QString name;
    const QJsonObject p = CameraRawPresets::fromXmp(xmp, &name);
    CHECK(name == "Test Look" && p.size() == 3 && p.value("exposure").toDouble() == 0.5 && p.value("hue_red").toDouble() == 12);
    CHECK(CameraRawPresets::builtIn().size() > 15);
    for (const auto& b : CameraRawPresets::builtIn())
        CHECK(!CameraRaw::isIdentity(b.params));
    const QJsonObject a{{"exposure", 1}, {"temp", 20}, {"sharpen", 40}}, b{{"exposure", 2}, {"contrast", 5}, {"temp", 5}};
    const QJsonObject c = CameraRawPresets::copyInto(a, b, {"basic", "detail"});
    CHECK(c.value("exposure").toInt() == 2 && c.value("contrast").toInt() == 5 && c.value("temp").toInt() == 20 && !c.contains("sharpen"));
    // Every slider of the window belongs to a group, so nothing is left out when settings are copied.
    CameraRawPresets::remember("/tmp/pep raw check.cr2", b);
    CHECK(CameraRawPresets::recall("/tmp/pep raw check.cr2") == b);
}

void window()
{
    QImage im = gradient(400, 300);
    {
        QPainter p(&im);
        p.setBrush(Qt::black);
        p.drawEllipse(QPoint(200, 150), 6, 6);
    }
    CameraRawDialog d(im, {}, im.size(), QJsonObject{}, "x");
    d.resize(1200, 800);
    d.show();
    d.waitForTest();
    CHECK(CameraRaw::isIdentity(d.params()));
    for (const QString& k : d.settingKeys())
        if (CameraRawPresets::groupOf(k).isEmpty()) {
            QTextStream(stdout) << "no group: " << k << "\n";
            CHECK(false);
        }
    d.showPageForTest(3);
    QWidget* v = d.pictureWidget();
    auto mouse = [&](QEvent::Type t, QPointF at, Qt::MouseButtons b) {
        QMouseEvent e(t, at, v->mapToGlobal(at), t == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, b, Qt::NoModifier);
        QApplication::sendEvent(v, &e);
    };
    const QPointF mid(v->width() / 2.0, v->height() / 2.0);
    mouse(QEvent::MouseButtonPress, mid, Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, mid, Qt::NoButton);
    d.waitForTest();
    QJsonArray sp = d.params().value("spots").toArray();
    CHECK(sp.size() == 1 && std::fabs(sp.at(0).toObject().value("x").toDouble() - 0.5) < 0.02);
    CHECK(!CameraRaw::isIdentity(d.params()));
    // Drag it a little: the source follows.
    const double sx = sp.at(0).toObject().value("sx").toDouble();
    mouse(QEvent::MouseButtonPress, mid, Qt::LeftButton);
    mouse(QEvent::MouseMove, mid + QPointF(40, 0), Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, mid + QPointF(40, 0), Qt::NoButton);
    sp = d.params().value("spots").toArray();
    CHECK(sp.size() == 1 && sp.at(0).toObject().value("x").toDouble() > 0.52 && sp.at(0).toObject().value("sx").toDouble() > sx + 0.02);
    QKeyEvent del(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
    QApplication::sendEvent(&d, &del);
    CHECK(d.params().value("spots").toArray().isEmpty());
}

void lensBlur()
{
    // A red square in front of a grey wall with a white dot.
    const QSize z(300, 200);
    QImage im(z, QImage::Format_ARGB32_Premultiplied), depth(z, QImage::Format_Grayscale8);
    im.fill(QColor(90, 100, 110));
    depth.fill(20);
    {
        QPainter p(&im), q(&depth);
        p.fillRect(100, 50, 80, 100, QColor(220, 20, 20));
        p.fillRect(40, 40, 6, 6, Qt::white);
        q.fillRect(100, 50, 80, 100, QColor(230, 230, 230));
    }
    QJsonObject p{{"engine", 2}, {"radius", 14}, {"range", 10}, {"focus", 90}, {"source", "ai"}, {"depthPng", LensBlur::encodeDepth(depth)}};
    Filters::Context c;
    c.docSize = z;
    QImage o = im;
    Filters::run("lensBlur", o, p, c);
    CHECK(diff(o, im, QRect(104, 54, 72, 92)) < 1);
    // The wall beside the sharp square keeps its own colour: no red halo.
    CHECK(diff(o, im, QRect(184, 60, 30, 80)) < 1.5);
    CHECK(diff(o, im, QRect(182, 60, 1, 80)) < 4);
    CHECK(qGray(o.pixel(43, 43)) < 200 && qGray(o.pixel(43, 43)) > qGray(im.pixel(20, 20)) && qGray(o.pixel(52, 43)) > qGray(im.pixel(20, 20)));
    // Focus on the wall: the square goes soft and spills over its outline.
    p["focus"] = 8;
    o = im;
    Filters::run("lensBlur", o, p, c);
    CHECK(o.pixel(43, 43) == im.pixel(43, 43) || diff(o, im, QRect(42, 42, 3, 3)) < 1);
    CHECK(qRed(o.pixel(184, 100)) > qRed(im.pixel(184, 100)) + 30 && qRed(o.pixel(178, 100)) < 215);
    // A flat picture stays flat with every iris, and a tall picture made in strips has no seams.
    QImage flat(500, 1200, QImage::Format_ARGB32_Premultiplied);
    flat.fill(QColor(70, 130, 200));
    for (int blades : {0, 3, 6}) {
        QImage f = flat.copy(0, 0, 120, 90);
        Filters::run("lensBlur", f, QJsonObject{{"engine", 2}, {"radius", 25}, {"source", "none"}, {"blades", blades}, {"angle", 20}}, {});
        CHECK(diff(f, flat.copy(0, 0, 120, 90)) < 1.01);
    }
    // Old settings still give the old blur.
    QImage a = im;
    Filters::run("lensBlur", a, QJsonObject{{"radius", 6}}, c);
    CHECK(diff(a, im) > 0.5);
}

void lab(const QString& in, const QString& out)
{
    QDir().mkpath(out);
    QTextStream log(stdout);
    for (const QFileInfo& f : QDir(in).entryInfoList({"*.jpg", "*.png"}, QDir::Files)) {
        const QImage pic = QImage(f.absoluteFilePath()).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (pic.isNull())
            continue;
        QElapsedTimer t;
        t.start();
        const auto lines = CameraRaw::findLines(pic);
        log << f.fileName() << " " << lines.size() << " lines, " << t.elapsed() << " ms\n";
        for (const char* mode : {"auto", "level", "vertical", "full"}) {
            t.restart();
            const QJsonArray h = CameraRaw::solveUpright(mode, lines, pic.size());
            log << "  " << mode << " " << t.elapsed() << " ms" << (h.isEmpty() ? " nothing" : "") << "\n";
            if (!h.isEmpty())
                CameraRaw::develop(pic, QJsonObject{{"upright", h}}).save(out + "/" + f.completeBaseName() + "-" + mode + ".jpg", "JPG", 90);
        }
        log.flush();
    }
}

} // namespace

int runRawChecks()
{
    failures = 0;
    if (const QString in = qEnvironmentVariable("PEP_RAW_LAB"); !in.isEmpty()) {
        lab(in, qEnvironmentVariable("PEP_PHOTO_OUT", "/tmp/rawlab"));
        return 0;
    }
    spots();
    fringes();
    upright();
    colours();
    noise();
    pictureMasks();
    presets();
    lensBlur();
    window();
    QTextStream(stdout) << "raw checks done, " << failures << " failures\n";
    return failures;
}
