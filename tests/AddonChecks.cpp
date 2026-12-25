// Checks for Minecraft addons: the files, the models their textures belong to, painting on them, saving back.
#include "CanvasView.h"
#include "DocArea.h"
#include "Document.h"
#include "Layer.h"
#include "MainWindow.h"
#include "ToolBox.h"
#include "minecraft/Addon.h"
#include "model/ModelDoc.h"
#include "model/ModelView.h"
#include "panels/AddonPanel.h"

#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QListWidget>
#include <QPainter>
#include <QTemporaryDir>
#include <QTextStream>
#include <QtTest/QTest>

namespace {
int s_failed = 0;
void check(bool ok, const char* what, int line)
{
    if (ok)
        return;
    ++s_failed;
    QTextStream(stdout) << "FAILED (addon, line " << line << "): " << what << "\n";
}
#define CHECK(x) check((x), #x, __LINE__)

void shot(const QImage& img, const QString& name)
{
    const QString dir = qEnvironmentVariable("PEP_ADDON_SHOTS");
    if (dir.isEmpty())
        return;
    QDir().mkpath(dir);
    img.save(dir + "/" + name + ".png");
}

QByteArray png(const QImage& img)
{
    return Addon::encode(img, "a.png", {}, nullptr);
}

void put(const QString& path, const QByteArray& bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    CHECK(f.open(QIODevice::WriteOnly));
    f.write(bytes);
}

// Every side of the box in a color of its own, with a letter-like mark in its top left corner.
QImage boxTexture(int w, int h, int x, int y, int z)
{
    QImage img(w, h, QImage::Format_ARGB32);
    img.fill(Qt::transparent);
    QPainter p(&img);
    auto side = [&](int u, int v, int a, int b, QColor c) {
        p.fillRect(u, v, a, b, c);
        p.fillRect(u, v, 1, 1, Qt::white);
    };
    side(z, 0, x, z, QColor(200, 200, 40)); // up
    side(z + x, 0, x, z, QColor(120, 60, 200)); // down
    side(0, z, z, y, QColor(200, 40, 40)); // east
    side(z, z, x, y, QColor(40, 160, 60)); // north (front)
    side(z + x, z, z, y, QColor(40, 80, 200)); // west
    side(2 * z + x, z, x, y, QColor(230, 130, 30)); // south
    return img;
}

QMap<QString, QByteArray> bedrockResources()
{
    QMap<QString, QByteArray> f;
    f["manifest.json"] = "\xEF\xBB\xBF{\n  // the pack\n  \"format_version\": 2,\n  \"header\": { \"name\": \"pack.name\", \"description\": \"Animals\", \"uuid\": \"11111111-1111-4111-8111-111111111111\", \"version\": [1, 0, 9], },\n"
                         "  \"modules\": [ { \"type\": \"resources\", \"uuid\": \"11111111-1111-4111-8111-111111111112\", \"version\": [1, 0, 0] } ]\n}\n";
    f["texts/en_US.lang"] = "pack.name=\xC2\xA7" "aZoo Animals\t#\n";
    f["pack_icon.png"] = png(QImage(32, 32, QImage::Format_RGB32));
    f["textures/entity/beast.png"] = png(boxTexture(64, 32, 8, 6, 10));
    f["entity/beast.entity.json"] = R"({"format_version":"1.10.0","minecraft:client_entity":{"description":{"identifier":"zoo:beast",
        "materials":{"default":"entity_alphatest"},"textures":{"default":"textures/entity/beast"},"geometry":{"default":"geometry.beast"},/* later */}}})";
    f["models/entity/beast.geo.json"] = R"({"format_version":"1.12.0","minecraft:geometry":[{"description":{"identifier":"geometry.beast","texture_width":64,"texture_height":32},
        "bones":[{"name":"root","pivot":[0,0,0]},{"name":"body","parent":"root","pivot":[0,4,0],"cubes":[{"origin":[-4,4,-5],"size":[8,6,10],"uv":[0,0]}]}]}]})";
    f["textures/terrain_texture.json"] = R"({"texture_data":{"zoo_crate":{"textures":"textures/blocks/crate"},"zoo_top":{"textures":["textures/blocks/crate_top"]}}})";
    f["textures/blocks/crate.tga"] = Addon::encode(boxTexture(16, 16, 4, 4, 4), "crate.tga", {}, nullptr);
    f["textures/blocks/crate_top.png"] = png(boxTexture(16, 16, 4, 4, 4));
    f["textures/blocks/fire.png"] = png(QImage(16, 64, QImage::Format_RGB32));
    f["textures/flipbook_textures.json"] = R"([{"flipbook_texture":"textures/blocks/fire","atlas_tile":"fire"}])";
    f["sounds/moo.ogg"] = QByteArray(5000, 'm');
    return f;
}

QMap<QString, QByteArray> bedrockBehavior()
{
    QMap<QString, QByteArray> f;
    f["manifest.json"] = R"({"format_version":2,"header":{"name":"Zoo BP","uuid":"22222222-2222-4222-8222-222222222222","version":[2,0,0]},
        "modules":[{"type":"data","uuid":"22222222-2222-4222-8222-222222222223","version":[1,0,0]}],
        "dependencies":[{"module_name":"@minecraft/server","version":"1.8.0"},{"uuid":"11111111-1111-4111-8111-111111111111","version":[1,0,9]}]})";
    f["blocks/crate.json"] = R"({"format_version":"1.20.0","minecraft:block":{"description":{"identifier":"zoo:crate"},
        "components":{"minecraft:material_instances":{"*":{"texture":"zoo_crate"},"up":{"texture":"zoo_top"}}}}})";
    return f;
}

void files()
{
    CHECK(LooseJson::parse("{\"a\": [1, 2,], // x\n \"b\": \"//no, ]\", }").toObject().value("b").toString() == "//no, ]");
    CHECK(LooseJson::parse("nonsense").isUndefined());
    const QByteArray text = "{ /* \"version\" */ \"header\": {\"version\" : [1, 2, 3]}, \"d\":[{\"u\":\"x\"}] }";
    const auto at = LooseJson::spans(text);
    const auto v = at.value("header/version");
    CHECK(text.mid(v.from, v.to - v.from) == "[1, 2, 3]" && at.contains("d/0/u"));

    QTemporaryDir dir;
    // An addon with both packs inside, as files.
    const QString path = dir.filePath("Zoo.mcaddon");
    put(path, AddonFiles::makeZip({{"zoo_rp.mcpack", AddonFiles::makeZip(bedrockResources())}, {"zoo_bp.mcpack", AddonFiles::makeZip(bedrockBehavior())}}));
    QString error;
    auto a = Addon::open(path, &error);
    CHECK(a != nullptr);
    if (!a)
        return;
    CHECK(a->packs().size() == 2 && !a->java() && a->edition() == "Bedrock addon");
    bool named = false;
    for (const auto& p : a->packs())
        named |= p.name == "Zoo Animals";
    CHECK(named);
    CHECK(a->textures().size() == 5 && a->textures()[0].name == "beast" && a->textures()[0].group == "Mobs");
    const QString beast = "zoo_rp.mcpack!textures/entity/beast.png", crate = "zoo_rp.mcpack!textures/blocks/crate.tga";
    CHECK(a->indexOf(beast) == 0 && a->indexOf(crate) > 0);
    CHECK(a->frame("zoo_rp.mcpack!textures/blocks/fire.png", QSize(16, 64)) == QSize(16, 16) && a->frame(crate, QSize(16, 16)) == QSize(16, 16));

    // Models
    QStringList entries;
    auto shapes = a->shapesFor(beast);
    CHECK(shapes.size() == 1 && shapes[0].kind == Addon::Shape::Bedrock);
    auto m = shapes.isEmpty() ? nullptr : a->build(shapes[0], beast, &entries);
    CHECK(m && m->triangles.size() == 12 && entries == QStringList{beast} && m->pixelated);
    if (m) {
        const auto again = Model3d::load(m->save());
        CHECK(again && again->pixelated && again->triangles.size() == 12);
        // The front (green) looks at the person, and the red side is on the person's left.
        const std::array<std::pair<QVector3D, QColor>, 6> sides = {{{{0, 0, 1}, QColor(40, 160, 60)}, {{0, 0, -1}, QColor(230, 130, 30)}, {{-1, 0, 0}, QColor(200, 40, 40)},
                                                                   {{1, 0, 0}, QColor(40, 80, 200)}, {{0, 1, 0}, QColor(200, 200, 40)}, {{0, -1, 0}, QColor(120, 60, 200)}}};
        const QImage tex = a->picture(beast);
        for (const auto& [way, color] : sides)
            for (int t = 0; t < 12; ++t)
                if (QVector3D::dotProduct(m->normals[t * 3], way) > 0.9f) {
                    const QVector2D uv = (m->uvs[t * 3] + m->uvs[t * 3 + 1] + m->uvs[t * 3 + 2]) / 3;
                    CHECK(tex.pixelColor(int(uv.x() * 64), int(uv.y() * 32)) == color);
                }
    }
    shapes = a->shapesFor(crate);
    CHECK(shapes.size() == 1 && shapes[0].kind == Addon::Shape::BedrockBlock);
    m = shapes.isEmpty() ? nullptr : a->build(shapes[0], crate, &entries);
    CHECK(m && m->materials.size() == 2 && entries.size() == 2 && entries[0] == crate && entries[1].endsWith("crate_top.png"));

    // Writing one texture touches nothing else, and both packs get their new version numbers.
    QImage img = a->picture(beast).convertToFormat(QImage::Format_ARGB32);
    img.setPixelColor(12, 12, Qt::black);
    const QByteArray before = a->files().read(beast);
    CHECK(a->write({{beast, Addon::encode(img, beast, before, &error)}}, &error));
    a = Addon::open(path, &error);
    CHECK(a && a->picture(beast).pixelColor(12, 12) == QColor(Qt::black) && a->picture(beast).pixelColor(13, 12) == QColor(40, 160, 60));
    if (!a)
        return;
    CHECK(a->files().read("zoo_rp.mcpack!sounds/moo.ogg") == QByteArray(5000, 'm'));
    const QByteArray rp = a->files().read("zoo_rp.mcpack!manifest.json"), bp = a->files().read("zoo_bp.mcpack!manifest.json");
    CHECK(rp.contains("\"version\": [1, 0, 10], }") && rp.contains("// the pack") && rp.contains("\"version\": [1, 0, 0]"));
    CHECK(bp.contains("\"version\":[2,0,1]") && bp.contains("\"version\":[1, 0, 10]") && bp.contains("\"version\":\"1.8.0\""));
    CHECK(a->changed() == QStringList{beast});
    CHECK(a->original(beast) == before && a->restore({beast}, &error) && a->files().read(beast) == before);

    // Colors below see-through texels survive (the game mixes them in), in both formats.
    for (const char* name : {"x.png", "x.tga"}) {
        QImage odd(4, 4, QImage::Format_ARGB32);
        odd.fill(qRgba(10, 20, 30, 0));
        odd.setPixel(1, 1, qRgba(200, 100, 51, 3));
        QImage painted = odd.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        painted.setPixel(2, 2, qRgba(1, 2, 3, 255));
        QByteArray was;
        if (QString(name).endsWith("tga")) {
            const char head[18] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 0, 4, 0, 32, 0x28};
            was = QByteArray(head, 18) + QByteArray(reinterpret_cast<const char*>(odd.constBits()), 64);
        } else {
            QBuffer b(&was);
            b.open(QIODevice::WriteOnly);
            odd.save(&b, "PNG");
        }
        const QImage out = Addon::decode(Addon::encode(painted, name, was, nullptr), name);
        CHECK(out.pixel(0, 0) == qRgba(10, 20, 30, 0) && out.pixel(1, 1) == qRgba(200, 100, 51, 3) && out.pixel(2, 2) == qRgba(1, 2, 3, 255));
    }

    // Damaged files are refused, never a crash.
    QFile f(path);
    CHECK(f.open(QIODevice::ReadOnly));
    const QByteArray all = f.readAll();
    for (int i = 1; i < 60; ++i) {
        QByteArray bad = i < 10 ? all.left(all.size() * i / 10) : all;
        if (i >= 10)
            for (qsizetype k = i; k < bad.size(); k += 37 * i)
                bad[k] = char(bad[k] ^ (i * 29));
        put(dir.filePath("bad.mcaddon"), bad);
        if (const auto b = Addon::open(dir.filePath("bad.mcaddon"), &error))
            for (const auto& t : b->textures())
                b->shapesFor(t.entry);
    }
    // A folder, also when a name tries to leave it.
    const auto res = bedrockResources();
    for (auto it = res.begin(); it != res.end(); ++it)
        put(dir.filePath("folder/" + it.key()), it.value());
    a = Addon::open(dir.filePath("folder"), &error);
    CHECK(a && a->textures().size() == 5);
    CHECK(a && !a->files().write({{"../outside.txt", "x"}}, &error) && !QFileInfo::exists(dir.filePath("outside.txt")));
    CHECK(a && a->write({{"textures/entity/beast.png", png(img)}}, &error) && a->files().read("manifest.json") == res["manifest.json"]);
    // Other zip files, and bought addons.
    put(dir.filePath("letters.zip"), AddonFiles::makeZip({{"a.txt", "hello"}}));
    CHECK(!Addon::open(dir.filePath("letters.zip"), &error) && error.contains("no Minecraft"));
    auto bought = bedrockResources();
    bought["contents.json"] = QByteArray("\0\0\0\0\xFC\xB9\xCF\x9B", 8) + QByteArray(300, 'x');
    put(dir.filePath("bought.mcpack"), AddonFiles::makeZip(bought));
    CHECK(!Addon::open(dir.filePath("bought.mcpack"), &error) && error.contains("Marketplace"));
}

void java()
{
    QTemporaryDir dir;
    QMap<QString, QByteArray> f;
    f["fabric.mod.json"] = R"({"id":"zoo","name":"Zoo Mod"})";
    f["code/Zoo.class"] = QByteArray(300, 'c');
    f["assets/zoo/textures/block/crate_side.png"] = png(boxTexture(16, 16, 4, 4, 4));
    f["assets/zoo/textures/block/crate_top.png"] = png(boxTexture(16, 16, 4, 4, 4));
    f["assets/zoo/textures/block/water.png"] = png(QImage(16, 32, QImage::Format_RGB32));
    f["assets/zoo/textures/block/water.png.mcmeta"] = R"({"animation":{"frametime":2}})";
    f["assets/zoo/textures/item/key.png"] = png(boxTexture(16, 16, 4, 4, 4));
    f["assets/zoo/models/block/crate.json"] = R"({"parent":"minecraft:block/cube_column","textures":{"side":"zoo:block/crate_side","end":"zoo:block/crate_top"}})";
    f["assets/zoo/models/block/step.json"] = R"({"textures":{"t":{"sprite":"zoo:block/crate_side"}},"elements":[{"from":[0,0,0],"to":[16,8,16],"rotation":{"origin":[8,8,8],"axis":"y","angle":45,"rescale":true},
        "faces":{"up":{"texture":"#t","rotation":90},"north":{"texture":"#t"}}}]})";
    f["assets/zoo/models/item/key.json"] = R"({"parent":"item/generated","textures":{"layer0":"zoo:item/key"}})";
    const QString path = dir.filePath("zoo-1.0.jar");
    put(path, AddonFiles::makeZip(f));
    QString error;
    const auto a = Addon::open(path, &error);
    CHECK(a && a->java() && a->edition() == "Java mod" && a->name() == "Zoo Mod" && a->textures().size() == 4);
    if (!a)
        return;
    const QString side = "assets/zoo/textures/block/crate_side.png";
    const auto shapes = a->shapesFor(side);
    CHECK(shapes.size() == 2);
    QStringList entries;
    for (const auto& s : shapes) {
        const auto m = a->build(s, side, &entries);
        CHECK(m && entries.first() == side && int(m->materials.size()) == (s.label == "crate" ? 2 : 1) && m->triangles.size() == (s.label == "crate" ? 12 : 4));
    }
    CHECK(a->shapesFor("assets/zoo/textures/item/key.png").isEmpty());
    const QString water = "assets/zoo/textures/block/water.png";
    CHECK(a->frame(water, QSize(16, 32)) == QSize(16, 16));
    const auto cube = a->shapesFor(water);
    CHECK(cube.size() == 1 && cube[0].kind == Addon::Shape::Cube);
    if (!cube.isEmpty())
        if (const auto m = a->build(cube[0], water, &entries))
            for (const QVector2D& uv : m->uvs)
                CHECK(uv.y() <= 0.5001f);
    CHECK(a->changesAsPack("x").isEmpty());
    CHECK(a->write({{side, png(boxTexture(16, 16, 5, 3, 3))}}, &error));
    CHECK(a->files().read("code/Zoo.class") == QByteArray(300, 'c'));
    put(dir.filePath("changes.zip"), a->changesAsPack("Zoo textures"));
    const auto pack = Addon::open(dir.filePath("changes.zip"), &error);
    CHECK(pack && pack->textures().size() == 1 && pack->edition() == "Java resource pack" && pack->textures()[0].entry == side);
}

// Every block model of the real game (PEP_ADDON_MODELS = a blocks_models.json): all of them can be put together.
void realModels()
{
    QFile in(qEnvironmentVariable("PEP_ADDON_MODELS"));
    if (!in.open(QIODevice::ReadOnly))
        return;
    const QJsonObject all = QJsonDocument::fromJson(in.readAll()).object();
    QMap<QString, QByteArray> f;
    f["pack.mcmeta"] = "{\"pack\":{\"pack_format\":34,\"description\":\"x\"}}";
    const QDir pictures(QFileInfo(in.fileName()).absolutePath() + "/blocks");
    for (const QString& n : pictures.entryList({"*.png"})) {
        QFile p(pictures.filePath(n));
        if (p.open(QIODevice::ReadOnly))
            f["assets/minecraft/textures/block/" + n] = p.readAll();
    }
    for (auto it = all.begin(); it != all.end(); ++it)
        f["assets/minecraft/models/block/" + it.key().section('/', -1) + ".json"] = QJsonDocument(it.value().toObject()).toJson();
    QTemporaryDir dir;
    put(dir.filePath("vanilla.zip"), AddonFiles::makeZip(f));
    QString error;
    const auto a = Addon::open(dir.filePath("vanilla.zip"), &error);
    CHECK(a != nullptr);
    if (!a)
        return;
    int with = 0, broken = 0;
    QImage sheet(1600, 1200, QImage::Format_RGB32);
    sheet.fill(QColor(50, 50, 50));
    QPainter p(&sheet);
    int cell = 0;
    QElapsedTimer clock;
    clock.start();
    const QStringList show = {"furnace_front", "crafting_table_front", "grass_block_side", "poppy", "anvil", "cauldron_side", "oak_stairs", "lectern_front", "brewing_stand", "hopper_outside", "campfire_log", "bell_bottom",
                              "chiseled_bookshelf_side", "oak_door_top", "rail", "lantern", "cactus_side", "wheat_stage7", "observer_front", "piston_side"};
    for (const Addon::Texture& t : a->textures()) {
        const auto shapes = a->shapesFor(t.entry);
        for (const auto& s : shapes) {
            QStringList entries;
            const auto m = a->build(s, t.entry, &entries);
            ++with;
            if (!m) {
                ++broken;
                QTextStream(stdout) << "  no model: " << t.entry << " " << s.id << "\n";
            } else if (show.contains(t.name) && &s == &shapes.first() && cell < 20) {
                ModelRender r;
                r.setModel(m);
                ModelCamera c;
                c.frame(*m);
                QVector<ModelRender::Surface> surfaces(m->materials.size());
                QVector<QImage> holes;
                for (int i = 0; i < m->materials.size(); ++i) {
                    const QImage img = ModelDoc::picture(m->materials[i].maps[Model3d::Color]);
                    auto mips = std::make_shared<MipImage>();
                    mips->set(img.convertToFormat(QImage::Format_ARGB32_Premultiplied));
                    if (!img.isNull())
                        surfaces[i].maps[Model3d::Color] = mips;
                    holes << (img.isNull() ? QImage() : mips->level(0));
                }
                r.trace(ModelProjection(c, QSize(310, 290)), holes);
                QImage out(310, 290, QImage::Format_RGB32);
                r.shade(out, surfaces, {}, out.rect());
                p.drawImage(cell % 5 * 320, cell / 5 * 300, out);
                p.setPen(Qt::white);
                p.drawText(cell % 5 * 320 + 6, cell / 5 * 300 + 285, t.name + " / " + s.label);
                ++cell;
            }
        }
    }
    QTextStream(stdout) << "real models: " << with << " built, " << broken << " not, " << clock.elapsed() << " ms\n";
    CHECK(with > 500 && broken * 50 < with);
    shot(sheet, "real-blocks");
}

} // namespace

class AddonUiChecks
{
public:
    static void program();
};

void AddonUiChecks::program()
{
    QTemporaryDir dir;
    const QString path = dir.filePath("Zoo.mcaddon");
    put(path, AddonFiles::makeZip({{"zoo_rp.mcpack", AddonFiles::makeZip(bedrockResources())}, {"zoo_bp.mcpack", AddonFiles::makeZip(bedrockBehavior())}}));
    MainWindow w;
    w.resize(1500, 900);
    w.show();
    QTest::qWait(50);
    w.openFiles({path});
    QTest::qWait(300);
    auto view = [&] { return w.currentView(); };
    CHECK(view() && view()->document()->model() && view()->document()->size() == QSize(64, 32));
    if (!view() || !ModelView::of(view()))
        return;
    Document* d = view()->document();
    CHECK(d->displayName() == "beast.png" && !d->isModified());
    auto* panel = w.findChild<AddonPanel*>();
    auto* list = panel ? panel->findChild<QListWidget*>("AddonTextures") : nullptr;
    CHECK(panel && panel->isVisible() && list && list->count() == 5);
    shot(w.grab().toImage(), "window");

    // The Pencil paints whole texels on the model, exactly the one under the pointer.
    CHECK(w.findChild<ToolBox*>()->currentTool() == ToolId::Pencil);
    ModelStage* stage = ModelView::of(view())->stage();
    stage->look(0, 0);
    stage->finish();
    const QImage was = d->image();
    const QPoint at = stage->rect().center() + QPoint(3, 5);
    QPointF uv;
    CHECK(stage->paint().under(at, &uv) >= 0);
    QTest::mouseMove(stage, at);
    QTest::mousePress(stage, Qt::LeftButton, Qt::NoModifier, at);
    QTest::mouseRelease(stage, Qt::LeftButton, Qt::NoModifier, at);
    auto differs = [&](const QImage& a) {
        QVector<QPoint> out;
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 64; ++x)
                if (a.pixel(x, y) != d->image().pixel(x, y))
                    out << QPoint(x, y);
        return out;
    };
    QVector<QPoint> spots = differs(was);
    CHECK(spots.size() == 1 && spots[0] == QPoint(int(uv.x() * 64), int(uv.y() * 32)) && d->image().pixelColor(spots.value(0)) == QColor(Qt::black));
    d->undo();
    CHECK(differs(was).isEmpty());
    // With the mirror on, the other half as well.
    QPoint aside = at;
    for (QPointF q = uv; aside.x() < stage->width() - 2 && int(q.x() * 64) < int(uv.x() * 64) + 2; aside.rx() += 2)
        stage->paint().under(aside, &q);
    stage->paint().options.mirror[0] = true;
    QTest::mousePress(stage, Qt::LeftButton, Qt::NoModifier, aside);
    QTest::mouseRelease(stage, Qt::LeftButton, Qt::NoModifier, aside);
    spots = differs(was);
    CHECK(spots.size() == 2 && spots[0].y() == spots.value(1).y() && spots[0].x() + spots.value(1).x() == 2 * 10 + 7);
    stage->paint().options.mirror[0] = false;
    // The eraser makes a hole; the bucket fills one side.
    w.findChild<ToolBox*>()->selectTool(ToolId::Eraser);
    QTest::mousePress(stage, Qt::LeftButton, Qt::NoModifier, at);
    QTest::mouseRelease(stage, Qt::LeftButton, Qt::NoModifier, at);
    CHECK(differs(was).size() == 3 && qAlpha(d->image().pixel(QPoint(int(uv.x() * 64), int(uv.y() * 32)))) == 0);
    stage->finish();
    QPointF through;
    stage->paint().under(at, &through);
    CHECK(QPoint(int(through.x() * 64), int(through.y() * 32)) != QPoint(int(uv.x() * 64), int(uv.y() * 32)));
    shot(stage->picture(QSize(900, 700)), "hole");
    stage->paint().fill(aside, ModelPaint::Fill::Triangle);
    CHECK(differs(was).size() == 8 * 6);
    CHECK(d->isModified());

    // Saving puts it into the addon, and opening it again brings the layers back.
    const QImage empty(64, 32, QImage::Format_ARGB32_Premultiplied);
    auto extra = Layer::createPixelLayer("Spots", empty);
    extra->image.fill(Qt::transparent);
    extra->image.setPixelColor(0, 0, Qt::red);
    d->insertLayer(extra);
    d->commit("Layer");
    CHECK(w.saveDocument(view()) && !d->isModified());
    const QImage now = d->composite8();
    QString error;
    auto a = Addon::open(path, &error);
    CHECK(a && a->picture("zoo_rp.mcpack!textures/entity/beast.png").convertToFormat(QImage::Format_ARGB32_Premultiplied) == now);
    CHECK(a && a->files().read("zoo_rp.mcpack!manifest.json").contains("[1, 0, 10]"));
    CHECK(w.closeTab(0));
    w.openFiles({path});
    QTest::qWait(50);
    CHECK(view() && view()->document()->layerCount() == 2 && view()->document()->model() && view()->document()->composite8() == now && !view()->document()->isModified());
    // A second save without changes leaves the file alone.
    QFile f(path);
    CHECK(f.open(QIODevice::ReadOnly));
    const QByteArray bytes = f.readAll();
    f.close();
    CHECK(w.saveDocument(view()));
    CHECK(f.open(QIODevice::ReadOnly) && f.readAll() == bytes);
    f.close();

    // A block with two textures: each is a page, and only the painted one is written.
    w.addonCommand("edit", {"zoo_rp.mcpack!textures/blocks/crate.tga"});
    d = view()->document();
    CHECK(d->hasPages() && d->pageList()->pages.size() == 2);
    ModelDoc::show(d, 1, Model3d::Color);
    d->activeLayer()->image.setPixelColor(5, 5, Qt::magenta);
    d->commit("Dot");
    const QByteArray side = Addon::open(path, &error)->files().read("zoo_rp.mcpack!textures/blocks/crate.tga");
    CHECK(w.saveDocument(view()));
    a = Addon::open(path, &error);
    CHECK(a && a->picture("zoo_rp.mcpack!textures/blocks/crate_top.png").pixelColor(5, 5) == QColor(Qt::magenta) && a->files().read("zoo_rp.mcpack!textures/blocks/crate.tga") == side);
    QTest::qWait(100);
    shot(w.grab().toImage(), "block");

    // A skin on its own
    QImage skin(64, 64, QImage::Format_ARGB32);
    skin.fill(Qt::transparent);
    QPainter p(&skin);
    p.drawImage(0, 0, boxTexture(32, 16, 8, 8, 8));
    p.drawImage(16, 16, boxTexture(24, 16, 8, 12, 4));
    for (const QPoint& k : {QPoint(40, 16), QPoint(0, 16), QPoint(32, 48), QPoint(16, 48)})
        p.drawImage(k, boxTexture(16, 16, 4, 12, 4));
    p.end();
    put(dir.filePath("me.png"), png(skin));
    CHECK(w.openSkin(dir.filePath("me.png")) && view()->document()->model() && view()->document()->model()->parts.size() == 12);
    ModelView::of(view())->stage()->finish();
    shot(ModelView::of(view())->stage()->picture(QSize(700, 900)), "skin");
    view()->document()->activeLayer()->image.setPixelColor(10, 10, Qt::red);
    view()->document()->commit("Dot");
    CHECK(w.saveDocument(view()) && QImage(dir.filePath("me.png")).pixelColor(10, 10) == QColor(Qt::red));
    for (int i = 0; i < 5 && view(); ++i) {
        view()->document()->setModified(false);
        w.closeTab(0);
    }
}

int runAddonChecks()
{
    s_failed = 0;
    const auto wants = [](const char* part) {
        const QStringList only = qEnvironmentVariable("PEP_ADDON").split(',', Qt::SkipEmptyParts);
        return only.isEmpty() || only.contains(part);
    };
    if (wants("files"))
        files();
    if (wants("java"))
        java();
    if (wants("real"))
        realModels();
    if (wants("program"))
        AddonUiChecks::program();
    QTextStream(stdout) << (s_failed ? "addon checks: FAILED " : "addon checks: passed ") << s_failed << "\n";
    return s_failed;
}
