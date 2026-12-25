// Checks for the files of other programs: Krita, Paint.NET, CorelDRAW, InDesign, EPS, JPEG 2000, and 3D files (USD, Maya,
// ZBrush). fixtures/files holds small files made for this (paintnet.pdn is from pypdn, MIT license).
// PEP_FORMATS=<parts>, PEP_FORMAT_SHOTS=<dir>; PEP_FORMAT_FILES=<folder> opens everything in a folder of real files.
#include "Document.h"
#include "ExtraFormats.h"
#include "FileFormats.h"
#include "Layer.h"
#include "MainWindow.h"
#include "Pdf.h"
#include "PhotoLibrary.h"
#include "SmartObject.h"
#include "TextEngine.h"
#include "formats/DocReader.h"
#include "formats/Jpeg2000.h"
#include "formats/LayeredFiles.h"
#include "model/ModelImport.h"

#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QPainter>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QTextStream>
#include <QtEndian>

#include <functional>
#include <memory>

class FormatUiChecks
{
public:
    static QString filter() { return MainWindow::openFilter(); }
};

namespace {
int s_failed = 0;
void check(bool ok, const char* what, int line)
{
    if (ok)
        return;
    ++s_failed;
    QTextStream(stdout) << "FAILED (formats, line " << line << "): " << what << "\n";
}
#define CHECK(x) check((x), #x, __LINE__)

QString fixture(const QString& name) { return QStringLiteral(PEP_FIXTURES) + "/files/" + name; }

void shot(const QImage& img, const QString& name)
{
    if (const QString dir = qEnvironmentVariable("PEP_FORMAT_SHOTS"); !dir.isEmpty()) {
        QDir().mkpath(dir);
        img.save(dir + "/" + name + ".png");
    }
}

std::unique_ptr<Document> open(const QString& path)
{
    QString error;
    std::unique_ptr<Document> d(Document::load(path, &error));
    if (!d)
        QTextStream(stdout) << QFileInfo(path).fileName() << ": " << error << "\n";
    else
        shot(d->composite8(), QFileInfo(path).fileName());
    return d;
}

int count(const Layer* l, const std::function<bool(const Layer&)>& what)
{
    int n = 0;
    for (const auto& c : l->children)
        n += int(what(*c)) + count(c.get(), what);
    return n;
}

bool put(const QString& path, const QByteArray& data)
{
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
}

bool near(QColor a, QColor b, int by = 6)
{
    return std::abs(a.red() - b.red()) <= by && std::abs(a.green() - b.green()) <= by && std::abs(a.blue() - b.blue()) <= by;
}

void layered()
{
    if (const auto d = open(fixture("rgb16.kra")); CHECK(d != nullptr), d) {
        CHECK(d->size() == QSize(300, 200) && qRound(d->dpi()) == 144);
        CHECK(count(d->root(), [](const Layer& l) { return l.name == "Circle multiply" && l.blend == BlendMode::Multiply; }) == 1);
        CHECK(count(d->root(), [](const Layer& l) { return l.isGroup; }) == 1);
        CHECK(count(d->root(), [](const Layer& l) { return l.clipped; }) == 1);
        CHECK(count(d->root(), [](const Layer& l) { return !l.mask.isNull(); }) == 1);
        CHECK(!d->isPsd() && !FileFormats::canWrite("kra")); // (Save asks for a new file, the original stays)
    }
    CHECK(open(fixture("gray8.kra")) != nullptr);
    if (const auto d = open(fixture("paintnet.pdn")); CHECK(d != nullptr), d)
        CHECK(d->layerCount() >= 1 && !d->composite8().isNull());
    CHECK(!LayeredFiles::preview(fixture("rgb16.kra")).isNull() && !ExtraFormats::thumbnail(fixture("rgb16.kra"), QSize(100, 100)).isNull());
    CHECK(FormatUiChecks::filter().contains("*.kra") && FormatUiChecks::filter().contains("*.jp2") && FormatUiChecks::filter().contains("*.ma"));

    // Damaged files are refused with a reason.
    const QTemporaryDir dir;
    for (const char* name : {"rgb16.kra", "paintnet.pdn", "coreldraw17.cdr", "indesign.idml"}) {
        QFile f(fixture(name));
        CHECK(f.open(QIODevice::ReadOnly));
        const QByteArray all = f.readAll();
        for (int part = 1; part < 6; ++part) {
            QByteArray cut = part < 4 ? all.left(all.size() * part / 4) : all;
            if (part >= 4)
                for (qsizetype i = part * 37; i < cut.size(); i += 211)
                    cut[i] = char(cut[i] ^ 0x5a);
            put(dir.filePath(name), cut);
            QString error;
            const std::unique_ptr<Document> d(Document::load(dir.filePath(name), &error));
            CHECK(d || !error.isEmpty());
        }
    }
    QString error;
    put(dir.filePath("a.c4d"), "QC4DC4D6");
    CHECK(!std::unique_ptr<Document>(Document::load(dir.filePath("a.c4d"), &error)) && error.contains("Export"));

    // Placed into another document
    Document doc(QSize(400, 300));
    CHECK(SmartObjects::placeFile(&doc, fixture("rgb16.kra"), &error) && doc.activeLayer()->smart);
}

void helper()
{
    if (!DocReader::available()) {
        QTextStream(stdout) << "formats: the helper for documents isn't there, its checks were left out\n";
        CHECK(!qEnvironmentVariableIsSet("PEP_FORMATS_ALL"));
        return;
    }
    if (const auto d = open(fixture("coreldraw17.cdr")); CHECK(d != nullptr), d)
        CHECK(count(d->root(), [](const Layer& l) { return l.text != nullptr; }) >= 1);
    if (const auto d = open(fixture("indesign.idml")); CHECK(d != nullptr), d) {
        CHECK(d->pageList() && d->pageList()->pages.size() == 2);
        CHECK(count(d->root(), [](const Layer& l) { return l.shape != nullptr; }) >= 1);
        CHECK(count(d->root(), [](const Layer& l) { return l.text && l.text->text.contains("Hello page"); }) == 1);
        const QImage img = d->composite8();
        CHECK(near(img.pixelColor(img.width() * 7 / 30, img.height() * 6 / 20), Qt::red, 20)); // (the red box)
        CHECK(near(img.pixelColor(img.width() * 7 / 30, img.height() * 18 / 20), Qt::white, 6));
    }
    if (!Pdf::available()) { // (EPS needs it)
        CHECK(!qEnvironmentVariableIsSet("PEP_FORMATS_ALL"));
        return;
    }
    const QTemporaryDir dir;
    put(dir.filePath("a.eps"), "%!PS-Adobe-3.0 EPSF-3.0\n%%BoundingBox: 0 0 100 50\n%%EndComments\n"
                               "1 0 0 setrgbcolor 10 10 30 30 rectfill\n0 0 1 setrgbcolor newpath 75 25 15 0 360 arc fill\nshowpage\n%%EOF\n");
    if (const auto d = open(dir.filePath("a.eps")); CHECK(d != nullptr), d) {
        const QImage img = d->composite8();
        CHECK(std::abs(img.width() - 2 * img.height()) < 4);
        CHECK(near(img.pixelColor(img.width() / 4, img.height() / 2), Qt::red) && near(img.pixelColor(img.width() * 3 / 4, img.height() / 2), Qt::blue));
        CHECK(img.pixelColor(2, 2).alpha() == 0);
    }
}

void jpeg2000()
{
    const QTemporaryDir dir;
    QImage img(200, 120, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    p.fillRect(0, 0, 100, 120, QColor(200, 40, 10));
    p.fillRect(100, 0, 60, 120, QColor(10, 90, 220));
    p.end();
    Document doc(QSize(200, 120));
    doc.root()->addChild(Layer::createPixelLayer("Layer 1", img));
    doc.refresh();
    QString error;
    for (int quality : {100, 60}) {
        const QString path = dir.filePath(QString("q%1.jp2").arg(quality));
        CHECK(doc.save(path, quality, &error, true));
        const auto back = open(path);
        CHECK(back && back->size() == img.size());
        if (!back)
            continue;
        const QImage got = back->composite8();
        CHECK(near(got.pixelColor(50, 60), QColor(200, 40, 10), quality == 100 ? 0 : 6) && near(got.pixelColor(130, 60), QColor(10, 90, 220), quality == 100 ? 0 : 6));
        CHECK(got.pixelColor(180, 60).alpha() < 8);
        CHECK(ExtraFormats::thumbnail(path, QSize(64, 64)).width() == 64);
    }
    // A picture with detail everywhere: lower quality makes a smaller file. (Flat areas are as small without any loss.)
    QImage noise(200, 120, QImage::Format_RGB32);
    QRandomGenerator dice(7);
    for (int y = 0; y < noise.height(); ++y)
        for (int x = 0; x < noise.width(); ++x)
            noise.setPixel(x, y, 0xff000000u | dice.generate());
    CHECK(Jpeg2000::write(noise, dir.filePath("n60.jp2"), 60, {}, &error) && Jpeg2000::write(noise, dir.filePath("n100.jp2"), 100, {}, &error));
    CHECK(QFileInfo(dir.filePath("n60.jp2")).size() < QFileInfo(dir.filePath("n100.jp2")).size() / 2);
}

// ---------------------------------------------------------------------------------------------------------------- 3D

std::shared_ptr<Model3d> model(const QString& path)
{
    QString error;
    auto m = ModelImport::read(path, &error);
    if (!m)
        QTextStream(stdout) << QFileInfo(path).fileName() << ": " << error << "\n";
    return m;
}

bool roughly(const QVector3D& a, const QVector3D& b, float by = 0.01f) { return (a - b).length() < by; }

void usd()
{
    if (!DocReader::available())
        return;
    // The sizes come from Pixar's own reader: references, variants, copies, turned and scaled parts, Z up.
    QVector3D low, high;
    for (const char* name : {"scene.usda", "scene.usdc", "scene.usdz"}) {
        const auto m = model(fixture(name));
        CHECK(m != nullptr);
        if (!m)
            continue;
        CHECK(m->parts.size() == 16 && m->triangles.size() == 9325);
        if (low.isNull())
            low = m->low, high = m->high;
        CHECK(roughly(m->low, low) && roughly(m->high, high));
        CHECK(roughly(high - low, QVector3D(14, 7.48173f, 11.4447f)));
        int pictures = 0;
        for (const Model3d::Material& k : m->materials)
            if (k.maps[Model3d::Color].found) {
                ++pictures;
                CHECK(k.hasUv && k.maps[Model3d::Roughness].channel == 1 && k.maps[Model3d::Metal].channel == 2);
            }
        CHECK(pictures == 1);
    }
}

const char* kMaya = R"(//Maya ASCII 2023 scene
requires maya "2023";
currentUnit -l centimeter -a degree -t film;
createNode transform -s -n "persp";
	setAttr ".v" no;
createNode transform -n "box";
	setAttr ".t" -type "double3" 10 0 0 ;
	setAttr ".r" -type "double3" 0 90 0 ;
createNode mesh -n "boxShape" -p "box";
	setAttr -k off ".v";
	setAttr -s 2 ".iog[0].og";
	setAttr ".iog[0].og[0].gcl" -type "componentList" 1 "f[0]";
	setAttr ".iog[0].og[1].gcl" -type "componentList" 1 "f[1]";
	setAttr ".uvst[0].uvsn" -type "string" "map1";
	setAttr -s 6 ".uvst[0].uvsp[0:5]" -type "float2" 0 0 1 0 1 1 0 1 2 0 2 1 ;
	setAttr -s 6 ".vt[0:5]"  0 0 0 2 0 0 2 1 0 0 1 0
		 4 0 0 4 1 0;
	setAttr ".pt[4]" -type "float3" 1 0 0 ;
	setAttr -s 7 ".ed[0:6]"  0 1 0 1 2 0 2 3 0 3 0 0 1 4 0 4 5 0 5 2 0;
	setAttr -s 2 -ch 8 ".fc[0:1]" -type "polyFaces"
		f 4 0 1 2 3
		mu 0 4 0 1 2 3
		f 4 4 5 6 -2
		mu 0 4 1 4 5 2;
createNode transform -n "ball" -p "box";
	setAttr ".s" -type "double3" 2 2 2 ;
createNode mesh -n "ballShape" -p "ball";
createNode polySphere -n "polySphere1";
	setAttr ".sa" 8;
	setAttr ".sh" 6;
createNode transform -n "hidden";
createNode mesh -n "hiddenShape" -p "hidden";
	setAttr ".io" yes;
createNode transform -n "cut";
createNode mesh -n "cutShape" -p "cut";
createNode polyExtrudeFace -n "polyExtrudeFace1";
createNode lambert -n "brick";
	setAttr ".c" -type "float3" 1 0 0 ;
createNode shadingEngine -n "brickSG";
createNode standardSurface -n "steel";
	setAttr ".sr" 0.25;
	setAttr ".m" 1;
createNode shadingEngine -n "steelSG";
createNode file -n "file1";
	setAttr ".ftn" -type "string" "sourceimages//steel_color.png";
connectAttr "polySphere1.out" "ballShape.i";
connectAttr "polySphere1.out" "polyExtrudeFace1.ip";
connectAttr "polyExtrudeFace1.out" "cutShape.i";
connectAttr "brick.oc" "brickSG.ss";
connectAttr "steel.oc" "steelSG.ss";
connectAttr "file1.oc" "steel.bc";
connectAttr "boxShape.iog.og[0]" "brickSG.dsm" -na;
connectAttr "boxShape.iog.og[1]" "steelSG.dsm" -na;
connectAttr "ballShape.iog" "steelSG.dsm" -na;
)";

void checkMaya(const std::shared_ptr<Model3d>& m, bool ball)
{
    CHECK(m != nullptr);
    if (!m)
        return;
    // The box is turned by 90 degrees around Y: its X goes into -Z.
    CHECK(m->parts.value(0) == "box" && m->triangles.size() >= 4);
    CHECK(roughly(m->points[m->triangles[0].v[0]], QVector3D(10, 0, 0)));
    float farthest = 0;
    int red = 0, steel = 0;
    for (int i = 0; i < m->triangles.size(); ++i) {
        const Model3d::Triangle& t = m->triangles[i];
        if (t.part != 0)
            continue;
        const Model3d::Material& k = m->materials[t.material];
        red += k.name == "brick" && k.color == QColor(Qt::red);
        steel += k.name == "steel" && k.metal == 1 && std::abs(k.roughness - 0.25f) < 0.01f && k.maps[Model3d::Color].path.endsWith("steel_color.png");
        for (int j : t.v)
            farthest = std::min(farthest, m->points[j].z());
        CHECK(roughly(m->normals[3 * i], QVector3D(1, 0, 0)));
    }
    CHECK(red == 2 && steel == 2);
    CHECK(std::abs(farthest + 5) < 0.01f); // (one point was moved)
    CHECK(m->uvs[0] == QVector2D(0, 1));
    if (ball) {
        CHECK(m->parts.size() == 2 && std::abs(m->high.y() - 2) < 0.01f);
        CHECK(!m->notes.filter("cut").isEmpty());
        // Seen from outside
        double volume = 0;
        for (const Model3d::Triangle& t : m->triangles)
            if (t.part == 1)
                volume += QVector3D::dotProduct(m->points[t.v[0]] - QVector3D(10, 0, 0),
                                                QVector3D::crossProduct(m->points[t.v[1]] - QVector3D(10, 0, 0), m->points[t.v[2]] - QVector3D(10, 0, 0)));
        CHECK(volume > 0);
    }
}

// The same box as a binary file, 32 or 64 bits wide.
struct MayaBinary {
    bool wide = false;
    template <class T> static QByteArray be(T v)
    {
        QByteArray b(sizeof(T), 0);
        qToBigEndian(v, b.data());
        return b;
    }
    static QByteArray text(const char* s) { return QByteArray(s) + '\0'; }
    QByteArray chunk(const char* tag, const QByteArray& data) const
    {
        QByteArray o = wide ? QByteArray(tag) + QByteArray(4, 0) + be(quint64(data.size())) : QByteArray(tag) + be(quint32(data.size()));
        o += data;
        const int round = wide ? 8 : 4;
        o += QByteArray((round - data.size() % round) % round, 0);
        return o;
    }
    QByteArray group(const char* kind, const QByteArray& inside) const { return chunk(wide ? "FOR8" : "FOR4", QByteArray(kind) + inside); }
    QByteArray node(const char* kind, const char* name, const char* parent, const QByteArray& inside) const
    {
        QByteArray crea = QByteArray(1, 0) + text(name);
        if (*parent)
            crea += text(parent);
        if (wide)
            crea += QByteArray(16, 7); // (its number, in newer versions)
        return group(kind, chunk("CREA", crea) + inside);
    }
    static QByteArray doubles(const char* name, std::initializer_list<double> v)
    {
        QByteArray b = text(name) + '\0';
        for (double d : v)
            b += be(d);
        return b;
    }
    static QByteArray floats(const char* name, std::initializer_list<float> v)
    {
        QByteArray b = text(name) + '\0';
        for (float d : v)
            b += be(d);
        return b;
    }
    QByteArray link(const char* a, const char* b) const { return chunk("CWFL", QByteArray(1, 0) + text(a) + text(b)); }

    QByteArray scene() const
    {
        QByteArray mesh = text("o") + '\0';
        const float points[] = {0, 0, 0, 2, 0, 0, 2, 1, 0, 0, 1, 0, 5, 0, 0, 4, 1, 0};
        mesh += be(quint32(18));
        for (float f : points)
            mesh += be(f);
        const quint32 edges[] = {0, 1, 1, 2, 2, 3, 3, 0, 1, 4, 4, 5, 5, 2};
        mesh += be(quint32(14));
        for (int i = 0; i < 14; ++i)
            mesh += be(edges[i] | (i % 2 ? 0 : 0x80000000u));
        mesh += be(quint32(8));
        for (quint32 e : {0u, 1u, 2u, 3u | 0x60000000u, 4u, 5u, 6u, 1u | 0xe0000000u})
            mesh += be(e);
        mesh += be(quint32(0)); // normals
        mesh += be(quint32(1)) + be(quint32(0)) + text("map1") + be(quint32(12));
        for (float f : {0.f, 0.f, 1.f, 0.f, 1.f, 1.f, 0.f, 1.f, 2.f, 0.f, 2.f, 1.f})
            mesh += be(f);
        mesh += be(quint32(8));
        for (qint32 i : {0, 1, 2, 3, 1, 4, 5, 2})
            mesh += be(i);
        auto faces = [&](const char* name, int f) { return chunk("CMP#", text(name) + '\0' + be(quint32(1)) + "CMDF" + be(quint32(1)) + be(f) + be(f)); };
        QByteArray all = group("HEAD", chunk("VERS", text(wide ? "2020" : "2011")));
        all += node("XFRM", "box", "", chunk("DBL3", doubles("t", {10, 0, 0})) + chunk("DBL3", doubles("r", {0, 1.5707963267948966, 0})));
        all += node("DMSH", "boxShape", "box", chunk("MESH", mesh) + faces("iog[0].og[0].gcl", 0) + faces("iog[0].og[1].gcl", 1));
        all += node("RLAM", "brick", "", chunk("FLT3", floats("c", {1, 0, 0})));
        all += node("SHAD", "brickSG", "", {});
        all += node("STDS", "standardSurface1", "", chunk("FLT ", floats("sr", {0.25f})) + chunk("FLT ", floats("m", {1})));
        all += node("SHAD", "steelSG", "", {});
        all += node("RTFT", "file1", "", chunk("STR ", text("ftn") + '\0' + text("sourceimages//steel_color.png")));
        all += group("CONN", link("brick.oc", "brickSG.ss") + link("standardSurface1.oc", "steelSG.ss") + link("file1.oc", "standardSurface1.bc") +
                                 link("boxShape.iog.og[0]", "brickSG.dsm") + link("boxShape.iog.og[1]", "steelSG.dsm"));
        return group("Maya", all);
    }
};

void maya()
{
    const QTemporaryDir dir;
    put(dir.filePath("a.ma"), kMaya);
    const auto m = model(dir.filePath("a.ma"));
    checkMaya(m, true);
    for (bool wide : {false, true}) {
        MayaBinary b;
        b.wide = wide;
        const QByteArray data = b.scene();
        put(dir.filePath("a.mb"), data);
        auto k = model(dir.filePath("a.mb"));
        if (k)
            for (Model3d::Material& x : k->materials)
                if (x.name == "standardSurface1")
                    x.name = "steel";
        checkMaya(k, false);
        for (int n = 1; n < 12; ++n) {
            QString error;
            put(dir.filePath("b.mb"), data.left(data.size() * n / 12));
            ModelImport::read(dir.filePath("b.mb"), &error);
            QByteArray other = data;
            for (qsizetype i = 40 + n; i < other.size(); i += 90 + n)
                other[i] = char(other[i] ^ 0xa5);
            put(dir.filePath("b.mb"), other);
            ModelImport::read(dir.filePath("b.mb"), &error);
        }
    }
}

template <class T> QByteArray le(std::initializer_list<T> v)
{
    QByteArray b;
    for (T x : v) {
        QByteArray one(sizeof(T), 0);
        qToLittleEndian(x, one.data());
        b += one;
    }
    return b;
}

// A list the way ZBrush packs it.
QByteArray packed(const QByteArray& data, quint32 item, bool plain)
{
    const quint32 n = quint32(data.size()) / item;
    QByteArray block;
    if (plain) {
        block = QByteArray(1, 1) + data + QByteArray(4, 0);
    } else {
        QByteArray rows;
        for (quint32 k = 0; k < item; ++k)
            for (quint32 i = 0; i < n; ++i)
                rows += data[qsizetype(i) * item + k];
        for (qsizetype i = 0; i < rows.size();) {
            qsizetype same = 1;
            while (i + same < rows.size() && same < 127 && rows[i + same] == rows[i])
                ++same;
            if (same > 1)
                block += char(same), block += rows[i];
            else
                block += char(255), block += rows[i];
            i += same;
        }
    }
    QByteArray record = le<quint32>({quint32(data.size()), item | item << 16, 1, 0x20000 / item * item, 2, quint32(block.size()), 0, 1}) + block;
    record = QByteArray::fromHex("03800100") + le<quint16>({6}) + le<quint32>({quint32(record.size()) + 10}) + record;
    return le<quint32>({0x400, item}) + QByteArray(1, 1) + le<quint32>({n, n}) + QByteArray(1, 0) + record;
}

void zbrush()
{
    const QTemporaryDir dir;
    // Two triangles and a quad; the tool has Y and Z upside down, and a finer level with more points before the faces.
    const QByteArray points = le<float>({0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 2, 0, 0, 2, 1, 0});
    QByteArray turned;
    for (qsizetype i = 0; i < points.size(); i += 4) {
        const float f = qFromLittleEndian<float>(points.constData() + i);
        turned += le<float>({(i / 4) % 3 ? -f : f});
    }
    const QByteArray faces = le<quint32>({0, 1, 2, 3, 1, 4, 5, 0xffffffffu, 1, 5, 2, 0xffffffffu});
    QByteArray places;
    for (int f = 0; f < 3; ++f)
        places += le<float>({0, 1, 1, 1, 1, 0, 0, 0});
    for (bool plain : {true, false}) {
        QByteArray file = QByteArray("ZBrush File.Copyright 1977-2022.PIXOLOGIC INC").leftJustified(0x4c, '\0') + QByteArray("LTZ\0", 4) + QByteArray(12, 0);
        file += packed(turned + turned, 12, plain) + packed(turned, 12, plain) + packed(faces, 16, plain) + packed(places, 32, plain);
        put(dir.filePath("a.ztl"), file);
        const auto m = model(dir.filePath("a.ztl"));
        CHECK(m != nullptr);
        if (!m)
            continue;
        CHECK(m->parts.size() == 1 && m->triangles.size() == 4 && roughly(m->low, {0, 0, 0}) && roughly(m->high, {2, 1, 0}));
        CHECK(roughly(m->normals[0], {0, 0, 1}) && m->materials[0].hasUv && m->uvs[0] == QVector2D(0, 1));
        for (int n = 1; n < 12; ++n) {
            QByteArray other = file;
            for (qsizetype i = 100 + n; i < other.size(); i += 30 + n)
                other[i] = char(other[i] ^ 0xa5);
            put(dir.filePath("b.ztl"), other);
            QString error;
            ModelImport::read(dir.filePath("b.ztl"), &error);
        }
    }
    auto block = [](quint32 kind, quint32 n, const QByteArray& data) { return le<quint32>({kind, quint32(data.size()) + 16, n, 0}) + data; };
    QByteArray goz = QByteArray("GoZb 1.0 ZBrush GoZ Binary").leftJustified(32, '.');
    goz += block(1, 1, QByteArray("Head") + '\0') + block(10001, 6, points) + block(20001, 3, faces) + block(25001, 3, places) + QByteArray(16, 0);
    put(dir.filePath("a.GoZ"), goz);
    const auto m = model(dir.filePath("a.GoZ"));
    CHECK(m && m->parts.value(0) == "Head" && m->triangles.size() == 4 && roughly(m->high, {2, 1, 0}));
}

// Real files: only that they open or say why not, and how long it takes.
void folder(const QString& path)
{
    QTextStream out(stdout);
    QDirIterator it(path, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString f = it.next();
        QElapsedTimer t;
        t.start();
        QString error;
        if (ModelImport::canRead(f)) {
            const auto m = ModelImport::read(f, &error);
            out << it.fileName() << ": " << (m ? QString("%1 triangles").arg(m->triangles.size()) : error.section('\n', 0, 0)) << ", " << t.elapsed() << " ms\n";
        } else if (LayeredFiles::handles(f) || Jpeg2000::handles(QFileInfo(f).suffix())) {
            const std::unique_ptr<Document> d(Document::load(f, &error));
            out << it.fileName() << ": " << (d ? QString("%1 layers").arg(d->layerCount()) : error.section('\n', 0, 0)) << ", " << t.elapsed() << " ms\n";
            if (d)
                shot(d->composite8(), it.fileName());
        }
        out.flush();
    }
}

} // namespace

int runFormatChecks()
{
    s_failed = 0;
    const auto wants = [](const char* part) {
        const QStringList only = qEnvironmentVariable("PEP_FORMATS").split(',', Qt::SkipEmptyParts);
        return only.isEmpty() || only.contains(part);
    };
    if (wants("layered"))
        layered();
    if (wants("helper"))
        helper();
    if (wants("jp2"))
        jpeg2000();
    if (wants("usd"))
        usd();
    if (wants("maya"))
        maya();
    if (wants("zbrush"))
        zbrush();
    if (const QString f = qEnvironmentVariable("PEP_FORMAT_FILES"); !f.isEmpty())
        folder(f);
    QTextStream(stdout) << (s_failed ? "format checks: FAILED " : "format checks: passed ") << s_failed << "\n";
    return s_failed;
}
