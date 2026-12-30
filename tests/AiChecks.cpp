// Self-checks for Describe a Change, Harmonize, Neural Filters, Rotate Object and Clean Up Layers, with stand-ins
// for the AI helper. Run alone with PEP_ONLY_AI=1 layerops; PEP_AI_REAL=<folder with man.png, coffee.png, cat.png,
// toy.png> also runs the real models and leaves pictures of the windows there.
#include "CanvasView.h"
#include "Compositor.h"
#include "CrashLog.h"
#include "Document.h"
#include "Layer.h"
#include "LayerCleanup.h"
#include "MainWindow.h"
#include "Preferences.h"
#include "SystemCheck.h"
#include "TextEngine.h"
#include "Theme.h"
#include "ai/AiCatalog.h"
#include "ai/AiClient.h"
#include "ai/AiEdit.h"
#include "ai/AiDraw.h"
#include "ai/AiMake.h"
#include "ai/AiPacks.h"
#include "dialogs/AiModelBox.h"
#include "dialogs/MaskCanvas.h"
#include "dialogs/DrawChangeDialog.h"
#include "dialogs/MaskCanvas.h"
#include "dialogs/ModelTermsDialog.h"
#include "ai/PhotoSearch.h"
#include "dialogs/NeuralDialog.h"
#include "dialogs/PhotoBrowser.h"
#include "dialogs/RotateObjectDialog.h"
#include "dialogs/SelectByTypingDialog.h"
#include "dialogs/SelectDialogs.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonArray>
#include <QLabel>
#include <QListView>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProgressDialog>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTest>
#include <QAbstractSpinBox>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>

#include <cmath>
#include <memory>

namespace {
int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL AiChecks line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

QImage plain(QSize s, const QColor& c)
{
    QImage i(s, QImage::Format_ARGB32_Premultiplied);
    i.fill(c);
    return i;
}

LayerPtr add(Document* d, const QString& name, const QImage& img, QPoint at = {})
{
    LayerPtr l = Layer::createPixelLayer(name, img, at);
    d->root()->addChild(l);
    return l;
}

QImage scene(QSize s)
{
    QImage i = plain(s, QColor(90, 120, 150));
    QPainter p(&i);
    p.fillRect(QRect(0, s.height() / 2, s.width(), s.height() / 2), QColor(110, 90, 60));
    return i;
}

void change()
{
    const QImage pic = scene({400, 300});
    // An "AI" that works at half size, drifts a little in colour and paints a red square.
    QSize seen;
    AiMake::Runner fake = [&seen](const QString& task, const QImage& in, const QImage&, const QJsonObject&, const QList<QImage>&) {
        AiResult r;
        if (task != AiCatalog::kEdit) {
            r.error = "unexpected";
            return r;
        }
        seen = in.size();
        QImage o = in.convertToFormat(QImage::Format_RGB32).scaled(in.size() / 2);
        for (int y = 0; y < o.height(); ++y)
            for (int x = 0; x < o.width(); ++x) {
                const QRgb c = o.pixel(x, y);
                o.setPixel(x, y, qRgb(std::min(255, qRed(c) + 5), qGreen(c), qBlue(c)));
            }
        QPainter p(&o);
        p.fillRect(QRect(60, 40, 40, 30), Qt::red);
        p.end();
        r.ok = true;
        r.image = o.convertToFormat(QImage::Format_RGBA8888);
        return r;
    };
    AiMake::Wish w;
    w.prompt = "a red square";
    QString why;
    AiEdit::Patch p = AiMake::describeChange(pic, w, fake, &why);
    CHECK(!p.image.isNull() && why.isEmpty());
    CHECK(p.rect.contains(QRect(120, 80, 80, 60)) && p.rect.width() < 140 && p.rect.height() < 120); // only what changed
    CHECK(qRed(p.image.pixel(QPoint(160, 110) - p.rect.topLeft())) > 240);
    // The rim has the picture's own colours: the drift is taken off.
    QImage after = pic;
    {
        QPainter q(&after);
        q.drawImage(p.rect.topLeft(), p.image);
    }
    int off = 0;
    for (int y = 0; y < after.height(); ++y)
        for (int x = 0; x < after.width(); ++x)
            if (!QRect(112, 72, 96, 76).contains(x, y) && std::abs(y - 150) > 4) // (the horizon is redrawn softer)
                off = std::max(off, std::abs(qRed(after.pixel(x, y)) - qRed(pic.pixel(x, y))));
    CHECK(off <= 2);

    // Inside a selection: a smaller piece is sent, and nothing outside the selection changes.
    w.limit = QImage(pic.size(), QImage::Format_Grayscale8);
    w.limit.fill(0);
    for (int y = 100; y < 200; ++y)
        std::fill_n(w.limit.scanLine(y) + 20, 60, uchar(255));
    p = AiMake::describeChange(pic, w, fake, &why);
    CHECK(seen.width() < 400);
    CHECK(p.image.isNull() || QRect(20, 100, 60, 100).contains(p.rect));

    // Nothing changed: says so instead of adding an empty layer.
    w.limit = QImage();
    why.clear();
    p = AiMake::describeChange(pic, w, [](const QString&, const QImage& in, const QImage&, const QJsonObject&, const QList<QImage>&) {
        AiResult r;
        r.ok = true;
        r.image = in;
        return r;
    }, &why);
    CHECK(p.image.isNull() && !why.isEmpty());
    // Everything changed: all of it comes along.
    p = AiMake::describeChange(pic, w, [](const QString&, const QImage& in, const QImage&, const QJsonObject&, const QList<QImage>&) {
        AiResult r;
        r.ok = true;
        r.image = QImage(in.size(), QImage::Format_RGBA8888);
        r.image.fill(Qt::white);
        return r;
    }, &why);
    CHECK(p.rect == pic.rect() && qAlpha(p.image.pixel(3, 3)) == 255);
}

// A layer as a reference: sent whole and by itself, and left out of the picture that is changed.
void reference()
{
    std::unique_ptr<Document> d(Document::createBlank(200, 150, Qt::white, 72, "r"));
    LayerPtr jacket = add(d.get(), "Jacket", plain({120, 90}, Qt::red), {150, 100}); // half of it beyond the canvas
    jacket->opacity = 100;
    LayerPtr group = Layer::createGroup("Clothes");
    d->root()->addChild(group);
    group->addChild(Layer::createPixelLayer("Hat", plain({30, 20}, Qt::blue), {-10, 5}));
    group->addChild(Layer::createPixelLayer("Shoes", plain({30, 20}, Qt::green), {60, 45}));
    d->refresh();
    const QImage whole = AiMake::wholeLayer(d.get(), jacket.get());
    CHECK(whole.size() == QSize(120, 90) && whole.pixelColor(110, 80) == QColor(Qt::red));
    CHECK(AiMake::wholeLayer(d.get(), group.get()).size() == QSize(100, 60));
    CHECK(AiMake::wholeLayer(d.get(), add(d.get(), "Nothing", plain({40, 40}, Qt::transparent)).get()).isNull());
    const QImage without = AiMake::pictureWithout(d.get(), {jacket->id()});
    CHECK(d->composite8().pixelColor(180, 120) != QColor(Qt::white) && without.pixelColor(180, 120) == QColor(Qt::white));
    CHECK(without.pixelColor(70, 50) == QColor(Qt::green) && jacket->visible);
    CHECK(AiMake::pictureWithout(d.get(), {group->children.back()->id()}).pixelColor(70, 50) == QColor(Qt::white)); // inside a group

    QSize sent;
    int many = 0;
    QString prompt, why;
    const AiMake::Runner look = [&](const QString&, const QImage&, const QImage&, const QJsonObject& params, const QList<QImage>& extras) {
        sent = extras.value(0).size();
        many = int(extras.size());
        prompt = params.value("prompt").toString();
        return AiResult();
    };
    AiMake::Wish w;
    w.prompt = "Give the man the jacket from the reference";
    AiMake::describeChange(without, w, look, &why);
    CHECK(sent.isEmpty() && prompt == w.prompt);
    w.references = {whole};
    AiMake::describeChange(without, w, look, &why);
    CHECK(sent == whole.size() && prompt.startsWith(w.prompt) && prompt.contains("Image 2 is the reference"));
    w.references = {plain({5000, 100}, Qt::red)};
    AiMake::describeChange(without, w, look, &why);
    CHECK(sent.width() == 2048 && std::abs(sent.height() - 41) <= 1 && many == 1);
    w.references = {whole, plain({10, 10}, Qt::blue), plain({10, 10}, Qt::green)};
    AiMake::describeChange(without, w, look, &why);
    CHECK(sent == whole.size() && many == 3 && prompt.startsWith(w.prompt) && prompt.contains("Image 2 is reference 1.") && prompt.contains("Image 4 is reference 3."));
    const QImage bare = AiMake::pictureWithout(d.get(), {jacket->id(), group->id()});
    CHECK(bare.pixelColor(180, 120) == QColor(Qt::white) && bare.pixelColor(70, 50) == QColor(Qt::white));
}

// Draw a Change: arrows, scribbles, crosses and rough drawings on a picture with a red and a blue square.
void drawn()
{
    using AiDraw::Mark;
    const QRect red(40, 60, 60, 60), blue(250, 150, 80, 60);
    QImage pic = plain({400, 300}, QColor(200, 200, 200));
    {
        QPainter p(&pic);
        p.fillRect(red, QColor(200, 30, 30));
        p.fillRect(blue, QColor(30, 30, 200));
    }
    QStringList jobs;
    QString prompt;
    QImage sent;
    int edits = 0;
    bool wipes = false; // an image model that wipes a drawing off instead of following it, or changes nothing
    const AiMake::Runner fake = [&](const QString& task, const QImage& in, const QImage& mask, const QJsonObject& params, const QList<QImage>&) {
        jobs << task;
        AiResult r;
        r.ok = true;
        if (task == AiCatalog::kObject) {
            const QJsonArray at = params.value("points")[0].toArray(), b = params.value("box").toArray();
            const QPointF p = at.isEmpty() ? QRectF(b[0].toDouble(), b[1].toDouble(), b[2].toDouble(), b[3].toDouble()).center() : QPointF(at[0].toDouble(), at[1].toDouble());
            r.image = QImage(in.size(), QImage::Format_Grayscale8);
            r.image.fill(0);
            QPainter q(&r.image);
            for (const QRect& thing : {red, blue})
                if (thing.contains(p.toPoint()))
                    q.fillRect(thing, Qt::white);
        } else if (task == AiCatalog::kInpaint) {
            r.image = QImage(in.size(), QImage::Format_RGBA8888);
            r.image.fill(Qt::transparent);
            for (int y = 0; y < in.height(); ++y)
                for (int x = 0; x < in.width(); ++x)
                    if (mask.constScanLine(y)[x] > 127)
                        r.image.setPixelColor(x, y, QColor(200, 200, 200));
        } else {
            ++edits;
            sent = in;
            prompt = params.value("prompt").toString();
            r.image = in;
            if (!wipes) {
                QPainter q(&r.image);
                q.fillRect(QRect(in.width() / 2 - 15, in.height() / 3 - 15, 30, 30), QColor(20, 160, 60));
            }
        }
        return r;
    };
    auto line = [](Mark::Kind k, QList<QPointF> pts, QColor c = Qt::red) {
        Mark m;
        m.kind = k;
        m.line = QPolygonF(pts);
        m.color = c;
        return m;
    };
    auto after = [&](const AiEdit::Patch& p) {
        QImage o = pic;
        QPainter q(&o);
        q.drawImage(p.rect.topLeft(), p.image);
        return o;
    };
    QString why;
    // An arrow: the thing stands at its end, by exactly as much, and its old place is filled in.
    AiDraw::Draft d = AiDraw::draft(pic, {line(Mark::Move, {{70, 90}, {120, 100}, {190, 210}})}, fake, &why);
    CHECK(!d.picture.isNull() && d.moved && jobs.first() == "object" && jobs.last() == "inpaint" && jobs.count("inpaint") == 1);
    QImage o = after(AiDraw::asPatch(d));
    CHECK(o.pixelColor(70, 90) == QColor(200, 200, 200) && o.pixelColor(190, 210) == QColor(200, 30, 30));
    CHECK(o.pixelColor(162, 182) == QColor(200, 30, 30) && o.pixelColor(157, 210) == QColor(200, 200, 200) && o.pixelColor(290, 180) == QColor(30, 30, 200));
    // A color: only that thing. A cross made of two lines takes away the other one. Both at once, and the arrow takes the new color along.
    CHECK(AiDraw::crossedOut({line(Mark::Remove, {{245, 145}, {335, 215}}), line(Mark::Remove, {{335, 145}, {245, 215}}), line(Mark::Remove, {{10, 10}, {30, 30}})}, pic.size()).size() == 2);
    d = AiDraw::draft(pic, {line(Mark::Color, {{50, 80}, {90, 85}, {55, 95}}, QColor(240, 200, 20)), line(Mark::Move, {{70, 90}, {190, 210}}),
                            line(Mark::Remove, {{245, 145}, {335, 215}}), line(Mark::Remove, {{335, 145}, {245, 215}})}, fake, &why);
    o = after(AiDraw::asPatch(d));
    const QColor moved = o.pixelColor(190, 210);
    CHECK(std::abs(moved.red() - 240) < 6 && std::abs(moved.green() - 200) < 6 && std::abs(moved.blue() - 20) < 6);
    CHECK(o.pixelColor(70, 90) == QColor(200, 200, 200) && o.pixelColor(290, 180) == QColor(200, 200, 200));
    // What stands in front of a crossed-out thing keeps every pixel; what is left of the thing behind it still goes.
    {
        const QRect board(100, 100, 200, 80), post(180, 90, 40, 150);
        QImage two = plain({400, 300}, QColor(200, 200, 200));
        QPainter p(&two);
        p.fillRect(board, QColor(200, 30, 30));
        p.fillRect(post, QColor(20, 120, 40));
        p.end();
        const AiMake::Runner see = [&](const QString& task, const QImage& in, const QImage& mask, const QJsonObject& params, const QList<QImage>& extras) {
            if (task != AiCatalog::kObject)
                return fake(task, in, mask, params, extras);
            AiResult r;
            r.ok = true;
            r.image = QImage(in.size(), QImage::Format_Grayscale8);
            const QJsonArray at = params.value("points")[0].toArray();
            const QPoint here = at.isEmpty() ? board.topLeft() : QPoint(int(at[0].toDouble()), int(at[1].toDouble()));
            const bool ground = !post.contains(here) && !board.contains(here);
            r.image.fill(ground ? 255 : 0);
            QPainter q(&r.image);
            q.fillRect(board, ground || post.contains(here) ? Qt::black : Qt::white);
            q.fillRect(post, post.contains(here) ? Qt::white : Qt::black);
            return r;
        };
        const AiDraw::Draft f = AiDraw::draft(two, {line(Mark::Remove, {{98, 98}, {302, 182}}), line(Mark::Remove, {{302, 98}, {98, 182}})}, see, &why);
        CHECK(!f.picture.isNull() && f.picture.copy(post) == two.convertToFormat(f.picture.format()).copy(post));
        CHECK(f.picture.pixelColor(130, 140) == QColor(200, 200, 200) && f.picture.pixelColor(222, 140) == QColor(200, 200, 200));
    }
    // Shading stays: the darker half of a thing is the darker half of the new color.
    {
        QImage two = pic, mask(pic.size(), QImage::Format_Grayscale8);
        mask.fill(0);
        QPainter(&two).fillRect(QRect(40, 60, 60, 20), QColor(100, 15, 15));
        QPainter(&mask).fillRect(red, Qt::white);
        const QImage c = AiDraw::recolored(two, mask, QColor(0, 0, 240));
        CHECK(std::abs(c.pixelColor(70, 100).blue() - 240) < 6 && std::abs(c.pixelColor(70, 70).blue() - 120) < 12 && c.pixelColor(150, 100) == two.pixelColor(150, 100));
    }
    // An arrow that starts at nothing says so.
    why.clear();
    CHECK(AiDraw::draft(pic, {line(Mark::Move, {{200, 20}, {300, 40}})}, fake, &why).picture.isNull() && why.contains("arrow"));
    CHECK(AiDraw::draft(pic, {}, fake, &why).picture.isNull());
    // A rough drawing goes to the image model, with the words, and only the part around it.
    jobs.clear();
    d = AiDraw::draft(pic, {line(Mark::Draw, {{190, 60}, {210, 60}}, QColor(20, 160, 60))}, fake, &why);
    CHECK(jobs.isEmpty() && after(AiDraw::asPatch(d)).pixelColor(200, 60) == QColor(20, 160, 60));
    AiEdit::Patch p = AiDraw::finish(d, {"a green ball", 512, 3}, fake, &why);
    CHECK(!p.image.isNull() && edits == 1 && prompt.contains("Replace the green paint with a green ball") && sent.width() < pic.width());
    CHECK(after(p).pixelColor(200, 51) == QColor(20, 160, 60) && d.picture.pixelColor(200, 51) == QColor(200, 200, 200)); // more than what was drawn
    CHECK(p.rect.width() < 200 && after(p).pixelColor(70, 90) == QColor(200, 30, 30));
    // A move and a drawing: two rounds, each told only about its own, and the first one only when it is wanted.
    edits = 0;
    d = AiDraw::draft(pic, {line(Mark::Move, {{70, 90}, {190, 210}}), line(Mark::Draw, {{300, 40}, {320, 40}}, QColor(20, 160, 60))}, fake, &why);
    CHECK(!AiDraw::gapSentence(d).contains("green") && !AiDraw::drawingSentence(d, "a ball").contains("montage"));
    CHECK(!AiDraw::finish(d, {"a ball", 512, 3}, fake, &why).image.isNull() && edits == 2 && prompt.contains("a ball"));
    CHECK(!AiDraw::finish(d, {"a ball", 512, 3, false}, fake, &why).image.isNull() && edits == 3);
    // Nothing changed: fine for a move, a clear word for a drawing.
    wipes = true;
    why.clear();
    CHECK(AiDraw::finish(d, {"a ball", 512, 3}, fake, &why).image.isNull() && why.contains("drawing"));
    d = AiDraw::draft(pic, {line(Mark::Move, {{70, 90}, {190, 210}})}, fake, &why);
    p = AiDraw::finish(d, {QString(), 512, 3}, fake, &why);
    CHECK(!p.image.isNull() && after(p).pixelColor(190, 210) == QColor(200, 30, 30));
    // Cancel ends it without a result.
    CHECK(AiDraw::draft(pic, {line(Mark::Move, {{70, 90}, {190, 210}})}, [](const QString&, const QImage&, const QImage&, const QJsonObject&, const QList<QImage>&) {
        AiResult r;
        r.error = "Cancelled.";
        return r;
    }, &why).picture.isNull() && why == "Cancelled.");

    // The window: draw with the mouse, take back, and what needs an image model is off without one.
    DrawChangeDialog dlg(pic, true);
    dlg.show();
    QCoreApplication::processEvents();
    auto* canvas = dlg.findChild<MaskCanvas*>();
    auto* ok = [&] {
        for (QPushButton* b : dlg.findChildren<QPushButton*>())
            if (b->text() == "Make the Change")
                return b;
        return static_cast<QPushButton*>(nullptr);
    }();
    CHECK(canvas && ok && !ok->isEnabled());
    auto drag = [&](QPointF a, QPointF b) {
        QTest::mousePress(canvas, Qt::LeftButton, {}, canvas->toWidget(a).toPoint());
        QTest::mouseMove(canvas, canvas->toWidget((a + b) / 2).toPoint());
        QTest::mouseMove(canvas, canvas->toWidget(b).toPoint());
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, canvas->toWidget(b).toPoint());
    };
    drag({70, 90}, {190, 210});
    CHECK(dlg.marks().size() == 1 && dlg.marks()[0].kind == Mark::Move && QLineF(dlg.marks()[0].line.last(), QPointF(190, 210)).length() < 3 && ok->isEnabled());
    drag({100, 100}, {100, 101}); // a click is no arrow
    CHECK(dlg.marks().size() == 1);
    dlg.chooseTool(Mark::Color);
    drag({260, 160}, {320, 200});
    CHECK(dlg.finish());
    dlg.chooseTool(Mark::Draw);
    auto* what = dlg.findChild<QLineEdit*>("drawing");
    CHECK(what && what->text().isEmpty() && !what->isEnabled());
    drag({200, 40}, {240, 40});
    CHECK(!ok->isEnabled()); // the drawing needs words
    what->setText("a ball");
    CHECK(ok->isEnabled());
    CHECK(dlg.marks().size() == 3 && what->isEnabled() && dlg.finish() && dlg.findChild<QCheckBox*>("finish")->isEnabled());
    if (const QString shot = qEnvironmentVariable("PEP_AI_DRAW_SHOT"); !shot.isEmpty())
        dlg.grab().save(shot);
    QTest::keyClick(canvas, Qt::Key_Z, Qt::ControlModifier);
    CHECK(dlg.marks().size() == 2 && !what->isEnabled());
    QTest::keyClick(canvas, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
    CHECK(dlg.marks().size() == 3);
    DrawChangeDialog colorOnly(pic, true);
    colorOnly.addMark(line(Mark::Color, {{260, 160}, {320, 200}}));
    CHECK(!colorOnly.finish() && colorOnly.variations() == 1);
    DrawChangeDialog plainOne(pic, false);
    plainOne.chooseTool(Mark::Draw);
    plainOne.addMark(line(Mark::Move, {{70, 90}, {190, 210}}));
    CHECK(!plainOne.finish() && !plainOne.findChild<QToolButton*>("mark3")->isEnabled());
}

void harmony()
{
    std::unique_ptr<Document> d(Document::createBlank(200, 150, Qt::white, 72, "h"));
    LayerPtr l = add(d.get(), "Thing", plain({60, 50}, QColor(0, 0, 255)), {40, 30});
    l->opacity = 100;
    l->visible = false; // what counts is the layer itself
    bool blue = false;
    QString why;
    const AiEdit::Patch p = AiMake::harmonize(d.get(), l.get(), [&blue](const QString&, const QImage& in, const QImage& mask, const QJsonObject&, const QList<QImage>& extras) {
        const QImage own = extras.value(0);
        blue = in.pixelColor(50, 40).blue() == 255 && in.pixelColor(50, 40).red() == 0 && mask.pixel(50, 40) == qRgb(255, 255, 255) && own.size() == in.size();
        AiResult r;
        r.ok = true;
        r.rect = QRect(40, 30, 60, 50);
        r.image = QImage(r.rect.size(), QImage::Format_RGBA8888);
        r.image.fill(QColor(200, 100, 50));
        return r;
    }, &why);
    CHECK(blue && p.rect == QRect(40, 30, 60, 50) && p.image.pixelColor(5, 5) == QColor(200, 100, 50));
    CHECK(AiMake::harmonize(d.get(), d->root()->children.front().get(), AiMake::Runner(), &why).image.isNull() && why.contains("whole picture"));
}

// A drawn face with spots: the spots go, the eyes and the background stay.
void skin()
{
    QImage i = plain({300, 340}, QColor(60, 90, 120));
    QPainter p(&i);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(224, 172, 140));
    p.drawEllipse(QRect(60, 40, 180, 240));
    p.setBrush(QColor(180, 110, 90));
    p.drawEllipse(QRect(95, 190, 5, 5)); // spots on a cheek
    p.drawEllipse(QRect(108, 182, 4, 4));
    p.setBrush(Qt::black);
    p.drawEllipse(QPoint(110, 140), 8, 5);
    p.drawEllipse(QPoint(190, 140), 8, 5);
    p.setBrush(QColor(170, 40, 50));
    p.drawEllipse(QPoint(150, 225), 30, 9);
    p.end();
    AiMake::Face f;
    f.box = QRectF(65, 60, 170, 215);
    f.points = {QPointF(110, 140), QPointF(190, 140), QPointF(150, 180), QPointF(122, 225), QPointF(178, 225)};
    const QImage o = AiMake::smoothSkin(i, {f}, 60, 100);
    CHECK(qGreen(i.pixel(97, 192)) < 130 && qGreen(o.pixel(97, 192)) > qGreen(i.pixel(97, 192)) + 18);
    CHECK(o.pixel(110, 140) == i.pixel(110, 140) && o.pixel(20, 20) == i.pixel(20, 20));
    CHECK(std::abs(qGreen(o.pixel(150, 225)) - qGreen(i.pixel(150, 225))) < 6);
    CHECK(AiMake::smoothSkin(i, {f}, 60, 0) == i.convertToFormat(QImage::Format_ARGB32));
}

void neural()
{
    QImage pic = plain({80, 60}, QColor(100, 100, 100));
    for (int x = 0; x < 20; ++x)
        for (int y = 0; y < 60; ++y)
            pic.setPixel(x, y, 0); // see-through on the left
    QStringList asked;
    const AiMake::Runner fake = [&asked](const QString& task, const QImage& in, const QImage&, const QJsonObject&, const QList<QImage>&) {
        asked << task;
        AiResult r;
        r.ok = true;
        r.image = QImage(in.size(), QImage::Format_RGBA8888);
        r.image.fill(QColor(200, 50, 50));
        return r;
    };
    AiMake::Neural s;
    s.kind = AiMake::Neural::Restore;
    s.clearFaces = 0;
    CHECK(s.idle());
    s.jpeg = 100;
    s.noise = 50;
    CHECK(!s.idle());
    QString why;
    QImage o = AiMake::neural(pic, s, {}, fake, &why);
    CHECK(o.size() == pic.size() && qAlpha(o.pixel(5, 5)) == 0 && qRed(o.pixel(50, 30)) == 200);
    CHECK(asked == QStringList({AiCatalog::kJpeg, AiCatalog::kDenoise}));
    s = AiMake::Neural();
    s.kind = AiMake::Neural::Colorize;
    s.strength = 50;
    o = AiMake::neural(pic, s, {}, fake, &why);
    CHECK(std::abs(qRed(o.pixel(50, 30)) - 150) <= 2);
    s.strength = 100;
    s.saturation = -100;
    o = AiMake::neural(pic, s, {}, fake, &why);
    CHECK(std::abs(qRed(o.pixel(50, 30)) - qBlue(o.pixel(50, 30))) <= 2);
    s = AiMake::Neural();
    s.kind = AiMake::Neural::Style;
    CHECK(s.idle());
    s.look = pic;
    s.keepColors = true;
    o = AiMake::neural(pic, s, {}, fake, &why);
    CHECK(std::abs(qRed(o.pixel(50, 30)) - qGreen(o.pixel(50, 30))) <= 2); // grey stays grey
    s = AiMake::Neural();
    s.kind = AiMake::Neural::FaceChange;
    s.faces[0]["smile"] = 0;
    CHECK(s.idle());
    CHECK(AiMake::neural(pic, AiMake::Neural(), {}, fake, &why).isNull() && why.contains("face"));
}

void solid()
{
    QImage alone = plain({300, 200}, Qt::transparent);
    {
        QPainter p(&alone);
        p.fillRect(QRect(100, 60, 80, 40), Qt::red);
    }
    AiMake::Solid s = AiMake::cutSquare(alone);
    CHECK(s.box == QRect(100, 60, 80, 40) && s.square.width() == s.square.height());
    CHECK(std::abs(s.place.width() - 80 / 0.85) < 1 && std::abs(s.place.center().x() - s.box.center().x()) < 1.5);
    // The model draws it at 70 % and to the left: turned by nothing, it must land where it was.
    const AiMake::Runner fake = [](const QString&, const QImage&, const QImage&, const QJsonObject& params, const QList<QImage>&) {
        const int n = params.value("size").toInt();
        AiResult r;
        r.ok = true;
        r.image = QImage(n, n, QImage::Format_RGBA8888);
        r.image.fill(Qt::transparent);
        QPainter p(&r.image);
        p.fillRect(QRectF(n * 0.1, n * 0.35, n * 0.6, n * 0.3), Qt::red);
        return r;
    };
    QString why;
    CHECK(AiMake::prepare(&s, fake, &why));
    QRectF place;
    const QImage t = AiMake::turned(s, {}, 256, fake, &place, &why);
    const QRectF red(place.x() + place.width() * 0.1, place.y() + place.height() * 0.35, place.width() * 0.6, place.height() * 0.3);
    CHECK(!t.isNull() && std::abs(red.x() - 100) < 2 && std::abs(red.y() - 60) < 2 && std::abs(red.width() - 80) < 2 && std::abs(red.height() - 40) < 2);
    CHECK(AiMake::cutSquare(plain({50, 50}, Qt::transparent)).box.isEmpty());
}

void cleanup()
{
    for (const char* n : {"Layer 1", "Layer 12 copy", "layer 3 copy 2", "Group 4", "Rectangle 1", "Shape 2", "", "IMG_2034"}) {
        Layer l;
        l.name = n;
        CHECK(LayerCleanup::automaticName(l));
    }
    for (const char* n : {"Sky", "Layer mask test", "Grouped cats", "Logo 2", "Shapely"}) {
        Layer l;
        l.name = n;
        CHECK(!LayerCleanup::automaticName(l));
    }
    std::unique_ptr<Document> d(Document::createBlank(120, 90, Qt::white, 72, "c"));
    QImage photo = plain({40, 40}, Qt::red);
    QPainter p(&photo);
    p.fillRect(QRect(0, 0, 20, 40), Qt::blue);
    p.end();
    const quint64 cat = add(d.get(), "Layer 1", photo)->id();
    const quint64 cat2 = add(d.get(), "Layer 2", photo.mirrored(true, false))->id();
    const quint64 kept = add(d.get(), "My Photo", photo)->id();
    const quint64 nothing = add(d.get(), "Layer 3", plain({120, 90}, Qt::transparent))->id();
    const quint64 green = add(d.get(), "Layer 4", plain({30, 30}, QColor(30, 160, 40)))->id();
    LayerPtr group = Layer::createGroup("Group 1");
    group->addChild(Layer::createPixelLayer("Layer 5", photo));
    d->root()->addChild(group);
    LayerPtr hollow = Layer::createGroup("Group 2");
    hollow->addChild(Layer::createPixelLayer("Layer 6", plain({9, 9}, Qt::transparent)));
    d->root()->addChild(hollow);
    LayerPtr words = add(d.get(), "Layer 7", photo);
    TextData t;
    t.text = "Summer sale\nstarts today and runs until the end of August";
    words->text = std::make_shared<TextData>(t);
    d->setActiveLayer(d->findLayer(nothing));
    d->commit("Setup");
    int looked = 0;
    const LayerCleanup::Namer namer = [&looked](const QImage&) { ++looked; return QString("Cat"); };
    const QList<LayerCleanup::Item> items = LayerCleanup::plan(d.get(), {}, namer);
    auto find = [&items](quint64 id) {
        for (const LayerCleanup::Item& i : items)
            if (i.layer == id)
                return i;
        return LayerCleanup::Item();
    };
    CHECK(looked == 3); // not for plain colours, type, or layers with a name
    CHECK(find(kept).layer == 0 && find(nothing).kind == LayerCleanup::Item::RemoveEmpty && find(hollow->id()).kind == LayerCleanup::Item::RemoveEmpty);
    CHECK(find(green).now == "Green Color" && find(words->id()).now.startsWith("Summer sale"));
    CHECK(find(cat).now.startsWith("Cat") && find(cat2).now.startsWith("Cat") && find(cat).now != find(cat2).now);
    CHECK(find(group->id()).now == "Cat Group");
    const int before = d->layerCount(), step = d->historyIndex();
    CHECK(LayerCleanup::apply(d.get(), items) == items.size());
    CHECK(d->historyIndex() == step + 1 && d->activeLayer() && !d->findLayer(nothing) && !d->findLayer(hollow->id()) && d->layerCount() < before);
    CHECK(d->findLayer(green)->name == "Green Color");
    d->undo();
    CHECK(d->findLayer(nothing) && d->findLayer(green)->name == "Layer 4" && d->layerCount() == before);
    // A document of empty layers keeps one.
    std::unique_ptr<Document> e(Document::createBlank(20, 20, Qt::transparent, 72, "e"));
    e->addLayer();
    LayerCleanup::apply(e.get(), LayerCleanup::plan(e.get(), {}, LayerCleanup::Namer()));
    CHECK(e->root()->children.size() >= 1 && e->activeLayer());
}

void packs()
{
    if (qEnvironmentVariableIsSet("PEP_AI_TEST") || qEnvironmentVariableIsSet("PEP_AI_REAL"))
        return; // another catalog
    const QStringList t2 = AiCatalog::tierPacks(2), t3 = AiCatalog::tierPacks(3);
    CHECK(t2.contains("t2e") && !t2.contains("t2") && !t2.contains("builtin") && !t2.contains("t0o"));
    CHECK(t3.contains("t3e") && !t3.contains("t2e") && !t3.contains("t3")); // the better version replaces the other
    CHECK(AiCatalog::recommendedTier(12 * 1024, 32 * 1024, true) == 3 && AiCatalog::recommendedTier(8 * 1024, 16 * 1024, true) == 2);
    CHECK(AiCatalog::packInstalled("builtin")); // beside the program
    // The image models: the tier's own version of FLUX.2, and the ones that can be added to it or taken instead.
    CHECK(AiCatalog::imageModelPacks(1).isEmpty());
    CHECK(AiCatalog::imageModelPacks(2) == QStringList({"t2e", "t2z", "t2q"}) && AiCatalog::imageModelPacks(3) == QStringList({"t3e", "t2z", "t2q"}));
    CHECK(!t3.contains("t2z") && !t3.contains("t2q"));
    auto does = [](const char* pack, const char* task) {
        return std::any_of(AiCatalog::models().begin(), AiCatalog::models().end(), [&](const AiCatalog::Model& m) { return m.pack == pack && m.task == task; });
    };
    CHECK(does("t2z", AiCatalog::kGenerate) && !does("t2z", AiCatalog::kEdit)); // Z-Image only makes pictures
    CHECK(does("t2l", AiCatalog::kLayers) && !t3.contains("t2l") && !AiCatalog::imageModelPacks(3).contains("t2l")); // one tool only: in Local Models
    CHECK(does("t2q", AiCatalog::kGenerate) && does("t2q", AiCatalog::kEdit));
    // FLUX.2 klein 9B has a license of its own: not in setup, and nothing is installed before it was agreed to.
    const AiCatalog::Pack* k9 = AiCatalog::findPack("t3k");
    CHECK(k9 && !k9->terms.isEmpty() && !t3.contains("t3k") && does("t3k", AiCatalog::kGenerate) && does("t3k", AiCatalog::kEdit));
    QSettings().remove("ai/terms/t3k");
    CHECK(!AiPackInstaller::termsAgreed(*k9) && AiPackInstaller::termsAgreed(*AiCatalog::findPack("t3e")));
    {
        AiPackInstaller inst;
        QString error;
        QObject::connect(&inst, &AiPackInstaller::finished, &inst, [&error](bool ok, const QString& e) { error = ok ? QString("ok") : e; });
        inst.install({"t3k"});
        for (int i = 0; i < 100 && error.isEmpty(); ++i)
            QTest::qWait(10);
        CHECK(!inst.busy() && error.contains("license"));
        inst.cancel();
        // The same for files from a folder: the pack is named, none of its files is touched.
        QTemporaryDir usb;
        QDir(usb.path()).mkpath("t3k/klein9");
        QFile f(usb.path() + "/t3k/klein9/flux2-vae.safetensors");
        CHECK(f.open(QIODevice::WriteOnly) && f.write("x") == 1);
        f.close();
        QString why;
        QStringList ask;
        CHECK(AiPackInstaller::importFolder(usb.path(), &why, &ask).isEmpty() && ask == QStringList{"t3k"} && why.isEmpty());
        CHECK(AiPackInstaller::importFolder(usb.path(), &why).isEmpty() && why.contains("license"));
    }
    {
        ModelTermsDialog dlg(*k9);
        dlg.show();
        auto* agree = dlg.findChild<QCheckBox*>("agree");
        auto* go = dlg.findChild<QPushButton*>("continue");
        auto* text = dlg.findChild<QPlainTextEdit*>("license");
        CHECK(agree && go && text && !agree->isChecked() && !go->isEnabled());
        CHECK(text && text->toPlainText().contains("FLUX Non-Commercial License v2.1") && text->toPlainText().contains("licensed by Black Forest Labs"));
        if (qEnvironmentVariableIsSet("PEP_AI_SHOTS")) {
            QTest::qWait(100);
            dlg.grab().save(qEnvironmentVariable("PEP_AI_SHOTS") + "/model_terms.png");
        }
        if (agree)
            agree->setChecked(true);
        CHECK(go && go->isEnabled() && !AiPackInstaller::termsAgreed(*k9)); // ticking alone isn't agreeing
        if (go)
            go->click();
        CHECK(dlg.result() == QDialog::Accepted && AiPackInstaller::termsAgreed(*k9) && ModelTermsDialog::ask(*k9, nullptr)); // asks only once
    }
    QSettings().remove("ai/terms/t3k");
    // SAM 3 (Select by Typing) has its own license too, free but with rules.
    const AiCatalog::Pack* sam = AiCatalog::findPack("t0f");
    CHECK(sam && !t3.contains("t0f") && does("t0f", AiCatalog::kFind) && sam->choice.isEmpty());
    if (sam) {
        QSettings().remove("ai/terms/t0f");
        CHECK(!AiPackInstaller::termsAgreed(*sam));
        ModelTermsDialog dlg(*sam);
        dlg.show();
        auto* text = dlg.findChild<QPlainTextEdit*>("license");
        CHECK(dlg.windowTitle().contains("SAM 3") && text && text->toPlainText().contains("SAM License"));
        for (const QLabel* l : dlg.findChildren<QLabel*>())
            CHECK(!l->text().contains("non-commercial") && !l->text().contains("Black Forest"));
        if (qEnvironmentVariableIsSet("PEP_AI_SHOTS")) {
            QTest::qWait(100);
            dlg.grab().save(qEnvironmentVariable("PEP_AI_SHOTS") + "/model_terms_sam.png");
        }
    }
    CHECK(AiCatalog::findPack("t2e")->choice == AiCatalog::findPack("t3e")->choice); // two versions, one choice
}

// Select by Typing with a stand-in for the AI: what is asked for, the window, and the mask that comes out.
void typing()
{
    using AiEdit::phrases;
    CHECK(phrases("all the red cars, and a dog.") == QStringList({"red cars", "dog"}));
    CHECK(phrases("The black and white cat and the Mouse") == QStringList({"black and white cat", "mouse"}));
    CHECK(phrases("  \"windows\" ; windows\n") == QStringList{"windows"} && phrases("t-shirt") == QStringList{"t-shirt"});
    CHECK(phrases(" the , !").isEmpty() && phrases("").isEmpty());

    QImage pic = plain({900, 600}, QColor(60, 90, 60));
    {
        QPainter p(&pic);
        p.fillRect(100, 200, 200, 200, Qt::red);
        p.fillRect(600, 200, 200, 200, Qt::red);
        p.fillRect(450, 50, 60, 60, Qt::blue);
    }
    auto square = [](const QRectF& r) { // shares of the picture
        QImage m(288, 288, QImage::Format_Grayscale8);
        m.fill(0);
        QPainter p(&m);
        p.fillRect(QRectF(r.x() * 288, r.y() * 288, r.width() * 288, r.height() * 288), Qt::white);
        p.end();
        return m;
    };
    const QRectF one(100 / 900., 1 / 3., 200 / 900., 1 / 3.), two(600 / 900., 1 / 3., 200 / 900., 1 / 3.), small(450 / 900., 50 / 600., 60 / 900., 0.1);
    QStringList asked;
    QSize seen;
    const SelectByTypingDialog::Finder fake = [&](const QImage& in, const QStringList& what, QList<AiEdit::Match>* out, QString*) {
        asked = what;
        seen = in.size();
        *out = {{"red box", 0.9, one, square(one)}, {"red box", 0.7, two, square(two)}, {"blue box", 0.35, small, square(small)}};
        return true;
    };
    Document d(pic);
    SelectByTypingDialog dlg(&d, nullptr, fake);
    dlg.show();
    auto* words = dlg.findChild<QLineEdit*>("words");
    auto* find = dlg.findChild<QPushButton*>("find");
    auto* list = dlg.findChild<QListWidget*>("found");
    auto* sure = dlg.findChild<SliderRow*>("sure");
    auto* message = dlg.findChild<QLabel*>("message");
    auto* canvas = dlg.findChild<MaskCanvas*>();
    auto* ok = dlg.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok);
    CHECK(words && find && list && sure && message && canvas && ok);
    if (!words || !find || !list || !sure || !message || !canvas || !ok)
        return;
    CHECK(words->text().isEmpty() && !find->isEnabled() && !ok->isEnabled() && dlg.mask().isNull());
    QTest::keyClicks(words, "all the red box, blue box, elephant");
    CHECK(find->isEnabled());
    QTest::keyClick(words, Qt::Key_Return); // finds, and doesn't close the window
    CHECK(dlg.isVisible() && asked == QStringList({"red box", "blue box", "elephant"}) && seen == pic.size());
    CHECK(list->count() == 2 && ok->isEnabled() && ok->isDefault());
    CHECK(message->text().contains("Nothing found for \"elephant\"") && message->text().contains("Not sure about \"blue box\""));
    auto at = [](const QImage& m, int x, int y) { return m.isNull() ? -1 : int(m.constScanLine(y)[x]); };
    QImage m = dlg.mask();
    CHECK(m.size() == pic.size() && at(m, 200, 300) > 250 && at(m, 700, 300) > 250 && at(m, 480, 80) < 5 && at(m, 450, 300) < 5);
    CHECK(at(m, 106, 300) > 200 && at(m, 94, 300) < 55); // the outline is where the picture has it
    sure->setValue(30);
    CHECK(list->count() == 3 && !message->text().contains("Not sure") && at(dlg.mask(), 480, 80) > 250);
    // Clicking a thing in the picture takes it out, and it stays out when the slider moves.
    emit canvas->pressed(QPointF(700, 300), Qt::NoModifier);
    CHECK(list->item(1)->checkState() == Qt::Unchecked);
    sure->setValue(50);
    m = dlg.mask();
    CHECK(list->count() == 2 && at(m, 200, 300) > 250 && at(m, 700, 300) < 5);
    emit canvas->pressed(QPointF(10, 10), Qt::NoModifier); // nothing there
    CHECK(list->item(0)->checkState() == Qt::Checked);
    if (qEnvironmentVariableIsSet("PEP_AI_SHOTS")) {
        QTest::qWait(100);
        dlg.grab().save(qEnvironmentVariable("PEP_AI_SHOTS") + "/select_by_typing.png");
    }
    QTest::keyClicks(words, "x"); // other words: Enter finds again
    CHECK(find->isDefault());
    CHECK(dlg.mode() == SelectionMode::New && !dlg.findChild<QComboBox*>("mode")->isEnabled());
    d.setSelection(m, "Test");
    SelectByTypingDialog more(&d, nullptr, fake);
    CHECK(more.findChild<QComboBox*>("mode")->isEnabled() && more.findChild<QComboBox*>("mode")->count() == 4);
}

// PEP_AI_FIND="photo.jpg|the red car|out.png" (more with ";;" between them): the real model in the real window, and what gets selected.
void typingReal(const QString& jobs)
{
    for (const QString& job : jobs.split(";;", Qt::SkipEmptyParts)) {
        const QStringList j = job.split('|');
        const QImage pic(j.value(0));
        if (pic.isNull() || j.size() < 3)
            continue;
        Document d(pic.convertToFormat(QImage::Format_ARGB32_Premultiplied));
        SelectByTypingDialog dlg(&d);
        dlg.show();
        dlg.findChild<QLineEdit*>("words")->setText(j[1]);
        QElapsedTimer t;
        t.start();
        dlg.findChild<QPushButton*>("find")->click();
        const qint64 find = t.restart();
        const QImage m = dlg.mask();
        QTextStream(stdout) << j[1] << ": " << dlg.findChild<QListWidget*>("found")->count() << " found in " << find << " ms, outline " << t.elapsed() << " ms. "
                            << dlg.findChild<QLabel*>("message")->text() << "\n";
        QTest::qWait(50);
        dlg.grab().save(j[2]);
        QImage cut = plain(pic.size(), Qt::white);
        for (int y = 0; !m.isNull() && y < cut.height(); ++y)
            for (int x = 0; x < cut.width(); ++x) {
                const int k = m.constScanLine(y)[x];
                const QRgb c = pic.pixel(x, y);
                cut.setPixel(x, y, qRgb((qRed(c) * k + 255 * (255 - k)) / 255, (qGreen(c) * k + 255 * (255 - k)) / 255, (qBlue(c) * k + 255 * (255 - k)) / 255));
            }
        cut.save(QString(j[2]).replace(".png", "-cut.png"));
    }
}

// The same through the helper, with the test models.
void typingWithHelper()
{
    QImage pic = plain({320, 200}, QColor(20, 20, 20));
    {
        QPainter p(&pic);
        p.fillRect(80, 50, 80, 100, QColor(250, 20, 20));
        p.fillRect(200, 50, 80, 100, QColor(20, 20, 250));
    }
    QList<AiEdit::Match> found;
    QString why;
    CHECK(AiEdit::findByWords(pic, {"a", "z"}, nullptr, &found, &why) && why.isEmpty());
    CHECK(found.size() == 2); // the third is the first once more, and there is no "z"
    if (found.size() == 2) {
        CHECK(found[0].phrase == "a" && found[0].score > 0.9 && found[1].score > 0.3 && found[1].score < 0.5);
        CHECK(found[0].box == QRectF(0.25, 0.25, 0.25, 0.5));
        const QImage m = AiEdit::fittedMask({found[0].small}, pic);
        CHECK(m.size() == pic.size() && m.constScanLine(100)[120] > 250 && m.constScanLine(100)[240] < 5 && m.constScanLine(20)[120] < 5);
    }
    CHECK(AiEdit::findByWords(pic, {"z"}, nullptr, &found, &why) && found.isEmpty());
}

// Split into Layers without any AI: from small, slightly wrong layers to ones that show the picture again.
void split()
{
    // A sky with a hill, a disc in front of both and a square that doesn't touch it.
    const QSize s(960, 640);
    auto behind = [s](double k) {
        QImage i(s * k, QImage::Format_ARGB32_Premultiplied);
        QPainter p(&i);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(k, k);
        QLinearGradient g(0, 0, 0, s.height());
        g.setColorAt(0, QColor(40, 90, 200));
        g.setColorAt(1, QColor(180, 210, 240));
        p.fillRect(QRect(QPoint(), s), g);
        p.fillRect(0, 420, s.width(), 220, QColor(60, 130, 50));
        return i;
    };
    auto things = [s](double k) {
        QImage i(s * k, QImage::Format_ARGB32_Premultiplied);
        i.fill(0);
        QPainter p(&i);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(k, k);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(240, 170, 30));
        p.drawEllipse(200, 200, 300, 300);
        p.setBrush(QColor(200, 30, 60));
        p.drawRect(700, 120, 120, 120);
        return i;
    };
    QImage picture = behind(1);
    {
        QPainter p(&picture);
        p.drawImage(0, 0, things(1));
        p.setPen(QPen(Qt::black, 1)); // detail that a small copy loses
        for (int x = 210; x < 490; x += 6)
            p.drawLine(x, 330, x, 370);
    }
    auto off = [](QImage i) { // the model's colors drift
        for (int y = 0; y < i.height(); ++y)
            for (int x = 0; x < i.width(); ++x) {
                const QRgb c = i.pixel(x, y);
                const int a = qAlpha(c);
                i.setPixel(x, y, qRgba(std::min(a, qRed(c) + 14 * a / 255), qGreen(c), std::max(0, qBlue(c) - 14 * a / 255), a));
            }
        return i;
    };
    QImage nothing(s / 4, QImage::Format_ARGB32_Premultiplied);
    nothing.fill(0);
    const QList<QImage> layers{off(behind(0.25)), off(things(0.25)), nothing};
    LayerSplit::Options o;
    QList<LayerSplit::Piece> made = LayerSplit::rebuild(picture, layers, o);
    CHECK(made.size() == 2 && LayerSplit::difference(picture, made) < 0.6);
    if (made.size() == 2) {
        CHECK(made[0].image.size() == s && made[0].at == QPoint() && !made[1].image.isNull() && made[1].from == 1);
        // What was hidden: the sky behind the disc, without the drift and without a trace of the disc.
        const QColor sky = made[0].image.pixelColor(350, 300), was = behind(1).pixelColor(350, 300);
        CHECK(std::abs(sky.red() - was.red()) < 12 && std::abs(sky.blue() - was.blue()) < 12);
        // What can be seen has the picture's own pixels, also the fine lines.
        CHECK(made[1].image.pixel(QPoint(216, 350) - made[1].at) == picture.pixel(216, 350) && made[1].image.pixel(QPoint(219, 350) - made[1].at) == picture.pixel(219, 350));
        CHECK(qAlpha(made[1].image.pixel(QPoint(600, 300) - made[1].at)) == 0); // clear between the two things
    }
    o.separate = true;
    made = LayerSplit::rebuild(picture, layers, o);
    CHECK(made.size() == 3 && LayerSplit::difference(picture, made) < 0.6);
    if (made.size() == 3)
        CHECK(made[1].image.width() < 340 && made[2].image.width() < 160 && made[2].at.x() > 680); // the bigger one first
    o.mostPieces = 2;
    CHECK(LayerSplit::rebuild(picture, layers, o).size() == 2);
    // The disc on two layers: only the upper one keeps it. The square is on the lower one alone and stays there.
    {
        QImage disc = layers[1];
        QPainter p(&disc);
        p.setCompositionMode(QPainter::CompositionMode_Clear);
        p.fillRect(150, 0, 90, 160, Qt::black);
        p.end();
        o = {};
        made = LayerSplit::rebuild(picture, {layers[0], layers[1], disc}, o);
        CHECK(made.size() == 3 && LayerSplit::difference(picture, made) < 0.6);
        if (made.size() == 3) {
            CHECK(made[1].image.width() < 160 && made[1].at.x() > 680 && made[2].image.width() < 340);
        }
        CHECK(LayerSplit::rebuild(picture, {layers[0], disc, disc}, o).size() == 2);
    }
    // A copy of a thing left in the background is noticed; a filled background isn't touched.
    CHECK(LayerSplit::leftBehind(layers).isNull());
    {
        QImage copy = layers[0];
        QPainter p(&copy);
        p.drawImage(0, 0, layers[1], 0, 0, 140, 160); // the disc, not the square
        p.end();
        const QImage hole = LayerSplit::leftBehind({copy, layers[1]});
        CHECK(hole.size() == copy.size() && hole.pixelColor(87, 87).red() == 255 && hole.pixelColor(190, 45).red() == 0 && hole.pixelColor(10, 10).red() == 0);
        // Only the lower half of it was left: only that is filled in.
        QImage half = layers[0];
        QPainter q(&half);
        q.drawImage(0, 100, layers[1], 0, 100, 140, 60);
        q.end();
        const QImage part = LayerSplit::leftBehind({half, layers[1]});
        CHECK(part.pixelColor(87, 112).red() == 255 && part.pixelColor(87, 70).red() == 0);
    }
    // A clear picture stays clear, stopping works, and nothing gives nothing.
    QImage half = picture;
    {
        QPainter p(&half);
        p.setCompositionMode(QPainter::CompositionMode_Clear);
        p.fillRect(0, 0, 100, s.height(), Qt::black);
    }
    made = LayerSplit::rebuild(half, layers);
    CHECK(!made.isEmpty() && qAlpha(made[0].image.pixel(50, 300)) == 0 && qAlpha(made[0].image.pixel(150, 300)) == 255);
    CHECK(LayerSplit::rebuild(picture, layers, {}, [](double) { return false; }).isEmpty());
    CHECK(LayerSplit::rebuild(picture, {}).isEmpty() && LayerSplit::rebuild(picture, {nothing}).isEmpty());
}

// Choosing between image models, with a stand-in for the second engine (PEP_AI_SDCPP).
void imageModels()
{
    using AiCatalog::kEdit;
    using AiCatalog::kGenerate;
    auto forget = [] {
        for (const char* key : {"ai/model/generate", "ai/model/edit", "ai/carefulModels"})
            QSettings().remove(key);
    };
    forget();
    const Prefs before = Preferences::get();
    auto names = [](const char* task) {
        QStringList out;
        for (const AiCatalog::Model* m : AiClient::modelChoices(task))
            out << AiCatalog::modelName(*m);
        return out;
    };
    CHECK(names(kGenerate) == QStringList({"FLUX test", "Stand-in Pictures", "Stand-in Editor"}));
    CHECK(names(kEdit) == QStringList({"FLUX test", "Stand-in Editor"}));
    CHECK(AiClient::chosenModel(kEdit)->id == "t-edit"); // nothing chosen yet: the best one
    Prefs low = before;
    low.aiMaxTier = 0; // what was added by itself counts anyway
    Preferences::instance()->set(low);
    CHECK(names(kEdit).contains("Stand-in Editor"));
    Preferences::instance()->set(before);
    {
        AiModelBox box(kGenerate, nullptr);
        CHECK(box.count() == 3 && box.model() && box.model()->id == "t-generate");
        box.setCurrentIndex(box.findText("Stand-in Pictures"));
        CHECK(AiClient::chosenModel(kGenerate)->id == "t-generate"); // only looking
        box.remember();
        CHECK(AiClient::chosenModel(kGenerate)->id == "pictures-generate" && AiClient::chosenModel(kEdit)->id == "t-edit");
        CHECK(AiModelBox(kGenerate, nullptr).currentText() == "Stand-in Pictures");
    }
    QSettings().setValue("ai/model/generate", "Not here any more");
    CHECK(AiClient::chosenModel(kGenerate)->id == "t-generate");

    // The jobs. The stand-in paints what is new green, a changed picture gets a red square, a picture from nothing is blue.
    QImage img(320, 200, QImage::Format_RGBA8888);
    img.fill(QColor(200, 180, 90));
    QImage hole(img.size(), QImage::Format_Grayscale8);
    hole.fill(0);
    for (int y = 60; y < 140; ++y)
        memset(hole.scanLine(y) + 100, 255, 90);
    for (const char* id : {"pictures-generate", "editor-generate"}) {
        AiClient::chooseModel(kGenerate, id);
        const AiResult r = AiClient::runWithProgress(nullptr, "Generative Fill", kGenerate, img, hole, {{"prompt", "a bench"}});
        CHECK(r.ok && r.rect.contains(QRect(100, 60, 90, 80)) && r.image.size() == r.rect.size());
        if (!r.ok) {
            QTextStream(stdout) << id << ": " << r.error << "\n";
            continue;
        }
        const QColor in = r.image.pixelColor(QPoint(145, 100) - r.rect.topLeft()), out = r.image.pixelColor(0, 0);
        CHECK(in.green() > 180 && in.red() < 60 && in.alpha() == 255 && out.alpha() == 0);
    }
    QImage empty = img;
    empty.fill(Qt::transparent);
    QImage all = hole;
    all.fill(255);
    AiClient::chooseModel(kGenerate, "pictures-generate");
    AiResult r = AiClient::runWithProgress(nullptr, "Generative Fill", kGenerate, empty, all, {{"prompt", "a bench"}});
    CHECK(r.ok && r.image.pixelColor(50, 50).blue() > 200);
    // Too big for the card: once more at a smaller size.
    QImage large(1100, 1000, QImage::Format_RGBA8888);
    large.fill(QColor(200, 180, 90));
    AiClient::chooseModel(kEdit, "editor-edit");
    r = AiClient::runWithProgress(nullptr, "Describe a Change", kEdit, large, QImage(), {{"prompt", "run out"}, {"size", 1024}});
    CHECK(r.ok && r.image.width() <= 640 && r.image.width() % 32 == 0);
    // The driver resets the card, or doesn't take the work: a new helper does it again, more carefully (768), and remembers that.
    // The old one must not touch the engine any more, not even to close it: that ends in a crash.
    if (CrashLog::folder().isEmpty())
        CrashLog::install();
    const auto crashes = CrashLog::reports().size();
    for (const char* prompt : {"reset the driver", "refuse the work"}) {
        r = AiClient::runWithProgress(nullptr, "Describe a Change", kEdit, large, QImage(), {{"prompt", prompt}, {"size", 1024}});
        CHECK(r.ok && r.image.width() > 700 && r.image.width() < 900);
        CHECK(QSettings().value("ai/carefulModels").toStringList().size() == 1);
        CHECK(CrashLog::reports().size() == crashes);
        QSettings().remove("ai/carefulModels");
    }
    // The same while the job is being cancelled: the next job finds out.
    r = AiClient::runWithProgress(nullptr, "Describe a Change", kEdit, large, QImage(), {{"prompt", "reset the driver and stop"}, {"size", 1024}});
    CHECK(!r.ok && r.error == "Cancelled.");
    r = AiClient::runWithProgress(nullptr, "Describe a Change", kEdit, large, QImage(), {{"prompt", "a red square"}, {"size", 1024}});
    CHECK(r.ok && CrashLog::reports().size() == crashes);
    QSettings().remove("ai/carefulModels");
    // A size that doesn't fit on the card together with the model comes down until it does (11 GB free in the stand-in).
    r = AiClient::runWithProgress(nullptr, "Describe a Change", kEdit, large, QImage(), {{"prompt", "a red square"}, {"size", 1024}});
    CHECK(r.ok && r.image.width() > 1024); // on the processor everything fits
    AiClient::instance()->stop();
    qputenv("PEP_AI_TEST_CARD", "1");
    r = AiClient::runWithProgress(nullptr, "Describe a Change", kEdit, large, QImage(), {{"prompt", "a red square"}, {"size", 1024}});
    CHECK(r.ok && r.image.width() > 800 && r.image.width() < 1024);
    qunsetenv("PEP_AI_TEST_CARD");
    AiClient::instance()->stop();
    // Cancel works too when the helper hangs. Ending it ourselves is no crash: no report, no second try, and the next job runs.
    {
        const auto reports = CrashLog::reports().size();
        for (bool cancel : {true, false}) {
            QEventLoop loop;
            AiResult got;
            bool done = false;
            QElapsedTimer t;
            const int id = AiClient::instance()->run(kEdit, large, QImage(), {{"prompt", "hang"}, {"size", 512}}, [&](const AiResult& a) {
                got = a;
                done = true;
                loop.quit();
            });
            QTimer::singleShot(3000, &loop, [&] {
                t.start();
                cancel ? AiClient::instance()->cancel(id) : AiClient::instance()->stop();
            });
            QTimer::singleShot(30000, &loop, &QEventLoop::quit);
            loop.exec();
            CHECK(done && !got.ok && got.error == "Cancelled." && t.elapsed() < 15000);
            QTest::qWait(200);
        }
        CHECK(CrashLog::reports().size() == reports && QSettings().value("ai/carefulModels").toStringList().isEmpty());
        CrashLog::markCleanExit();
        r = AiClient::runWithProgress(nullptr, "Describe a Change", kEdit, large, QImage(), {{"prompt", "a red square"}, {"size", 512}});
        CHECK(r.ok);
    }
    // Describe a Change brings only what changed.
    AiMake::Wish w;
    w.prompt = "a red square";
    QString why;
    const AiEdit::Patch p = AiMake::describeChange(large.convertToFormat(QImage::Format_ARGB32_Premultiplied), w, AiMake::withProgress(nullptr, "Describe a Change"), &why);
    CHECK(!p.image.isNull() && p.rect.width() < 700 && p.rect.contains(550, 500));
    if (!p.image.isNull())
        CHECK(p.image.pixelColor(QPoint(550, 500) - p.rect.topLeft()).red() > 200);
    // Split into Layers: the stand-in cuts two rectangles out.
    {
        QImage photo = plain({700, 500}, QColor(90, 140, 200)); // with stripes, to see that the layers have the picture's own pixels
        QPainter q(&photo);
        for (int x = 0; x < 700; x += 4)
            q.fillRect(x, 0, 2, 500, QColor(200, 180, 90));
        q.end();
        AiMake::Split sp;
        why.clear();
        sp.separate = false;
        QList<LayerSplit::Piece> made = AiMake::splitLayers(photo, sp, AiMake::withProgress(nullptr, "Split into Layers"), nullptr, &why);
        CHECK(made.size() == 2 && why.isEmpty() && LayerSplit::difference(photo, made) < 2);
        sp.separate = true;
        made = AiMake::splitLayers(photo, sp, AiMake::withProgress(nullptr, "Split into Layers"), nullptr, &why);
        CHECK(made.size() == 3);
        sp.quick = true;
        sp.seed = 4242; // comes back empty: it tries once more by itself
        CHECK(AiMake::splitLayers(photo, sp, AiMake::withProgress(nullptr, "Split into Layers"), nullptr, &why).size() == 3);
        if (!why.isEmpty())
            QTextStream(stdout) << "split: " << why << "\n";
    }
    // Cancel in the middle, and the next job works.
    {
        AiClient* c = AiClient::instance();
        QEventLoop loop;
        AiResult ended;
        const int id = c->run(kEdit, img, QImage(), {{"prompt", "slowly"}}, [&](const AiResult& a) {
            ended = a;
            loop.quit();
        });
        const auto started = QObject::connect(c, &AiClient::progress, &loop, [c, id](int job, double v) {
            if (job == id && v > 0.3)
                c->cancel(id);
        });
        QTimer::singleShot(30000, &loop, &QEventLoop::quit);
        loop.exec();
        QObject::disconnect(started);
        CHECK(!ended.ok && ended.error == "Cancelled.");
        CHECK(AiClient::runWithProgress(nullptr, "Describe a Change", kEdit, img, QImage(), {{"prompt", "x"}}).ok);
    }
    // The engine isn't there: a sentence a person understands.
    AiClient::instance()->stop();
    const QByteArray engine = qgetenv("PEP_AI_SDCPP");
    qputenv("PEP_AI_SDCPP", "/nothing/here");
    r = AiClient::runWithProgress(nullptr, "Describe a Change", kEdit, img, QImage(), {{"prompt", "x"}});
    CHECK(!r.ok && r.error.contains("engine for this image model"));
    AiClient::instance()->stop();
    qputenv("PEP_AI_SDCPP", engine);
    forget();
}

// ---- with the real models
QImage cut(const QImage& pic, const QString& why0)
{
    QString why = why0;
    const QImage m = AiEdit::subjectMask(pic, nullptr, &why);
    QImage o = pic.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (m.isNull())
        return o;
    QImage a = m;
    a.reinterpretAsFormat(QImage::Format_Alpha8);
    QPainter p(&o);
    p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
    p.drawImage(0, 0, a);
    return o;
}

void real(const QString& dir)
{
    QTextStream out(stdout);
    QElapsedTimer t;
    t.start();
    const QStringList only = qEnvironmentVariable("PEP_AI_REAL_ONLY").split(',', Qt::SkipEmptyParts);
    auto wanted = [&only](const char* n) { return only.isEmpty() || only.contains(n); };
    auto lap = [&](const QString& n) { out << "real: " << n << " " << t.restart() << " ms\n"; out.flush(); };
    const QImage man(dir + "/man.png"), coffee(dir + "/coffee.png");
    if (wanted("neural")) {
        NeuralDialog dlg(man);
        dlg.show();
        AiMake::Neural s;
        s.blur = 60;
        s.smooth = 80;
        dlg.chooseForTest(0, s);
        CHECK(dlg.waitForTest());
        CHECK(dlg.faces().size() == 1);
        dlg.grab().save(dir + "/win_skin.png");
        dlg.previewForTest().save(dir + "/skin.png");
        lap("skin");
        s.faces[0] = QJsonObject{{"smile", -50}, {"eyes", 40}, {"gazeX", 40}};
        dlg.chooseForTest(1, s);
        CHECK(dlg.waitForTest());
        CHECK(dlg.previewForTest() != man.convertToFormat(QImage::Format_ARGB32_Premultiplied));
        dlg.grab().save(dir + "/win_face.png");
        lap("face");
        s.clearFaces = 80;
        dlg.chooseForTest(4, s);
        CHECK(dlg.waitForTest());
        lap("restore");
        dlg.reject();
    }
    if (wanted("style")) {
        NeuralDialog dlg(coffee);
        dlg.show();
        AiMake::Neural s;
        dlg.chooseForTest(3, s);
        CHECK(dlg.waitForTest());
        dlg.grab().save(dir + "/win_style.png");
        lap("style");
        dlg.accept();
        const QImage full = AiMake::neural(coffee, dlg.settings(), {}, AiMake::withProgress(nullptr, "Style"), nullptr);
        CHECK(full.size() == coffee.size());
        full.save(dir + "/style.png");
    }
    if (wanted("colorize")) {
        NeuralDialog dlg(coffee.convertToFormat(QImage::Format_Grayscale8).convertToFormat(QImage::Format_RGB32));
        dlg.show();
        dlg.chooseForTest(2, {});
        CHECK(dlg.waitForTest());
        dlg.grab().save(dir + "/win_colorize.png");
        lap("colorize");
        dlg.reject();
    }
    if (wanted("styles")) { // every built-in style on one sheet
        QImage sheet(4 * 384, 2 * 384, QImage::Format_RGB32);
        QPainter p(&sheet);
        int i = 0;
        for (const char* name : {"oil", "watercolor", "ink", "swirl", "mosaic", "pop", "pencil", "wave"}) {
            AiMake::Neural s;
            s.kind = AiMake::Neural::Style;
            s.look = QImage(QString(":/ai/styles/%1.jpg").arg(name));
            const QImage o = AiMake::neural(coffee, s, {}, AiMake::withProgress(nullptr, "Style"), nullptr);
            CHECK(!o.isNull());
            p.drawImage(QRect(i % 4 * 384, i / 4 * 384, 384, 384), o);
            ++i;
        }
        p.end();
        sheet.save(dir + "/styles.png");
        lap("styles");
    }
    if (wanted("harmonize")) {
        std::unique_ptr<Document> d(Document::createBlank(coffee.width(), coffee.height(), Qt::white, 72, "h"));
        add(d.get(), "Coffee", coffee.convertToFormat(QImage::Format_ARGB32_Premultiplied));
        QImage cat = cut(QImage(dir + "/cat.png"), {});
        for (int y = 0; y < cat.height(); ++y)
            for (int x = 0; x < cat.width(); ++x) {
                const QColor c = cat.pixelColor(x, y);
                cat.setPixelColor(x, y, QColor(int(c.red() * 0.7), int(c.green() * 0.95), std::min(255, int(c.blue() * 1.3)), c.alpha()));
            }
        LayerPtr l = add(d.get(), "Cat", cat.scaledToWidth(coffee.width() / 2, Qt::SmoothTransformation), {coffee.width() / 20, coffee.height() / 3});
        d->refresh();
        d->composite8().save(dir + "/harm_before.png");
        QString why;
        const AiEdit::Patch p = AiMake::harmonize(d.get(), l.get(), AiMake::withProgress(nullptr, "Harmonize"), &why);
        CHECK(!p.image.isNull());
        LayerPtr h = add(d.get(), "Harmonize", p.image, p.rect.topLeft());
        h->clipped = true;
        d->refresh();
        d->composite8().save(dir + "/harm_after.png");
        lap("harmonize");
    }
    if (wanted("rotate")) {
        const QImage toy(dir + "/toy.png");
        AiMake::Solid s = AiMake::cutSquare(cut(toy, {}));
        QString why;
        CHECK(AiMake::prepare(&s, AiMake::withProgress(nullptr, "3D"), &why));
        lap("3D shape " + why);
        RotateObjectDialog dlg(s, plain(toy.size(), QColor(235, 235, 235)));
        dlg.show();
        for (const int a : {0, 35, -50}) {
            dlg.setTurnForTest({double(a), a ? 10.0 : 0.0, 0});
            CHECK(dlg.waitForTest());
            dlg.grab().save(dir + QString("/win_rotate%1.png").arg(a));
            lap(QString("turn %1").arg(a));
        }
        dlg.reject();
    }
}

// The commands themselves in the app's window, with whatever models are installed (the tiny ones of
// tests/ai/make_test_models.py do). `answer` fills in each window that opens.
void inApp(const QString& shots)
{
    QTemporaryDir tmp;
    const QString file = tmp.path() + "/scene.png";
    const QImage coffee(shots.isEmpty() ? QString() : shots + "/coffee.png");
    (coffee.isNull() ? scene({320, 240}) : coffee).save(file);
    // What was typed in the AI windows isn't kept, and what earlier versions kept is deleted.
    const QStringList typed{"ai/lastPrompt", "ai/lastNegative", "ai/lastChange", "ai/lastGlass"};
    for (const QString& key : typed)
        QSettings().setValue(key, "a wooden bench");
    auto nothingKept = [&typed] {
        QSettings s;
        return std::none_of(typed.begin(), typed.end(), [&s](const QString& key) { return s.contains(key); });
    };
    MainWindow w;
    CHECK(nothingKept());
    w.resize(1500, 900);
    w.show();
    w.openFiles({file});
    CanvasView* v = w.findChild<CanvasView*>();
    CHECK(v);
    if (!v)
        return;
    Document* d = v->document();
    QStringList windows;
    std::function<void(QDialog*)> answer;
    QTimer watch;
    QObject::connect(&watch, &QTimer::timeout, &w, [&] {
        auto* dlg = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (!dlg || qobject_cast<QProgressDialog*>(dlg) || dlg->property("seen").toBool())
            return;
        dlg->setProperty("seen", true);
        windows << dlg->windowTitle();
        if (auto* box = qobject_cast<QMessageBox*>(dlg)) {
            QTextStream(stdout) << "message: " << box->text() << "\n";
            dlg->reject();
            return;
        }
        if (answer)
            answer(dlg);
        if (!shots.isEmpty())
            dlg->grab().save(shots + "/app_" + dlg->windowTitle().toLower().replace(' ', '_') + ".png");
        dlg->accept();
    });
    watch.start(30);
    auto run = [&w](const QString& name) {
        for (QAction* a : w.findChildren<QAction*>())
            if (a->text() == name) {
                CHECK(a->isEnabled() && a->isVisible());
                a->trigger();
                return;
            }
        QTextStream(stdout) << "no command " << name << "\n";
        ++failures;
    };
    const QStringList only = qEnvironmentVariable("PEP_AI_REAL_ONLY").split(',', Qt::SkipEmptyParts);
    auto wanted = [&only](const char* n) { return only.isEmpty() || only.contains(n); };
    QElapsedTimer t;
    t.start();
    auto lap = [&t](const char* n) { QTextStream(stdout) << "app: " << n << " " << t.restart() << " ms\n"; };

    if (wanted("app-change") && AiClient::hasTask(AiCatalog::kEdit)) {
        const int step = d->historyIndex(), n = d->layerCount();
        answer = [](QDialog* dlg) {
            auto* e = dlg->findChild<QPlainTextEdit*>();
            CHECK(e && e->toPlainText().isEmpty());
            if (e)
                e->setPlainText("Make the cup and saucer deep blue");
            for (QComboBox* q : dlg->findChildren<QComboBox*>())
                q->setCurrentIndex(0);
        };
        run("Describe a Change…");
        // The tiny model makes a blur of the picture: a change, so a layer.
        CHECK(windows.contains("Describe a Change") && d->historyIndex() == step + 1 && d->layerCount() == n + 1);
        CHECK(d->activeLayer()->name.startsWith("Change: "));
        if (!shots.isEmpty())
            d->composite8().save(shots + "/app_change.png");
        d->undo();
        CHECK(d->layerCount() == n);
        // The next time the box is empty again.
        CHECK(nothingKept());
        bool empty = false;
        answer = [&empty](QDialog* dlg) {
            auto* e = dlg->findChild<QPlainTextEdit*>();
            empty = e && e->toPlainText().isEmpty();
            if (e)
                e->setPlainText("Make the cup red");
        };
        run("Describe a Change…");
        CHECK(empty && nothingKept());
        d->undo();
        CHECK(d->layerCount() == n);
        lap("change");
    }
    // The other windows with text: empty every time, and nothing is kept.
    for (const QString& name : {QString("Generative Expand…"), QString("Remove Reflections…")}) {
        if (!wanted("app-change") || !AiClient::hasTask(name.startsWith("Gen") ? AiCatalog::kGenerate : AiCatalog::kEdit))
            continue;
        for (int i = 0; i < 2; ++i) {
            int boxes = 0, filled = 0;
            answer = [&](QDialog* dlg) {
                for (auto* e : dlg->findChildren<QLineEdit*>()) {
                    if (qobject_cast<QAbstractSpinBox*>(e->parentWidget()))
                        continue;
                    ++boxes;
                    filled += !e->text().isEmpty();
                    e->setText("the shop window");
                }
                for (QComboBox* q : dlg->findChildren<QComboBox*>())
                    q->setCurrentIndex(0);
            };
            const int step = d->historyIndex();
            run(name);
            CHECK(boxes == (name.startsWith("Gen") ? 2 : 1) && filled == 0 && nothingKept());
            while (d->historyIndex() > step)
                d->undo();
        }
        lap("empty boxes");
    }
    if (wanted("app-draw") && AiClient::hasTask(AiCatalog::kObject) && AiClient::hasTask(AiCatalog::kInpaint)) {
        const int step = d->historyIndex(), n = d->layerCount();
        const QSize size = d->size();
        answer = [size](QDialog* dlg) {
            auto* draw = qobject_cast<DrawChangeDialog*>(dlg);
            CHECK(draw && draw->marks().isEmpty() && draw->drawing().isEmpty());
            if (!draw)
                return;
            AiDraw::Mark cross;
            cross.kind = AiDraw::Mark::Remove;
            cross.line << QPointF(size.width() * 0.3, size.height() * 0.3) << QPointF(size.width() * 0.6, size.height() * 0.6);
            draw->addMark(cross);
        };
        run("Draw a Change…");
        CHECK(windows.contains("Draw a Change") && d->historyIndex() == step + 1 && d->layerCount() == n + 1 && d->activeLayer()->name == "Drawn Change");
        d->undo();
        CHECK(d->layerCount() == n);
        lap("draw");
    }
    if (wanted("app-reference") && AiClient::hasTask(AiCatalog::kEdit)) {
        const QImage own(shots.isEmpty() ? QString() : shots + "/reference.png");
        d->insertLayer(Layer::createPixelLayer("Pattern", own.isNull() ? plain({90, 70}, QColor(220, 60, 60)) : own.convertToFormat(QImage::Format_ARGB32_Premultiplied), {40, 50}));
        d->commit("Paste");
        const quint64 id = d->activeLayer()->id();
        const int step = d->historyIndex(), n = d->layerCount();
        answer = [](QDialog* dlg) {
            auto* box = dlg->findChild<QComboBox*>("reference");
            auto* hide = dlg->findChild<QCheckBox*>("hideReference");
            CHECK(box && hide && !hide->isVisible() && box->currentText() == "None" && box->itemText(1) == "Pattern");
            if (!box || !hide)
                return;
            box->setCurrentIndex(1);
            CHECK(hide->isVisible() && hide->isChecked());
            for (QComboBox* q : dlg->findChildren<QComboBox*>())
                if (q != box)
                    q->setCurrentIndex(0);
            dlg->findChild<QPlainTextEdit*>()->setPlainText(qEnvironmentVariable("PEP_AI_WISH", "Give the cup the pattern of the reference"));
            QCoreApplication::processEvents();
        };
        run("Describe a Change…");
        CHECK(d->historyIndex() == step + 1 && d->layerCount() == n + 1 && d->activeLayer()->name.startsWith("Change: "));
        Layer* ref = d->findLayer(id);
        CHECK(ref && !ref->visible && d->activeLayer()->parent == ref->parent && d->activeLayer()->indexInParent() == ref->indexInParent() + 1);
        if (!shots.isEmpty())
            d->composite8().save(shots + "/app_reference.png");
        d->undo(); // the reference is back as well
        CHECK(d->layerCount() == n && d->findLayer(id)->visible);
        if (shots.isEmpty()) { // a reference in a hidden group, chosen while it is the active layer
            LayerPtr group = Layer::createGroup("References");
            group->visible = false;
            d->root()->addChild(group);
            LayerPtr in = Layer::createPixelLayer("Pattern", plain({20, 20}, Qt::red));
            group->addChild(in);
            d->setActiveLayer(in.get());
            d->commit("Group");
            answer = [](QDialog* dlg) {
                auto* box = dlg->findChild<QComboBox*>("reference");
                CHECK(box && box->itemText(2).trimmed() == "Pattern");
                box->setCurrentIndex(2);
                CHECK(!dlg->findChild<QCheckBox*>("hideReference")->isVisible());
                dlg->findChild<QPlainTextEdit*>()->setPlainText("Give the cup the pattern of the reference");
            };
            run("Describe a Change…");
            CHECK(d->activeLayer()->name.startsWith("Change: ") && d->activeLayer()->parent == d->root());
            d->undo();
            d->undo();
        }
        // Several: two more layers on top, all three hidden afterwards, in one step.
        QList<quint64> ids;
        const QStringList files{"reference2.png", "reference3.png"};
        for (int i = 0; i < 2; ++i) {
            const QImage more(shots.isEmpty() ? QString() : shots + "/" + files[i]);
            d->insertLayer(Layer::createPixelLayer(QString("More %1").arg(i + 1), more.isNull() ? plain({40, 30}, i ? Qt::green : Qt::blue)
                                                                                                 : more.convertToFormat(QImage::Format_ARGB32_Premultiplied), {10, 10}));
            ids << d->activeLayer()->id();
        }
        ids << id;
        d->commit("Paste");
        const int several = d->historyIndex(), layers = d->layerCount();
        answer = [](QDialog* dlg) { // the list: None, More 2, More 1, Pattern, the picture
            auto* one = dlg->findChild<QComboBox*>("reference");
            auto* two = dlg->findChild<QComboBox*>("reference2");
            auto* three = dlg->findChild<QComboBox*>("reference3");
            auto* hide = dlg->findChild<QCheckBox*>("hideReference");
            CHECK(one && two && three && hide);
            if (!one || !two || !three || !hide)
                return;
            CHECK(one->isVisible() && !two->isVisible() && !three->isVisible());
            one->setCurrentIndex(1);
            CHECK(two->isVisible() && !three->isVisible() && !dlg->findChild<QLabel*>("referenceTip")->isVisible() && hide->text() == "Hide the reference layer");
            two->setCurrentIndex(1); // the same once more: doesn't count
            CHECK(two->currentIndex() == 0 && !three->isVisible());
            two->setCurrentIndex(2);
            three->setCurrentIndex(3);
            CHECK(three->isVisible() && hide->text() == "Hide the reference layers" && dlg->findChild<QLabel*>("referenceTip")->isVisible());
            one->setCurrentIndex(0); // the others move up
            CHECK(one->currentText() == "More 1" && two->currentText() == "Pattern" && three->currentIndex() == 0 && three->isVisible());
            one->setCurrentIndex(0);
            CHECK(one->currentText() == "Pattern" && two->isVisible() && !three->isVisible());
            two->setCurrentIndex(2);
            three->setCurrentIndex(1);
            for (QComboBox* q : dlg->findChildren<QComboBox*>())
                if (!q->objectName().startsWith("reference"))
                    q->setCurrentIndex(0);
            dlg->findChild<QPlainTextEdit*>()->setPlainText(qEnvironmentVariable("PEP_AI_WISH3", "Mix reference 1, reference 2 and reference 3"));
            QCoreApplication::processEvents();
        };
        run("Describe a Change…");
        CHECK(d->historyIndex() == several + 1 && d->layerCount() == layers + 1 && d->activeLayer()->name.startsWith("Change: "));
        CHECK(d->activeLayer()->visible && d->activeLayer()->parent == d->root());
        for (const quint64 i : ids)
            CHECK(d->findLayer(i) && !d->findLayer(i)->visible);
        if (!shots.isEmpty())
            d->composite8().save(shots + "/app_references.png");
        d->undo();
        for (const quint64 i : ids)
            CHECK(d->findLayer(i)->visible);
        d->undo();
        d->undo();
        lap("reference");
    }
    if (wanted("app-harmonize") && AiClient::hasTask(AiCatalog::kHarmonize)) {
        d->insertLayer(Layer::createPixelLayer("Layer 1", plain({90, 70}, QColor(60, 90, 220)), {40, 50}));
        d->commit("Paste");
        const int n = d->layerCount();
        run("Harmonize");
        CHECK(d->layerCount() == n + 1 && d->activeLayer()->clipped && d->activeLayer()->name == "Harmonize: Layer 1");
        CHECK(d->composite8().pixel(80, 80) != qRgb(60, 90, 220) && qAlpha(d->composite8().pixel(80, 80)) == 255);
        run("Harmonize"); // again: replaces the earlier one
        CHECK(d->layerCount() == n + 1 && d->activeLayer()->clipped);
        d->undo();
        d->undo();
        CHECK(d->layerCount() == n);
        lap("harmonize");
    }
    if (wanted("app-neural") && AiClient::hasTask(AiCatalog::kStyle)) {
        d->setActiveLayer(d->root()->children.front().get());
        const int n = d->layerCount();
        answer = [](QDialog* dlg) {
            if (auto* nd = qobject_cast<NeuralDialog*>(dlg)) {
                AiMake::Neural s;
                nd->chooseForTest(3, s);
                CHECK(nd->waitForTest());
            }
        };
        run("Neural Filters…");
        CHECK(d->layerCount() == n + 1 && d->activeLayer()->name == "Style Transfer" && d->activeLayer()->bounds() == QRect(QPoint(), d->size()));
        d->undo();
        lap("neural");
    }
    if (wanted("app-split") && AiClient::hasTask(AiCatalog::kLayers)) {
        const int step = d->historyIndex(), n = int(d->root()->children.size());
        const QImage was = d->composite8();
        answer = [&](QDialog* dlg) {
            auto* count = dlg->findChild<QSpinBox*>("splitCount");
            auto* about = dlg->findChild<QLineEdit*>("splitAbout");
            CHECK(count && about && dlg->findChild<QCheckBox*>("splitApart") && about->text().isEmpty());
            if (!count || !about)
                return;
            count->setValue(3);
            if (qEnvironmentVariableIsSet("PEP_AI_SHOTS"))
                dlg->grab().save(qEnvironmentVariable("PEP_AI_SHOTS") + "/split_window.png");
            about->setText("a test picture");
        };
        run("Split into Layers…");
        CHECK(windows.contains("Split into Layers") && d->historyIndex() == step + 1 && int(d->root()->children.size()) == n + 1);
        const Layer* g = d->root()->children.back().get();
        CHECK(g->isGroup && g->name == "Split Layers" && g->children.size() >= 2 && g->children.front()->name == "Background");
        const QImage now = d->composite8(); // looks as before
        double away = 0;
        for (int y = 0; y < now.height(); ++y)
            for (int x = 0; x < now.width(); ++x)
                away += std::abs(qGreen(now.pixel(x, y)) - qGreen(was.pixel(x, y)));
        CHECK(away / (now.width() * now.height()) < 3);
        d->undo();
        CHECK(int(d->root()->children.size()) == n);
        lap("split");
    }
    if (wanted("app-cleanup")) {
        const int step = d->historyIndex();
        d->addLayer();
        answer = {};
        run("Clean Up Layers…");
        CHECK(windows.contains("Clean Up Layers") && d->historyIndex() == step + 2);
        lap("cleanup");
    }
    if (wanted("app-rotate") && AiClient::hasTask(AiCatalog::kObject3d) && !shots.isEmpty()) {
        d->insertLayer(Layer::createPixelLayer("Locomotive", cut(QImage(shots + "/toy.png"), {}).scaledToWidth(300, Qt::SmoothTransformation), {20, 80}));
        d->commit("Paste");
        const int n = d->layerCount();
        const bool redraw = qEnvironmentVariableIsSet("PEP_AI_REDRAW");
        answer = [redraw](QDialog* dlg) {
            if (auto* r = qobject_cast<RotateObjectDialog*>(dlg)) {
                for (QCheckBox* c : r->findChildren<QCheckBox*>())
                    c->setChecked(redraw);
                r->setTurnForTest({40, 5, 0});
                CHECK(r->waitForTest());
            }
        };
        run("Rotate Object…");
        CHECK(d->layerCount() == n + 1 && d->activeLayer()->name == "Locomotive turned");
        d->composite8().save(shots + "/app_rotated.png");
        lap("rotate");
    }
    if (!shots.isEmpty()) {
        QCoreApplication::processEvents();
        w.grab().save(shots + "/app.png");
    }
    d->setModified(false);
    watch.stop();
}

} // namespace

// The graphics card's driver brings the helper down: the job is done again on the processor, and so are later ones.
static void crashRetry()
{
    QSettings().remove("ai/processorModels");
    const AiCatalog::Model* m = AiCatalog::bestModel(AiCatalog::kSubject, 9);
    CHECK(m);
    if (!m)
        return;
    AiClient::instance()->stop();
    qputenv("PEP_AI_TEST_CRASH", m->id.toUtf8());
    if (CrashLog::folder().isEmpty())
        CrashLog::install(); // the helper gets the folder from there
    const auto helperReports = [] { return CrashLog::reports().filter("/helper-").size(); };
    const auto before = helperReports();
    QImage img(100, 70, QImage::Format_RGBA8888);
    img.fill(Qt::white);
    for (int i = 0; i < 2; ++i) {
        const AiResult r = AiClient::runWithProgress(nullptr, "Select Subject", AiCatalog::kSubject, img);
        CHECK(r.ok && r.image.size() == img.size());
        CHECK(QSettings().value("ai/processorModels").toStringList() == QStringList(m->id));
    }
    qunsetenv("PEP_AI_TEST_CRASH");
    CHECK(helperReports() == before + 1);
    CrashLog::markCleanExit();
    AiClient::instance()->stop();
}

// The graphics card stops responding (Windows resets it after 2 seconds without an answer): a new helper goes on, small
// models on the processor, the big image model at smaller sizes, and the person never sees the driver's own words.
static void cardLost()
{
    auto forget = [] {
        for (const char* key : {"ai/processorModels", "ai/carefulModels"})
            QSettings().remove(key);
    };
    forget();
    QImage img(100, 70, QImage::Format_RGBA8888);
    img.fill(Qt::white);
    const AiCatalog::Model* small = AiCatalog::bestModel(AiCatalog::kSubject, 9);
    const AiCatalog::Model* big = nullptr;
    for (const AiCatalog::Model& m : AiCatalog::models())
        if (m.task == AiCatalog::kGenerate && m.spec.value("vramMB").toInt() > 2500 && AiCatalog::modelInstalled(m))
            big = &m;
    CHECK(small);
    if (small) {
        AiClient::instance()->stop();
        qputenv("PEP_AI_TEST_CARDLOST", small->id.toUtf8());
        // Two at once: the second waits behind the one that loses the card.
        int answers = 0;
        QEventLoop loop;
        for (int i = 0; i < 2; ++i)
            AiClient::instance()->run(AiCatalog::kSubject, img, QImage(), {}, [&](const AiResult& r) {
                CHECK(r.ok && r.image.size() == img.size());
                if (++answers == 2)
                    loop.quit();
            });
        QTimer::singleShot(60000, &loop, &QEventLoop::quit);
        loop.exec();
        CHECK(answers == 2);
    }
    if (big) {
        AiClient::instance()->stop();
        qputenv("PEP_AI_TEST_CARDLOST", big->id.toUtf8());
        QImage mask(img.size(), QImage::Format_Grayscale8);
        mask.fill(0);
        for (int y = 20; y < 50; ++y)
            memset(mask.scanLine(y) + 30, 255, 40);
        AiResult r = AiClient::runWithProgress(nullptr, "Generative Fill", AiCatalog::kGenerate, img, mask, {{"size", 256}}, big->id);
        CHECK(r.ok && !r.image.isNull());
        CHECK(QSettings().value("ai/carefulModels").toStringList() == QStringList({big->id, big->id}));
        AiClient::instance()->stop();
        qputenv("PEP_AI_TEST_CARDLOST_ALWAYS", "1");
        r = AiClient::runWithProgress(nullptr, "Generative Fill", AiCatalog::kGenerate, img, mask, {{"size", 256}}, big->id);
        CHECK(!r.ok && r.error.contains("stopped responding") && !r.error.contains("887A"));
        qunsetenv("PEP_AI_TEST_CARDLOST_ALWAYS");
    } else {
        QTextStream(stdout) << "card lost: no big image model installed, part skipped\n";
    }
    qunsetenv("PEP_AI_TEST_CARDLOST");
    forget();
    AiClient::instance()->stop();
}

// Another engine in Preferences counts from the next job on, without restarting the program.
static void engineChange()
{
    AiClient* c = AiClient::instance();
    const Prefs before = Preferences::get();
    const QByteArray forced = qgetenv("PEP_AI_ENGINE");
    qunsetenv("PEP_AI_ENGINE");
    auto choose = [](int engine) {
        Prefs p = Preferences::get();
        p.aiEngine = engine;
        Preferences::instance()->set(p);
    };
    QImage img(100, 70, QImage::Format_RGBA8888);
    img.fill(Qt::white);
    auto job = [&] {
        CHECK(AiClient::runWithProgress(nullptr, "Select Subject", AiCatalog::kSubject, img).ok);
        return c->workerPid();
    };
    c->stop();
    choose(0);
    const qint64 first = job();
    CHECK(first != 0 && job() == first); // nothing changed: the same helper
    choose(3);
    const qint64 second = job();
    CHECK(second != 0 && second != first && c->engineInUse() == "CPU");
    CHECK(job() == second);
    // Changed while a job runs: that job isn't lost, the one after it gets the new engine.
    int answers = 0;
    QEventLoop loop;
    auto count = [&](const AiResult& r) {
        CHECK(r.ok);
        if (++answers == 2)
            loop.quit();
    };
    c->run(AiCatalog::kSubject, img, QImage(), {}, count);
    choose(0);
    c->run(AiCatalog::kSubject, img, QImage(), {}, count);
    CHECK(c->workerPid() == second);
    QTimer::singleShot(60000, &loop, &QEventLoop::quit);
    loop.exec();
    CHECK(answers == 2);
    CHECK(job() != second);
    c->stop();
    Preferences::instance()->set(before);
    if (!forced.isEmpty())
        qputenv("PEP_AI_ENGINE", forced);
}

// Search by Content in Browse Photos, with a stand-in model that knows the words "red" and "blue".
static void photoSearch()
{
    QTemporaryDir dir;
    const QString in = dir.filePath("photos"), store = dir.filePath("store/photos.bin");
    QDir().mkpath(in + "/more");
    auto photo = [&](const QString& name, const QColor& c) { CHECK(plain({300, 200}, c).convertToFormat(QImage::Format_RGB32).save(in + "/" + name)); };
    for (int i = 1; i <= 10; ++i)
        photo(QString("a%1.png").arg(i), i % 5 ? QColor(20, 20, 240) : QColor(240, 20, 20));
    photo("pale.png", QColor(240, 90, 90));
    photo("red notes.png", QColor(20, 20, 240));
    photo("more/far.png", QColor(240, 20, 20));
    QFile broken(in + "/broken.png");
    CHECK(broken.open(QIODevice::WriteOnly) && broken.write("no picture") == 10);
    broken.close();
    PhotoSearch& s = PhotoSearch::get();
    s.setFile(store);
    QSettings().remove("browser/content");
    CHECK(PhotoSearch::available());
    PhotoBrowser b;
    b.showFolder(in);
    b.show();
    auto* list = b.findChild<QListView*>("photos");
    auto* box = b.findChild<QLineEdit*>("search");
    auto* sort = b.findChild<QComboBox*>("sort");
    CHECK(list && box && sort);
    if (!list || !box || !sort)
        return;
    auto wait = [](const std::function<bool()>& done) {
        for (int i = 0; i < 600 && !done(); ++i)
            QTest::qWait(25);
        return done();
    };
    auto shown = [&] {
        QStringList l;
        for (int i = 0; i < list->model()->rowCount(); ++i)
            l << list->model()->index(i, 0).data().toString();
        return l;
    };
    // (the list is refreshed once a second while photos are being looked at)
    CHECK(wait([&] { return s.known() == 12 && s.left() == 0; }) && s.problem().isEmpty());
    const int orders = sort->count();
    // The word in a name goes first, then the best matches; the order goes back afterwards.
    box->setText("Red");
    CHECK(wait([&] { return shown() == QStringList({"red notes.png", "a5.png", "a10.png", "pale.png"}); }));
    CHECK(sort->count() == orders + 1 && sort->currentText() == "Best match");
    box->setText("blue");
    CHECK(wait([&] { return shown().size() == 9 && !shown().contains("a5.png"); }));
    sort->setCurrentIndex(0); // another order for these: stays while searching
    emit sort->activated(0);
    CHECK(shown().first() == "a1.png" && sort->currentIndex() == 0);
    box->setText("zebra");
    CHECK(wait([&] { return s.isReady("zebra") && shown().isEmpty(); }));
    box->clear();
    CHECK(wait([&] { return shown().size() == 13; }) && sort->count() == orders);
    // Folders inside: only the new photo is looked at. A changed photo is looked at again.
    b.findChild<QCheckBox*>("deep")->setChecked(true);
    CHECK(wait([&] { return s.known() == 13 && s.left() == 0; }));
    box->setText("red");
    CHECK(wait([&] { return shown().contains("far.png"); }));
    // What is known comes back from the file, also when its last entry was cut off.
    const qint64 size = QFileInfo(store).size();
    CHECK(size == 64 + 13 * (20 + 6));
    QFile::resize(store, size - 5);
    s.setFile(store);
    s.prepare({});
    CHECK(s.known() == 12 && QFileInfo(store).size() == size - 26);
    // Switched off: names and notes only.
    QSettings().setValue("browser/content", false);
    b.hide();
    b.show();
    CHECK(wait([&] { return shown() == QStringList{"red notes.png"}; }) && sort->count() == orders);
    QSettings().remove("browser/content");
    AiClient::instance()->stop();
}

// The real model on a folder of real photos: PEP_SEARCH_PHOTOS=<folder> PEP_SEARCH_WORDS="dog on a beach|red car", pictures of
// the window go to PEP_AI_SHOTS=<folder>.
static void realPhotoSearch(const QString& folder)
{
    Theme::apply(*qApp);
    PhotoSearch& s = PhotoSearch::get();
    PhotoBrowser b;
    b.resize(1280, 800);
    QElapsedTimer t;
    t.start();
    b.showFolder(folder);
    b.show();
    auto* list = b.findChild<QListView*>("photos");
    auto* box = b.findChild<QLineEdit*>("search");
    for (int i = 0; i < 4000 && (list->model()->rowCount() == 0 || s.left() > 0) && s.problem().isEmpty(); ++i)
        QTest::qWait(25);
    QTextStream out(stdout);
    out << s.known() << " photos looked at in " << t.elapsed() / 1000.0 << " s " << s.problem() << "\n";
    if (!PhotoSearch::available()) { // how it looks before the model is there
        b.grab().save(qEnvironmentVariable("PEP_AI_SHOTS") + "/search-offer.png");
        return;
    }
    CHECK(s.known() > 0 && s.left() == 0);
    int n = 0;
    const QStringList words = qEnvironmentVariable("PEP_SEARCH_WORDS", "dog on a beach").split('|');
    for (const QString& w : words) {
        t.restart();
        box->setText(w);
        for (int i = 0; i < 400 && !s.isReady(w); ++i)
            QTest::qWait(10);
        const qint64 ms = t.elapsed();
        QTest::qWait(1200);
        QStringList first;
        for (int i = 0; i < std::min(8, list->model()->rowCount()); ++i)
            first << list->model()->index(i, 0).data().toString();
        out << w << ": " << list->model()->rowCount() << " photos in " << ms << " ms, " << first.join(" ") << "\n";
        if (qEnvironmentVariableIsSet("PEP_AI_SHOTS"))
            b.grab().save(QString("%1/search-%2.png").arg(qEnvironmentVariable("PEP_AI_SHOTS")).arg(++n));
    }
}

int runAiChecks()
{
    if (qEnvironmentVariableIsSet("PEP_SEARCH_PHOTOS")) {
        realPhotoSearch(qEnvironmentVariable("PEP_SEARCH_PHOTOS"));
        return failures;
    }
    change();
    reference();
    drawn();
    harmony();
    skin();
    neural();
    solid();
    cleanup();
    split();
    packs();
    if (qEnvironmentVariableIsSet("PEP_AI_FIND")) {
        typingReal(qEnvironmentVariable("PEP_AI_FIND"));
        return failures;
    }
    typing();
    if (qEnvironmentVariableIsSet("PEP_AI_TEST")) {
        photoSearch();
        typingWithHelper();
        engineChange();
        crashRetry();
        cardLost();
        if (qEnvironmentVariableIsSet("PEP_AI_SDCPP"))
            imageModels();
    }
    if (qEnvironmentVariableIsSet("PEP_AI_REAL"))
        real(qEnvironmentVariable("PEP_AI_REAL"));
    if (AiCatalog::runtimeInstalled())
        inApp(qEnvironmentVariable("PEP_AI_REAL"));
    QTextStream(stdout) << (failures ? "AI TOOL CHECKS FAILED\n" : "ai tools: ok\n");
    return failures;
}
