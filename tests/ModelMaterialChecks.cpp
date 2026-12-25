// Checks for materials, wear, lines and detail on 3D models.
#include "model/MaterialLibrary.h"
#include "model/ModelGeometry.h"
#include "model/ModelImport.h"
#include "model/ModelRender.h"
#include "model/ModelUnwrap.h"
#include "model/SurfaceLines.h"
#include "model/SurfaceMaterial.h"

#include <QDir>
#include <QElapsedTimer>
#include <QPainter>
#include <QTextStream>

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
    CHECK(at(maps.fine, 0.165, 0.165) == 0 && at(maps.fine, 0.022, 0.165) > 120 && at(maps.coarse, 0.024, 0.165) > 10);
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
} // namespace

int runModelMaterialChecks()
{
    if (wants("shapes"))
        shapes();
    if (wants("materials"))
        materials();
    if (wants("wears"))
        wears();
    return s_failed;
}
