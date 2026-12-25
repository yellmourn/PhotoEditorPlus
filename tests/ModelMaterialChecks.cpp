// Checks for materials, wear, lines and detail on 3D models.
#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "MainWindow.h"
#include "Pages.h"
#include "Preferences.h"
#include "Theme.h"
#include "ColorSwatches.h"
#include "ToolBox.h"
#include "DocArea.h"
#include "dialogs/ModelDialogs.h"
#include "model/MaterialLayers.h"
#include "model/MaterialLibrary.h"
#include "model/ModelBake.h"
#include "model/ModelExport.h"
#include "model/ModelGeometry.h"
#include "model/ModelImport.h"
#include "model/ModelRender.h"
#include "model/ModelUnwrap.h"
#include "model/ModelView.h"
#include "model/Stencils.h"
#include "model/SurfaceLines.h"
#include "model/SurfaceMaterial.h"
#include "panels/MaterialsPanel.h"

#include <QDir>
#include <QElapsedTimer>
#include <QPainter>
#include <QApplication>
#include <QComboBox>
#include <QListWidget>
#include <QScreen>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextStream>
#include <QtTest/QTest>

#include <cmath>

namespace {
int s_failed = 0;

void check(bool ok, const char* what, int line)
{
    if (ok)
        return;
    ++s_failed;
    QTextStream(stdout) << "FAILED (model materials, line " << line << "): " << what << "\n";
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

double mean(const QImage& grey, const QRect& r)
{
    double sum = 0;
    for (int y = r.top(); y <= r.bottom(); ++y)
        for (int x = r.left(); x <= r.right(); ++x)
            sum += grey.constScanLine(y)[x];
    return sum / (r.width() * r.height());
}

// The robot with one layout for all of it
std::shared_ptr<Model3d> robot()
{
    QString error;
    auto m = ModelImport::read(fixture("robot.stl"), &error);
    if (!m || !ModelUnwrap::unwrap(*m, {0}, 1024, {}))
        return nullptr;
    return m;
}

// All coats of a material over each other, seen from the front
QImage dressed(const ModelPtr& model, const QJsonObject& material, int size, const QSize& view)
{
    std::array<QImage, Model3d::MapCount> maps;
    for (const QJsonValue& v : material.value("coats").toArray()) {
        const QJsonObject c = v.toObject();
        const SurfaceMaterial::Result r = SurfaceMaterial::render(model, 0, QSize(size, size), c, 1, {});
        for (int map = 0; map < Model3d::Normal; ++map) {
            if (map == Model3d::Glow && !SurfaceMaterial::glows(material))
                continue;
            QImage& to = maps[size_t(map)];
            if (to.isNull()) {
                to = QImage(size, size, QImage::Format_ARGB32_Premultiplied);
                to.fill(map == Model3d::Color ? QColor(190, 190, 190) : map == Model3d::Metal || map == Model3d::Glow ? QColor(Qt::black) : QColor(128, 128, 128));
            }
            QImage top = r.maps[size_t(map)];
            if (top.isNull()) {
                top = QImage(size, size, QImage::Format_ARGB32_Premultiplied);
                top.fill(r.plain[size_t(map)]);
            }
            if (!r.mask.isNull()) {
                QImage alpha = r.mask;
                alpha.reinterpretAsFormat(QImage::Format_Alpha8);
                QPainter p(&top);
                p.setCompositionMode(QPainter::CompositionMode_DestinationIn);
                p.drawImage(0, 0, alpha);
            }
            QPainter p(&to);
            p.setOpacity(SurfaceMaterial::strength(c, map));
            p.drawImage(0, 0, top);
        }
    }
    ModelRender render;
    render.setModel(model);
    ModelCamera camera;
    camera.frame(*model);
    render.trace(ModelProjection(camera, view * 2));
    QVector<ModelRender::Surface> s(1);
    for (int map = 0; map < Model3d::Normal; ++map)
        if (!maps[size_t(map)].isNull()) {
            s[0].maps[size_t(map)] = std::make_shared<MipImage>();
            s[0].maps[size_t(map)]->set(maps[size_t(map)]);
        }
    QImage out(view * 2, QImage::Format_RGB32);
    render.shade(out, s, {}, out.rect());
    return out.scaled(view, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

void shapes()
{
    // A box with six sides next to each other in the texture: raised edges all around, nothing hollow.
    auto box = std::make_shared<Model3d>();
    PolyMesh mesh;
    for (int i = 0; i < 8; ++i)
        mesh.points << QVector3D(i & 1 ? 1 : -1, i & 2 ? 1 : -1, i & 4 ? 1 : -1);
    const int faces[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
    for (int f = 0; f < 6; ++f) {
        mesh.addFace({faces[f][0], faces[f][1], faces[f][2], faces[f][3]}, 0, quint32(1) << f);
        const float l = float(f % 3) / 3 + 0.02f, t = float(f / 3) / 2 + 0.02f, s = 0.29f;
        mesh.uvs << QVector2D(l, t) << QVector2D(l, t + s) << QVector2D(l + s, t + s) << QVector2D(l + s, t);
    }
    box->materials.append(Model3d::Material());
    box->parts << "Box";
    mesh.addTo(*box, QMatrix4x4(), 0);
    CHECK(box->finish());
    const ModelPtr model = box;
    const auto g = ModelGeometry::of(model);
    CHECK(g == ModelGeometry::of(model));
    for (int t = 0; t < model->triangles.size(); ++t)
        for (int k = 0; k < 3; ++k)
            CHECK(g->neighbor(t, k) >= 0);
    CHECK(g->smoothArea(0, 30).size() == 2 && g->smoothArea(0, 100).size() == 12);
    const auto hit = g->ray(QVector3D(0.2f, 0.1f, 5), QVector3D(0, 0, -1), 100);
    CHECK(hit.valid() && std::abs(hit.distance - 4) < 1e-4f);
    CHECK(!g->ray(QVector3D(3, 0, 5), QVector3D(0, 0, -1), 100).valid());
    const auto close = g->nearest(QVector3D(0.3f, 2.5f, 0));
    CHECK(close.valid() && std::abs(close.distance - 1.5f) < 1e-4f && g->faceNormal(close.triangle).y() > 0.99f);
    const auto maps = g->maps(0, QSize(1024, 1024));
    const int n = maps.fine.width();
    auto at = [&](const QImage& i, double x, double y) { return i.constScanLine(int(y * n))[int(x * n)]; };
    if (qEnvironmentVariableIsSet("PEP_BENCH"))
        QTextStream(stdout) << "edges: " << at(maps.fine, 0.022, 0.165) << " " << at(maps.coarse, 0.022, 0.165) << " " << at(maps.coarse, 0.024, 0.165) << " " << at(maps.coarse, 0.03, 0.165) << "\n";
    CHECK(at(maps.fine, 0.165, 0.165) == 0 && at(maps.fine, 0.022, 0.165) > 40 && at(maps.coarse, 0.024, 0.165) > 10);
    CHECK(at(maps.hollow, 0.022, 0.165) == 0 && at(maps.shade, 0.165, 0.165) > 250);
    shot(maps.coarse, "mat-0-box-edges");
    // Wear on it: worn edges at the edges, dust only on top
    QJsonObject coat{{"color", "#808080"}, {"wear", QJsonObject{{"kind", "edges"}, {"amount", 0.5}, {"breakup", 0.0}}}};
    const QImage worn = SurfaceMaterial::render(model, 0, QSize(512, 512), coat, 1, {}).mask;
    CHECK(worn.constScanLine(84)[12] > 150 && worn.constScanLine(84)[84] == 0);
    coat["wear"] = QJsonObject{{"kind", "dust"}, {"amount", 0.6}, {"breakup", 0.0}};
    const QImage dust = SurfaceMaterial::render(model, 0, QSize(512, 512), coat, 1, {}).mask;
    // (the fourth face looks up, the third one down)
    CHECK(mean(dust, QRect(30, 290, 90, 90)) > 200 && mean(dust, QRect(370, 30, 90, 90)) < 1 && mean(dust, QRect(30, 30, 90, 90)) < 1);
    coat["wear"] = QJsonObject{{"kind", "drips"}, {"amount", 0.8}, {"reach", 0.7}};
    const QImage drips = SurfaceMaterial::render(model, 0, QSize(512, 512), coat, 1, {}).mask;
    shot(drips, "mat-0-box-drips");
    CHECK(mean(drips, QRect(30, 30, 90, 90)) > 4 && mean(drips, QRect(30, 290, 90, 90)) < 1);
    // A line over two sides
    const SurfaceLines::Path line = SurfaceLines::through(*g, {QVector3D(-0.5f, 0.2f, 1), QVector3D(1, 0.2f, 1), QVector3D(1, 0.2f, -0.5f)}, 0.05f, false, true);
    CHECK(line.size() > 20 && std::abs(line.last().along - 3) < 0.05f);
    int inside = 0;
    std::mutex lock;
    SurfaceLines::walk(model, 0, QSize(512, 512), {line}, [&](int, int, const SurfaceLines::Spot& s) {
        const std::lock_guard<std::mutex> guard(lock);
        inside += std::abs(s.across) <= 1;
    });
    // 3 long and 0.1 wide, where 2 are 148 texels
    CHECK(std::abs(inside - 3 * 0.1 * 74 * 74) < 250);
}

void materials()
{
    MaterialLibrary& library = MaterialLibrary::get();
    CHECK(library.all().size() > 50 && library.groups().contains("Smart"));
    QElapsedTimer t;
    t.start();
    const int count = int(library.all().size()), across = 12, cell = 150;
    QImage sheet(across * cell, (count + across - 1) / across * (cell + 16), QImage::Format_RGB32);
    sheet.fill(QColor(50, 50, 50));
    QPainter p(&sheet);
    p.setPen(Qt::white);
    QSet<QString> ids;
    for (int i = 0; i < count; ++i) {
        const QJsonObject& m = library.all()[i];
        CHECK(!ids.contains(m.value("id").toString()));
        ids << m.value("id").toString();
        const QImage thumb = SurfaceMaterial::thumbnail(m, cell);
        CHECK(thumb.width() == cell);
        const QPoint at(i % across * cell, i / across * (cell + 16));
        p.drawImage(at, thumb);
        p.drawText(QRect(at + QPoint(0, cell - 2), QSize(cell, 16)), Qt::AlignCenter, m.value("name").toString());
    }
    p.end();
    QTextStream(stdout) << count << " pictures of materials: " << t.elapsed() << " ms\n";
    shot(sheet, "mat-1-library");
}

void wears()
{
    const ModelPtr model = robot();
    CHECK(model != nullptr);
    if (!model)
        return;
    QElapsedTimer t;
    t.start();
    ModelGeometry::of(model)->maps(0, QSize(2048, 2048));
    QTextStream(stdout) << "shape of the robot: " << t.restart() << " ms\n";
    QVector<QJsonObject> all;
    for (const QJsonObject& m : MaterialLibrary::get().all())
        if (m.value("group") == "Smart" || m.value("group") == "Wear")
            all << m;
    const QSize cell(300, 400);
    const int across = 6;
    QImage sheet(across * cell.width(), (int(all.size()) + across - 1) / across * cell.height(), QImage::Format_RGB32);
    QPainter p(&sheet);
    p.setPen(Qt::white);
    for (int i = 0; i < all.size(); ++i) {
        const QRect r(QPoint(i % across * cell.width(), i / across * cell.height()), cell);
        p.drawImage(r.topLeft(), dressed(model, all[i], 1024, cell));
        p.drawText(r.adjusted(0, 0, 0, -4), Qt::AlignBottom | Qt::AlignHCenter, all[i].value("name").toString());
    }
    p.end();
    QTextStream(stdout) << all.size() << " smart materials at 1024: " << t.elapsed() << " ms\n";
    shot(sheet, "mat-2-smart");
}

// Detail of a fine model as a normal map on a simple one, and the names of the files for games
void detail()
{
    const auto wave = [](float x, float y) { return 0.04f * std::sin(6 * x) * std::cos(5 * y); };
    auto fine = std::make_shared<Model3d>();
    {
        PolyMesh mesh;
        const int n = 160;
        for (int y = 0; y <= n; ++y)
            for (int x = 0; x <= n; ++x) {
                const float px = float(x) / n * 2 - 1, py = float(y) / n * 2 - 1;
                mesh.points << QVector3D(px, py, wave(px, py));
            }
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                const int a = y * (n + 1) + x;
                mesh.addFace({a, a + 1, a + n + 2, a + n + 1});
            }
        fine->materials.append(Model3d::Material());
        fine->parts << "Waves";
        mesh.addTo(*fine, QMatrix4x4(), 0);
        CHECK(fine->finish());
    }
    for (const bool mirrored : {false, true}) {
        auto simple = std::make_shared<Model3d>();
        PolyMesh mesh;
        mesh.points << QVector3D(-1, -1, 0) << QVector3D(1, -1, 0) << QVector3D(1, 1, 0) << QVector3D(-1, 1, 0);
        mesh.addFace({0, 1, 2, 3});
        const float l = mirrored ? 1 : 0, r = 1 - l;
        mesh.uvs << QVector2D(l, 1) << QVector2D(r, 1) << QVector2D(r, 0) << QVector2D(l, 0);
        simple->materials.append(Model3d::Material());
        simple->parts << "Plate";
        mesh.addTo(*simple, QMatrix4x4(), 0);
        CHECK(simple->finish());
        ModelBake::Options o;
        o.reach = 0.06f;
        const QSize size(256, 256);
        const ModelBake::Result made = ModelBake::bake(simple, 0, size, fine, {}, o);
        CHECK(made.normal.size() == size && made.missed == 0 && made.found > 60000);
        if (made.normal.isNull())
            return;
        shot(made.normal, mirrored ? "mat-20-waves-mirrored" : "mat-20-waves");
        int worst = 0;
        for (int y = 8; y < 250; y += 11)
            for (int x = 8; x < 250; x += 11) {
                const float u = (float(x) + 0.5f) / 256, px = (mirrored ? 1 - u : u) * 2 - 1, py = 1 - (float(y) + 0.5f) / 128;
                const QVector3D n = QVector3D(-0.24f * std::cos(6 * px) * std::cos(5 * py), 0.2f * std::sin(6 * px) * std::sin(5 * py), 1).normalized();
                const QRgb c = made.normal.pixel(x, y);
                worst = std::max({worst, std::abs(qRed(c) - int((n.x() * (mirrored ? -1 : 1) + 1) * 127.5f)), std::abs(qGreen(c) - int((n.y() + 1) * 127.5f))});
            }
        CHECK(worst <= 6);
        // The plate with it looks like the waves themselves
        auto view = [](const ModelPtr& m, const QImage& normal) {
            ModelRender render;
            render.setModel(m);
            ModelCamera camera;
            camera.target = QVector3D();
            camera.distance = 5;
            camera.yaw = 20;
            render.trace(ModelProjection(camera, QSize(300, 300)));
            QVector<ModelRender::Surface> s(1);
            if (!normal.isNull()) {
                s[0].maps[Model3d::Normal] = std::make_shared<MipImage>();
                s[0].maps[Model3d::Normal]->set(normal);
            }
            QImage out(300, 300, QImage::Format_RGB32);
            render.shade(out, s, {}, out.rect());
            return out;
        };
        const QImage real = view(fine, {}), with = view(simple, made.normal), without = view(simple, {});
        auto apart = [](const QImage& a, const QImage& b) {
            double sum = 0;
            for (int y = 90; y < 210; ++y)
                for (int x = 90; x < 210; ++x)
                    sum += std::abs(qGray(a.pixel(x, y)) - qGray(b.pixel(x, y)));
            return sum / (120 * 120);
        };
        shot(real, "mat-21-real");
        shot(with, "mat-21-with");
        if (qEnvironmentVariableIsSet("PEP_BENCH"))
            QTextStream(stdout) << "waves: worst " << worst << ", with " << apart(real, with) << ", without " << apart(real, without) << "\n";
        CHECK(apart(real, with) < 3 && apart(real, with) * 3 < apart(real, without));
    }
    // A model has no detail on top of itself; and one from another program is turned and sized to fit
    if (const ModelPtr model = robot()) {
        ModelBake::Options o;
        o.reach = 0.01f;
        const ModelBake::Result same = ModelBake::bake(model, 0, QSize(256, 256), model, {}, o);
        int off = 0;
        for (int y = 0; y < same.normal.height(); ++y)
            for (int x = 0; x < same.normal.width(); ++x)
                off += std::abs(qRed(same.normal.pixel(x, y)) - 128) > 6 || std::abs(qGreen(same.normal.pixel(x, y)) - 128) > 6;
        if (qEnvironmentVariableIsSet("PEP_BENCH"))
            QTextStream(stdout) << "robot on itself: " << off << " texels differ, " << same.missed << " missed\n";
        CHECK(off < 256 * 256 / 20); // (parts that stick into each other)
        CHECK(ModelBake::align(*model, *model).isIdentity());
        QMatrix4x4 lying;
        lying.scale(100);
        lying.rotate(90, 1, 0, 0);
        const ModelPtr other = ModelBake::moved(*model, lying);
        CHECK(ModelBake::distance(model, other) > 0.1f);
        CHECK(ModelBake::distance(model, ModelBake::moved(*other, ModelBake::align(*model, *other))) < 0.005f);
    }

    // Names: the tiles of a layout get their numbers
    Model3d tiles;
    tiles.name = "hero";
    for (const char* name : {"Skin 1001", "Skin 1002", "Eyes"}) {
        tiles.materials.append(Model3d::Material());
        tiles.materials.last().name = name;
    }
    CHECK(tiles.tileOf(0) == 1001 && tiles.tileOf(1) == 1002 && tiles.tileOf(2) == 0);
    CHECK(ModelExport::pictureName(tiles, 1, Model3d::Color, "png") == "hero_Skin_Color.1002.png");
    CHECK(ModelExport::pictureName(tiles, 2, Model3d::Roughness, "png") == "hero_Eyes_Roughness.png");
    std::array<QImage, Model3d::MapCount> maps;
    maps[Model3d::Color] = QImage(32, 32, QImage::Format_ARGB32);
    maps[Model3d::Color].fill(QColor(200, 100, 50));
    maps[Model3d::Roughness] = QImage(16, 16, QImage::Format_ARGB32);
    maps[Model3d::Roughness].fill(QColor(60, 60, 60));
    maps[Model3d::Normal] = QImage(32, 32, QImage::Format_RGB32);
    maps[Model3d::Normal].fill(QColor(128, 200, 230));
    auto names = [](const QVector<QPair<QString, QImage>>& files) {
        QStringList l;
        for (const auto& f : files)
            l << f.first;
        return l.join(' ');
    };
    const auto unreal = ModelExport::filesFor("unreal", tiles, 1, maps, {});
    CHECK(names(unreal) == "T_hero_Skin_BaseColor.1002 T_hero_Skin_Normal.1002 T_hero_Skin_ORM.1002");
    CHECK(unreal.size() == 3 && qGreen(unreal[1].second.pixel(5, 5)) == 55 && unreal[2].second.size() == QSize(32, 32) && std::abs(qGreen(unreal[2].second.pixel(5, 5)) - 60) < 3 &&
          qRed(unreal[2].second.pixel(5, 5)) == 255);
    const auto unity = ModelExport::filesFor("unity", tiles, 2, maps, maps[Model3d::Roughness]);
    CHECK(names(unity) == "hero_Eyes_Albedo hero_Eyes_Normal hero_Eyes_MetallicSmoothness hero_Eyes_Occlusion hero_Eyes_MaskMap");
    CHECK(unity.size() == 5 && qGreen(unity[1].second.pixel(5, 5)) == 200 && std::abs(qAlpha(unity[2].second.pixel(5, 5)) - 195) < 3);
    // Bumps lie on top of a normal map: a flat one changes nothing
    maps[Model3d::Bump] = QImage(32, 32, QImage::Format_RGB32);
    maps[Model3d::Bump].fill(QColor(128, 128, 128));
    const QRgb kept = ModelExport::normalOf(maps).pixel(9, 9), was = maps[Model3d::Normal].pixel(9, 9);
    const QVector3D n = QVector3D(qRed(was) - 127.5f, qGreen(was) - 127.5f, qBlue(was) - 127.5f).normalized() * 127.5f;
    CHECK(std::abs(qRed(kept) - 127.5f - n.x()) < 3 && std::abs(qGreen(kept) - 127.5f - n.y()) < 3 && std::abs(qBlue(kept) - 127.5f - n.z()) < 3);
}
} // namespace

class ModelMaterialUiChecks {
public:
    static void change();
    static void paint();
    static void tools();

private:
    struct Stage; // a window with the robot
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
    template <class F>
    static bool until(F&& done, int ms = 30000)
    {
        QElapsedTimer t;
        t.start();
        while (!done()) {
            if (t.elapsed() > ms)
                return false;
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        }
        return true;
    }
    static void drag(QWidget* w, QPointF a, QPointF b, int steps = 24)
    {
        QTest::mousePress(w, Qt::LeftButton, {}, a.toPoint());
        for (int i = 1; i <= steps; ++i) {
            const QPointF at = a + (b - a) * i / steps;
            QMouseEvent e(QEvent::MouseMove, at, w->mapToGlobal(at), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(w, &e);
        }
        QTest::mouseRelease(w, Qt::LeftButton, {}, b.toPoint());
    }
};

struct ModelMaterialUiChecks::Stage {
    MainWindow w;
    Document* d = nullptr;
    ModelView* side = nullptr;
    ModelStage* stage = nullptr;
    QPointF belly;
    int body = -1;
    static void prepare()
    {
        QSettings().remove("model");
        Prefs p = Preferences::get();
        p.uiStyle = qEnvironmentVariableIntValue("PEP_LOOK");
        Preferences::instance()->set(p);
        Theme::apply(*qApp);
    }
    Stage() : w((prepare(), nullptr))
    {
        w.applyUiStyle(qEnvironmentVariableIntValue("PEP_LOOK"), true);
        const QStringList size = qEnvironmentVariable("PEP_MODEL_WINDOW", "1600x980").split('x');
        w.resize(size.value(0).toInt(), size.value(1).toInt());
        w.show();
        wait(50);
        ++w.m_quietOpen;
        CHECK(w.openFile(fixture("robot.glb")));
        w.showPanel(w.libraryDock("Materials"));
        wait(150);
        d = w.currentView() ? w.currentView()->document() : nullptr;
        side = ModelView::of(w.currentView());
        CHECK(d && side);
        if (!side)
            return;
        stage = side->stage();
        stage->look(0, 5);
        stage->finish();
        for (int i = 0; i < d->model()->materials.size(); ++i)
            if (d->model()->materials[i].name == "Body")
                body = i;
        const QPointF middle = QRectF(stage->rect()).center();
        for (int y = stage->height() - 20; y > 0; y -= 4)
            if (const int t = stage->paint().under(QPointF(middle.x(), y)); t >= 0 && d->model()->triangles[t].material == body) {
                belly = QPointF(middle.x(), y - stage->height() * 0.12);
                break;
            }
        ModelDoc::show(d, body, Model3d::Color);
        stage->finish();
    }
    QColor texel(const QPointF& at, int map) const
    {
        QPointF uv;
        const int t = stage->paint().under(at, &uv);
        if (t < 0)
            return {};
        const QImage img = ModelDoc::texture(d, d->model()->triangles[t].material, map);
        return img.isNull() ? QColor() : img.pixelColor(int(uv.x() * img.width()), int(uv.y() * img.height()));
    }
    QColor shown(const QPointF& at) const // in the view
    {
        const QImage img = stage->grab().toImage();
        const double k = img.devicePixelRatio();
        return img.pixelColor(int(at.x() * k), int(at.y() * k));
    }
};

void ModelMaterialUiChecks::paint()
{
    Stage s;
    if (!s.stage)
        return;
    Document* d = s.d;
    MainWindow& w = s.w;
    auto* panel = w.m_materialsPanel;
    const MaterialLibrary& library = MaterialLibrary::get();
    CHECK(until([&] { return panel->findChild<QListWidget*>("MaterialList")->count() > 50; }));
    // A red metal: every map tells it apart
    const QJsonObject red{{"name", "Red Metal"}, {"coats", QJsonArray{QJsonObject{{"name", "Red"}, {"color", "#d01010"}, {"rough", 0.1}, {"metal", 1.0}, {"bump", 0.4}}}}};
    panel->take(red);
    CHECK(w.m_toolBox->currentTool() == ToolId::Brush && s.stage->fill() == ModelPaint::Fill::Smooth);
    w.m_settings.brush.size = 40;
    w.m_settings.brush.hardness = 100;
    const QPointF a = s.belly - QPointF(50, 0), b = s.belly + QPointF(50, 0), above = s.belly - QPointF(0, 45);
    const int steps = d->historyIndex(), had = Pages::count(d);
    // The other maps change on the model while the stroke goes on
    QTest::mousePress(s.stage, Qt::LeftButton, {}, a.toPoint());
    for (int i = 1; i <= 20; ++i) {
        const QPointF at = a + (b - a) * i / 20;
        QMouseEvent e(QEvent::MouseMove, at, s.stage->mapToGlobal(at), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(s.stage, &e);
    }
    const QImage during = s.stage->grab().toImage();
    QTest::mouseRelease(s.stage, Qt::LeftButton, {}, b.toPoint());
    const QImage after = s.stage->grab().toImage();
    const QPoint px = (s.belly * during.devicePixelRatio()).toPoint();
    const QColor c1 = during.pixelColor(px), c2 = after.pixelColor(px);
    if (qEnvironmentVariableIsSet("PEP_BENCH"))
        QTextStream(stdout) << "during and after: " << c1.name() << " " << c2.name() << "\n";
    shot(during, "mat-3a-during");
    shot(after, "mat-3b-after");
    CHECK(std::abs(c1.red() - c2.red()) < 12 && std::abs(c1.green() - c2.green()) < 12);
    CHECK(d->historyIndex() == steps + 1);
    CHECK(Pages::count(d) > had);
    CHECK(s.texel(s.belly, Model3d::Color).red() > 190 && s.texel(s.belly, Model3d::Color).green() < 40);
    CHECK(s.texel(above, Model3d::Color).green() > 60);
    CHECK(s.texel(s.belly, Model3d::Roughness).red() < 40 && s.texel(s.belly, Model3d::Metal).red() > 240);
    CHECK(s.texel(above, Model3d::Metal).red() < 40);
    CHECK(s.texel(s.belly, Model3d::Bump).red() > s.texel(above, Model3d::Bump).red() + 10);
    wait(50);
    shot(seen(w), "mat-3-stroke");
    // A second stroke goes on with the same layer; undo takes all maps back
    drag(s.stage, a - QPointF(0, 40), b - QPointF(0, 40));
    CHECK(d->historyIndex() == steps + 2 && s.texel(above, Model3d::Metal).red() > 200);
    int roots = 0;
    for (const LayerPtr& l : d->root()->children)
        roots += MaterialLayers::is(l.get());
    CHECK(roots == 1);
    d->undo();
    CHECK(s.texel(above, Model3d::Metal).red() < 40 && s.texel(above, Model3d::Color).green() > 60 && s.texel(s.belly, Model3d::Metal).red() > 240);
    d->undo();
    CHECK(s.texel(s.belly, Model3d::Color).green() > 60 && Pages::count(d) == had);
    d->redo();
    CHECK(s.texel(s.belly, Model3d::Metal).red() > 240 && s.texel(s.belly, Model3d::Color).green() < 40);
    // Erasing takes it away from all of them
    w.m_toolBox->selectTool(ToolId::Eraser);
    drag(s.stage, a, b);
    CHECK(s.texel(s.belly, Model3d::Metal).red() < 60 && s.texel(s.belly, Model3d::Color).green() > 60);
    d->undo();

    // The bucket: the smooth area; then the wear and settings through the panel
    w.m_toolBox->selectTool(ToolId::PaintBucket);
    const QJsonObject worn = [&] {
        for (const QJsonObject& m : library.all())
            if (m.value("name") == "Painted Metal, Worn")
                return m;
        return QJsonObject();
    }();
    CHECK(!worn.isEmpty());
    panel->take(worn);
    QTest::mouseClick(s.stage, Qt::LeftButton, {}, above.toPoint());
    wait(50);
    Layer* root = MaterialLayers::active(d);
    CHECK(root && root->isGroup && MaterialLayers::material(root) == worn);
    CHECK(panel->shown() == worn);
    const QColor paintNow = s.texel(above, Model3d::Color);
    CHECK(paintNow.blue() > paintNow.red());
    s.stage->finish();
    shot(seen(w), "mat-4-bucket");
    for (const char* name : {"ModelMaterial", "ModelMap", "ModelFill"}) // readable also in a small window
        CHECK(s.side->findChild<QComboBox*>(name)->isVisible() && s.side->findChild<QComboBox*>(name)->width() >= 70);
    QJsonObject green = worn;
    QJsonArray coats = green.value("coats").toArray();
    QJsonObject first = coats[0].toObject();
    first["color"] = "#10c020";
    coats[0] = first;
    green["coats"] = coats;
    const int before = d->historyIndex();
    const int layers = int(d->root()->children.size());
    panel->change(green, "Change Material");
    CHECK(until([&] { return !panel->working() && MaterialLayers::active(d) && MaterialLayers::material(MaterialLayers::active(d)).value("coats") == green.value("coats"); }));
    CHECK(d->historyIndex() == before + 1 && int(d->root()->children.size()) == layers);
    CHECK(s.texel(above, Model3d::Color).green() > s.texel(above, Model3d::Color).blue() + 40);
    first["rough"] = 0.95;
    coats[0] = first;
    green["coats"] = coats;
    panel->change(green, "Change Material");
    CHECK(until([&] { return !panel->working() && MaterialLayers::material(MaterialLayers::active(d)).value("coats") == green.value("coats"); }));
    CHECK(d->historyIndex() == before + 1); // one step for a series
    CHECK(s.texel(above, Model3d::Roughness).red() > 215);
    d->undo();
    wait(30);
    CHECK(s.texel(above, Model3d::Color).blue() > s.texel(above, Model3d::Color).green() && panel->shown().value("coats") == worn.value("coats"));
    d->redo();
    wait(30);

    // Hiding the layer hides it on every map, deleting it takes it off all of them
    root = MaterialLayers::active(d);
    d->setLayerVisible(root, false);
    CHECK(s.texel(above, Model3d::Roughness).red() < 215);
    d->setLayerVisible(MaterialLayers::active(d), true);
    CHECK(s.texel(above, Model3d::Roughness).red() > 215);

    // Saved and opened again it is still the same material
    QTemporaryDir tmp;
    const QString path = tmp.filePath("robot.psd");
    {
        QString error;
        CHECK(d->save(path, 95, &error));
    }
    QString why;
    const std::unique_ptr<Document> back(Document::load(path, &why));
    CHECK(back && Pages::count(back.get()) == Pages::count(d));
    if (back) {
        const Layer* again = MaterialLayers::active(back.get());
        CHECK(again && MaterialLayers::material(again).value("coats") == green.value("coats"));
    }
    d->deleteLayer(MaterialLayers::active(d));
    CHECK(s.texel(above, Model3d::Roughness).red() < 215 && s.texel(above, Model3d::Color).green() > 60);

    // The whole model at once, with a smart material; dropping one on the scarf
    panel->take(library.find("rusty-iron").isEmpty() ? worn : library.find("rusty-iron"));
    s.stage->dropMaterial(panel->shown(), s.belly, ModelPaint::Fill::Model);
    for (int m = 0; m < d->model()->materials.size(); ++m)
        CHECK(ModelDoc::pageOf(d, m, Model3d::Metal) && MaterialLayers::where(d, panel->shown()).contains(m));
    s.stage->look(25, 10);
    s.stage->finish();
    wait(400);
    shot(seen(w), "mat-5-whole");
    // A color puts the material down
    w.m_toolBox->swatches()->setForeground(QColor(20, 40, 220));
    CHECK(w.m_settings.paintMaterial.isEmpty() && s.stage->fill() == ModelPaint::Fill::Similar);
    s.stage->look(0, 5);
    s.stage->finish();
    w.m_toolBox->selectTool(ToolId::Brush);
    drag(s.stage, a, b);
    CHECK(s.texel(s.belly, Model3d::Color).blue() > 200 && !MaterialLayers::active(d));
}

void ModelMaterialUiChecks::tools()
{
    Stage s;
    if (!s.stage)
        return;
    Document* d = s.d;
    MainWindow& w = s.w;
    const QPointF left = s.belly - QPointF(60, 0), right = s.belly + QPointF(60, 0);
    // A stencil: the right half lets the paint through
    QImage half(200, 200, QImage::Format_Grayscale8);
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 200; ++x)
            half.scanLine(y)[x] = x < 100 ? 0 : 255;
    s.stage->startStencil(half, false);
    CHECK(s.stage->adjustingStencil());
    s.stage->moveDecal(s.belly, 2);
    shot(seen(w), "mat-6-stencil");
    QTest::keyClick(w.currentView(), Qt::Key_Return);
    CHECK(s.stage->stencil() && !s.stage->adjustingStencil());
    w.m_toolBox->selectTool(ToolId::Brush);
    w.m_settings.brush.size = 30;
    w.m_settings.foreground = QColor(230, 20, 20);
    drag(s.stage, left, right);
    CHECK(s.texel(s.belly + QPointF(20, 0), Model3d::Color).green() < 40 && s.texel(s.belly - QPointF(20, 0), Model3d::Color).green() > 60);
    s.stage->endStencil();
    drag(s.stage, left, right);
    CHECK(s.texel(s.belly - QPointF(20, 0), Model3d::Color).green() < 40);
    d->undo();
    for (const auto& [id, name] : Stencils::all()) {
        const QImage img = Stencils::make(id, 256);
        const double m = mean(img, img.rect());
        CHECK(m > 8 && m < 247);
        shot(img, "stencil-" + id);
    }

    // Lines: clicks, Enter; the maps change; then the same line with another style
    const int steps = d->historyIndex();
    w.modelCommand("line:stitch");
    CHECK(s.stage->line());
    for (const QPointF& p : {left, s.belly - QPointF(0, 25), right})
        QTest::mouseClick(s.stage, Qt::LeftButton, {}, p.toPoint());
    CHECK(s.stage->lineNow().points.size() == 3);
    s.stage->finish();
    shot(seen(w), "mat-7-line-drawing");
    QTest::keyClick(w.currentView(), Qt::Key_Return);
    CHECK(!s.stage->line() && d->historyIndex() == steps + 1);
    wait(30);
    Layer* root = MaterialLayers::active(d);
    CHECK(root && SurfaceLines::isLine(MaterialLayers::material(root)));
    s.stage->finish();
    shot(seen(w), "mat-8-line");
    CHECK(w.editMaterialLayer(root) && s.stage->line() && s.stage->lineNow().points.size() == 3);
    SurfaceLines::Line line = s.stage->lineNow();
    CHECK(line.style == "stitch");
    line.style = "weld";
    line.width = 0.03f;
    s.stage->setLine(line);
    QTest::keyClick(w.currentView(), Qt::Key_Return);
    CHECK(d->historyIndex() == steps + 2);
    root = MaterialLayers::active(d);
    CHECK(root && MaterialLayers::material(root).value("line") == "weld");
    CHECK(s.texel(s.belly - QPointF(0, 25), Model3d::Metal).red() > 150);
    s.stage->finish();
    shot(seen(w), "mat-9-weld");
    // Esc leaves everything as it was, Backspace takes a point back
    w.modelCommand("line:rope");
    QTest::mouseClick(s.stage, Qt::LeftButton, {}, left.toPoint());
    QTest::mouseClick(s.stage, Qt::LeftButton, {}, right.toPoint());
    QTest::keyClick(w.currentView(), Qt::Key_Backspace);
    CHECK(s.stage->lineNow().points.size() == 1);
    QTest::keyClick(w.currentView(), Qt::Key_Escape);
    CHECK(!s.stage->line() && d->historyIndex() == steps + 2);

    // Text that bends around the belly, raised
    const QImage text = ModelTextDialog::draw("ROBO 7", QFont("DejaVu Sans"), QColor(250, 240, 30));
    CHECK(text.width() > text.height() * 2);
    s.stage->startDecal(text, "ROBO 7");
    s.stage->setDecalBent(true);
    s.stage->setDecalAs(ModelPaint::As::Raised);
    s.stage->moveDecal(s.belly + QPointF(0, 30), 180.0 / text.width());
    s.stage->finish();
    shot(seen(w), "mat-10-text-placing");
    const int beforeText = d->historyIndex();
    s.stage->endDecal(true);
    CHECK(d->historyIndex() == beforeText + 1);
    CHECK(ModelDoc::pageOf(d, s.body, Model3d::Bump));
    s.stage->look(20, 8);
    s.stage->finish();
    shot(seen(w), "mat-11-text");
    s.stage->look(0, 5);
    s.stage->finish();

    // Hiding: what is behind comes to light, and is painted
    const int hit = s.stage->paint().under(s.belly);
    CHECK(hit >= 0);
    s.stage->hide(ModelStage::Hide::Piece, hit);
    s.stage->finish();
    CHECK(s.stage->anythingHidden() && s.stage->paint().under(s.belly) != hit);
    shot(seen(w), "mat-12-hidden");
    s.stage->hide(ModelStage::Hide::Nothing);
    s.stage->finish();
    CHECK(!s.stage->anythingHidden() && s.stage->paint().under(s.belly) == hit);
}

// The model gets another layout, another file, detail from a finer one: the paint stays where it was.
void ModelMaterialUiChecks::change()
{
    Stage s;
    if (!s.stage)
        return;
    MainWindow& w = s.w;
    Document* d = s.d;
    w.m_settings.brush.size = 40;
    w.m_settings.brush.hardness = 100;
    const QPointF side(60, 0);
    // A material, plain paint over it, and a weld
    w.m_materialsPanel->take(QJsonObject{{"name", "Red Metal"}, {"coats", QJsonArray{QJsonObject{{"name", "Red"}, {"color", "#d01010"}, {"rough", 0.1}, {"metal", 1.0}}}}});
    drag(s.stage, s.belly - side, s.belly + side);
    w.m_materialsPanel->take({});
    w.m_settings.foreground = QColor(20, 40, 220);
    const QPointF up(0, -45);
    ModelDoc::show(d, s.body, Model3d::Color);
    d->addLayer();
    drag(s.stage, s.belly + up - side, s.belly + up + side);
    w.modelCommand("line:weld");
    QTest::mouseClick(s.stage, Qt::LeftButton, {}, (s.belly + QPointF(-50, 32)).toPoint());
    QTest::mouseClick(s.stage, Qt::LeftButton, {}, (s.belly + QPointF(50, 32)).toPoint());
    s.stage->endLine(true);
    CHECK(until([&] { return !s.stage->line(); }));
    s.stage->look(0, 5);
    s.stage->finish();
    auto view = [&](ModelStage* stage) { return stage->picture(QSize(500, 600)); };
    const QImage before = view(s.stage);
    shot(before, "mat-30-before");
    auto apart = [](const QImage& a, const QImage& b) { // share of pixels that look different
        if (a.size() != b.size())
            return 100.0;
        int off = 0;
        for (int y = 0; y < a.height(); ++y)
            for (int x = 0; x < a.width(); ++x) {
                const QRgb p = a.pixel(x, y), q = b.pixel(x, y);
                off += std::abs(qRed(p) - qRed(q)) + std::abs(qGreen(p) - qGreen(q)) + std::abs(qBlue(p) - qBlue(q)) > 60;
            }
        return off * 100.0 / (a.width() * a.height());
    };
    const auto bench = [](const char* what, double v) {
        if (qEnvironmentVariableIsSet("PEP_BENCH"))
            QTextStream(stdout) << what << ": " << v << "\n";
        return v;
    };
    CanvasView* first = w.currentView();
    const int steps = d->historyIndex(), pages = Pages::count(d);
    auto look = [&](const QString& name) {
        ModelView* side = ModelView::of(w.currentView());
        if (!side || w.currentView() == first)
            return QImage();
        side->stage()->finish();
        const QImage img = view(side->stage());
        shot(img, name);
        shot(ModelDoc::texture(w.currentView()->document(), s.body, Model3d::Color), name + "-texture");
        return img;
    };
    QSet<int> all;
    for (int i = 0; i < d->model()->materials.size(); ++i)
        all << i;
    QElapsedTimer t;
    t.start();
    CHECK(w.newModelLayout(all));
    bench("new layout, ms", double(t.restart()));
    CHECK(bench("new layout, % different", apart(before, look("mat-31-layout"))) < 1.5);
    Document* made = w.currentView()->document();
    CHECK(made != d && made->isModified() && Pages::count(made) >= pages && ModelUnwrap::needed(*made->model()).isEmpty());
    CHECK(d->historyIndex() == steps && Pages::count(d) == pages);
    // The layers are still there, and the material can still be changed
    ModelDoc::show(made, s.body, Model3d::Color);
    int materials = 0;
    for (const LayerPtr& l : made->root()->children)
        materials += MaterialLayers::is(l.get());
    CHECK(materials == 2 && ModelDoc::pageOf(made, s.body, Model3d::Metal));

    // The same model from another program: nothing moves in the texture
    for (const char* file : {"robot.obj", "robot.fbx"}) {
        w.m_tabs->setCurrentWidget(first);
        CHECK(w.replaceModel(fixture(file)));
        CHECK(bench(file, apart(before, look(QString("mat-32-") + file))) < 1.5);
        CHECK(ModelDoc::pageOf(w.currentView()->document(), s.body, Model3d::Metal));
    }
    // One without materials or a layout
    w.m_tabs->setCurrentWidget(first);
    CHECK(w.replaceModel(fixture("robot.stl")));
    CHECK(!look("mat-33-stl").isNull() && w.currentView()->document()->model()->materials.size() == 1);

    // Detail from a finer model: a normal map for each material, in one step
    w.m_tabs->setCurrentWidget(first);
    t.restart();
    CHECK(w.addModelDetail(fixture("robot.obj")));
    bench("detail, ms", double(t.elapsed()));
    CHECK(d->historyIndex() == steps + 1 && ModelDoc::current(d).map == Model3d::Color);
    ModelDoc::show(d, s.body, Model3d::Normal);
    CHECK(d->activeLayer() && d->activeLayer()->name.startsWith("Detail from"));
    s.stage->finish();
    wait(30);
    shot(seen(w), "mat-34-detail");
    d->undo();
    CHECK(Pages::count(d) == pages && !ModelDoc::pageOf(d, s.body, Model3d::Normal));

    // A stroke over the border of two materials
    s.stage->look(0, 5);
    s.stage->finish();
    ModelDoc::show(d, s.body, Model3d::Color);
    d->addLayer();
    s.stage->paint().acrossMaterials = true;
    const auto& triangles = d->model()->triangles;
    QPointF other;
    for (double y = s.belly.y(); y > 0 && other.isNull(); y -= 3)
        if (const int hit = s.stage->paint().under(QPointF(s.belly.x(), y)); hit >= 0 && triangles[hit].material != s.body)
            other = QPointF(s.belly.x(), y - 8);
    CHECK(!other.isNull());
    w.m_settings.foreground = QColor(240, 0, 240);
    const int at = d->historyIndex();
    drag(s.stage, s.belly, other);
    CHECK(d->historyIndex() == at + 1);
    const QColor here = s.texel(s.belly, Model3d::Color), there = s.texel(other, Model3d::Color);
    CHECK(here.green() < 20 && here.blue() > 200 && there.green() < 20 && there.blue() > 200);
    d->undo();
    CHECK(s.texel(other, Model3d::Color).green() > 20);

    for (int i = w.m_tabs->count() - 1; i >= 0; --i)
        static_cast<CanvasView*>(w.m_tabs->widget(i))->document()->setModified(false);
    // The windows
    ModelLayoutDialog layout(*d->model(), s.body);
    ModelDetailDialog finer(*d->model(), *d->model(), 0.1f, s.body);
    ModelTexturesDialog files(QDir::tempPath(), 5, true, true);
    if (auto* box = files.findChild<QComboBox*>("ModelTexturesFor"))
        box->setCurrentIndex(2);
    int n = 0;
    for (QDialog* dlg : QList<QDialog*>{&layout, &finer, &files}) {
        dlg->show();
        wait(30);
        shot(dlg->grab().toImage(), QString("mat-35-window-%1").arg(++n));
    }
    CHECK(files.program() == "unreal" && layout.materials().size() > 0);
}

int runModelMaterialChecks()
{
    if (wants("detail"))
        detail();
    if (wants("change"))
        ModelMaterialUiChecks::change();
    if (wants("paint"))
        ModelMaterialUiChecks::paint();
    if (wants("tools"))
        ModelMaterialUiChecks::tools();
    if (wants("shapes"))
        shapes();
    if (wants("materials"))
        materials();
    if (wants("wears"))
        wears();
    return s_failed;
}
