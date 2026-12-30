// Self-checks for Edit Text in Photo. Run alone with PEP_ONLY_PHOTOTEXT=1 layerops (pictures: PEP_PHOTOTEXT_SHOTS=<dir>).
// PEP_PHOTOTEXT_REAL=<folder with photos> also reads real photos with the real models (PEP_AI_WORKER, PEP_AI_ENGINES and
// PEP_AI_MODELS say where they are) and leaves pictures of what came out in the shots folder.

#include "CanvasView.h"
#include "Document.h"
#include "HighBit.h"
#include "Layer.h"
#include "PhotoText.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "ai/AiEdit.h"
#include "tools/PhotoTextTool.h"
#include "tools/TextTool.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QPainter>
#include <QPainterPath>
#include <QRandomGenerator>
#include <QTest>

#include <cmath>
#include <cstdio>

namespace {

int s_failed = 0;

void check(bool ok, const char* what, int line)
{
    if (ok)
        return;
    ++s_failed;
    std::fprintf(stderr, "FAILED PhotoTextChecks.cpp:%d: %s\n", line, what);
}
#define CHECK(x) check(bool(x), #x, __LINE__)

void shot(const QImage& img, const QString& name)
{
    const QString dir = qEnvironmentVariable("PEP_PHOTOTEXT_SHOTS");
    if (!dir.isEmpty()) {
        QDir().mkpath(dir);
        img.save(dir + "/" + name + ".png");
    }
}

// A photo of a sign: paper that gets darker to one side, grain, letters seen through `t`, a soft lens.
struct Sign {
    QImage with, without;
    PhotoText::Line line;
    QPolygonF letters; // corners of the letters' box
};

Sign sign(const QString& text, const QFont& font, const QTransform& t, const QColor& paper, const QColor& ink, double soft)
{
    const QSize size(900, 520);
    Sign s;
    QPainterPath p;
    p.addText(0, 0, font, text);
    const QRectF b = p.boundingRect();
    p.translate(-b.center());
    const QRectF box = p.boundingRect();
    auto make = [&](bool letters) {
        QImage img(size, QImage::Format_ARGB32_Premultiplied);
        QPainter q(&img);
        QLinearGradient g(0, 0, size.width(), size.height());
        g.setColorAt(0, paper.lighter(112));
        g.setColorAt(1, paper.darker(118));
        q.fillRect(img.rect(), g);
        if (letters) {
            q.setRenderHint(QPainter::Antialiasing);
            q.setTransform(t);
            q.fillPath(p, ink);
        }
        q.end();
        if (soft > 0) {
            const QSize small = size / (1 + soft);
            img = img.scaled(small, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        }
        QRandomGenerator r(7);
        for (int y = 0; y < size.height(); ++y) {
            QRgb* o = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = 0; x < size.width(); ++x) {
                const int n = int(r.bounded(9)) - 4;
                auto c = [n](int v) { return std::clamp(v + n, 0, 255); };
                o[x] = qRgb(c(qRed(o[x])), c(qGreen(o[x])), c(qBlue(o[x])));
            }
        }
        return img;
    };
    s.with = make(true);
    s.without = make(false);
    // As the reader marks it: a little more than the letters.
    const double m = box.height() * 0.2;
    s.line.quad = t.map(QPolygonF({box.topLeft() + QPointF(-m, -m), box.topRight() + QPointF(m, -m), box.bottomRight() + QPointF(m, m), box.bottomLeft() + QPointF(-m, m)}));
    // It always marks a box with square corners, also when the sign is seen from the side.
    if (!t.isAffine()) {
        const QPointF c = (s.line.quad[0] + s.line.quad[1] + s.line.quad[2] + s.line.quad[3]) / 4;
        QPointF u = s.line.quad[1] - s.line.quad[0] + s.line.quad[2] - s.line.quad[3];
        u /= std::hypot(u.x(), u.y());
        const QPointF v(-u.y(), u.x());
        double a = 0, d = 0;
        for (const QPointF& p : s.line.quad) {
            a = std::max(a, std::abs(QPointF::dotProduct(p - c, u)));
            d = std::max(d, std::abs(QPointF::dotProduct(p - c, v)));
        }
        s.line.quad = QPolygonF({c - u * a - v * d, c + u * a - v * d, c + u * a + v * d, c - u * a + v * d});
    }
    s.line.text = text;
    s.line.score = 1;
    s.letters = t.map(QPolygonF({box.topLeft(), box.topRight(), box.bottomRight(), box.bottomLeft()}));
    return s;
}

double difference(const QImage& a, const QImage& b, const QRect& r)
{
    double sum = 0;
    for (int y = r.top(); y <= r.bottom(); ++y)
        for (int x = r.left(); x <= r.right(); ++x) {
            const QRgb p = a.pixel(x, y), q = b.pixel(x, y);
            sum += (std::abs(qRed(p) - qRed(q)) + std::abs(qGreen(p) - qGreen(q)) + std::abs(qBlue(p) - qBlue(q))) / 3.0;
        }
    return sum / (r.width() * r.height());
}

QImage put(const QImage& picture, const PhotoText::Lifted& l, bool letters, const TextData* other = nullptr)
{
    QImage out = picture.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    QPainter p(&out);
    if (!l.behind.isNull())
        p.drawImage(l.area.topLeft(), l.behind);
    if (letters) {
        const TextRaster r = TextEngine::rasterize(other ? *other : l.text, 72);
        QImage img = r.image;
        img.setDotsPerMeterX(out.dotsPerMeterX());
        img.setDotsPerMeterY(out.dotsPerMeterY());
        p.drawImage(r.offset, img);
    }
    return out;
}

void engine()
{
    struct Case {
        const char *name, *text, *family, *style;
        QTransform t;
        QColor paper, ink;
        double soft;
        bool flat; // no perspective, no slant expected
    };
    auto turned = [](double x, double y, double angle, double shear = 0) {
        QTransform t;
        t.translate(x, y);
        t.rotate(angle);
        t.shear(shear, 0);
        return t;
    };
    QTransform side;
    QTransform::quadToQuad(QPolygonF({{-300, -80}, {300, -80}, {300, 80}, {-300, 80}}), QPolygonF({{200, 190}, {680, 130}, {690, 350}, {210, 320}}), side);
    const QList<Case> cases{
        {"straight", "OPEN DAILY", "DejaVu Sans", "Bold", turned(450, 250, 0), QColor(190, 40, 35), QColor(245, 240, 230), 0, true},
        {"serif", "Fresh Bread", "Liberation Serif", "Regular", turned(450, 250, 0), QColor(225, 215, 190), QColor(50, 35, 25), 0.6, true},
        {"turned", "Parking 24h", "Liberation Sans", "Bold", turned(450, 250, -14), QColor(30, 80, 160), QColor(250, 250, 250), 0.4, true},
        {"side", "WELCOME", "Liberation Sans", "Bold", side, QColor(60, 120, 70), QColor(250, 230, 90), 0.5, false},
        {"soft", "Station", "Liberation Sans", "Regular", turned(450, 250, 3), QColor(235, 235, 235), QColor(20, 20, 20), 3, true},
    };
    for (const Case& c : cases) {
        QFont f(c.family);
        f.setStyleName(c.style);
        f.setPixelSize(QString(c.name) == "side" ? 120 : 110);
        const Sign s = sign(c.text, f, c.t, c.paper, c.ink, c.soft);
        PhotoText::Lifted l;
        QString why;
        QElapsedTimer t;
        t.start();
        const bool ok = PhotoText::lift(s.with, s.line, 72, {}, &l, &why);
        CHECK(ok);
        if (!ok) {
            std::fprintf(stderr, "  %s: %s\n", c.name, qPrintable(why));
            continue;
        }
        const CharStyle st = l.text.styleAt(1);
        const QImage empty = put(s.with, l, false), again = put(s.with, l, true);
        const double behind = difference(empty, s.without, l.area), same = difference(again, s.with, l.area);
        std::printf("  %-9s %-16s %-8s %5.1f pt  match %.3f  behind %.2f  again %.2f  soften %.1f  %lld ms\n", c.name, qPrintable(st.family), qPrintable(st.style), st.size,
                    l.match, behind, same, l.text.soften, static_cast<long long>(t.elapsed()));
        shot(s.with, QString(c.name) + "_1");
        shot(empty, QString(c.name) + "_2");
        shot(again, QString(c.name) + "_3");
        CHECK(l.match > (c.soft > 1 ? 0.7 : 0.8));
        CHECK(!l.behind.isNull() && behind < 4.5);
        CHECK(same < 6.5);
        CHECK(st.style == c.style && (st.family == c.family || (!c.flat && st.family.endsWith("Sans")))); // (from the side, FreeSans and Liberation Sans look the same)
        CHECK(std::abs(st.color.red() - c.ink.red()) < 24 && std::abs(st.color.green() - c.ink.green()) < 24 && std::abs(st.color.blue() - c.ink.blue()) < 24);
        CHECK(l.text.transform.isAffine() == c.flat);
        CHECK(c.soft > 1 ? l.text.soften > 1.4 : l.text.soften < 1.3);
        CHECK(l.text.text == c.text && !l.text.boxText);
        // Saved and read again, it is drawn the same.
        CHECK(TextEngine::rasterize(TextData::fromJson(l.text.toJson()), 72).image == TextEngine::rasterize(l.text, 72).image);
    }
    // Nothing there, and stopped halfway.
    PhotoText::Lifted l;
    QString why;
    QImage blank(400, 200, QImage::Format_RGB32);
    blank.fill(QColor(120, 130, 140));
    PhotoText::Line line;
    line.quad = QPolygonF({{50, 50}, {300, 50}, {300, 110}, {50, 110}});
    line.text = "Nothing";
    CHECK(PhotoText::lift(blank, line, 72, {}, &l, &why) && l.match == 0 && l.behind.isNull()); // letters of the right size, the whole box goes
    CHECK(l.hole.pixelColor(QPoint(175, 80) - l.area.topLeft()).value() == 255 && std::abs(l.text.transform.map(QPointF(0, 0)).x() - 175) < 6);
    line.quad = QPolygonF({{-500, 50}, {-300, 50}, {-300, 110}, {-500, 110}});
    CHECK(!PhotoText::lift(blank, line, 72, {}, &l, &why) && !why.isEmpty()); // outside the picture
    QFont f("Liberation Sans");
    f.setPixelSize(90);
    const Sign s = sign("Stop", f, QTransform::fromTranslate(450, 250), Qt::white, Qt::black, 0);
    CHECK(!PhotoText::lift(s.with, s.line, 72, {}, &l, &why, [](int v) { return v < 20; }) && why == "Cancelled.");
}

// Two lines on one sign, read by a stand-in that only knows them in the picture it is shown (`seen` = what it was asked).
void onCanvas()
{
    QFont f("Liberation Sans");
    f.setStyleName("Bold");
    f.setPixelSize(80);
    const Sign one = sign("Open today", f, QTransform::fromTranslate(450, 170), QColor(40, 110, 70), Qt::white, 0.3);
    QImage pic = one.with;
    QPolygonF second;
    {
        QPainter p(&pic);
        p.setRenderHint(QPainter::Antialiasing);
        QPainterPath path;
        path.addText(0, 0, f, "Closed");
        path.translate(QPointF(450, 380) - path.boundingRect().center());
        p.fillPath(path, QColor(250, 210, 60));
        second = QPolygonF(path.boundingRect().adjusted(-12, -12, 12, 12));
        second.resize(4);
    }
    int asked = 0;
    PhotoTextTool::setReader([&](const QImage& img) {
        ++asked;
        AiResult r;
        r.ok = true;
        QJsonArray lines;
        auto line = [&](const QPolygonF& q, const QString& text) {
            QJsonArray c;
            for (const QPointF& p : q) {
                c << p.x() << p.y();
            }
            lines << QJsonObject{{"text", text}, {"score", 0.9}, {"quad", c}};
        };
        if (img.size() == pic.size()) {
            auto light = [&](const QRectF& in) { // still there?
                int n = 0;
                for (int y = int(in.top()); y < in.bottom(); y += 2)
                    for (int x = int(in.left()); x < in.right(); x += 2)
                        n += qRed(img.pixel(x, y)) > 200;
                return n > 100;
            };
            if (light(one.line.quad.boundingRect()))
                line(one.line.quad, one.line.text);
            if (light(second.boundingRect()))
                line(second, "Closed");
        }
        r.info["lines"] = lines;
        return r;
    });
    std::unique_ptr<Document> d(new Document(pic));
    d->commit("Open");
    ToolSettings s;
    CanvasView v(d.get(), &s);
    v.resize(1000, 640);
    v.show();
    v.fitOnScreen();
    v.setTool(ToolId::PhotoText);
    auto* t = static_cast<PhotoTextTool*>(v.currentTool());
    QStringList said, wanted;
    QObject::connect(&v, &CanvasView::toolCommand, &v, [&](const QString& what) { wanted << what; });
    QObject::connect(&v, &CanvasView::statusMessage, &v, [&](const QString& what) { said << what; });
    auto use = [&](QPointF from, QPointF to) {
        ToolEvent e;
        e.button = Qt::LeftButton;
        e.pos = from;
        t->press(e);
        e.buttons = Qt::LeftButton;
        e.pos = to;
        t->move(e);
        t->release(e);
    };
    QTest::qWait(400); // it looks by itself once it is in hand
    CHECK(t->looked() && t->lines().size() == 2 && asked == 1 && said.last().startsWith("Found 2 lines"));
    shot(v.grab().toImage(), "tool");
    const int steps = d->historyIndex();
    use({450, 170}, {450, 170});
    const auto& layers = d->root()->children;
    CHECK(wanted == QStringList{"phototext:type"} && d->historyIndex() == steps + 1 && layers.size() == 3);
    if (layers.size() != 3)
        return;
    CHECK(layers[1]->name == "Behind Open today" && !layers[1]->text && layers[2]->name == "Open today" && layers[2]->text && layers[2]->text->text == "Open today");
    CHECK(d->activeLayer() == layers[2].get() && layers[2]->text->styleAt(0).family == "Liberation Sans");
    CHECK(difference(d->composite8(), pic, QRect(100, 100, 700, 140)) < 4);
    shot(d->composite8(), "tool-one");
    TextTool::modifyLayer(d.get(), layers[2].get(), [](TextData& x) { x.replace(0, int(x.text.size()), "Hello"); }, "Edit");
    CHECK(d->composite8().pixelColor(140, 170).green() < 160 && layers[2]->text->text == "Hello"); // the old letters are gone at the sides
    // The words that are text now aren't found again; the other line is.
    QTest::qWait(400);
    CHECK(t->looked() && t->lines().size() == 1);
    // A click on them edits the text that is there.
    wanted.clear();
    use({450, 170}, {450, 170});
    CHECK(wanted == QStringList{"phototext:type"} && layers.size() == 3 && d->activeLayer() == layers[2].get());
    // The next one: its background goes below the type that is there already.
    use({450, 380}, {450, 380});
    CHECK(layers.size() == 5 && layers[2]->name == "Behind Closed" && layers[3]->name == "Hello" && layers[4]->name == "Closed" && layers[4]->text);
    d->undo(); // (makes the layers anew: `layers` is gone)
    CHECK(d->root()->children.size() == 3);
    while (d->historyIndex() > steps && d->canUndo())
        d->undo();
    CHECK(d->root()->children.size() == 1 && d->composite8() == Document(pic).composite8());
    // A box around both, clicked before the picture has been read. One step in the history.
    wanted.clear();
    const int at = d->historyIndex();
    use({20, 60}, {880, 480});
    CHECK(d->historyIndex() == at + 1 && d->root()->children.size() == 4 && wanted.isEmpty() && said.last().startsWith("2 lines are text now"));
    CHECK(d->root()->children[1]->name == QString("Behind Open today") + QChar(0x2026) && difference(d->composite8(), pic, QRect(0, 0, 900, 520)) < 3);
    shot(d->composite8(), "tool-both");
    // Nothing there: it looks closer once and says so.
    QTest::qWait(400);
    asked = 0;
    use({60, 480}, {60, 480});
    CHECK(asked == 1 && said.last().startsWith("No words found there") && d->historyIndex() == at + 1);
    // In a 16-bit document, with a font of one's own.
    std::unique_ptr<Document> deep(new Document(pic));
    HighBit::convert(deep.get(), 16);
    s.photoTextFont = false;
    s.typeStyle.family = "Liberation Serif";
    s.typeStyle.style = "Regular";
    CanvasView v2(deep.get(), &s);
    v2.resize(1000, 640);
    v2.show();
    v2.setTool(ToolId::PhotoText);
    t = static_cast<PhotoTextTool*>(v2.currentTool());
    QTest::qWait(400);
    use({450, 380}, {450, 380});
    CHECK(deep->root()->children.size() == 3 && deep->activeLayer()->text && deep->activeLayer()->text->styleAt(0).family == "Liberation Serif");
    PhotoTextTool::setReader({});
}

void real(const QString& folder)
{
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    const QStringList files = QDir(folder).entryList({"*.jpg", "*.jpeg", "*.png"}, QDir::Files, QDir::Name);
    for (const QString& name : files) {
        const QImage pic = QImage(folder + "/" + name).convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QElapsedTimer t;
        t.start();
        const AiResult r = AiClient::runWithProgress(nullptr, "Reading", AiCatalog::kRead, pic);
        const auto lines = PhotoText::linesFrom(r.info);
        std::printf("== %s %dx%d: %d lines, %lld ms %s\n", qPrintable(name), pic.width(), pic.height(), int(lines.size()), static_cast<long long>(t.elapsed()), qPrintable(r.error));
        QImage marked = pic, swapped = pic, same = pic, clean = pic;
        QPainter p(&marked);
        p.setRenderHint(QPainter::Antialiasing);
        QVector<PhotoText::Line> big = lines;
        std::sort(big.begin(), big.end(), [](const auto& a, const auto& b) { return a.height() > b.height(); });
        for (int i = 0; i < big.size(); ++i) {
            p.setPen(QPen(i < 4 ? QColor(255, 0, 90) : QColor(0, 160, 255), 2));
            p.drawPolygon(big[i].quad);
            if (i >= 4)
                continue;
            PhotoText::Lifted l;
            QString why;
            t.restart();
            if (!PhotoText::lift(clean, big[i], 72, {}, &l, &why)) {
                std::printf("   \"%s\": %s\n", qPrintable(big[i].text), qPrintable(why));
                continue;
            }
            const CharStyle st = l.text.styleAt(1);
            std::printf("   \"%s\" %.2f h %.0f: %s %s %.0f pt %s match %.2f soften %.1f %s%s %lld ms\n", qPrintable(big[i].text), big[i].score, big[i].height(), qPrintable(st.family),
                        qPrintable(st.style), st.size, qPrintable(st.color.name()), l.match, l.text.soften, l.behind.isNull() ? "busy" : "plain",
                        l.text.transform.isAffine() ? "" : " perspective", static_cast<long long>(t.elapsed()));
            if (l.behind.isNull()) {
                QImage hole(pic.size(), QImage::Format_Grayscale8);
                hole.fill(0);
                {
                    QPainter h(&hole);
                    h.drawImage(l.area.topLeft(), l.hole);
                }
                const AiEdit::Patch patch = AiEdit::removalPatch(clean, hole, nullptr, &why);
                l.behind = patch.image;
                l.area = patch.rect;
            }
            clean = put(clean, l, false);
            same = put(same, l, true);
            TextData other = l.text;
            other.replace(0, int(other.text.size()), other.text == other.text.toUpper() ? "CHANGED" : "Changed");
            swapped = put(swapped, l, true, &other);
        }
        p.end();
        QImage all(pic.width() * 2, pic.height() * 2, QImage::Format_RGB32);
        QPainter q(&all);
        q.drawImage(0, 0, pic);
        q.drawImage(pic.width(), 0, marked);
        q.drawImage(0, pic.height(), same);
        q.drawImage(pic.width(), pic.height(), swapped);
        q.end();
        shot(all, "real_" + QFileInfo(name).completeBaseName());
    }
}

} // namespace

int runPhotoTextChecks()
{
    s_failed = 0;
    if (const QString folder = qEnvironmentVariable("PEP_PHOTOTEXT_REAL"); !folder.isEmpty()) {
        real(folder);
        return s_failed;
    }
    engine();
    onCanvas();
    return s_failed;
}
