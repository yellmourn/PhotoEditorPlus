// Self-checks for selections and photo work: Select and Mask, Focus Area, sky, distractions,
// Content-Aware Fill window. PEP_PHOTO_LAB=<folder of photos> (with PEP_PHOTO_OUT=<folder>) also runs
// them on real photos and writes pictures to look at.
#include "ContentAware.h"
#include "Cutout.h"
#include "Document.h"
#include "HighBit.h"
#include "Layer.h"
#include "Matting.h"
#include "SelectOps.h"
#include "SkyReplace.h"
#include "ai/AiEdit.h"
#include "dialogs/PhotoSelectDialogs.h"
#include "dialogs/SelectAndMaskDialog.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QPainter>
#include <QTextStream>

#include <cmath>
#include <memory>
#include <random>

namespace {

int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL PhotoChecks line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

QImage argb(int w, int h, QColor c)
{
    QImage i(w, h, QImage::Format_ARGB32_Premultiplied);
    i.fill(c);
    return i;
}

// A dark disc with thin "hairs" on a bright background, its true coverage in `truth`.
QImage hairy(QImage* truth)
{
    const int n = 400;
    QImage t(n * 2, n * 2, QImage::Format_Grayscale8);
    t.fill(0);
    {
        QPainter p(&t);
        p.setRenderHint(QPainter::Antialiasing);
        p.setBrush(Qt::white);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QPointF(n, n), n * 0.45, n * 0.45);
        p.setPen(QPen(Qt::white, 3));
        for (int i = 0; i < 90; ++i) {
            const double a = i * 2 * 3.14159265 / 90;
            p.drawLine(QPointF(n + std::cos(a) * n * 0.4, n + std::sin(a) * n * 0.4), QPointF(n + std::cos(a + 0.1) * n * 0.6, n + std::sin(a + 0.1) * n * 0.6));
        }
    }
    t = t.scaled(n, n, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
    QImage pic(n, n, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x) {
            const double a = qGray(t.pixel(x, y)) / 255.0, g = x * 0.08;
            pic.setPixel(x, y, qRgb(int(70 * a + (150 + g) * (1 - a)), int(40 * a + (200 - g) * (1 - a)), int(30 * a + 235 * (1 - a))));
        }
    *truth = t;
    return pic;
}

double meanError(const QImage& a, const QImage& b, const QRect& r)
{
    double s = 0;
    for (int y = r.top(); y <= r.bottom(); ++y)
        for (int x = r.left(); x <= r.right(); ++x)
            s += std::abs(int(a.constScanLine(y)[x]) - int(b.constScanLine(y)[x]));
    return s / (double(r.width()) * r.height());
}

void selectAndMask()
{
    QImage truth;
    const QImage pic = hairy(&truth);
    // A rough selection: the disc without its hairs.
    QImage rough(pic.size(), QImage::Format_Grayscale8);
    rough.fill(0);
    {
        QPainter p(&rough);
        p.setBrush(Qt::white);
        p.drawEllipse(QPointF(200, 200), 88, 88);
    }
    Document d(pic);
    d.setSelection(rough, "Rough");
    SelectAndMaskDialog dlg(&d);
    dlg.waitForTest();
    const double before = meanError(rough, truth, truth.rect());
    dlg.setTool(SelectAndMaskDialog::Refine);
    QList<QPointF> ring;
    for (int i = 0; i <= 60; ++i)
        ring << QPointF(200 + std::cos(i / 60.0 * 6.2832) * 105, 200 + std::sin(i / 60.0 * 6.2832) * 105);
    dlg.strokeForTest(ring, false, 60);
    dlg.waitForTest();
    const double after = meanError(dlg.mask(), truth, truth.rect());
    QTextStream(stdout) << "select and mask: hair error " << before << " -> " << after << "\n";
    if (const QString o = qEnvironmentVariable("PEP_PHOTO_OUT"); !o.isEmpty()) {
        QDir().mkpath(o);
        pic.save(o + "/hair.png");
        truth.save(o + "/hair-truth.png");
        dlg.mask().save(o + "/hair-mask.png");
    }
    CHECK(after < before * 0.35);
    CHECK(dlg.mask().constScanLine(200)[200] == 255 && dlg.mask().constScanLine(10)[10] == 0);

    // Outputs.
    const QImage m = dlg.mask();
    CHECK(Cutout::deliver(&d, m, Cutout::ToSelection, 0, "x") == nullptr && d.hasSelection());
    const int layers = d.layerCount();
    Cutout::deliver(&d, m, Cutout::ToNewLayerWithMask, 1.0, "x");
    CHECK(d.layerCount() == layers + 1 && d.activeLayer()->mask.image.size() == d.size() && !d.hasSelection());
    CHECK(!d.root()->children.front()->visible);
    // Clean colours: on white, a hair is brown rather than sky blue.
    std::unique_ptr<Document> fresh(Cutout::deliver(&d, m, Cutout::ToNewDocument, 1.0, "x"));
    CHECK(fresh && fresh->layerCount() == 1 && fresh->size() == d.size());
    if (fresh) {
        const QImage cut = fresh->composite8();
        double blue = 0;
        int n = 0;
        for (int y = 0; y < cut.height(); ++y)
            for (int x = 0; x < cut.width(); ++x) {
                const QColor c = cut.pixelColor(x, y);
                if (c.alpha() > 60 && c.alpha() < 200) {
                    blue += c.blue() - c.red();
                    ++n;
                }
            }
        CHECK(n > 200 && blue / n < 30);
    }
    // 16-bit pixels survive a cut-out.
    Document deep(pic);
    HighBit::convert(&deep, 16);
    Cutout::deliver(&deep, m, Cutout::ToNewLayer, 0, "x");
    CHECK(HighBit::has(*deep.activeLayer()) && qAlpha(deep.activeLayer()->image.pixel(5, 5)) == 0);
}

void focusArea()
{
    // Noise texture, sharp in the middle third, blurred elsewhere.
    std::mt19937 rng(5);
    QImage sharp(480, 320, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < sharp.height(); ++y)
        for (int x = 0; x < sharp.width(); ++x) {
            const int v = 60 + int(rng() % 140);
            sharp.setPixel(x, y, qRgb(v, v, v));
        }
    sharp = sharp.scaled(240, 160, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).scaled(480, 320, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    const QImage soft = sharp.scaled(30, 20, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).scaled(480, 320, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    QImage pic = soft.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    {
        QPainter p(&pic);
        p.drawImage(QPoint(160, 80), sharp, QRect(160, 80, 160, 160));
    }
    Document d(pic);
    FocusAreaDialog dlg(&d, {});
    dlg.waitForTest();
    const QImage m = dlg.mask();
    CHECK(m.size() == d.size() && m.constScanLine(160)[240] > 200 && m.constScanLine(20)[20] < 40 && m.constScanLine(300)[460] < 40);
}

void sky()
{
    // Blue over green, a dark tower in between.
    QImage pic(600, 400, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < 400; ++y)
        for (int x = 0; x < 600; ++x)
            pic.setPixel(x, y, y < 220 ? qRgb(110 + y / 4, 160 + y / 5, 230) : qRgb(70 + (x * 7 + y * 13) % 30, 110, 50));
    {
        QPainter p(&pic);
        p.fillRect(QRect(280, 90, 60, 200), QColor(60, 45, 40));
    }
    const QImage m = Matting::classicSky(pic);
    CHECK(!m.isNull() && m.constScanLine(20)[20] > 230 && m.constScanLine(150)[310] < 30 && m.constScanLine(350)[100] < 20);
    if (m.isNull())
        return;
    for (const SkyReplace::Sky& s : SkyReplace::skies())
        if (!s.own) {
            const QImage i = SkyReplace::skyImage(s.id, 320);
            CHECK(i.size() == QSize(320, 180));
        }
    Document d(pic);
    d.commit("Open");
    SkyReplace::Settings s;
    s.sky = "sunset";
    CHECK(SkyReplace::apply(&d, m, SkyReplace::skyImage(s.sky, 800), s));
    d.commit("Sky");
    const QImage out = d.composite8();
    const QColor top = out.pixelColor(20, 200), ground = out.pixelColor(100, 380);
    CHECK(top.red() > top.blue());               // sunset near the horizon
    CHECK(ground.green() < 110);                  // darker light on the ground
    CHECK(d.activeLayer()->isGroup && d.activeLayer()->children.size() >= 4);
    CHECK(out.pixelColor(300, 0).blue() < 200 && out.pixelColor(0, 200).red() > out.pixelColor(0, 200).blue()); // right up to the border
    // No rim of the old blue around the tower.
    for (int x = 277; x < 283; ++x)
        CHECK(out.pixelColor(x, 150).blue() < 190);
    // Undo brings the picture back.
    d.undo();
    CHECK(d.composite8().pixelColor(20, 200) == pic.pixelColor(20, 200));
    // The same as one layer.
    s.singleLayer = true;
    CHECK(SkyReplace::apply(&d, m, SkyReplace::skyImage(s.sky, 800), s) && d.layerCount() == 2);
    const QColor again = d.composite8().pixelColor(20, 200);
    CHECK(std::abs(again.red() - top.red()) < 4 && std::abs(again.blue() - top.blue()) < 4);
    // A picture without sky.
    CHECK(Matting::classicSky(argb(300, 200, QColor(60, 90, 40))).isNull());
}

void fillWindow()
{
    // Left half red stripes, right half green; a hole in the red part filled from green only.
    QImage pic = argb(320, 200, QColor(30, 160, 60));
    QPainter p(&pic);
    p.fillRect(0, 0, 160, 200, QColor(180, 40, 40));
    p.end();
    QImage hole(pic.size(), QImage::Format_Grayscale8);
    hole.fill(0);
    {
        QPainter q(&hole);
        q.fillRect(60, 80, 40, 40, Qt::white);
    }
    ContentFillDialog dlg(pic, pic, hole);
    dlg.waitForTest();
    CHECK(!dlg.result().isNull() && dlg.result().pixelColor(80, 100).red() > 150);
    QImage only(pic.size(), QImage::Format_Grayscale8);
    only.fill(0);
    {
        QPainter q(&only);
        q.fillRect(200, 20, 110, 160, Qt::white);
    }
    dlg.setAllowedForTest(only);
    dlg.waitForTest();
    CHECK(!dlg.result().isNull());
    if (!dlg.result().isNull())
        CHECK(dlg.result().pixelColor(80, 100).green() > dlg.result().pixelColor(80, 100).red());
}

void distractions()
{
    QImage pic = argb(640, 420, QColor(150, 190, 230));
    {
        QPainter p(&pic);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(100, 300, 40, 60, QColor(200, 30, 30));
        p.fillRect(400, 200, 160, 200, QColor(30, 30, 160));
    }
    AiEdit::Scene s;
    s.size = pic.size();
    s.map = QImage(320, 210, QImage::Format_Grayscale8);
    s.map.fill(0);
    {
        QPainter p(&s.map);
        p.fillRect(50, 150, 20, 30, QColor(1, 1, 1));
        p.fillRect(200, 100, 80, 100, QColor(2, 2, 2));
    }
    s.things = {{1, "Person", true, false, 0.9, 0.009, QRect()}, {2, "Person", true, false, 0.9, 0.12, QRect()}, {3, "Sky", false, true, 0.9, 0.5, QRect()}};
    Document d(pic);
    DistractionsDialog dlg(&d, s);
    CHECK(dlg.countForTest() == 2);
    const QList<QImage> h = dlg.holes();
    CHECK(h.size() == 1); // the small one behind, not the main person
    if (h.size() != 1)
        return;
    CHECK(h[0].size() == pic.size() && h[0].constScanLine(330)[120] == 255 && h[0].constScanLine(300)[480] == 0);
    if (qEnvironmentVariableIsSet("PEP_PHOTO_LAB"))
        return; // with the real AI this takes longer
    QString why;
    CHECK(AiEdit::removeAreas(&d, h, "Find Distractions", nullptr, &why));
    CHECK(d.composite8().pixelColor(120, 330).blue() > 200 && d.layerCount() == 2);
}

// ------------------------------------------------------------------ real photos, to look at

// PEP_PHOTO_WHAT: any of "sky focus distract skies" (default: all but skies).
void lab(const QString& in, const QString& out)
{
    QDir().mkpath(out);
    const QStringList what = qEnvironmentVariable("PEP_PHOTO_WHAT", "sky focus distract").split(' ');
    QTextStream log(stdout);
    if (what.contains("skies"))
        for (const SkyReplace::Sky& s : SkyReplace::skies())
            SkyReplace::skyImage(s.id, 960).save(out + "/sky-" + s.id + ".jpg", "JPG", 92);
    const QFileInfoList files = QDir(in).entryInfoList({"*.jpg", "*.png"}, QDir::Files);
    for (const QFileInfo& f : files) {
        const QImage pic = QImage(f.absoluteFilePath()).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (pic.isNull())
            continue;
        const QString base = out + "/" + f.completeBaseName();
        QElapsedTimer t;
        t.start();
        QString why;
        AiEdit::Scene scene;
        QStringList names;
        const bool ai = AiEdit::sceneThings(pic, "Find", nullptr, &scene, &why);
        QList<int> skyIds;
        for (const AiEdit::Thing& th : std::as_const(scene.things)) {
            names << QString("%1 %2%").arg(th.name).arg(th.area * 100, 0, 'f', 1);
            if (th.sky)
                skyIds << th.id;
        }
        log << f.fileName() << " " << pic.width() << "x" << pic.height() << " " << t.elapsed() << " ms " << (ai ? names.join(", ") : why) << "\n";
        if (what.contains("sky")) {
            t.restart();
            const QImage m = ai ? (skyIds.isEmpty() ? QImage() : scene.mask(skyIds, pic)) : Matting::classicSky(pic);
            log << "  sky mask " << t.elapsed() << " ms\n";
            for (const QString& id : {QString("sunset"), QString("clouds")}) {
                if (m.isNull())
                    break;
                Document d(pic);
                SkyReplace::Settings s;
                s.sky = id;
                SkyReplace::apply(&d, m, SkyReplace::skyImage(id, pic.width()), s);
                d.composite8().convertToFormat(QImage::Format_RGB32).save(base + "-" + id + ".jpg", "JPG", 92);
            }
        }
        if (what.contains("focus")) {
            t.restart();
            Document d(pic);
            FocusAreaDialog dlg(&d, scene);
            dlg.waitForTest();
            log << "  focus " << t.elapsed() << " ms\n";
            d.activeLayer()->isBackground = false;
            Cutout::applyMask(&d, d.activeLayer(), dlg.mask());
            d.refresh();
            d.composite8().save(base + "-focus.png");
        }
        if (what.contains("distract") && ai) {
            Document d(pic);
            DistractionsDialog dlg(&d, scene);
            const QList<QImage> holes = dlg.holes();
            t.restart();
            const bool ok = !holes.isEmpty() && AiEdit::removeAreas(&d, holes, "Find Distractions", nullptr, &why);
            log << "  distractions " << holes.size() << (ok ? " removed " : " ") << t.elapsed() << " ms\n";
            if (ok)
                d.composite8().convertToFormat(QImage::Format_RGB32).save(base + "-clean.jpg", "JPG", 92);
        }
        log.flush();
    }
}

} // namespace

int runPhotoChecks()
{
    failures = 0;
    if (!qEnvironmentVariableIsSet("PEP_PHOTO_LAB")) {
        selectAndMask();
        focusArea();
        sky();
        fillWindow();
        distractions();
    }
    if (const QString in = qEnvironmentVariable("PEP_PHOTO_LAB"); !in.isEmpty())
        lab(in, qEnvironmentVariable("PEP_PHOTO_OUT", "/tmp/photolab"));
    QTextStream(stdout) << "photo checks done, " << failures << " failures\n";
    return failures;
}
