// Self-checks for .jsx scripts, action conditions, batch jobs and the tool bar layout. Run alone with PEP_ONLY_AUTO=1 layerops.
#include "Actions.h"
#include "Adjustments.h"
#include "Channels.h"
#include "Document.h"
#include "Filters.h"
#include "HighBit.h"
#include "ImageOps.h"
#include "Layer.h"
#include "Script.h"
#include "TextEngine.h"
#include "ToolLayout.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTextStream>

#include <algorithm>
#include <memory>

namespace {
int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL AutomationChecks line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

// A small stand-in for the program window.
struct Desk {
    std::vector<std::unique_ptr<Document>> docs;
    Document* active = nullptr;
    QColor fg = Qt::black, bg = Qt::white;
    std::vector<ActionStep> played;
    QStringList alerts;

    Script::App app()
    {
        Script::App a;
        a.documents = [this] {
            std::vector<Document*> out;
            for (auto& d : docs)
                out.push_back(d.get());
            return out;
        };
        a.active = [this] { return active; };
        a.activate = [this](Document* d) { active = d; };
        a.open = [this](const QString& p, QString* why) -> Document* {
            Document* d = Document::load(p, why, nullptr);
            if (d) {
                docs.emplace_back(d);
                active = d;
            }
            return d;
        };
        a.add = [this](Document* d) {
            d->resetHistory("New");
            docs.emplace_back(d);
            active = d;
        };
        a.close = [this](Document* d, int) {
            docs.erase(std::find_if(docs.begin(), docs.end(), [d](auto& x) { return x.get() == d; }));
            active = docs.empty() ? nullptr : docs.back().get();
        };
        a.settle = [](Document*) {};
        a.play = [this](const ActionStep& s) {
            played.push_back(s);
            return s.type == "filter" && !Filters::find(s.id) ? "no filter " + s.id : QString();
        };
        a.playAction = [](const QString& set, const QString& act) { return set == "Set" && act == "Act" ? QString() : QString("no such action"); };
        a.color = [this](bool f) { return f ? fg : bg; };
        a.setColor = [this](bool f, const QColor& c) { (f ? fg : bg) = c; };
        a.alert = [this](const QString& t) { alerts << t; };
        return a;
    }
};

// Runs a script; `expect` is what it must write with $.write.
void script(Desk& desk, const QString& code, const QString& expect, const QString& path = QString())
{
    const Script::Result r = Script::run(code, path, desk.app());
    if (!r.ok || r.log.trimmed() != expect) {
        QTextStream(stdout) << "FAIL script " << code.simplified().left(70) << ": wrote \"" << r.log.trimmed() << "\", expected \"" << expect << "\" " << r.error << "\n";
        ++failures;
    }
}

void scripts()
{
    QTemporaryDir tmp;
    Desk desk;
    // Documents, layers, groups.
    script(desk, R"(#target photoshop
        app.preferences.rulerUnits = Units.PIXELS;
        var doc = app.documents.add(200, 100, 72, "Test", NewDocumentMode.RGB, DocumentFill.WHITE);
        var a = doc.artLayers.add(); a.name = "One";
        var g = doc.layerSets.add(); g.name = "Set";
        var b = g.artLayers.add(); b.name = "Two"; b.opacity = 50; b.blendMode = BlendMode.MULTIPLY;
        a.move(g, ElementPlacement.INSIDE);
        $.write([app.documents.length, doc.name, doc.width.value, doc.height.as("px"), doc.layers.length, g.layers.length,
                 g.layers[0].name, g.artLayers.getByName("Two").opacity.toFixed(0), b.blendMode, doc.activeLayer.typename, b.parent.name].join("|"));
    )", "1|Test|200|100|2|2|One|50|BlendMode.MULTIPLY|ArtLayer|Set");
    // Selections, fills, bounds, moving and scaling.
    script(desk, R"(
        var doc = app.activeDocument, l = doc.artLayers.add(), c = new SolidColor();
        c.rgb.hexValue = "FF0000";
        doc.selection.select([[10, 20], [60, 20], [60, 50], [10, 50]]);
        doc.selection.fill(c);
        doc.selection.deselect();
        var before = l.bounds.join(",");
        l.translate(5, UnitValue(10, "px"));
        l.resize(200, 100, AnchorPosition.TOPLEFT);
        l.name = "Box";
        $.write(before + " / " + l.bounds.join(","));
    )", "10 px,20 px,60 px,50 px / 15 px,30 px,115 px,60 px");
    Document* d = desk.active;
    CHECK(d && d->composite8().pixelColor(100, 40) == QColor(255, 0, 0));
    // Colour models.
    script(desk, R"(
        var c = new SolidColor(); c.hsb.hue = 120; c.hsb.saturation = 100; c.hsb.brightness = 100;
        app.foregroundColor = c;
        c.cmyk.cyan = 0; c.cmyk.magenta = 0; c.cmyk.yellow = 0; c.cmyk.black = 50;
        $.write(app.foregroundColor.rgb.hexValue + " " + c.rgb.hexValue);
    )", "00FF00 808080");
    CHECK(desk.fg == QColor(0, 255, 0));
    // Type.
    script(desk, R"(
        var l = app.activeDocument.artLayers.add(); l.kind = LayerKind.TEXT;
        var t = l.textItem; t.contents = "Hello\rWorld"; t.size = 24; t.position = [20, 40]; t.justification = Justification.CENTER;
        var c = new SolidColor(); c.rgb.red = 10; c.rgb.green = 20; c.rgb.blue = 30; t.color = c;
        $.write([l.kind, t.contents === "Hello\rWorld", t.size, t.position.join(","), t.justification, t.color.rgb.hexValue].join("|"));
    )", "LayerKind.TEXT|true|24 pt|20 px,40 px|Justification.CENTER|0A141E");
    CHECK(d->activeLayer()->text && d->activeLayer()->text->text == "Hello\nWorld");
    // Adjustments change the pixels; filters go to the program, in the right order.
    script(desk, R"(
        var doc = app.activeDocument; doc.activeLayer = doc.artLayers.getByName("Box");
        doc.activeLayer.invert(); doc.activeLayer.applyGaussianBlur(3.5);
        $.write(doc.activeLayer.name);
    )", "Box");
    CHECK(d->activeLayer()->image.pixelColor(d->activeLayer()->image.rect().center()) == QColor(0, 255, 255));
    CHECK(!desk.played.empty() && desk.played.back().id == "gaussianBlur" && desk.played.back().params["radius"].toDouble() == 3.5);
    // Recorded commands (Action Manager).
    script(desk, R"(
        var d = new ActionDescriptor(); d.putUnitDouble(charIDToTypeID("Rds "), charIDToTypeID("#Pxl"), 7);
        executeAction(charIDToTypeID("GsnB"), d, DialogModes.NO);
        try { executeAction(stringIDToTypeID("somethingElse")); } catch (e) { $.write(e.message.indexOf("somethingElse") > 0); }
    )", "true");
    CHECK(desk.played.back().id == "gaussianBlur" && desk.played.back().params["radius"].toDouble() == 7);
    // Image and canvas size, crop, turn, trim, history.
    script(desk, R"(
        var doc = app.activeDocument, out = [];
        function size() { out.push(doc.width.value + "x" + doc.height.value); }
        doc.resizeImage(100); size();
        doc.resizeCanvas(120, 80, AnchorPosition.TOPLEFT); size();
        doc.rotateCanvas(90); size();
        doc.crop([0, 0, 40, 60]); size();
        doc.flipCanvas(Direction.HORIZONTAL);
        doc.guides.add(Direction.VERTICAL, 12);
        out.push(doc.guides.length + "@" + doc.guides[0].coordinate.toString());
        var copy = doc.duplicate("Copy", true);
        out.push(copy.layers.length + copy.name); copy.close(SaveOptions.DONOTSAVECHANGES);
        app.preferences.rulerUnits = Units.INCHES; doc.resizeImage(undefined, undefined, 40, ResampleMethod.NONE); out.push(doc.width.value.toFixed(2) + doc.width.type);
        $.write(out.join(" "));
    )", "100x50 120x80 80x120 40x60 1@12 px 1Copy 1.00in");
    // Several steps as one history step.
    {
        const int before = d->historyIndex();
        script(desk, R"(
            var doc = app.activeDocument;
            function work() { doc.artLayers.add(); doc.artLayers.add().name = "Last"; }
            doc.suspendHistory("Two layers", 'work()');
            $.write(doc.activeHistoryState.name + " " + doc.activeLayer.name);
        )", "Two layers Last");
        CHECK(d->historyIndex() == before + 1);
    }
    // Files: save, open, folders, text files.
    const QString dir = tmp.path();
    script(desk, QString(R"(
        var f = new Folder("%1/out dir"); f.create();
        var doc = app.activeDocument, o = new JPEGSaveOptions(); o.quality = 12;
        doc.saveAs(new File(f + "/pic"), o, true, Extension.LOWERCASE);
        doc.saveAs(File("%1/out dir/two.png"), new PNGSaveOptions(), true);
        var t = new File(f + "/note.txt"); t.open("w"); t.writeln("a"); t.writeln("b"); t.close();
        t.open("r"); var lines = []; while (!t.eof) lines.push(t.readln()); t.close();
        var n = app.documents.length, p = app.open(f.getFiles("*.jpg")[0]);
        $.write([lines.join(""), f.getFiles(/\.(jpg|png)$/).length, decodeURI(f.name), app.documents.length - n, p.width.as("px")].join("|"));
        p.close(SaveOptions.DONOTSAVECHANGES);
    )").arg(dir), "ab|2|out dir|1|40");
    CHECK(QFile::exists(dir + "/out dir/pic.jpg") && QFile::exists(dir + "/out dir/two.png"));
    // #include, relative to the script.
    {
        QFile f(dir + "/lib.jsxinc");
        CHECK(f.open(QIODevice::WriteOnly));
        f.write("const SIZE = 7;\nfunction twice(x) { return 2 * x; }\n");
        f.close();
        script(desk, "#include \"lib.jsxinc\"\n$.write(twice(SIZE) + $.fileName.split('/').pop());", "14main.jsx", dir + "/main.jsx");
        const Script::Result r = Script::run("//@include 'gone.jsx'\n", dir + "/main.jsx", desk.app());
        CHECK(!r.ok && r.error.contains("gone.jsx"));
    }
    // Problems: plain message with the line; scripts can catch them.
    {
        const Script::Result r = Script::run("var a = 1;\n\napp.activeDocument.layers.getByName('Nope');\n", {}, desk.app());
        CHECK(!r.ok && r.error.contains("Nope") && r.error.contains("Line 3:"));
        const Script::Result r2 = Script::run("var a = ;\n", {}, desk.app());
        CHECK(!r2.ok && r2.error.contains("Line 1:"));
        const Script::Result r3 = Script::run("app.activeDocument.layers[0].applyFilter('nonsense');", {}, desk.app());
        CHECK(!r3.ok && r3.error.contains("nonsense"));
        script(desk, "app.doAction('Act', 'Set'); try { app.doAction('x', 'y'); } catch (e) { $.write('caught'); }", "caught");
        script(desk, "alert('Hi there'); $.write(typeof __host);", "undefined");
        CHECK(desk.alerts == QStringList{"Hi there"});
    }
    // 16 bits and Grayscale.
    script(desk, R"(
        var doc = app.documents.add(20, 20, 72, "Deep"); doc.bitsPerChannel = BitsPerChannelType.SIXTEEN;
        doc.activeLayer.invert(); doc.changeMode(ChangeMode.GRAYSCALE);
        $.write([doc.bitsPerChannel, doc.mode, app.activeDocument.name].join("|"));
    )", "BitsPerChannelType.SIXTEEN|DocumentMode.GRAYSCALE|Deep");
    CHECK(desk.active->composite8().pixelColor(5, 5).red() < 3);
    // Every filter the script layer offers exists.
    QFile dom(":/scripts/dom.js");
    CHECK(dom.open(QIODevice::ReadOnly));
    const QString text = QString::fromUtf8(dom.readAll());
    auto it = QRegularExpression("filter\\(\"apply\\w+\", \"(\\w+)\"").globalMatch(text);
    int n = 0;
    while (it.hasNext()) {
        const QString id = it.next().captured(1);
        if (!Filters::find(id)) {
            QTextStream(stdout) << "FAIL scripts use a filter that isn't there: " << id << "\n";
            ++failures;
        }
        ++n;
    }
    CHECK(n > 20);
}

void actions()
{
    std::unique_ptr<Document> d(Document::createBlank(80, 40, Qt::white, 72, "A"));
    using ActionConditions::holds;
    CHECK(holds("landscape", d.get()) && !holds("portrait", d.get()) && !holds("square", d.get()));
    CHECK(holds("background", d.get()) && holds("bits8", d.get()) && holds("rgb", d.get()) && !holds("selection", d.get()) && !holds("layers", d.get()));
    d->selectAll();
    auto l = std::make_shared<Layer>();
    l->adjustment = std::make_shared<AdjustmentData>(AdjustmentData{AdjKind::Invert, {}});
    d->root()->addChild(l);
    d->setActiveLayer(l.get());
    CHECK(holds("selection", d.get()) && holds("layers", d.get()) && holds("adjustment", d.get()) && !holds("pixels", d.get()));
    CHECK(!holds("nonsense", d.get()) && !holds("landscape", nullptr));

    // A droplet's job file.
    BatchJob j;
    j.set.name = "S";
    j.set.actions = {{"First", {}}, {"Second", {{"if", "", "If", {{"cond", "square"}, {"then", "First"}}, true, false}}}};
    j.action = "Second";
    j.folder = "/x";
    j.format = 3;
    j.suffix = "_small";
    j.stopOnError = false;
    const BatchJob k = BatchJob::fromJson(j.toJson());
    CHECK(k.actionIndex() == 1 && k.set.actions[1].steps[0].params["then"].toString() == "First" && !k.stopOnError);
    CHECK(k.target("/pics/a.b.png") == "/x/a.b_small.jpg");
    QTemporaryDir tmp;
    QDir(tmp.path()).mkpath("sub");
    for (const char* n : {"b.png", "a.jpg", "notes.doc", "sub/c.psd"}) {
        QFile f(tmp.filePath(n));
        CHECK(f.open(QIODevice::WriteOnly));
    }
    CHECK(BatchJob::collect({tmp.path()}, false).size() == 2 && BatchJob::collect({tmp.path(), tmp.filePath("b.png")}, true).size() == 3);
}

void toolbar()
{
    ToolLayout::setPluginTools({}); // (a window of earlier checks may have brought some)
    const auto& std0 = defaultToolGroups();
    QSet<QString> names;
    size_t count = 0;
    for (const ToolGroup& g : std0)
        for (const ToolVariant& v : g.items) {
            names.insert(v.name);
            ++count;
        }
    CHECK(size_t(names.size()) == count); // layouts go by name
    CHECK(ToolLayout::toJson(ToolLayout::fromJson(ToolLayout::toJson(std0))) == ToolLayout::toJson(std0));
    // Only a few tools placed: the others come along, none twice.
    QJsonObject o{{"groups", QJsonArray{QJsonObject{{"line", false}, {"tools", QJsonArray{"Zoom Tool", "Brush Tool", "Zoom Tool", "Gone Tool"}}}}},
                  {"extra", QJsonArray{"Hand Tool"}}};
    const auto mine = ToolLayout::fromJson(o);
    size_t n = 0;
    for (const ToolGroup& g : mine)
        n += g.items.size();
    CHECK(n == count && mine.front().items[0].name == "Zoom Tool" && mine.back().extra && mine.back().items.size() == 1);
    CHECK(std::any_of(mine.front().items.begin(), mine.front().items.end(), [](const ToolVariant& v) { return v.name == "Pencil Tool"; }));
    ToolLayout::set(mine);
    CHECK(toolGroups().back().extra);
    ToolLayout::reset();
    CHECK(toolGroups().size() == std0.size());
}
} // namespace

int runAutomationChecks()
{
    failures = 0;
    scripts();
    actions();
    toolbar();
    QTextStream(stdout) << (failures ? "Automation checks FAILED\n" : "Automation checks passed\n");
    return failures;
}
