// Checks for Paper Model (3D > Paper Model): PEP_ONLY_MAKER=1 PEP_MAKER=paper layerops, pictures with PEP_MAKER_SHOTS=<dir>,
// models of your own with PEP_PAPER_MODELS=<folder>.
#include "PaperChecks.h"

#include "CanvasView.h"
#include "CraftPattern.h"
#include "Document.h"
#include "Lessons.h"
#include "MainWindow.h"
#include "Pages.h"
#include "PaperModel.h"
#include "PaperModelData.h"
#include "dialogs/MaskCanvas.h"
#include "dialogs/PaperModelDialog.h"
#include "model/ModelDoc.h"
#include "model/ModelImport.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QTemporaryDir>
#include <QTextStream>
#include <QtTest/QTest>

#include <cmath>
#include <set>

using namespace PaperModel;

namespace {
int s_failed = 0;

void check(bool ok, const char* what, int line)
{
    if (ok)
        return;
    ++s_failed;
    QTextStream(stdout) << "FAILED (paper, line " << line << "): " << what << "\n";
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

std::shared_ptr<Model3d> box(float w, float h, float d, int cuts = 1)
{
    auto m = std::make_shared<Model3d>();
    m->name = "Box";
    m->materials.resize(1);
    auto side = [&](const QVector3D& o, const QVector3D& u, const QVector3D& v, int cell) { // o = its bottom left, seen from outside
        for (int y = 0; y < cuts; ++y)
            for (int x = 0; x < cuts; ++x) {
                const int first = int(m->points.size());
                QVector<QVector2D> at;
                for (const auto& [i, k] : {std::pair{0, 0}, {1, 0}, {1, 1}, {0, 1}}) {
                    const float s = float(x + i) / cuts, t = float(y + k) / cuts;
                    m->points << o + u * s + v * t;
                    at << QVector2D((float(cell % 3) + s) / 3, (float(cell / 3) + 1 - t) / 2);
                }
                for (const auto& c : {std::array<int, 3>{0, 1, 2}, {0, 2, 3}}) {
                    Model3d::Triangle f;
                    for (int k = 0; k < 3; ++k) {
                        f.v[k] = first + c[size_t(k)];
                        m->uvs << at[c[size_t(k)]];
                        m->normals << QVector3D::crossProduct(u, v).normalized();
                    }
                    m->triangles << f;
                }
            }
    };
    const QVector3D x(w, 0, 0), y(0, h, 0), z(0, 0, d);
    side(z, x, y, 0);           // front
    side(z + x, -z, y, 1);      // right
    side(x, -x, y, 2);          // back
    side({}, z, y, 3);          // left
    side(z + y, x, -z, 4);      // top
    side({}, x, z, 5);          // bottom
    m->finish();
    return m;
}

// A ball of many triangles.
std::shared_ptr<Model3d> ball(int rings)
{
    auto m = std::make_shared<Model3d>();
    m->materials.resize(1);
    const int n = rings * 2;
    for (int r = 0; r <= rings; ++r)
        for (int i = 0; i < n; ++i) {
            const double a = r * kPi / rings, b = i * 2 * kPi / n;
            m->points << QVector3D(float(std::sin(a) * std::cos(b)), float(std::cos(a)), float(-std::sin(a) * std::sin(b)));
        }
    for (int r = 0; r < rings; ++r)
        for (int i = 0; i < n; ++i) {
            const int a = r * n + i, b = r * n + (i + 1) % n;
            for (const auto& c : {std::array<int, 3>{a, a + n, b + n}, {a, b + n, b}}) {
                Model3d::Triangle f;
                for (int k = 0; k < 3; ++k) {
                    f.v[k] = c[size_t(k)];
                    m->uvs << QVector2D(0, 0);
                    m->normals << m->points[f.v[k]];
                }
                m->triangles << f;
            }
        }
    m->finish();
    return m;
}

QImage letters()
{
    QImage img(900, 600, QImage::Format_RGB32);
    QPainter p(&img);
    QFont f("Arial");
    f.setPixelSize(220);
    f.setBold(true);
    p.setFont(f);
    const QColor colors[] = {QColor(230, 80, 70), QColor(70, 150, 230), QColor(250, 200, 60), QColor(90, 180, 90), QColor(170, 110, 210), QColor(240, 150, 60)};
    for (int i = 0; i < 6; ++i) {
        const QRect r(i % 3 * 300, i / 3 * 300, 300, 300);
        p.fillRect(r, colors[i]);
        p.setPen(Qt::white);
        p.drawText(r, Qt::AlignCenter, QString("FRBLTU"[i]));
        p.fillRect(QRect(r.topLeft(), QSize(60, 60)), Qt::black); // top left of every side
    }
    return img;
}
} // namespace

class PaperChecks
{
public:
    static void sound(const Plan& p);
    static void shapes();
    static void hand();
    static void window();
    static void real();
};

// What has to be true for every paper model, or it can't be built.
void PaperChecks::sound(const Plan& p)
{
    const Plan::Data& d = *p.m;
    const size_t n = d.faces.size();
    double paper = 0, model = 0, longest = 0;
    bool lengths = true, facing = true, inside = true, meet = true;
    for (size_t f = 0; f < n; ++f) {
        const auto& t = d.flat[f];
        double e[3];
        for (size_t k = 0; k < 3; ++k) {
            const auto &a = d.points[size_t(d.faces[f].v[k])], &b = d.points[size_t(d.faces[f].v[(k + 1) % 3])];
            e[k] = (b - a).length() * d.scale;
            longest = std::max(longest, e[k]);
            lengths = lengths && std::abs(std::hypot(t[(k + 1) % 3].x() - t[k].x(), t[(k + 1) % 3].y() - t[k].y()) - e[k]) < 0.01;
            inside = inside && t[k].x() > d.margin - 0.01 && t[k].y() > d.margin - 0.01 && t[k].x() < p.paper.width() - d.margin + 0.01 && t[k].y() < p.paper.height() - d.margin + 0.01;
            const int s = int(f * 3 + k), o = d.twin[size_t(s)];
            if (d.fold[size_t(s)])
                meet = meet && o >= 0 && QLineF(d.from(s), d.to(o)).length() < 0.1 && QLineF(d.to(s), d.from(o)).length() < 0.1;
        }
        const double area = (t[1].x() - t[0].x()) * (t[2].y() - t[0].y()) - (t[1].y() - t[0].y()) * (t[2].x() - t[0].x());
        facing = facing && area < 0.001; // counter-clockwise as seen on the page: not mirrored
        paper -= area / 2;
        const double s = (e[0] + e[1] + e[2]) / 2;
        model += std::sqrt(std::max(0., s * (s - e[0]) * (s - e[1]) * (s - e[2])));
    }
    CHECK(lengths);
    CHECK(facing);
    CHECK(inside);
    CHECK(meet);
    CHECK(std::abs(paper - model) < 0.001 * model + 0.1);
    // Nothing lies over anything else, tabs included. Drawn small, every shape counts up the dots it covers.
    const double k = 3;
    for (int page = 0; page < p.sheets(); ++page) {
        const int w = int(p.paper.width() * k), h = int(p.paper.height() * k);
        std::vector<int> owner(size_t(w * h), -1);
        int twice = 0, any = 0;
        auto cover = [&](const QPointF* q, int count, int id) {
            const QRectF r = QPolygonF(QVector<QPointF>(q, q + count)).boundingRect();
            for (int y = std::max(0, int(r.top() * k)); y <= std::min(h - 1, int(r.bottom() * k)); ++y)
                for (int x = std::max(0, int(r.left() * k)); x <= std::min(w - 1, int(r.right() * k)); ++x) {
                    const QPointF at((x + 0.5) / k, (y + 0.5) / k);
                    bool in = true;
                    double sign = 0;
                    for (int i = 0; i < count && in; ++i) {
                        const QPointF a = q[i], b = q[(i + 1) % count];
                        const double l = std::hypot(b.x() - a.x(), b.y() - a.y());
                        if (l < 1e-6)
                            continue;
                        const double v = ((b.x() - a.x()) * (at.y() - a.y()) - (b.y() - a.y()) * (at.x() - a.x())) / l;
                        if (sign == 0)
                            sign = v > 0 ? 1 : -1;
                        in = v * sign > 0.08; // (well inside)
                    }
                    if (!in)
                        continue;
                    ++any;
                    int& o = owner[size_t(y * w + x)];
                    twice += o >= 0 && o != id;
                    o = id;
                }
        };
        int id = 0;
        for (const auto& c : d.pieces)
            if (c.page == page) {
                for (int f : c.faces)
                    cover(d.flat[size_t(f)].data(), 3, id++);
                for (const auto& t : c.tabs) {
                    cover(t.p, 4, id++);
                    for (const QPointF& q : t.p)
                        inside = inside && q.x() > d.margin - 0.5 && q.y() > d.margin - 0.5 && q.x() < p.paper.width() - d.margin + 0.5 && q.y() < p.paper.height() - d.margin + 0.5;
                }
            }
        CHECK(any > 0);
        CHECK(twice == 0);
    }
    CHECK(inside); // (tabs too)
    // Every edge is folded, open, or glued with at most one tab; every part is on a page and goes around once.
    std::set<int> tabs;
    for (const auto& c : d.pieces) {
        CHECK(c.page >= 0 && c.page < p.sheets() && !c.cuts.empty());
        for (const auto& t : c.tabs) {
            CHECK(!d.fold[size_t(t.edge)] && d.twin[size_t(t.edge)] >= 0);
            CHECK(tabs.insert(t.edge).second && !tabs.count(d.twin[size_t(t.edge)]));
        }
    }
    int cut = 0;
    for (size_t e = 0; e < n * 3; ++e)
        cut += !d.fold[e] && d.twin[e] > int(e);
    CHECK(cut == p.glued);
}

void PaperChecks::shapes()
{
    const auto cube = std::make_shared<const Source>(box(2, 2, 2), std::vector<QImage>{letters()});
    PlanPtr p = make(cube, {{"size", 50}, {"paper", 1}});
    CHECK(p != nullptr);
    if (!p)
        return;
    sound(*p);
    CHECK(p->parts == 1 && p->faces == 6 && p->glued == 7 && p->sheets() == 1 && p->pages == 2 && !p->reduced);
    CHECK(p->m->pieces[0].tabs.size() == 7 && p->m->pieces[0].cuts.size() == 1);
    CHECK(std::abs(p->size[0] - 50) < 0.01 && std::abs(p->size[2] - 50) < 0.01);
    for (const auto& c : p->m->folds)
        CHECK(c.crease == Away || c.crease == Level);
    shot(p->render(0, 150), "paper-cube");
    shot(p->render(1, 150), "paper-cube-guide");
    shot(p->picture(Plan::Finished, 30, 20, QSize(600, 600)), "paper-cube-finished");
    // The paint is where it belongs, and not mirrored: each corner of a side has the color of its texture.
    {
        const QImage img = p->render(0, 200, Plan::Colors), tex = letters();
        int wrong = 0, seen = 0;
        for (size_t f = 0; f < p->m->faces.size(); ++f) {
            const auto& t = p->m->flat[f];
            const auto model = cube->data().model;
            const QVector2D* uv = model->uvs.constData() + p->m->faces[f].orig * 3;
            for (const auto& b : {std::array<double, 3>{0.8, 0.1, 0.1}, {0.1, 0.8, 0.1}, {0.1, 0.1, 0.8}, {0.34, 0.33, 0.33}}) {
                const QPointF at = (t[0] * b[0] + t[1] * b[1] + t[2] * b[2]) * (200 / 25.4);
                const QVector2D u = uv[0] * float(b[0]) + uv[1] * float(b[1]) + uv[2] * float(b[2]);
                const QRgb a = img.pixel(at.toPoint()), want = tex.pixel(int(u.x() * 900), int(u.y() * 600));
                ++seen;
                wrong += std::abs(qRed(a) - qRed(want)) + std::abs(qGreen(a) - qGreen(want)) + std::abs(qBlue(a) - qBlue(want)) > 40;
            }
        }
        CHECK(seen == 48 && wrong <= 2);
    }
    // Larger than the paper: the sides are cut, and still fit.
    p = make(cube, {{"size", 400}, {"paper", 0}, {"guide", false}});
    CHECK(p && p->parts > 6 && p->pages == p->sheets());
    if (p)
        sound(*p);
    // No tabs, numbers beside the parts.
    p = make(cube, {{"size", 50}, {"tabs", false}, {"numbers", 1}});
    CHECK(p && p->m->pieces[0].tabs.empty() && p->glued == 7);

    // A box of many small triangles is still a box, also when it is worked out again from its surface.
    const auto fine = std::make_shared<const Source>(box(3, 1, 2, 12), std::vector<QImage>{letters()});
    p = make(fine, {{"size", 90}, {"faces", 12}, {"paper", 1}});
    CHECK(p && p->reduced && p->faces == 6 && p->parts == 1);
    if (p) {
        sound(*p);
        CHECK(std::abs(p->size[0] - 90) < 0.1 && std::abs(p->size[1] - 30) < 0.1);
        shot(p->render(0, 150), "paper-box");
        shot(p->picture(Plan::Finished, 30, 20, QSize(600, 600)), "paper-box-finished");
    }

    // A ball: fewer faces, still closed.
    const auto round = std::make_shared<const Source>(ball(40), std::vector<QImage>{});
    for (const int part : {0, 14, 6})
        for (const int faces : {40, 200, 600}) {
            p = make(round, {{"size", 150}, {"faces", faces}, {"paper", 1}, {"partFaces", part}});
            CHECK(p && p->reduced && int(p->m->faces.size()) <= faces && int(p->m->faces.size()) > faces - 4);
            if (!p)
                continue;
            CHECK(std::none_of(p->m->twin.begin(), p->m->twin.end(), [](int t) { return t < 0; }));
            sound(*p);
            for (const auto& c : p->m->pieces)
                CHECK(part == 0 || c.flats <= part);
            QTextStream(stdout) << "  ball " << faces << " faces, part " << part << ": " << p->parts << " parts, " << p->sheets() << " pages\n";
            shot(p->render(0, 110), QString("paper-ball-%1-%2").arg(faces).arg(part));
        }
    CHECK(make(round, {}, [](int) { return false; }) == nullptr);

    // Loose pieces: one that is hidden inside, one that is tiny.
    auto loose = ball(12);
    const auto add = [&](float size, const QVector3D& to) {
        const auto b = box(size, size, size);
        const int first = int(loose->points.size());
        for (const QVector3D& v : b->points)
            loose->points << v + to;
        for (Model3d::Triangle t : b->triangles) {
            for (int& v : t.v)
                v += first;
            loose->triangles << t;
        }
        loose->uvs += b->uvs;
        loose->normals += b->normals;
    };
    add(0.5f, {-0.25f, -0.25f, -0.25f});
    add(0.02f, {1.2f, 0, 0});
    add(0.4f, {1.3f, 0, 0});
    loose->finish();
    const auto many = std::make_shared<const Source>(loose, std::vector<QImage>{});
    p = make(many, {{"size", 200}});
    CHECK(p && p->inside == 1 && p->tooSmall == 1);
    p = make(many, {{"size", 200}, {"hidden", false}, {"small", 0}});
    CHECK(p && p->inside == 0 && p->tooSmall == 0);
}

void PaperChecks::hand()
{
    const auto cube = std::make_shared<const Source>(box(2, 2, 2), std::vector<QImage>{});
    const QJsonObject s = {{"size", 50}, {"paper", 1}};
    const PlanPtr p = make(cube, s);
    int fold = -1;
    for (size_t e = 0; e < p->m->fold.size() && fold < 0; ++e)
        if (p->m->fold[e] && p->m->crease(int(e)) != Level)
            fold = int(e);
    const QPointF middle = (p->m->from(fold) + p->m->to(fold)) / 2;
    const int found = p->edgeAt(0, middle + QPointF(0.4, 0.3), 2);
    CHECK((found == fold || found == p->m->twin[size_t(fold)]) && p->isFold(found) && !p->isOpen(found));
    CHECK(p->edgeAt(0, QPointF(1, 1), 2) == -1);
    auto with = [&](QJsonObject o, const QJsonObject& more) {
        for (auto it = more.begin(); it != more.end(); ++it)
            o[it.key()] = it.value();
        return o;
    };
    const PlanPtr cut = make(cube, with(s, p->changed(found)));
    CHECK(cut && cut->parts == 2 && cut->glued == 8 && !cut->isFold(found));
    sound(*cut);
    const PlanPtr back = make(cube, with(s, cut->changed(found)));
    CHECK(back && back->parts == 1 && back->glued == 7 && back->isFold(found) && back->refused == 0);
    // Other faces: the changes don't belong to them, and nothing breaks.
    CHECK(make(cube, with({{"size", 500}, {"paper", 1}}, cut->changed(found))) != nullptr);
    // A join that can't be: the parts would lie over each other.
    int refused = 0;
    for (size_t e = 0; e < p->m->fold.size(); ++e)
        if (!p->m->fold[e] && p->m->twin[e] > int(e))
            refused += make(cube, with(s, p->changed(int(e))))->refused;
    CHECK(refused == 7);
}

void PaperChecks::window()
{
    QSettings().remove("dialogs/paperModel");
    QTemporaryDir dir;
    MainWindow w;
    w.resize(1500, 950);
    w.show();
    std::unique_ptr<Document> robot = Lessons::practice("robot");
    CHECK(robot && robot->model());
    if (!robot || !robot->model())
        return;
    std::vector<QImage> colors;
    for (int i = 0; i < robot->model()->materials.size(); ++i)
        colors.push_back(ModelDoc::texture(robot.get(), i, Model3d::Color));
    PaperModelDialog d(std::make_shared<const Source>(robot->model(), colors), "Robot", dir.path());
    d.resize(1250, 860);
    d.show();
    d.waitForTest();
    CHECK(d.plan() && d.plan()->parts > 1);
    sound(*d.plan());
    shot(d.grab().toImage(), "paper-window-pages");
    // Turning the model
    d.set("show", 1);
    d.waitForTest();
    shot(d.grab().toImage(), "paper-window-parts");
    const QImage before = d.canvas()->picture();
    emit d.canvas()->pressed(QPointF(300, 300), {});
    emit d.canvas()->dragged(QPointF(500, 300));
    emit d.canvas()->released(QPointF(500, 300));
    d.waitForTest();
    CHECK(d.canvas()->picture() != before && !d.changedByHand());
    d.set("show", 2);
    d.waitForTest();
    shot(d.grab().toImage(), "paper-window-finished");
    d.showPage(0);
    d.waitForTest();
    // Clicking on a fold cuts, clicking again joins.
    const PlanPtr p = d.plan();
    int fold = -1;
    for (size_t e = 0; e < p->m->fold.size() && fold < 0; ++e)
        if (p->m->fold[e] && p->m->crease(int(e)) != Level && p->m->pieces[size_t(p->m->pieceOf[e / 3])].page == 0)
            fold = int(e);
    const double k = d.canvas()->picture().width() / p->paper.width();
    const QPointF at = (p->m->from(fold) + p->m->to(fold)) / 2 * k;
    {
        const QPointF to = d.canvas()->toWidget(at).toPoint();
        QMouseEvent move(QEvent::MouseMove, to, d.canvas()->mapToGlobal(to), Qt::NoButton, Qt::NoButton, {});
        QApplication::sendEvent(d.canvas(), &move);
    }
    CHECK(d.m_edge >= 0);
    shot(d.grab().toImage(), "paper-window-hover");
    QTest::mouseClick(d.canvas(), Qt::LeftButton, {}, d.canvas()->toWidget(at).toPoint());
    d.waitForTest();
    CHECK(d.changedByHand() && d.plan() != p && d.plan()->glued == p->glued + 1);
    sound(*d.plan());
    // Joining two parts that don't fit beside each other is refused, and nothing changes.
    {
        const PlanPtr now = d.plan();
        const auto settings = d.m_hand;
        for (size_t e = 0; e < now->m->fold.size(); ++e) {
            if (now->m->fold[e] || now->m->twin[e] < 0 || now->m->pieceOf[e / 3] != now->m->pieceOf[size_t(now->m->twin[e] / 3)] || now->m->pieces[size_t(now->m->pieceOf[e / 3])].page != 0)
                continue;
            d.change((now->m->from(int(e)) + now->m->to(int(e))) / 2); // (two edges of the same part)
            d.waitForTest();
            CHECK(d.m_hand == settings && d.m_hint->text().startsWith("These two") && d.plan()->parts == now->parts);
            break;
        }
    }
    d.set("faces", 150); // (other faces: forgotten)
    d.waitForTest();
    CHECK(d.plan()->refused == 0);
    // Files
    CHECK(d.savePdf(dir.filePath("robot.pdf")) && QFileInfo(dir.filePath("robot.pdf")).size() > 10000);
    if (const QString out = qEnvironmentVariable("PEP_MAKER_SHOTS"); !out.isEmpty()) {
        QFile::remove(out + "/paper-robot.pdf");
        QFile::copy(dir.filePath("robot.pdf"), out + "/paper-robot.pdf");
    }
    QString why;
    const QStringList svg = d.saveCuts(dir.filePath("robot.svg"), &why), dxf = d.saveCuts(dir.filePath("robot.dxf"), &why);
    CHECK(why.isEmpty() && svg.size() == d.plan()->sheets() && dxf.size() == svg.size());
    for (const QString& f : dxf)
        CHECK(QFileInfo(dir.filePath(f)).size() > 3000);
    if (const QString out = qEnvironmentVariable("PEP_MAKER_SHOTS"); !out.isEmpty())
        for (const QString& f : svg + dxf)
            QFile::copy(dir.filePath(f), out + "/" + f);
    d.saveCuts(dir.filePath("no/such/robot.svg"), &why);
    CHECK(!why.isEmpty());
    // As a document
    const PlanPtr q = d.plan();
    w.placePages(q->paper, q->pages, "Paper Model", [&](int page, double dpi) {
        return std::vector<LayerPtr>{Layer::createPixelLayer("Paint", q->render(page, dpi, Plan::Colors)), Layer::createPixelLayer("Cut Lines", q->render(page, dpi, Plan::Lines))};
    });
    Document* doc = w.currentView()->document();
    CHECK(Pages::count(doc) == q->pages && doc->root()->children.size() == 3 && doc->isModified());
}

void PaperChecks::real()
{
    const QString folder = qEnvironmentVariable("PEP_PAPER_MODELS");
    if (folder.isEmpty())
        return;
    for (const QFileInfo& f : QDir(folder).entryInfoList(QDir::Files)) {
        QString why;
        const auto model = ModelImport::read(f.filePath(), &why);
        if (!model) {
            QTextStream(stdout) << "  " << f.fileName() << ": " << why << "\n";
            continue;
        }
        std::vector<QImage> colors;
        for (const auto& m : model->materials)
            colors.push_back(ModelDoc::picture(m.maps[Model3d::Color]));
        QElapsedTimer t;
        t.start();
        const auto source = std::make_shared<const Source>(model, colors);
        const qint64 opened = t.restart();
        {
            std::vector<Face> faces = source->data().faces;
            const std::vector<int> twin = twinsOf(faces, false);
            QTextStream(stdout) << "  " << f.fileName() << ": " << source->data().pieces << " pieces, " << std::count(twin.begin(), twin.end(), -1) << " open edges\n";
        }
        for (const int faces : {200, 600}) {
            t.restart();
            const PlanPtr p = make(source, {{"size", 200}, {"faces", faces}, {"small", 8}, {"partFaces", 14}, {"paper", 1}, {"title", f.completeBaseName()}});
            CHECK(p != nullptr);
            if (!p)
                continue;
            const qint64 made = t.restart();
            const QImage page = p->render(0, 145);
            const qint64 drawn = t.restart();
            int tabs = 0;
            for (const auto& c : p->m->pieces)
                tabs += int(c.tabs.size());
            QTextStream(stdout) << "  " << f.fileName() << " (" << model->triangles.size() << "), " << faces << ": opened " << opened << " ms, made " << made << " ms, page " << drawn << " ms; "
                                << p->parts << " parts, " << p->faces << " faces, " << p->sheets() << " pages, " << p->glued << " edges, " << tabs << " tabs, left out " << p->inside << " + " << p->tooSmall << "\n";
            sound(*p);
            const QString name = "paper-" + f.completeBaseName() + "-" + QString::number(faces);
            shot(page, name);
            shot(p->render(p->pages - 1, 110), name + "-guide");
            shot(p->picture(Plan::Finished, 30, 15, QSize(900, 900)), name + "-finished");
        }
    }
}

int PaperCheck::run()
{
    s_failed = 0;
    const QStringList only = qEnvironmentVariable("PEP_MAKER").split(',', Qt::SkipEmptyParts);
    if (!only.isEmpty() && !only.contains("paper"))
        return 0;
    QElapsedTimer t;
    t.start();
    PaperChecks::shapes();
    QTextStream(stdout) << "  shapes " << t.elapsed() << " ms\n";
    PaperChecks::hand();
    PaperChecks::real();
    PaperChecks::window();
    QTextStream(stdout) << "maker paper: " << t.elapsed() << " ms\n";
    return s_failed;
}
