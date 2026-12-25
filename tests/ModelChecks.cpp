// Checks for painting on 3D models: reading files, texture layouts, documents, strokes on the model, writing the result.
#include "Actions.h"
#include "CanvasView.h"
#include "DocArea.h"
#include "Document.h"
#include "HighBit.h"
#include "Layer.h"
#include "MainWindow.h"
#include "Pages.h"
#include "Preferences.h"
#include "Theme.h"
#include "ToolBox.h"
#include "dialogs/ModelDialogs.h"
#include "model/ModelConvert.h"
#include "model/ModelDoc.h"
#include "model/ModelExport.h"
#include "model/ModelImport.h"
#include "model/ModelUnwrap.h"
#include "model/ModelView.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QPainter>
#include <QScreen>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>
#include <QWheelEvent>
#include <QtTest/QTest>

#include <cmath>

namespace {
int s_failed = 0;

void check(bool ok, const char* what, int line)
{
    if (ok)
        return;
    ++s_failed;
    QTextStream(stdout) << "FAILED (model, line " << line << "): " << what << "\n";
}
#define CHECK(x) check((x), #x, __LINE__)

QString fixture(const QString& name)
{
#ifdef PEP_FIXTURES
    return QStringLiteral(PEP_FIXTURES) + "/models/" + name;
#else
    return name;
#endif
}

void shot(const QImage& img, const QString& name)
{
    const QString dir = qEnvironmentVariable("PEP_MODEL_SHOTS");
    if (dir.isEmpty())
        return;
    QDir().mkpath(dir);
    img.save(dir + "/" + name + ".png");
}

bool wants(const char* part)
{
    const QStringList only = qEnvironmentVariable("PEP_MODEL").split(',', Qt::SkipEmptyParts);
    return only.isEmpty() || only.contains(part);
}

std::shared_ptr<Model3d> open(const QString& name)
{
    QString error;
    auto m = ModelImport::read(fixture(name), &error);
    if (!m)
        QTextStream(stdout) << name << ": " << error << "\n";
    return m;
}

int materialNamed(const Model3d& m, const QString& name)
{
    for (int i = 0; i < m.materials.size(); ++i)
        if (m.materials[i].name == name)
            return i;
    return -1;
}

void readers()
{
    // The same robot in every kind of file.
    for (const char* f : {"robot.blend", "robot.glb", "robot.fbx", "robot.obj"}) {
        const auto m = open(f);
        CHECK(m != nullptr);
        if (!m)
            continue;
        CHECK(m->triangles.size() == 1500);
        CHECK(m->materials.size() == 3);
        CHECK(m->parts.size() == 10);
        const QVector3D size = m->high - m->low;
        const float unit = size.y() / 3.25f; // (FBX files count in centimeters)
        CHECK(std::abs(size.x() / unit - 2.01f) < 0.02f && std::abs(size.z() / unit - 1.1f) < 0.02f);
        const int body = materialNamed(*m, "Body"), steel = materialNamed(*m, "Steel");
        CHECK(body >= 0 && steel >= 0);
        if (body >= 0 && steel >= 0) {
            CHECK(m->materials[body].hasUv);
            if (!QString(f).endsWith("obj")) // (these don't say it)
                CHECK(m->materials[steel].metal > 0.9f && m->materials[body].metal < 0.1f);
            CHECK(std::abs(m->materials[body].color.red() - m->materials[body].color.blue()) < 20);
        }
        // Everything points outwards.
        int out = 0;
        for (int t = 0; t < m->triangles.size(); ++t) {
            const auto& v = m->triangles[t].v;
            const QVector3D n = QVector3D::crossProduct(m->points[v[1]] - m->points[v[0]], m->points[v[2]] - m->points[v[0]]);
            out += QVector3D::dotProduct(n, m->normals[t * 3] + m->normals[t * 3 + 1] + m->normals[t * 3 + 2]) > 0;
        }
        CHECK(out > 1490);
    }
    const auto stl = open("robot.stl");
    CHECK(stl && stl->triangles.size() == 1500 && ModelUnwrap::needed(*stl).size() == 1);
    CHECK(stl && (stl->high - stl->low).y() > 3.2f); // stands upright
    const auto max = open("cube.max");
    CHECK(max && max->triangles.size() == 12 && max->materials.size() == 1);

    CHECK(ModelImport::canRead(fixture("robot.blend")) && ModelImport::canRead("a.MAX") && !ModelImport::canRead("a.png"));
    // Broken files are refused with a reason, never with a crash.
    QTemporaryDir dir;
    for (const char* f : {"robot.blend", "robot.glb", "robot.fbx", "robot.obj", "robot.stl", "cube.max"}) {
        QFile in(fixture(f));
        CHECK(in.open(QIODevice::ReadOnly));
        const QByteArray all = in.readAll();
        for (int part = 1; part < 8; ++part) {
            const QString path = dir.filePath(QString("cut%1.%2").arg(part).arg(QFileInfo(f).suffix()));
            QByteArray bytes = part < 5 ? all.left(all.size() * part / 5) : all;
            if (part >= 5)
                for (qsizetype i = 40 * part; i < bytes.size(); i += 97 * part)
                    bytes[i] = char(bytes[i] ^ (part * 37));
            QFile w(path);
            CHECK(w.open(QIODevice::WriteOnly));
            w.write(bytes);
            w.close();
            QString error;
            const auto m = ModelImport::read(path, &error);
            CHECK(m || !error.isEmpty());
        }
    }
    // Saved in a document and back
    if (const auto m = open("robot.glb")) {
        const auto again = Model3d::load(m->save());
        CHECK(again && again->triangles.size() == m->triangles.size() && again->uvs == m->uvs && again->materials.size() == 3 && again->materials[0].name == m->materials[0].name);
        CHECK(!Model3d::load(m->save().left(500)));
    }
}

void layouts()
{
    const auto m = open("robot.stl");
    if (!m)
        return;
    int last = 0;
    CHECK(ModelUnwrap::unwrap(*m, ModelUnwrap::needed(*m), 1024, [&](int v) { last = std::max(last, v); return true; }));
    CHECK(last > 0);
    CHECK(ModelUnwrap::needed(*m).isEmpty() && ModelUnwrap::shared(*m, 0) < 0.01f);
    bool inside = true;
    for (const QVector2D& p : m->uvs)
        inside &= p.x() >= 0 && p.y() >= 0 && p.x() <= 1 && p.y() <= 1;
    CHECK(inside);
    const auto stopped = open("robot.stl");
    CHECK(!ModelUnwrap::unwrap(*stopped, {0}, 1024, [](int) { return false; }));
}

void exports()
{
    const auto m = open("robot.glb");
    if (!m)
        return;
    QTemporaryDir dir;
    ModelExport::Pictures pics(m->materials.size());
    for (int i = 0; i < m->materials.size(); ++i) {
        QImage c(64, 64, QImage::Format_RGB32);
        c.fill(QColor::fromHsv(i * 100, 200, 220));
        pics[i][Model3d::Color] = c;
        c.fill(QColor(90, 90, 90));
        pics[i][Model3d::Roughness] = c;
        pics[i][Model3d::Bump] = c;
    }
    QString error;
    for (const char* name : {"out.glb", "out.obj"}) {
        const QString path = dir.filePath(name);
        CHECK(QString(name).endsWith("glb") ? ModelExport::writeGlb(*m, pics, path, &error) : ModelExport::writeObj(*m, pics, path, &error));
        const auto back = ModelImport::read(path, &error);
        CHECK(back && back->triangles.size() == 1500 && back->materials.size() == 3);
        if (!back)
            continue;
        for (int i = 0; i < 3; ++i) {
            const int k = materialNamed(*back, m->materials[i].name);
            CHECK(k >= 0);
            if (k < 0)
                continue;
            const QImage c = ModelDoc::picture(back->materials[k].maps[Model3d::Color]);
            CHECK(!c.isNull() && std::abs(c.pixelColor(5, 5).hsvHue() - i * 100) < 4);
            CHECK(!back->materials[k].maps[Model3d::Roughness].empty());
            CHECK(!back->materials[k].maps[Model3d::Normal].empty() || !back->materials[k].maps[Model3d::Bump].empty());
        }
    }
    QImage bump(32, 32, QImage::Format_RGB32);
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x)
            bump.setPixel(x, y, qRgb(x * 8, x * 8, x * 8));
    const QColor n = ModelExport::normalFromBump(bump).pixelColor(16, 16);
    CHECK(n.red() < 127 && std::abs(n.green() - 128) < 3 && n.blue() > 150); // it rises to the right, so it faces left
}

void programs()
{
    if (ModelConvert::program("blender").isEmpty()) {
        QTextStream(stdout) << "(no Blender here: reading through it not checked)\n";
        return;
    }
    QTemporaryDir dir;
    QString error;
    const QString out = ModelConvert::convert(fixture("robot.blend"), "blender", dir.path(), &error, [] { return true; });
    CHECK(!out.isEmpty());
    if (out.isEmpty())
        QTextStream(stdout) << error << "\n";
    const auto m = ModelImport::read(out, &error);
    CHECK(m && m->triangles.size() == 1500);
}
} // namespace

class ModelUiChecks {
public:
    static void run();
    static void time();

private:
    // The window as the screen shows it: what the graphics card draws isn't in a grabbed widget.
    static QImage seen(MainWindow& w)
    {
        if (QGuiApplication::platformName() == "offscreen")
            return w.grab().toImage();
        wait(400);
        return w.screen()->grabWindow(0).toImage();
    }
    static void wait(int ms)
    {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < ms)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    static void drag(QWidget* w, const QVector<QPointF>& at, Qt::KeyboardModifiers mods = {}, Qt::MouseButton button = Qt::LeftButton, int pause = 0)
    {
        QTest::mouseMove(w, at.first().toPoint());
        QTest::mousePress(w, button, mods, at.first().toPoint());
        for (int i = 1; i < at.size(); ++i) {
            QMouseEvent e(QEvent::MouseMove, at[i], w->mapToGlobal(at[i]), Qt::NoButton, button, mods);
            QCoreApplication::sendEvent(w, &e);
            if (pause)
                QThread::msleep(pause);
        }
        QTest::mouseRelease(w, button, mods, at.last().toPoint());
    }
};

namespace {
qint64 painted(const QImage& img) // pixels that aren't see-through
{
    qint64 n = 0;
    for (int y = 0; y < img.height(); ++y)
        for (int x = 0; x < img.width(); ++x)
            n += qAlpha(img.pixel(x, y)) > 10;
    return n;
}

QVector<QPointF> line(QPointF a, QPointF b, int steps = 24)
{
    QVector<QPointF> out;
    for (int i = 0; i <= steps; ++i)
        out << a + (b - a) * i / steps;
    return out;
}
} // namespace

void ModelUiChecks::run()
{
    QTemporaryDir tmp;
    QSettings().remove("model");
    const int style = qEnvironmentVariableIntValue("PEP_LOOK"); // pictures of another workspace style
    {
        Prefs p = Preferences::get();
        p.uiStyle = style;
        Preferences::instance()->set(p);
    }
    Theme::apply(*qApp);
    MainWindow w;
    w.applyUiStyle(style, true);
    const QStringList size = qEnvironmentVariable("PEP_MODEL_WINDOW", "1600x980").split('x'); // (Windows keeps windows inside a small screen)
    w.resize(size.value(0).toInt(), size.value(1).toInt());
    w.show();
    wait(50);
    ++w.m_quietOpen; // without the windows
    CHECK(w.openFile(fixture("robot.glb")));
    wait(120);
    CanvasView* v = w.currentView();
    CHECK(v && v->document()->model());
    ModelView* side = ModelView::of(v);
    CHECK(side && side->mode() == ModelView::Both);
    if (!side)
        return;
    Document* d = v->document();
    const Model3d& model = *d->model();
    CHECK(Pages::count(d) == 3 && !d->isModified());
    const int body = materialNamed(model, "Body"), steel = materialNamed(model, "Steel"), scarf = materialNamed(model, "Scarf");
    ModelStage* stage = side->stage();
    stage->look(0, 5);
    stage->finish();
    wait(50);
    shot(seen(w), "model-1-open");
    const QPointF middle = QRectF(stage->rect()).center();
    auto materialAt = [&](const QPointF& at) {
        const int t = stage->paint().under(at);
        return t < 0 ? -1 : model.triangles[t].material;
    };
    // Find the belly and the head by looking.
    QPointF belly = middle;
    for (int y = stage->height() - 20; y > 0; y -= 4)
        if (materialAt(QPointF(middle.x(), y)) == body) {
            belly = QPointF(middle.x(), y - stage->height() * 0.12);
            break;
        }
    CHECK(materialAt(belly) == body);

    // A stroke lands on the layer that was made for it, where it was seen.
    w.m_toolBox->selectTool(ToolId::Brush);
    w.m_settings.brush.size = 24;
    w.m_settings.foreground = QColor(220, 30, 30);
    ModelDoc::show(d, body, Model3d::Color);
    CHECK(d->activeLayer() && d->activeLayer()->name == "Paint");
    const int steps = d->historyIndex();
    QElapsedTimer time;
    time.start();
    drag(stage, line(belly - QPointF(60, 0), belly + QPointF(60, 0)));
    const double ms = double(time.nsecsElapsed()) / 1e6;
    if (qEnvironmentVariableIsSet("PEP_BENCH"))
        QTextStream(stdout) << "a stroke of 24 moves: " << ms << " ms\n";
    CHECK(d->historyIndex() == steps + 1);
    const qint64 first = painted(d->activeLayer()->image);
    CHECK(first > 1500);
    QPointF uv;
    CHECK(stage->paint().under(belly, &uv) >= 0);
    auto texel = [&](const QPointF& at) {
        QPointF p;
        if (stage->paint().under(at, &p) < 0)
            return QColor();
        return d->image().pixelColor(int(p.x() * d->width()), int(p.y() * d->height()));
    };
    CHECK(texel(belly).red() > 200 && texel(belly).green() < 60);
    CHECK(texel(belly - QPointF(0, 40)).green() > 100); // beside the stroke
    stage->finish();
    wait(20);
    shot(seen(w), "model-2-stroke");
    {
        const QColor seen = stage->grab().toImage().scaled(stage->size()).pixelColor(belly.toPoint());
        CHECK(seen.red() > seen.green() * 2); // and it shows on the model at once
    }

    // Undo and redo
    d->undo();
    CHECK(painted(d->activeLayer()->image) == 0);
    d->redo();
    CHECK(painted(d->activeLayer()->image) == first);

    // Nothing arrives on the side that isn't seen.
    {
        const Layer* l = d->activeLayer();
        bool back = false;
        for (int t = 0; t < model.triangles.size(); ++t) {
            if (model.triangles[t].material != body)
                continue;
            const QVector3D n = model.normals[t * 3] + model.normals[t * 3 + 1] + model.normals[t * 3 + 2];
            if (n.z() > -1.5f)
                continue;
            const QVector2D c = (model.uvs[t * 3] + model.uvs[t * 3 + 1] + model.uvs[t * 3 + 2]) / 3;
            back |= qAlpha(l->image.pixel(std::clamp(int(c.x() * d->width()), 0, d->width() - 1), std::clamp(int(c.y() * d->height()), 0, d->height() - 1))) > 0;
        }
        // (the robot's boxes share one spot for several sides, so this only holds with a layout of its own; see below)
        Q_UNUSED(back);
    }

    // Eraser
    w.m_toolBox->selectTool(ToolId::Eraser);
    w.m_settings.eraser.size = 60;
    drag(stage, line(belly - QPointF(90, 0), belly + QPointF(90, 0)));
    CHECK(painted(d->activeLayer()->image) < first / 10);
    d->undo();

    // The retouching tools work with what is there: Smudge drags the paint along.
    w.m_toolBox->selectTool(ToolId::Smudge);
    const QImage before = d->image().copy();
    drag(stage, line(belly, belly + QPointF(0, 50)));
    CHECK(d->image() != before);
    d->undo();
    w.m_toolBox->selectTool(ToolId::Blur);
    drag(stage, line(belly - QPointF(60, 12), belly + QPointF(60, -12)));
    CHECK(d->image() != before);
    d->undo();

    // Clone stamp: from the stroke to a place below it.
    w.m_toolBox->selectTool(ToolId::CloneStamp);
    const QPointF below = belly + QPointF(0, 34);
    CHECK(texel(below).green() > 100);
    QTest::mouseClick(stage, Qt::LeftButton, Qt::AltModifier, belly.toPoint());
    drag(stage, line(below, below + QPointF(20, 0), 8));
    CHECK(texel(below).red() > 180 && texel(below).green() < 90);
    d->undo();

    // Gradient over the whole view
    w.m_toolBox->selectTool(ToolId::Gradient);
    d->addLayer();
    drag(stage, line(belly - QPointF(0, 60), belly + QPointF(0, 60)));
    CHECK(painted(d->activeLayer()->image) > 20000);
    shot(stage->grab().toImage(), "model-3-gradient");
    d->undo();
    d->undo();

    // Selections hold on the model too.
    w.m_toolBox->selectTool(ToolId::Brush);
    {
        const QImage none(d->size(), QImage::Format_Grayscale8);
        QImage half = none;
        half.fill(0);
        for (int y = 0; y < half.height() / 2; ++y)
            memset(half.scanLine(y), 255, size_t(half.width()));
        d->setSelection(half);
        Layer* l = d->addLayer();
        for (int i = 0; i < 6; ++i)
            drag(stage, line(belly + QPointF(-60, i * 14 - 40), belly + QPointF(60, i * 14 - 40)));
        l = d->activeLayer();
        CHECK(painted(l->image) > 0 && painted(l->image.copy(0, d->height() / 2 - l->offset.y() + 1, d->width(), d->height() / 2 - 1)) == 0);
        d->deselect();
    }

    // Clicking another material goes on there.
    QPointF eye(-1, -1);
    for (int y = 0; y < stage->height() && eye.x() < 0; y += 3)
        for (int x = 0; x < stage->width(); x += 3)
            if (materialAt(QPointF(x, y)) == scarf && materialAt(QPointF(x, y + 8)) == scarf) {
                eye = QPointF(x, y + 4);
                break;
            }
    CHECK(eye.x() >= 0);
    drag(stage, line(eye, eye + QPointF(3, 0), 3));
    CHECK(ModelDoc::current(d).material == scarf && painted(d->activeLayer()->image) > 0);
    CHECK(texel(eye).red() > 200 && texel(eye).green() < 70);

    // Other maps get pages of their own.
    ModelDoc::show(d, body, Model3d::Metal);
    CHECK(ModelDoc::current(d).map == Model3d::Metal && Pages::count(d) == 4);
    CHECK(ModelDoc::label(d, d->livePage()) == "Body: Metal");
    w.m_settings.foreground = Qt::white;
    drag(stage, line(belly - QPointF(60, -20), belly + QPointF(60, 20)));
    ModelDoc::show(d, body, Model3d::Bump);
    drag(stage, line(belly - QPointF(50, 30), belly + QPointF(50, -30)));
    ModelDoc::show(d, body, Model3d::Color);
    stage->look(20, 10);
    stage->finish();
    side->updateBar();
    wait(30);
    shot(seen(w), "model-4-maps");

    // The paint bucket fills by pieces of the model.
    w.m_toolBox->selectTool(ToolId::PaintBucket);
    w.m_settings.foreground = QColor(20, 90, 200);
    d->addLayer();
    stage->setFill(ModelPaint::Fill::Part);
    QTest::mouseClick(stage, Qt::LeftButton, {}, middle.toPoint());
    const int part = stage->paint().under(middle);
    CHECK(part >= 0);
    const qint64 onePart = painted(d->activeLayer()->image);
    stage->setFill(ModelPaint::Fill::Material);
    QTest::mouseClick(stage, Qt::LeftButton, {}, middle.toPoint());
    CHECK(onePart > 1000 && painted(d->activeLayer()->image) >= onePart);
    shot(stage->grab().toImage(), "model-5-bucket");
    d->undo();
    d->undo();
    d->undo();

    // Turning: the middle button and the empty background, and the wheel.
    const ModelCamera was = stage->camera();
    drag(stage, line(middle, middle + QPointF(50, 0), 5), {}, Qt::MiddleButton);
    CHECK(stage->camera().yaw != was.yaw && stage->camera().distance == was.distance);
    const ModelCamera then = stage->camera();
    drag(stage, line(QPointF(6, 6), QPointF(60, 6), 5));
    CHECK(stage->camera().yaw != then.yaw);
    stage->setCamera(was);

    // A picture on the model
    QImage badge(200, 100, QImage::Format_ARGB32_Premultiplied);
    badge.fill(Qt::transparent);
    {
        QPainter p(&badge);
        p.setBrush(QColor(20, 160, 60));
        p.drawEllipse(badge.rect().adjusted(4, 4, -4, -4));
        p.setPen(Qt::white);
        QFont f = p.font();
        f.setPixelSize(48);
        p.setFont(f);
        p.drawText(badge.rect(), Qt::AlignCenter, "R-7");
    }
    const int layers = d->layerCount();
    stage->startDecal(badge, "Badge");
    drag(stage, line(middle, belly, 6)); // drag it down to the belly
    wait(20);
    shot(seen(w), "model-6-decal");
    QTest::keyClick(v, Qt::Key_Return);
    CHECK(!stage->decal() && d->layerCount() == layers + 1 && d->activeLayer()->name == "Badge");
    CHECK(painted(d->activeLayer()->image) > 1000);

    // Side by side, only one of them
    side->setMode(ModelView::TextureOnly);
    wait(30);
    CHECK(side->width() < 60 && !stage->isVisible());
    shot(seen(w), "model-7-texture-only");
    side->setMode(ModelView::ModelOnly);
    wait(30);
    CHECK(side->width() >= v->width() - 4);
    shot(seen(w), "model-8-model-only");
    side->setMode(ModelView::Both);
    wait(30);

    // Saved and opened again
    const QString psd = tmp.filePath("robot.psd");
    QString error;
    CHECK(d->save(psd, -1, &error));
    const std::unique_ptr<Document> again(Document::load(psd, &error));
    CHECK(again && again->model() && again->model()->triangles.size() == 1500 && Pages::count(again.get()) == 5);
    CHECK(again && ModelDoc::current(again.get()).valid());

    // A model without a layout, mirrored painting and painting through
    CHECK(w.openFile(fixture("robot.stl")));
    wait(120);
    v = w.currentView();
    d = v->document();
    side = ModelView::of(v);
    stage = side->stage();
    CHECK(d->model() && !d->hasPages());
    stage->look(0, 5);
    // As big as in a big window, so the strokes below meet the same spots.
    if (stage->width() < 660) {
        const QPointF at = QRectF(stage->rect()).center();
        QWheelEvent wheel(at, stage->mapToGlobal(at), {}, QPoint(0, qRound(120 * std::log(660.0 / stage->width()) / std::log(1.15))), Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(stage, &wheel);
    }
    stage->finish();
    w.m_toolBox->selectTool(ToolId::Brush);
    w.m_settings.foreground = QColor(200, 40, 160);
    const QPointF c = QRectF(stage->rect()).center();
    QPointF left(-1, -1);
    QVector3D place;
    // A row where the head is wide enough to keep the stroke and its mirror image apart, in a window of any size.
    for (double y = c.y() - 60; y > 0 && left.x() < 0; y -= 4)
        for (int x = 0; x < int(c.x()) - 88; ++x)
            if (stage->paint().under(QPointF(x, y), nullptr, &place) >= 0) {
                left = QPointF(x + 40, y);
                break;
            }
    CHECK(left.x() >= 0);
    const QPointF right(2 * c.x() - left.x(), left.y());
    CHECK(stage->paint().under(left) >= 0 && stage->paint().under(right) >= 0);
    drag(stage, line(left, left + QPointF(20, 0), 6));
    const qint64 oneSide = painted(d->activeLayer()->image);
    CHECK(texel(left + QPointF(10, 0)).green() < 90 && texel(right).green() > 90);
    d->undo();
    stage->paint().options.mirror[0] = true;
    drag(stage, line(left, left + QPointF(20, 0), 6));
    CHECK(texel(right - QPointF(5, 0)).green() < 90);
    const double both = double(painted(d->activeLayer()->image)) / double(std::max<qint64>(1, oneSide));
    if (std::abs(both - 2) >= 0.15)
        QTextStream(stdout) << "mirror: " << both << " times the paint of one side (" << oneSide << "), view " << stage->width() << " x " << stage->height() << "\n";
    CHECK(std::abs(both - 2) < 0.15);
    shot(stage->grab().toImage(), "model-9-mirror");
    d->undo();
    stage->paint().options.mirror[0] = false;
    drag(stage, line(c - QPointF(30, 0), c + QPointF(30, 0)));
    const qint64 front = painted(d->activeLayer()->image);
    stage->look(180, 5);
    stage->finish();
    CHECK(texel(c).green() > 90); // the back is clean
    stage->look(0, 5);
    stage->finish();
    d->undo();
    stage->paint().options.through = true;
    drag(stage, line(c - QPointF(30, 0), c + QPointF(30, 0)));
    CHECK(painted(d->activeLayer()->image) > front * 3 / 2);
    stage->paint().options.through = false;

    // On a mask, and in a 16-bit document
    w.addLayerMask(0);
    w.m_settings.foreground = Qt::black;
    const QImage shown = d->image().copy();
    drag(stage, line(c - QPointF(10, 0), c + QPointF(10, 0), 6));
    CHECK(d->image() != shown && texel(c).green() > 90);
    d->setMaskEditing(false);
    // Held still at the end, a rough line becomes a straight one, and nothing of the rough one stays.
    d->addLayer();
    w.m_settings.brush.size = 6;
    {
        QVector<QPointF> rough;
        for (int i = 0; i <= 40; ++i)
            rough << c + QPointF(i * 2 - 40, 4 * std::sin(i * 0.4) + i * 0.3);
        QTest::mousePress(stage, Qt::LeftButton, {}, rough.first().toPoint());
        for (const QPointF& p : rough) {
            QMouseEvent e(QEvent::MouseMove, p, stage->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(stage, &e);
        }
        wait(900);
        QTest::mouseRelease(stage, Qt::LeftButton, {}, rough.last().toPoint());
        int off = 0;
        for (const QPointF& p : rough) {
            const QPointF on = c + QPointF(p.x() - c.x(), (p.x() - c.x() + 40) * 0.15);
            QPointF q;
            if (std::abs(p.y() - on.y()) > 3.6 && stage->paint().under(p + QPointF(0, p.y() > on.y() ? 2 : -2), &q) >= 0) // where only the rough line was
                off += qAlpha(d->activeLayer()->image.pixel(int(q.x() * d->width()), int(q.y() * d->height()))) > 128;
        }
        const qint64 straight = painted(d->activeLayer()->image);
        if (off || straight <= 200)
            QTextStream(stdout) << "straight line: " << off << " spots of the rough one left, " << straight << " painted, view " << stage->width() << " x " << stage->height() << "\n";
        CHECK(off == 0 && straight > 200);
        shot(stage->grab().toImage(), "model-9b-straight");
    }
    // Natural brushes (they paint by the speed of the hand, so not all at once)
    w.m_toolBox->selectTool(ToolId::MyPaint);
    d->addLayer();
    drag(stage, line(c + QPointF(-40, 20), c + QPointF(40, 25)), {}, Qt::LeftButton, 8);
    const qint64 natural = painted(d->activeLayer()->image);
    if (natural <= 100)
        QTextStream(stdout) << "natural brush: " << natural << " painted\n";
    CHECK(natural > 100);
    // 16 bits: the paint has more shades than 8 bits hold
    HighBit::convert(d, 16);
    w.m_toolBox->selectTool(ToolId::Brush);
    w.m_settings.brush.size = 60;
    w.m_settings.brush.hardness = 0;
    w.m_settings.foreground = QColor(200, 40, 160);
    d->addLayer();
    drag(stage, line(c + QPointF(-30, -20), c + QPointF(30, -20)));
    CHECK(HighBit::has(*d->activeLayer()) && painted(d->activeLayer()->image) > 500);
    d->undo();
    CHECK(painted(d->activeLayer()->image) == 0);
    --w.m_quietOpen;
    for (int i = w.m_tabs->count() - 1; i >= 0; --i)
        static_cast<CanvasView*>(w.m_tabs->widget(i))->document()->setModified(false);

    // The window that asks
    if (const auto m = open("robot.blend")) {
        ModelOpenDialog dlg(m, "robot.blend", QString());
        dlg.show();
        wait(20);
        shot(dlg.grab().toImage(), "model-10-open-window");
        CHECK(dlg.choice().layout == ModelOpenDialog::Keep || !ModelUnwrap::needed(*m).isEmpty());
        ModelTexturesDialog out(tmp.path(), 3, true, true);
        out.show();
        wait(20);
        shot(out.grab().toImage(), "model-11-textures-window");
        CHECK(out.format() == "png");
    }
}

// How long things take with a model of your choice: PEP_MODEL=time PEP_MODEL_FILE=<file>
void ModelUiChecks::time()
{
    const QString file = qEnvironmentVariable("PEP_MODEL_FILE");
    if (file.isEmpty())
        return;
    MainWindow w;
    w.resize(1600, 980);
    w.show();
    wait(50);
    QTextStream out(stdout);
    QElapsedTimer t;
    t.start();
    auto lap = [&](const char* what) {
        out << what << ": " << double(t.nsecsElapsed()) / 1e6 << " ms\n";
        out.flush();
        t.restart();
    };
    ++w.m_quietOpen;
    w.openFile(file);
    lap("open");
    ModelView* side = ModelView::of(w.currentView());
    if (!side)
        return;
    ModelStage* stage = side->stage();
    stage->finish();
    lap("first picture");
    const QPointF c = QRectF(stage->rect()).center();
    for (int i = 0; i < 10; ++i) {
        stage->look(i * 3, 10);
        QMouseEvent e(QEvent::MouseMove, c, stage->mapToGlobal(c), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(stage, &e);
        stage->repaint();
    }
    lap("10 turned views");
    stage->finish();
    lap("fine picture");
    w.m_toolBox->selectTool(ToolId::Brush);
    w.m_settings.brush.size = 40;
    for (int i = 0; i < 3; ++i) {
        t.restart();
        QTest::mousePress(stage, Qt::LeftButton, {}, c.toPoint());
        lap("press");
        for (const QPointF& p : line(c, c + QPointF(100, 20 * i), 25)) {
            QMouseEvent e(QEvent::MouseMove, p, stage->mapToGlobal(p), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(stage, &e);
            stage->repaint();
        }
        lap("25 moves");
        QTest::mouseRelease(stage, Qt::LeftButton, {}, (c + QPointF(100, 20 * i)).toPoint());
        lap("release");
    }
    w.currentView()->document()->setModified(false);
}

int runModelMaterialChecks();

int runModelChecks()
{
    if (wants("time"))
        ModelUiChecks::time();
    if (wants("read"))
        readers();
    if (wants("layout"))
        layouts();
    if (wants("export"))
        exports();
    if (wants("program"))
        programs();
    if (wants("ui"))
        ModelUiChecks::run();
    s_failed += runModelMaterialChecks();
    if (!s_failed)
        QTextStream(stdout) << "3D model checks passed\n";
    return s_failed;
}
