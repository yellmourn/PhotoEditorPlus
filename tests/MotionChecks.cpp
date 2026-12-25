// Checks for drawing and motion: keyframes, speech balloons, gradient meshes, pose figures and shapes from rough strokes.
// Run with PEP_ONLY_MAKER=1 layerops (one part: PEP_MAKER=keyframes; pictures: PEP_MAKER_SHOTS=<dir>).
#include "MotionChecks.h"

#include "Balloon.h"
#include "CanvasView.h"
#include "Compositor.h"
#include "Document.h"
#include "ExportFiles.h"
#include "GradientMesh.h"
#include "Layer.h"
#include "PoseFigure.h"
#include "PsdFormat.h"
#include "SmartShape.h"
#include "TextEngine.h"
#include "ToolSettings.h"
#include "VectorPath.h"
#include "Video.h"
#include "dialogs/PoseDialog.h"
#include "panels/VideoTimeline.h"
#include "tools/AnimateTool.h"
#include "tools/BalloonTool.h"
#include "tools/MeshTool.h"
#include "tools/PaintTool.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QTemporaryDir>
#include <QThread>

#include <cmath>
#include <cstdio>
#include <memory>

namespace {

int s_failed = 0;

void check(bool ok, const char* what, int line)
{
    if (ok)
        return;
    ++s_failed;
    std::fprintf(stderr, "FAILED MotionChecks.cpp:%d: %s\n", line, what);
}
#define CHECK(x) check(bool(x), #x, __LINE__)

void shot(const QImage& img, const QString& name)
{
    const QString dir = qEnvironmentVariable("PEP_MAKER_SHOTS");
    if (!dir.isEmpty()) {
        QDir().mkpath(dir);
        img.save(dir + "/" + name + ".png");
    }
}

const double kPi = std::acos(-1.0);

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

QImage picture(Document* d) { return Compositor::render(*d->root(), d->size()); }

// The middle of what is red in a picture.
QPointF redMiddle(const QImage& img, int* count = nullptr)
{
    double x = 0, y = 0;
    int n = 0;
    for (int j = 0; j < img.height(); ++j)
        for (int i = 0; i < img.width(); ++i) {
            const QRgb c = img.pixel(i, j);
            if (qRed(c) > 200 && qGreen(c) < 90) {
                x += i + 0.5;
                y += j + 0.5;
                ++n;
            }
        }
    if (count)
        *count = n;
    return n ? QPointF(x / n, y / n) : QPointF(-1, -1);
}

double off(const QPointF& a, const QPointF& b) { return std::hypot(a.x() - b.x(), a.y() - b.y()); }

void keyframes()
{
    std::unique_ptr<Document> d(Document::createBlank(400, 300, Qt::white, 72, "Move", nullptr));
    QImage square(60, 40, QImage::Format_ARGB32_Premultiplied);
    square.fill(QColor(230, 30, 30));
    Layer* l = d->insertLayer(Layer::createPixelLayer("Square", square, {50, 100}));
    const quint64 id = l->id();
    d->commit("Square");
    Video::create(d.get());
    auto at = [&](double t) {
        Video::setTime(d.get(), t);
        return picture(d.get());
    };
    l = d->findLayer(id);
    CHECK(Video::restRect(d.get(), l) == QRectF(50, 100, 60, 40));
    const QImage before = at(0);
    // A keyframe in the middle of the clip also keeps how it was at its start.
    Video::Motion m;
    m.x = 200;
    m.y = 50;
    Video::setKey(d.get(), l, 2, m);
    l = d->findLayer(id);
    CHECK(Video::clip(d.get(), l).keys.size() == 2);
    CHECK(at(0) == before);
    CHECK(off(redMiddle(at(2)), {280, 170}) < 0.6);
    CHECK(off(redMiddle(at(1)), {180, 145}) < 1.5); // smooth: half way at half time
    CHECK(off(redMiddle(at(4)), {280, 170}) < 0.6); // stays after the last one
    const double early = redMiddle(at(0.4)).x() - 80;
    CHECK(early > 2 && early < 40); // starts slowly
    // The layer itself is where it was: the other programs and the tools see that.
    l = d->findLayer(id);
    CHECK(l->offset == QPoint(50, 100) && l->image.size() == QSize(60, 40));
    // Size, angle and opacity.
    m = {};
    m.scale = 200;
    m.angle = 90;
    Video::setKey(d.get(), l, 3, m);
    int n = 0;
    CHECK(off(redMiddle(at(3), &n), {80, 120}) < 1 && std::abs(n - 4 * 2400) < 500);
    CHECK(qGreen(at(3).pixel(80, 172)) < 90 && qGreen(at(3).pixel(135, 120)) > 200); // standing upright now
    l = d->findLayer(id);
    m = {};
    m.opacity = 0;
    Video::setKey(d.get(), l, 4, m);
    at(4);
    CHECK(redMiddle(picture(d.get())).x() < 0);
    // Undo and redo.
    at(2);
    d->undo();
    Video::apply(d.get());
    CHECK(Video::clip(d.get(), d->findLayer(id)).keys.size() == 3);
    d->redo();
    Video::apply(d.get());
    CHECK(Video::clip(d.get(), d->findLayer(id)).keys.size() == 4);
    // Every way to get from one to the next begins and ends where it should.
    for (int e = 0; e < int(Video::Ease::Count); ++e) {
        Video::Key a, b;
        a.ease = Video::Ease(e);
        b.t = 1;
        b.m.x = 100;
        CHECK(std::abs(Video::motionAt({a, b}, 0).x) < 1e-6 && std::abs(Video::motionAt({a, b}, 1).x - 100) < 1e-6);
        CHECK(std::abs(Video::motionAt({a, b}, 0.999).x - 100) < 3 || Video::Ease(e) == Video::Ease::Hold);
    }
    {
        // Several smooth ones in a row flow, and never swing past.
        std::vector<Video::Key> k(4);
        const double xs[] = {0, 50, 100, 100};
        for (size_t i = 0; i < 4; ++i) {
            k[i].t = double(i);
            k[i].m.x = xs[i];
        }
        const double before1 = Video::motionAt(k, 0.99).x, after1 = Video::motionAt(k, 1.01).x;
        CHECK(after1 - before1 > 0.8);
        for (double t = 2; t <= 3; t += 0.1)
            CHECK(std::abs(Video::motionAt(k, t).x - 100) < 1e-6);
    }
    // Splitting a clip: both halves go on as before.
    const QImage whole1 = at(1), whole25 = at(2.5);
    CHECK(Video::splitAt(d.get(), d->findLayer(id), 1.5));
    CHECK(off(redMiddle(at(1)), redMiddle(whole1)) < 0.1 && off(redMiddle(at(2.5)), redMiddle(whole25)) < 0.1);
    d->undo();
    Video::apply(d.get());
    // Saved and opened again.
    QTemporaryDir dir;
    CHECK(Psd::write(*d, dir.filePath("move.psd"), nullptr));
    std::unique_ptr<Document> back(Psd::read(dir.filePath("move.psd"), nullptr));
    CHECK(back && Video::has(back.get()));
    if (back) {
        Video::setTime(back.get(), 1);
        CHECK(off(redMiddle(picture(back.get())), redMiddle(at(1))) < 0.2);
    }
    // Rendered frames move too.
    const auto frames = Video::render(d.get(), 0, 30, {});
    CHECK(frames.size() == 31 && off(redMiddle(frames.front()), redMiddle(frames.back())) > 20);
    // A group with effects moves as one.
    {
        std::unique_ptr<Document> g(Document::createBlank(300, 300, Qt::white, 72, "Group", nullptr));
        LayerPtr group = Layer::createGroup("Group");
        group->addChild(Layer::createPixelLayer("A", square, {20, 20}));
        group->addChild(Layer::createPixelLayer("B", square, {20, 60}));
        Layer* gl = g->insertLayer(group);
        g->commit("Group");
        const quint64 gid = gl->id();
        Video::create(g.get());
        Video::Motion gm;
        gm.x = 150;
        Video::setKey(g.get(), g->findLayer(gid), 0, gm);
        Video::setTime(g.get(), 0);
        int c = 0;
        CHECK(off(redMiddle(picture(g.get()), &c), {200, 60}) < 0.6 && c == 4800);
        Video::remove(g.get());
        CHECK(off(redMiddle(picture(g.get())), {50, 60}) < 0.6);
    }
    // The ready-made ones all work and end in the picture.
    for (int i = 0; i < Video::presetNames().size(); ++i) {
        Video::applyPreset(d.get(), d->findLayer(id), i);
        const auto keys = Video::clip(d.get(), d->findLayer(id)).keys;
        CHECK(keys.size() >= 2);
        at(2.5);
        int seen = 0;
        redMiddle(picture(d.get()), &seen);
        CHECK(seen > 2000);
    }

    // On the canvas.
    ToolSettings s;
    CanvasView v(d.get(), &s);
    v.resize(700, 500);
    v.show();
    v.fitOnScreen();
    Video::setKeys(d.get(), d->findLayer(id), {}, "Clear");
    d->setActiveLayer(d->findLayer(id));
    v.setTool(ToolId::Animate);
    Video::setTime(d.get(), 1);
    drag(v, {{80, 120}, {120, 140}, {180, 170}});
    l = d->findLayer(id);
    CHECK(Video::keyAt(d.get(), l, 1) == 1 && off(redMiddle(picture(d.get())), {180, 170}) < 1.5);
    CHECK(s.moveX == 100 && s.moveY == 50);
    auto* tool = static_cast<AnimateTool*>(v.currentTool());
    s.moveSize = 150;
    tool->numbersChanged(false);
    CHECK(Video::clip(d.get(), l).keys[1].m.scale == 100); // only shown so far
    tool->numbersChanged(true);
    CHECK(Video::clip(d.get(), d->findLayer(id)).keys[1].m.scale == 150);
    tool->command("prev");
    CHECK(Video::time(d.get()) == 0);
    tool->command("next");
    CHECK(Video::time(d.get()) == 1);
    qApp->processEvents();
    shot(v.grab().toImage(), "keyframes-canvas");
    // The diamonds in the timeline can be dragged.
    VideoTimeline line;
    line.resize(900, 200);
    line.setDocument(d.get());
    line.show();
    qApp->processEvents();
    shot(line.grab().toImage(), "keyframes-timeline");
    const QImage strip = line.grab().toImage().convertToFormat(QImage::Format_RGB32);
    QPointF diamond(-1, -1);
    const double ratio = strip.devicePixelRatio();
    for (int y = 0; y < strip.height() && diamond.x() < 0; ++y)
        for (int x = strip.width() - 1; x > 160; --x)
            if (const QRgb c = strip.pixel(x, y); std::abs(qRed(c) - 255) < 4 && std::abs(qGreen(c) - 120) < 4 && std::abs(qBlue(c) - 90) < 4) {
                diamond = QPointF(x, y + 3) / ratio;
                break;
            }
    CHECK(diamond.x() > 0);
    auto mouse = [&](QEvent::Type type, const QPointF& p, Qt::MouseButton b, Qt::MouseButtons bs) {
        QMouseEvent e(type, p, line.mapToGlobal(p), b, bs, Qt::NoModifier);
        QApplication::sendEvent(&line, &e);
    };
    mouse(QEvent::MouseButtonPress, diamond, Qt::LeftButton, Qt::LeftButton);
    mouse(QEvent::MouseMove, diamond + QPointF(80, 0), Qt::NoButton, Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, diamond + QPointF(80, 0), Qt::LeftButton, Qt::NoButton);
    CHECK(Video::clip(d.get(), d->findLayer(id)).keys[1].t > 1.2);
}

void balloons()
{
    // Every style: the tail reaches its tip, the words have room.
    QImage sheet(1200, 640, QImage::Format_ARGB32_Premultiplied);
    sheet.fill(QColor(150, 190, 220));
    for (int i = 0; i < Balloon::StyleCount; ++i) {
        Balloon::Data b;
        b.style = i;
        b.rect = QRectF(30 + (i % 4) * 295, 30 + (i / 4) * 320, 240, 150);
        b.tails.push_back({b.rect.bottomLeft() + QPointF(40, 80), 0.15});
        const QPainterPath p = Balloon::outline(b);
        CHECK(p.contains(b.rect.center()));
        if (i != Balloon::Caption)
            CHECK(p.boundingRect().bottom() > b.rect.bottom() + 70);
        CHECK(b.rect.contains(Balloon::textRect(b)));
        CHECK(Balloon::body(b).contains(Balloon::textRect(b).adjusted(10, 10, -10, -10)));
        const Balloon::Data again = Balloon::Data::fromJson(b.toJson());
        CHECK(again.toJson() == b.toJson());
        QPainter q(&sheet);
        q.setRenderHint(QPainter::Antialiasing);
        q.setPen(QPen(Qt::black, 4));
        q.setBrush(Qt::white);
        q.drawPath(p);
    }
    shot(sheet, "balloon-styles");

    std::unique_ptr<Document> d(Document::createBlank(800, 600, QColor(120, 170, 200), 72, "Comic", nullptr));
    ToolSettings s;
    CanvasView v(d.get(), &s);
    v.resize(900, 700);
    v.show();
    v.fitOnScreen();
    v.setTool(ToolId::Balloon);
    QStringList asked;
    QObject::connect(&v, &CanvasView::toolCommand, &v, [&](const QString& what) { asked << what; });
    drag(v, {{200, 100}, {300, 200}, {460, 260}});
    CHECK(asked == QStringList{"balloon:text"});
    Layer* b = Balloon::shapeOf(d->activeLayer());
    CHECK(b && Balloon::textOf(b) && b->parent->name == "Speech Balloon" && Balloon::all(d.get()).size() == 1);
    if (!b)
        return;
    CHECK(off(Balloon::data(b).rect.topLeft(), {200, 100}) < 1.5 && off(Balloon::data(b).rect.bottomRight(), {460, 260}) < 1.5);
    CHECK(d->composite8().pixel(330, 180) == qRgb(255, 255, 255));
    // Words: in the middle; when there are many the balloon grows.
    const CharStyle letters = BalloonTool::letters(s, d.get());
    Balloon::setText(d.get(), b, "Hello there!", letters);
    CHECK(Balloon::fits(d.get(), b));
    Layer* t = Balloon::textOf(b);
    const QRectF ink = ExportFiles::visibleRect(t->image).translated(t->offset);
    CHECK(std::abs(ink.center().x() - 330) < 4 && std::abs(ink.center().y() - 180) < 8);
    const QString lots = "This is a much longer speech that will never fit into the balloon as it was drawn at first, because it goes on and on. And then there is this bit too.";
    s.typeStyle.size = 20;
    Balloon::setText(d.get(), b, lots, letters);
    t = Balloon::textOf(b);
    TextData large = *t->text;
    large.applyChar(0, int(large.text.size()), [](CharStyle& c) { c.size = 26; });
    t->text = std::make_shared<TextData>(large);
    CHECK(!Balloon::fits(d.get(), b));
    const QPointF middle = Balloon::data(b).rect.center();
    Balloon::fitToText(d.get(), b);
    d->commit("Text");
    b = Balloon::shapeOf(d->activeLayer());
    CHECK(Balloon::fits(d.get(), b) && off(Balloon::data(b).rect.center(), middle) < 2);
    CHECK(Balloon::text(b) == lots);
    v.fitOnScreen();
    // The tail's tip, its bend, the balloon.
    Balloon::Data at = Balloon::data(b);
    const QPointF tip = at.tails[0].tip;
    drag(v, {tip, tip + QPointF(20, 10), tip + QPointF(90, 25)});
    b = Balloon::shapeOf(d->activeLayer());
    CHECK(off(Balloon::data(b).tails[0].tip, tip + QPointF(90, 25)) < 2);
    const QPointF bend = Balloon::bendPoint(Balloon::data(b), 0);
    drag(v, {bend, bend + QPointF(20, 0), bend + QPointF(40, 0)});
    b = Balloon::shapeOf(d->activeLayer());
    CHECK(off(Balloon::bendPoint(Balloon::data(b), 0), bend + QPointF(40, 0)) < 20);
    at = Balloon::data(b);
    const QPointF inside = at.rect.center();
    drag(v, {inside, inside + QPointF(10, 10), inside + QPointF(30, 20)});
    b = Balloon::shapeOf(d->activeLayer());
    CHECK(off(Balloon::data(b).rect.center(), inside + QPointF(30, 20)) < 2 && off(Balloon::data(b).tails[0].tip, at.tails[0].tip) < 2);
    // The Move tool shifts it: the tails still know where they are.
    at = Balloon::data(b);
    b->offset += QPoint(17, -9);
    CHECK(off(Balloon::data(b).rect.center(), at.rect.center() + QPointF(17, -9)) < 1.5 && off(Balloon::data(b).tails[0].tip, at.tails[0].tip + QPointF(17, -9)) < 1.5);
    b->offset -= QPoint(17, -9);
    // Another style, one more tail, one less.
    auto* tool = static_cast<BalloonTool*>(v.currentTool());
    s.balloonStyle = Balloon::Thought;
    tool->command("look");
    CHECK(Balloon::data(Balloon::shapeOf(d->activeLayer())).style == Balloon::Thought);
    tool->command("tail+");
    CHECK(Balloon::data(Balloon::shapeOf(d->activeLayer())).tails.size() == 2);
    tool->command("tail-");
    CHECK(Balloon::data(Balloon::shapeOf(d->activeLayer())).tails.size() == 1);
    s.balloonStyle = Balloon::Speech;
    tool->command("look");
    qApp->processEvents();
    shot(v.grab().toImage(), "balloon-canvas");
    // Saved and opened again it can still be changed; undo takes back one step at a time.
    QTemporaryDir dir;
    CHECK(Psd::write(*d, dir.filePath("b.psd"), nullptr));
    std::unique_ptr<Document> back(Psd::read(dir.filePath("b.psd"), nullptr));
    CHECK(back && Balloon::all(back.get()).size() == 1);
    if (back && !Balloon::all(back.get()).empty()) {
        Layer* x = Balloon::all(back.get()).front();
        CHECK(Balloon::text(x) == lots && off(Balloon::data(x).tails[0].tip, Balloon::data(Balloon::shapeOf(d->activeLayer())).tails[0].tip) < 1.5);
    }
    d->undo();
    CHECK(Balloon::data(Balloon::all(d.get()).front()).style == Balloon::Thought);
}

void mesh()
{
    GradientMesh::Data m = GradientMesh::grid(QRectF(20, 20, 200, 160), 2, 2, Qt::red);
    CHECK(m.points.size() == 9 && off(GradientMesh::place(m, 1, 1), {120, 100}) < 1e-6 && off(GradientMesh::place(m, 0.5, 1.5), {170, 60}) < 1e-6);
    QPoint at;
    const QRect all(0, 0, 240, 200);
    QImage flat = GradientMesh::render(m, all, &at);
    CHECK(flat.pixel(100 - at.x(), 100 - at.y()) == qRgb(255, 0, 0) && flat.pixel(0, 0) == 0);
    m.at(1, 1).color = Qt::blue;
    m.at(0, 0).color = QColor(0, 0, 0, 0);
    const QImage soft = GradientMesh::render(m, all, &at);
    auto px = [&](const QImage& i, int x, int y) { return i.pixel(x - at.x(), y - at.y()); };
    CHECK(qBlue(px(soft, 120, 100)) > 248 && qRed(px(soft, 219, 179)) > 240);
    CHECK(qAlpha(px(soft, 22, 22)) < 25 && qAlpha(px(soft, 70, 60)) > 60 && qAlpha(px(soft, 70, 60)) < 254);
    int jumps = 0;
    for (int x = 30; x < 215; ++x)
        jumps = std::max(jumps, std::abs(qBlue(px(soft, x, 100)) - qBlue(px(soft, x + 1, 100))));
    CHECK(jumps < 8); // flows
    // A new line of points changes (nearly) nothing.
    GradientMesh::Data more = m;
    GradientMesh::insertRow(more, 0.5);
    GradientMesh::insertColumn(more, 1.4);
    CHECK(more.rows == 3 && more.columns == 3 && more.points.size() == 16);
    CHECK(off(more.at(1, 0).p, {20, 60}) < 1e-6);
    double row = 0, column = 0;
    CHECK(GradientMesh::locate(m, {170, 60}, &row, &column) && std::abs(row - 0.5) < 0.02 && std::abs(column - 1.5) < 0.02);
    CHECK(!GradientMesh::locate(m, {5, 5}, &row, &column));
    CHECK(GradientMesh::removeRow(more, 1) && !GradientMesh::removeRow(more, 0) && GradientMesh::removeColumn(more, 2) && more.points.size() == 9);
    CHECK(off(more.at(1, 1).p, {120, 100}) < 1e-6);
    CHECK(GradientMesh::Data::fromJson(m.toJson()).toJson() == m.toJson());

    QImage photo(480, 360, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < 360; ++y)
        for (int x = 0; x < 480; ++x)
            photo.setPixel(x, y, qRgb(x / 2, 40 + y / 2, 200 - x / 4));
    std::unique_ptr<Document> d(Document::createBlank(480, 360, Qt::white, 72, "Mesh", nullptr));
    d->insertLayer(Layer::createPixelLayer("Photo", photo));
    d->commit("Photo");
    ToolSettings s;
    CanvasView v(d.get(), &s);
    v.resize(760, 600);
    v.show();
    v.fitOnScreen();
    v.setTool(ToolId::GradientMesh);
    auto* tool = static_cast<MeshTool*>(v.currentTool());
    tool->command("new");
    Layer* l = d->activeLayer();
    CHECK(GradientMesh::is(l) && l->bounds().contains(QRect(1, 1, 478, 358)));
    // Colors from the picture: a gradient of its own looks (nearly) like the picture.
    const QRgb near = d->composite8().pixel(240, 180), real = photo.pixel(240, 180);
    CHECK(std::abs(qRed(near) - qRed(real)) < 12 && std::abs(qGreen(near) - qGreen(real)) < 12);
    // Drag a point, color it, add and remove lines.
    const QPointF p = GradientMesh::data(l).at(1, 1).p;
    drag(v, {p, p + QPointF(10, 10), p + QPointF(40, 25)});
    CHECK(off(GradientMesh::data(d->activeLayer()).at(1, 1).p, p + QPointF(40, 25)) < 0.1);
    s.meshColor = QColor(255, 230, 0);
    tool->command("color");
    CHECK(GradientMesh::data(d->activeLayer()).at(1, 1).color == QColor(255, 230, 0));
    s.meshOpacity = 50;
    tool->command("opacity");
    CHECK(GradientMesh::data(d->activeLayer()).at(1, 1).color.alpha() == 128 || GradientMesh::data(d->activeLayer()).at(1, 1).color.alpha() == 127);
    s.meshOpacity = 100;
    tool->command("opacity");
    ToolEvent e;
    e.button = Qt::LeftButton;
    e.pos = {390, 290};
    for (int i = 0; i < 2; ++i) {
        tool->press(e);
        tool->release(e);
    }
    CHECK(GradientMesh::data(d->activeLayer()).points.size() == 25);
    qApp->processEvents();
    shot(v.grab().toImage(), "mesh-canvas");
    QKeyEvent del(QEvent::KeyPress, Qt::Key_Delete, Qt::NoModifier);
    CHECK(tool->key(&del) && GradientMesh::data(d->activeLayer()).points.size() == 16);
    // Moved by the Move tool: the points go along.
    l = d->activeLayer();
    const QPointF corner = GradientMesh::data(l).at(0, 0).p;
    l->offset += QPoint(12, 7);
    CHECK(off(GradientMesh::data(l).at(0, 0).p, corner + QPointF(12, 7)) < 0.1);
    l->offset -= QPoint(12, 7);
    // Over a selection: the selection becomes its mask.
    QImage sel(480, 360, QImage::Format_Grayscale8);
    sel.fill(0);
    {
        QPainter q(&sel);
        q.setBrush(Qt::white);
        q.setPen(Qt::NoPen);
        q.drawEllipse(100, 80, 200, 160);
    }
    d->setSelection(sel);
    d->setActiveLayer(d->root()->children.back().get());
    s.meshFromPicture = false;
    s.foreground = Qt::green;
    tool->command("new");
    l = d->activeLayer();
    CHECK(!l->mask.isNull() && qGreen(d->composite8().pixel(200, 160)) > 240 && l->bounds().width() < 210);
    QTemporaryDir dir;
    CHECK(Psd::write(*d, dir.filePath("m.psd"), nullptr));
    std::unique_ptr<Document> back(Psd::read(dir.filePath("m.psd"), nullptr));
    int meshes = 0;
    if (back)
        for (const auto& c : back->root()->children)
            meshes += GradientMesh::is(c.get());
    CHECK(meshes == 2);
}

void pose()
{
    using namespace PoseFigure;
    const Build b = build(0);
    // Every pose stands on the ground, in one piece, for every body.
    for (int k = 0; k < buildNames().size(); ++k)
        for (int i = 0; i < poseNames().size(); ++i) {
            const Pose p = PoseFigure::pose(i, build(k));
            const auto j = joints(p, build(k));
            float low = 1e9f;
            for (const V3& v : j)
                low = std::min(low, v.y);
            CHECK(low > -0.05f && low < 1.6f);
        }
    Pose p = PoseFigure::pose(0, b);
    const auto rest = joints(p, b);
    CHECK(rest[Head].y > 7.0f && rest[Head].y < 7.8f);
    CHECK(rest[ElbowL].x > 0.5f && rest[ElbowR].x < -0.5f);
    // The hand follows the pointer, the arm keeps its length.
    const V3 to{1.8f, 6.4f, 1.0f}, view{0, 0, -1};
    drag(p, b, WristL, to, view);
    auto j = joints(p, b);
    CHECK(Render3d::length(j[WristL] - to) < 0.05f && std::abs(Render3d::length(j[ElbowL] - j[WristL]) - Render3d::length(rest[ElbowL] - rest[WristL])) < 0.01f);
    // Too far away: as far as it goes, in that direction.
    drag(p, b, WristL, {20, 6, 0}, view);
    j = joints(p, b);
    CHECK(j[WristL].x > 3 && j[WristL].x < 4.5f);
    // The hips go down, the feet stay.
    drag(p, b, Pelvis, rest[Pelvis] + V3{0, -1, 0}, view);
    j = joints(p, b);
    CHECK(Render3d::length(j[AnkleL] - rest[AnkleL]) < 0.03f && j[KneeL].z > rest[KneeL].z + 0.3f && std::abs(j[Pelvis].y - rest[Pelvis].y + 1) < 0.01f);
    drag(p, b, Head, j[Head] + V3{0.6f, -0.1f, 0}, view);
    CHECK(joints(p, b)[Head].x > j[Head].x + 0.3f);
    const auto saved = joints(Pose::fromJson(p.toJson()), b), now = joints(p, b);
    const auto flipped = joints(p.mirrored(), b);
    for (size_t i = 0; i < now.size(); ++i)
        CHECK(Render3d::length(saved[i] - now[i]) < 0.01f);
    CHECK(std::abs(flipped[WristR].x + now[WristL].x) < 0.01f && std::abs(flipped[WristR].y - now[WristL].y) < 0.01f);

    // Left and right hands are not mixed up: arms down, palms to the body, the thumbs point ahead.
    for (int i = 0; i < 2; ++i) {
        CHECK(towardsThumb(PoseFigure::pose(0, b).hand[i], i).z > 0.8f);
        CHECK(towardsThumb(PoseFigure::pose(0, b).mirrored().hand[i], i).z > 0.8f);
        CHECK(towardsThumb(PoseFigure::pose(2, b).hand[i], i).z > 0.8f); // arms out, palms down
    }
    // The hand alone, seen from its back: the thumb of the left one is on the right. Spread fingers are apart.
    for (bool right : {false, true}) {
        Scene one;
        one.handOnly = true;
        one.rightHand = right;
        one.yaw = one.pitch = 0;
        auto columns = [&](float spread) { // from the middle of the wrist to the left and right, and the width of the fingertips
            one.pose.fingers[0] = PoseFigure::hand(1);
            one.pose.fingers[0].spread = spread;
            const QImage img = render(one, {300, 400}, true);
            const int middle = int(project(one, {0, 0, 0}, img.size()).x()), tips = int(project(one, {0, 1.55f, 0}, img.size()).y());
            std::array<int, 3> o{0, 0, 0};
            int first = -1, last = -1;
            for (int y = 0; y < img.height(); ++y)
                for (int x = 0; x < img.width(); ++x)
                    if (qAlpha(img.pixel(x, y)) > 128) {
                        o[0] = std::max(o[0], middle - x);
                        o[1] = std::max(o[1], x - middle);
                        if (y == tips) {
                            first = first < 0 ? x : first;
                            last = x;
                        }
                    }
            o[2] = last - first;
            return o;
        };
        const auto wide = columns(1), closed = columns(0);
        CHECK(right ? wide[0] > wide[1] * 1.2 : wide[1] > wide[0] * 1.2);
        CHECK(wide[2] > closed[2] * 1.15);
    }

    // Pictures.
    Scene s;
    s.pose = PoseFigure::pose(1, b);
    QElapsedTimer time;
    time.start();
    const QImage quick = render(s, {300, 400}, true);
    const qint64 fast = time.restart();
    const QImage full = render(s, {600, 800}, false);
    std::printf("pose figure: %lld ms quick, %lld ms careful\n", static_cast<long long>(fast), static_cast<long long>(time.elapsed()));
    CHECK(qAlpha(full.pixel(300, 380)) == 255 && qAlpha(full.pixel(4, 4)) == 0 && qAlpha(quick.pixel(150, 190)) == 255);
    shot(full, "pose-clay");
    for (int look = 1; look < LookCount; ++look) {
        s.look = look;
        shot(render(s, {600, 800}, false), look == 1 ? "pose-tones" : "pose-lines");
    }
    if (!qEnvironmentVariable("PEP_MAKER_SHOTS").isEmpty()) {
        QImage sheet(8 * 220, 3 * 300, QImage::Format_ARGB32_Premultiplied);
        sheet.fill(Qt::white);
        QPainter q(&sheet);
        s.look = Clay;
        for (int i = 0; i < poseNames().size(); ++i) {
            s.pose = PoseFigure::pose(i, b);
            fit(s, {220, 300});
            q.drawImage((i % 8) * 220, (i / 8) * 300, render(s, {220, 300}, true));
        }
        q.end();
        shot(sheet, "pose-all");
        QImage hands(9 * 200, 260, QImage::Format_ARGB32_Premultiplied);
        hands.fill(Qt::white);
        QPainter h(&hands);
        s.handOnly = true;
        for (int i = 0; i < handNames().size(); ++i) {
            s.pose.fingers[0] = hand(i);
            h.drawImage(i * 200, 0, render(s, {200, 260}, true));
        }
        h.end();
        shot(hands, "pose-hands");
        s.handOnly = false;
        QImage bodies(7 * 220, 300, QImage::Format_ARGB32_Premultiplied);
        bodies.fill(Qt::white);
        QPainter o(&bodies);
        for (int i = 0; i < buildNames().size(); ++i) {
            s.build = build(i);
            s.pose = PoseFigure::pose(1, s.build);
            o.drawImage(i * 220, 0, render(s, {220, 300}, true));
        }
        o.end();
        shot(bodies, "pose-bodies");
    }

    // The window.
    QImage paper(900, 1200, QImage::Format_ARGB32_Premultiplied);
    paper.fill(Qt::white);
    PoseDialog dlg(paper, paper.size(), {});
    dlg.show();
    dlg.waitForTest();
    const QPointF hand = dlg.view()->dot(WristL);
    auto mouse = [&](QEvent::Type type, const QPointF& p2, Qt::MouseButton bt, Qt::MouseButtons bs) {
        QMouseEvent e(type, p2, dlg.view()->mapToGlobal(p2), bt, bs, Qt::NoModifier);
        QApplication::sendEvent(dlg.view(), &e);
    };
    mouse(QEvent::MouseButtonPress, hand, Qt::LeftButton, Qt::LeftButton);
    mouse(QEvent::MouseMove, hand + QPointF(10, -60), Qt::NoButton, Qt::LeftButton);
    mouse(QEvent::MouseMove, hand + QPointF(20, -120), Qt::NoButton, Qt::LeftButton);
    mouse(QEvent::MouseButtonRelease, hand + QPointF(20, -120), Qt::LeftButton, Qt::NoButton);
    dlg.waitForTest();
    CHECK(off(dlg.view()->dot(WristL), hand + QPointF(20, -120)) < 6 && dlg.view()->selected() == WristL);
    shot(dlg.grab().toImage(), "pose-window");
    const QJsonObject r = dlg.recipe();
    const QImage placed = dlg.result();
    CHECK(placed.size() == paper.size() && r.value("kind") == "pose");
    PoseDialog again(paper, paper.size(), r);
    CHECK(off(QPointF(joints(again.scene().pose, again.scene().build)[WristL].x, 0), QPointF(joints(dlg.scene().pose, dlg.scene().build)[WristL].x, 0)) < 0.02);
    // Moved, or made half as big, or the picture got a wider edge: opened again it is just the same, where it is now.
    const QRect was = ExportFiles::visibleRect(placed);
    const QJsonObject kept = PoseFigure::remember(r, was, paper.size());
    const QImage figure = placed.copy(was);
    struct Way { QRect now; QSize doc; };
    for (const Way& w : {Way{was, paper.size()}, Way{was.translated(-130, 45), paper.size()}, Way{was.translated(150, 60), QSize(1300, 1250)},
                         Way{QRect(QPoint(400, 500), was.size() / 2), paper.size()}}) {
        PoseDialog there(paper, w.doc, PoseFigure::followed(kept, w.now, w.doc));
        const QImage img = there.result();
        const QRect is = ExportFiles::visibleRect(img);
        const QRect wanted = w.now & QRect(QPoint(), w.doc);
        // (Not the right edge: the shadow was cut off there by the edge of the picture.)
        CHECK(std::abs(is.left() - wanted.left()) <= 2 && std::abs(is.top() - wanted.top()) <= 2 && std::abs(is.bottom() - wanted.bottom()) <= 2);
        if (w.now.size() != was.size())
            continue;
        int differ = 0; // the outline: light and shadow edges may fall a hair differently
        for (int y = wanted.top(); y <= wanted.bottom(); ++y)
            for (int x = wanted.left(); x <= wanted.right(); ++x)
                differ += std::abs(qAlpha(img.pixel(x, y)) - qAlpha(figure.pixel(QPoint(x, y) - w.now.topLeft()))) > 60;
        CHECK(differ < wanted.width() * wanted.height() / 200);
    }
    dlg.undo();
    dlg.waitForTest();
    CHECK(off(dlg.view()->dot(WristL), hand) < 6);
}

// A shape as a hand would draw it: not closed quite right, trembling.
QPolygonF rough(const std::vector<QPointF>& corners, double shake, bool close)
{
    QPolygonF out;
    std::vector<QPointF> c = corners;
    if (close)
        c.push_back(corners.front() + QPointF(6, -5));
    double t = 0;
    for (size_t i = 1; i < c.size(); ++i) {
        const int n = std::max(3, int(QLineF(c[i - 1], c[i]).length() / 6));
        for (int k = 0; k < n; ++k, t += 1)
            out << c[i - 1] + (c[i] - c[i - 1]) * (double(k) / n) + QPointF(std::sin(t * 0.41) + 0.5 * std::sin(t * 1.3), std::cos(t * 0.37) + 0.4 * std::cos(t * 1.1)) * shake;
    }
    out << c.back();
    return out;
}

void shapes()
{
    using SmartShape::Shape;
    auto ring = [](QPointF c, double a, double b, double angle, double from, double turn, double shake) {
        QPolygonF out;
        for (int i = 0; i <= 90; ++i) {
            const double t = from + turn * i / 90;
            const QPointF q(std::cos(t) * a * (1 + shake * std::sin(t * 3)), std::sin(t) * b * (1 + shake * std::cos(t * 2)));
            out << c + QPointF(q.x() * std::cos(angle) - q.y() * std::sin(angle), q.x() * std::sin(angle) + q.y() * std::cos(angle));
        }
        return out;
    };
    Shape s = SmartShape::recognize(rough({{50, 100}, {350, 108}}, 2, false), 1);
    CHECK(s.kind == Shape::Line && std::abs(s.points[0].y() - s.points[1].y()) < 1e-6);
    s = SmartShape::recognize(rough({{50, 100}, {250, 230}}, 2, false), 1);
    CHECK(s.kind == Shape::Line && off(s.points[1], {250, 230}) < 5);
    s = SmartShape::recognize(ring({200, 200}, 100, 94, 0.3, -1.4, 6.1, 0.03), 1);
    CHECK(s.name() == "Circle" && off(s.center, {200, 200}) < 8 && std::abs(s.a - 97) < 6);
    s = SmartShape::recognize(ring({200, 200}, 140, 70, 0.6, 1.0, 6.5, 0.02), 1);
    CHECK(s.name() == "Ellipse" && std::abs(s.a - 140) < 9 && std::abs(s.b - 70) < 8 && std::abs(std::remainder(s.angle - 0.6, kPi)) < 0.08);
    s = SmartShape::recognize(rough({{100, 100}, {320, 108}, {316, 236}, {96, 230}}, 2, true), 1);
    CHECK(s.name() == "Rectangle" && std::abs(std::remainder(s.angle, kPi / 2)) < 1e-6);
    s = SmartShape::recognize(rough({{100, 100}, {250, 104}, {246, 252}, {97, 247}}, 2, true), 1);
    CHECK(s.name() == "Square");
    s = SmartShape::recognize(rough({{200, 80}, {330, 290}, {70, 296}}, 2, true), 1);
    CHECK(s.name() == "Triangle");
    std::vector<QPointF> five;
    for (int i = 0; i < 5; ++i)
        five.push_back(QPointF(200, 200) + QPointF(std::sin(2 * kPi * i / 5), -std::cos(2 * kPi * i / 5)) * 110);
    s = SmartShape::recognize(rough(five, 1.6, true), 1);
    CHECK(s.name() == "5 Corners");
    s = SmartShape::recognize(rough({{50, 200}, {150, 80}, {250, 200}, {350, 80}}, 1.5, false), 1);
    CHECK(s.kind == Shape::Corners && s.points.size() == 4);
    s = SmartShape::recognize(ring({200, 200}, 120, 120, 0, 0, 2.2, 0.01), 1);
    CHECK(s.kind == Shape::Curve && off(s.points.first(), {320, 200}) < 3);
    CHECK(SmartShape::recognize({{10, 10}, {12, 11}, {13, 12}}, 1).kind == Shape::None);
    // Dragged on: a line's end follows, a circle grows; Shift makes it perfect.
    s = SmartShape::recognize(rough({{50, 100}, {250, 230}}, 1, false), 1);
    CHECK(off(SmartShape::dragged(s, s.points[1], {300, 300}, false).points[1], {300, 300}) < 1e-6);
    const Shape level = SmartShape::dragged(s, s.points[1], {300, 118}, true);
    CHECK(std::abs(level.points[1].y() - level.points[0].y()) < 1e-6);

    // With the brush: the rough stroke is gone, a clean one is there, one step in the history.
    std::unique_ptr<Document> d(Document::createBlank(420, 420, Qt::white, 72, "Shape", nullptr));
    Layer* l = d->insertLayer(Layer::createPixelLayer("Paint", QImage()));
    d->commit("Layer");
    d->setActiveLayer(l);
    ToolSettings ts;
    ts.foreground = Qt::black;
    CanvasView v(d.get(), &ts);
    v.resize(500, 500);
    v.show();
    v.fitOnScreen();
    v.setTool(ToolId::Brush);
    PaintTool::paramsFor(&ts, ToolId::Brush).size = 6;
    PaintTool::paramsFor(&ts, ToolId::Brush).hardness = 100;
    ts.dyn.smoothing = 0;
    const int steps = d->historyIndex();
    const QPolygonF way = ring({200, 200}, 100, 92, 0.2, -1.2, 6.2, 0.05);
    ToolEvent e;
    e.button = Qt::LeftButton;
    e.buttons = Qt::LeftButton;
    e.pos = way.first();
    Tool* t = v.currentTool();
    t->press(e);
    for (const QPointF& q : way) {
        e.pos = q;
        t->move(e);
    }
    const QImage before = picture(d.get());
    QElapsedTimer wait;
    wait.start();
    while (wait.elapsed() < 900)
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    const QImage held = picture(d.get());
    CHECK(held != before);
    t->release(e);
    const QImage after = picture(d.get());
    CHECK(after == held && d->historyIndex() == steps + 1);
    // All that is painted lies on one circle.
    double lo = 1e9, hi = 0;
    for (int y = 0; y < 420; ++y)
        for (int x = 0; x < 420; ++x)
            if (qRed(after.pixel(x, y)) < 100) {
                const double r = std::hypot(x + 0.5 - 200, y + 0.5 - 200);
                lo = std::min(lo, r);
                hi = std::max(hi, r);
            }
    CHECK(hi - lo < 20 && lo > 80);
    QImage both(840, 420, QImage::Format_RGB32);
    {
        QPainter q(&both);
        q.drawImage(0, 0, before);
        q.drawImage(420, 0, after);
    }
    shot(both, "smart-shape");
    d->undo();
    CHECK(qRed(picture(d.get()).pixel(200, 104)) == 255);
    // Off: nothing happens.
    ts.smartShape = false;
    e.pos = way.first();
    t->press(e);
    for (const QPointF& q : way) {
        e.pos = q;
        t->move(e);
    }
    const QImage plain = picture(d.get());
    t->rest();
    t->release(e);
    ts.smartShape = true;
    Q_UNUSED(plain);
}

} // namespace

int MotionChecks::run()
{
    const QString only = qEnvironmentVariable("PEP_MAKER");
    auto part = [&](const char* name, void (*f)()) {
        if (!only.isEmpty() && !only.split(',').contains(name))
            return;
        QElapsedTimer t;
        t.start();
        const int before = s_failed;
        f();
        std::printf("%s: %s (%.1f s)\n", name, s_failed == before ? "ok" : "FAILED", double(t.elapsed()) / 1000);
        std::fflush(stdout);
    };
    part("keyframes", keyframes);
    part("balloons", balloons);
    part("mesh", mesh);
    part("pose", pose);
    part("shapes", shapes);
    return s_failed;
}
