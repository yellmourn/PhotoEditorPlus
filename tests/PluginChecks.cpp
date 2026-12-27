// Self-checks for Python plug-ins (src/PyPlugins.*, pyhost/): the ready-made ones, what plug-ins can do with pictures, tools
// on the canvas, everything that can go wrong, and the windows. PEP_PLUGINS=<part,...> picks parts (host, filters, commands,
// tools, windows), PEP_PLUGIN_SHOTS=<folder> keeps pictures, PEP_LOOK=<style> = in that workspace style.
#include "Actions.h"
#include "CanvasView.h"
#include "Document.h"
#include "Filters.h"
#include "HighBit.h"
#include "Layer.h"
#include "MainWindow.h"
#include "Preferences.h"
#include "PyPlugins.h"
#include "Shortcuts.h"
#include "SmartObject.h"
#include "ToolBox.h"
#include "ToolLayout.h"
#include "dialogs/FilterDialog.h"
#include "dialogs/PluginsDialog.h"

#include <QApplication>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTextStream>
#include <QTimer>

#include <cmath>
#include <functional>
#include <map>

using namespace PyPlugins;

// What these checks may use of the main window.
struct PluginProbe {
    static CanvasView* view(MainWindow& w) { return w.currentView(); }
    static void add(MainWindow& w, Document* d) { w.addDocument(d, true); }
    static QString run(MainWindow& w, const QString& id, bool dialog, const QJsonObject& s = {}) { return w.runPlugin(id, dialog, s); }
    static void filter(MainWindow& w, const QString& id, bool dialog, const QJsonObject& s = {}) { w.runFilter(id, dialog, s); }
    static QString step(MainWindow& w, const ActionStep& s) { return w.playStep(s, nullptr); }
    static void dontAsk(MainWindow& w) { w.m_askingAboutPlugins = true; }
};

namespace {
int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL PluginChecks line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

const QString& shots()
{
    static const QString dir = qEnvironmentVariable("PEP_PLUGIN_SHOTS");
    return dir;
}

// Not in the temporary folder: there plug-ins may write.
QString outside()
{
    static const QString dir = QDir::tempPath() + "/pep-outside-XXXXXX";
    return dir;
}

// (qputenv loses letters on Windows that aren't in the PC's own code page)
void setEnv(const char* name, const QString& value)
{
#ifdef Q_OS_WIN
    _wputenv_s(reinterpret_cast<const wchar_t*>(QString(name).utf16()), reinterpret_cast<const wchar_t*>(value.utf16()));
#else
    qputenv(name, QFile::encodeName(value));
#endif
}

void keep(const QImage& img, const QString& name)
{
    if (!shots().isEmpty() && !img.isNull())
        img.save(shots() + "/" + name + ".png");
}

QImage photo(int w, int h)
{
    QImage img(w, h, QImage::Format_ARGB32_Premultiplied);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing);
    QLinearGradient sky(0, 0, 0, h);
    sky.setColorAt(0, QColor(70, 120, 200));
    sky.setColorAt(0.6, QColor(240, 200, 160));
    sky.setColorAt(1, QColor(60, 80, 50));
    p.fillRect(img.rect(), sky);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(250, 230, 120));
    p.drawEllipse(QPointF(w * 0.7, h * 0.3), h * 0.12, h * 0.12);
    p.setBrush(QColor(90, 60, 50));
    p.drawRect(QRectF(w * 0.15, h * 0.4, w * 0.25, h * 0.45));
    p.setBrush(QColor(170, 60, 40));
    p.drawPolygon(QPolygonF({{w * 0.12, h * 0.4}, {w * 0.275, h * 0.22}, {w * 0.43, h * 0.4}}));
    return img;
}

void write(const QString& path, const QByteArray& text)
{
    QFile f(path);
    CHECK(f.open(QIODevice::WriteOnly));
    f.write(text);
}

// A plug-in of the person's, turned on.
QString plugin(const char* name, const QByteArray& code)
{
    write(userFolder() + "/" + name + ".py", "import numpy as np\nimport pep\n" + code);
    Catalog::get().rescan(true);
    Catalog::get().setOn(name, true);
    return name;
}

const Plugin* find(const QString& key)
{
    static const Plugin none;
    const Plugin* p = Catalog::get().find(key);
    return p ? p : &none; // (a check that fails here must not end the others)
}

QVariantMap filterProblem(const QString& id)
{
    const Item* i = Catalog::get().item(id);
    CHECK(i);
    if (!i)
        return {};
    QVariantMap problem;
    const QImage img = photo(60, 40);
    runFilter(*i, img, Filters::defaults(settingsDef(*i)), {}, &problem, {});
    return problem;
}

// Whatever window opens next: `with` does something with it.
void whenOpen(const std::function<void(QWidget*)>& with, int tries = 200)
{
    QTimer::singleShot(25, qApp, [with, tries] {
        if (QWidget* w = QApplication::activeModalWidget())
            with(w);
        else if (tries > 0)
            whenOpen(with, tries - 1);
        else
            CHECK(!"no window opened");
    });
}

void press(QWidget* window, const QString& button)
{
    for (QPushButton* b : window->findChildren<QPushButton*>())
        if (b->text().remove('&') == button) {
            b->click();
            return;
        }
    CHECK(!"button not found");
    QTextStream(stdout) << "  " << button << " in " << window->windowTitle() << "\n";
    window->close();
}

// ------------------------------------------------------------------ the process and its rules

void hostChecks()
{
    CHECK(find("pixel_sort")->state == Plugin::On && find("pixel_sort")->builtIn);
    for (const Plugin& p : Catalog::get().plugins()) {
        CHECK(p.state == Plugin::On && p.error.isEmpty() && !p.about.isEmpty() && p.needs.isEmpty());
        if (!p.error.isEmpty())
            QTextStream(stdout) << "  " << p.key << ": " << p.error << "\n" << p.details << "\n";
    }
    CHECK(Catalog::get().items(Item::Filter).size() == 3 && Catalog::get().items(Item::Command).size() == 3 && Catalog::get().items(Item::Tool).size() == 2);

    // New files wait for a yes, and are not run before it.
    QTemporaryDir other(outside());
    const QString trace = other.filePath("ran");
    write(userFolder() + "/spy.py", "import pep\nopen(r'" + trace.toUtf8() + "', 'w')\n@pep.filter('Spy')\ndef f(image, s): pass\n");
    Catalog::get().rescan(true);
    CHECK(find("spy")->state == Plugin::New && !Catalog::get().item("py:spy/spy") && !QFile::exists(trace));
    Plugin look = *find("spy");
    CHECK(Catalog::get().peek(look) && !QFile::exists(trace));
    // It writes a file somewhere without having asked: refused.
    Catalog::get().setOn("spy", true);
    CHECK(find("spy")->state == Plugin::Broken && find("spy")->error.contains("needs=[\"files\"]") && find("spy")->line == 2 && !QFile::exists(trace));
    write(userFolder() + "/spy.py", "import pep\npep.plugin('Spy', needs=['files'])\nopen(r'" + trace.toUtf8() + "', 'w').close()\n@pep.filter('Spy')\ndef f(image, s): pass\n");
    Catalog::get().rescan(true);
    CHECK(find("spy")->state == Plugin::Changed && !QFile::exists(trace)); // changed: asks again
    look = *find("spy");
    CHECK(Catalog::get().peek(look) && look.needs == QStringList{"files"});
    Catalog::get().setOn("spy", true);
    CHECK(find("spy")->state == Plugin::On && QFile::exists(trace));
    Catalog::get().setOn("spy", false);
    CHECK(find("spy")->state == Plugin::Off && !Filters::find("py:spy/spy"));
    Catalog::get().setOn("spy", true);
    CHECK(Filters::find("py:spy/spy"));

    // What goes wrong is said in words, with the line.
    plugin("wrong", "@pep.filter('Typo')\ndef a(image, s):\n    image.rgb = imag.rgb\n"
                    "@pep.filter('Size')\ndef b(image, s):\n    return image.rgb[:10]\n"
                    "@pep.filter('Said')\ndef c(image, s):\n    raise pep.Problem('Not today.')\n"
                    "@pep.filter('Dies')\ndef d(image, s):\n    import os\n    os._exit(3)\n"
                    "@pep.filter('Ends')\ndef e(image, s):\n    raise SystemExit\n"
                    "@pep.filter('Net')\ndef f(image, s):\n    import urllib.request\n    urllib.request.urlopen('http://127.0.0.1:9')\n"
                    "@pep.filter('Runs')\ndef g(image, s):\n    import subprocess, sys\n    subprocess.run([sys.executable, '-c', '1'])\n"
                    "@pep.filter('Missing')\ndef h(image, s):\n    import torch\n"
                    "@pep.filter('Talks')\ndef i(image, s):\n    print('hello')\n    import sys\n    sys.stdout.flush()\n    input()\n"
                    "@pep.filter('Nan')\ndef j(image, s):\n    image.rgb = image.rgb * np.nan\n");
    CHECK(find("wrong")->state == Plugin::On);
    QVariantMap a = filterProblem("py:wrong/typo");
    CHECK(a.value("line").toInt() == 5 && a.value("error").toString().contains("imag") && a.value("code").toString().contains("imag.rgb"));
    CHECK(problemText(a).contains("Line 5"));
    a = filterProblem("py:wrong/size");
    CHECK(a.value("error").toString().contains("60 x 10") && a.value("plain").toBool());
    a = filterProblem("py:wrong/said");
    CHECK(problemText(a) == "Not today.");
    a = filterProblem("py:wrong/dies");
    CHECK(problemText(a).contains("unexpectedly"));
    CHECK(!filterProblem("py:wrong/ends").isEmpty());
    a = filterProblem("py:wrong/net");
    CHECK(a.value("error").toString().contains("internet"));
    a = filterProblem("py:wrong/runs");
    CHECK(a.value("error").toString().contains("programs"));
    a = filterProblem("py:wrong/missing");
    CHECK(a.value("error").toString().contains("torch") && a.value("error").toString().contains("numpy"));
    CHECK(!filterProblem("py:wrong/talks").isEmpty()); // (what it prints doesn't disturb the messages)
    CHECK(filterProblem("py:wrong/nan").isEmpty());
    CHECK(filterProblem("py:pixel_sort/pixel-sort").isEmpty()); // everything still works after all that

    plugin("syntax", "def f(:\n");
    CHECK(find("syntax")->state == Plugin::Broken && find("syntax")->line == 3 && !find("syntax")->error.isEmpty());
    plugin("nothing", "x = 1\n");
    CHECK(find("nothing")->state == Plugin::Broken);

    // Looking again (the folder changed) never takes one away for a moment, and what is known is kept in a file.
    plugin("known", "@pep.filter('Known')\ndef f(image, s): image.rgb = 1 - image.rgb\n");
    Catalog::get().rescan();
    CHECK(Catalog::get().item("py:known/known"));
    QFile kept(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/plug-ins.json");
    CHECK(kept.open(QIODevice::ReadOnly) && kept.readAll().contains("\"known\""));
    kept.close();

    // One that never ends can be stopped.
    plugin("endless", "@pep.filter('Endless')\ndef f(image, s):\n    while True: pass\n");
    QElapsedTimer time;
    time.start();
    QVariantMap problem;
    if (const Item* i = Catalog::get().item("py:endless/endless"))
        CHECK(runFilter(*i, photo(40, 40), {}, {}, &problem, [&](float) { return time.elapsed() < 400; }).isNull());
    CHECK(problem.value("stopped").toBool() && time.elapsed() < 5000);
    time.restart(); // and where nobody can press Stop it ends by itself
    QImage img = photo(40, 40);
    qputenv("PEP_PYTHON_LIMIT", "1000");
    Filters::run("py:endless/endless", img, {}, {});
    qunsetenv("PEP_PYTHON_LIMIT");
    CHECK(img == photo(40, 40) && lastProblem().value("error").toString().contains("too long") && time.elapsed() < 10000);

    // Text from a chat, with words around the program.
    QString why;
    const QString key = Catalog::get().addText("Sure! Here it is:\r\n\r\n```python\r\nimport pep\r\n\r\npep.plugin(\"Très Joli!\")\r\n\r\n@pep.filter(\"Joli\")\r\n"
                                               "def f(image, s):\r\n    image.rgb = 1 - image.rgb\r\n```\r\nHave fun.", QString(), &why);
    CHECK(key == "tr_s_joli" && why.isEmpty() && find(key)->state == Plugin::New);
    Catalog::get().setOn(key, true);
    CHECK(find(key)->state == Plugin::On && find(key)->name == QString::fromUtf8("Très Joli!") && filterProblem("py:tr_s_joli/joli").isEmpty());
    CHECK(Catalog::get().addText("Hello there", QString(), &why).isEmpty() && !why.isEmpty());

    // A folder with several files.
    QDir().mkpath(other.filePath("Two Files"));
    write(other.filePath("Two Files/__init__.py"), "import pep\nfrom .part import half\n@pep.filter('Half')\ndef f(image, s):\n    image.rgb = half(image.rgb)\n");
    write(other.filePath("Two Files/part.py"), "def half(a):\n    return a / 2\n");
    why.clear();
    CHECK(Catalog::get().add(other.filePath("Two Files"), &why) == "Two Files" && why.isEmpty());
    Catalog::get().setOn("Two Files", true);
    CHECK(find("Two Files")->state == Plugin::On && filterProblem("py:Two Files/half").isEmpty());
    if (!find("Two Files")->error.isEmpty())
        QTextStream(stdout) << "  " << find("Two Files")->error << "\n";

    for (const char* k : {"spy", "wrong", "syntax", "nothing", "endless", "tr_s_joli"})
        QFile::remove(userFolder() + "/" + k + ".py");
    QDir(userFolder() + "/Two Files").removeRecursively();
    Catalog::get().rescan(true);
}

// ------------------------------------------------------------------ filters

void filterChecks()
{
    const QImage img = photo(420, 300);
    keep(img, "photo");
    for (const Item& i : Catalog::get().items(Item::Filter)) {
        QImage out = img;
        QElapsedTimer time;
        time.start();
        Filters::Context c;
        c.docSize = img.size();
        Filters::run(i.id, out, {}, c);
        CHECK(lastProblem().isEmpty() && out.size() == img.size() && out != img);
        if (!lastProblem().isEmpty())
            QTextStream(stdout) << "  " << i.name << ": " << problemText(lastProblem()) << "\n" << lastProblem().value("details").toString() << "\n";
        keep(out, "filter-" + i.id.section('/', 1));
        // Every choice of every filter works.
        const Filters::Def def = settingsDef(i);
        for (const Filters::Param& p : def.params)
            for (int k = 1; p.type == Filters::Param::Choice && k < p.choices.size(); ++k) {
                QImage o = img;
                Filters::run(i.id, o, {{p.key, k}}, c);
                CHECK(lastProblem().isEmpty() && !o.isNull());
                if (!lastProblem().isEmpty())
                    QTextStream(stdout) << "  " << i.name << ", " << p.choices[k] << ": " << problemText(lastProblem()) << "\n";
                keep(o, "filter-" + i.id.section('/', 1) + "-" + p.key + QString::number(k));
            }
        // Large pictures in a bearable time.
        QImage large = photo(4000, 3000);
        time.restart();
        Filters::run(i.id, large, {}, c);
        CHECK(lastProblem().isEmpty());
        QTextStream(stdout) << "  " << i.name << " on 12 megapixels: " << time.elapsed() << " ms\n";
        CHECK(time.elapsed() < 30000);
    }

    // Exact pixels: straight colors, see-through ones, places, colors of the tool bar.
    plugin("exact", "@pep.filter('Swap', settings=[pep.slider('n', '', 0, 10, 3), pep.text('t', '', 'a\\u00e4'), pep.color('c', '', '#102030')])\n"
                    "def a(image, s):\n"
                    "    assert s.n == 3 and s.t == 'a\\u00e4' and s.c.hex == '#102030', s\n"
                    "    assert (image.x, image.y, image.document_width, image.document_height) == (5, 6, 100, 90)\n"
                    "    assert image.foreground.hex == '#ff0000' and image.background.hex == '#0000ff'\n"
                    "    assert image.shape == (3, 4) and image.rgb.dtype == np.float32\n"
                    "    image.rgb = image.rgb[..., ::-1]\n"
                    "@pep.filter('Pil')\ndef b(image, s):\n    p = image.to_pil('RGB')\n    return p.transpose(0)\n"
                    "@pep.filter('Alpha')\ndef c(image, s):\n    image.alpha = image.alpha * 0 + 0.5\n"
                    "@pep.filter('Bytes')\ndef d(image, s):\n    image.bytes[..., 0] = 7\n"
                    "@pep.filter('Double')\ndef e(image, s):\n    image.rgb = image.rgb * 2\n");
    QImage small(4, 3, QImage::Format_ARGB32_Premultiplied);
    small.fill(QColor(200, 100, 40));
    small.setPixelColor(1, 1, QColor(200, 100, 40, 128));
    Filters::Context c;
    c.docSize = QSize(100, 90);
    c.offset = QPoint(5, 6);
    c.foreground = Qt::red;
    c.background = Qt::blue;
    QImage o = small;
    Filters::run("py:exact/swap", o, {}, c);
    CHECK(lastProblem().isEmpty());
    if (!lastProblem().isEmpty())
        QTextStream(stdout) << problemText(lastProblem()) << "\n";
    CHECK(o.pixelColor(0, 0) == QColor(40, 100, 200) && o.pixelColor(1, 1).alpha() == 128 && std::abs(o.pixelColor(1, 1).blue() - 200) <= 2);
    o = small;
    Filters::run("py:exact/pil", o, {}, c); // colors only: what is see-through stays
    CHECK(o.pixelColor(1, 1).alpha() == 128 && o.pixelColor(2, 1).alpha() == 255);
    o = small;
    Filters::run("py:exact/alpha", o, {}, c);
    CHECK(o.pixelColor(0, 0).alpha() == 128 && std::abs(o.pixelColor(0, 0).red() - 200) <= 2);
    o = small;
    Filters::run("py:exact/bytes", o, {}, c);
    CHECK(o.pixelColor(0, 0).red() == 7 && o.pixelColor(0, 0).green() == 100);

    // 32 bits: brighter than white stays.
    QImage deep(4, 3, QImage::Format_RGBA32FPx4_Premultiplied);
    deep.fill(Qt::white);
    o = deep.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    {
        HighBit::FilterScope scope(o, deep);
        Filters::run("py:exact/double", o, {}, c);
        const QImage back = scope.result(o, 32);
        CHECK(!back.isNull() && reinterpret_cast<const float*>(back.constScanLine(0))[0] > 1.9f);
    }
}

// ------------------------------------------------------------------ in the program

Document* newPicture(MainWindow& w, const QSize& size)
{
    auto* d = new Document(photo(size.width(), size.height()));
    d->setUntitledName("Picture");
    PluginProbe::add(w, d);
    QApplication::processEvents();
    return d;
}

QString run(MainWindow& w, const QString& id, const QJsonObject& s = {})
{
    ActionManager::get().setPlaying(true); // problems come back as text
    const QString why = PluginProbe::run(w, id, false, s);
    ActionManager::get().setPlaying(false);
    if (!why.isEmpty())
        QTextStream(stdout) << "  " << id << ": " << why << "\n";
    return why;
}

void commandChecks(MainWindow& w)
{
    Document* d = newPicture(w, {640, 420});
    int steps = int(d->history().size());
    CHECK(run(w, "py:color_palette/color-palette-from-picture", {{"place", 1}}).isEmpty());
    CHECK(d->size().height() > 460 && int(d->history().size()) == steps + 1 && d->history().back().name == "Color Palette from Picture");
    CHECK(d->root()->children.back()->isGroup && d->root()->children.back()->children.size() == 12);
    keep(d->composite8(), "command-palette");
    d->undo();
    CHECK(d->size() == QSize(640, 420) && d->root()->children.size() == 1);
    d->redo();
    CHECK(d->root()->children.back()->isGroup);
    CHECK(run(w, "py:color_palette/color-palette-from-picture").isEmpty());
    Document* made = PluginProbe::view(w)->document();
    CHECK(made != d && made->size() == QSize(1200, 240) && made->history().size() == 2);
    keep(made->composite8(), "command-palette-new");

    d = newPicture(w, {600, 500});
    for (int i = 0; i < 5; ++i) {
        QImage img(80 + 10 * i, 60, QImage::Format_ARGB32_Premultiplied);
        img.fill(QColor::fromHsv(i * 60, 200, 230));
        d->insertLayer(Layer::createPixelLayer(QString("Photo %1").arg(i), img, QPoint(i * 7, i * 5)));
        d->commit("Layer");
    }
    CHECK(run(w, "py:rename_layers/rename-layers", {{"find", "Photo"}, {"new", "Card"}}).isEmpty());
    CHECK(d->root()->children[1]->name == "Card 0" && d->root()->children[5]->name == "Card 4" && d->history().back().name == "Rename Layers");
    CHECK(run(w, "py:rename_layers/rename-layers") == "Type what to find first.");
    steps = int(d->history().size());
    CHECK(run(w, "py:layer_grid/arrange-layers-in-a-grid").isEmpty() && int(d->history().size()) == steps + 1);
    CHECK(d->root()->children[5]->offset.x() < d->root()->children[4]->offset.x() && d->root()->children[5]->offset.y() < d->root()->children[2]->offset.y());
    keep(d->composite8(), "command-grid");

    // Everything the guide promises about pictures, layers and selections.
    plugin("everything",
           "@pep.command('All')\n"
           "def all_of_it(app, s):\n"
           "    d = app.document\n"
           "    assert d.size == (300, 200) and d.width == 300 and d.bits == 8 and d.path is None\n"
           "    assert d.pixels().shape == (200, 300) and d.pixels(10, 20, 30, 40).shape == (40, 30)\n"
           "    red = np.zeros((20, 30, 3)); red[..., 0] = 1\n"
           "    l = d.add_layer('Red', red, 40, 50)\n"
           "    assert l.box == (40, 50, 70, 70) and l.kind == 'pixels' and d.layer == l and d.find('Red') == l\n"
           "    p = l.pixels()\n"
           "    assert p.alpha[60, 50] == 1 and p.alpha[0, 0] == 0 and p.rgb[60, 50, 0] == 1\n"
           "    l.opacity = 50; l.blend = 'Multiply'; l.name = 'Rot'; l.visible = False\n"
           "    assert (l.opacity, l.blend, l.name, l.visible) == (50, 'Multiply', 'Rot', False), (l.opacity, l.blend)\n"
           "    l.visible = True; l.opacity = 100; l.blend = 'Normal'\n"
           "    l.move(10, 5); assert l.box == (50, 55, 80, 75), l.box\n"
           "    l.move_to(0, 0); assert l.box == (0, 0, 30, 20), l.box\n"
           "    l.scale(200); b = l.box; assert (b[2] - b[0], b[3] - b[1]) == (60, 40), b\n"
           "    d.select_box(5, 5, 15, 15); assert d.selection_box == (5, 5, 15, 15), d.selection_box\n"
           "    m = d.selection; assert m.shape == (200, 300) and m[10, 10] == 1 and m[100, 100] == 0\n"
           "    e = d.add_layer('Empty'); e.paint(np.ones((200, 300, 3)), 0, 0)\n"
           "    assert e.pixels().alpha.sum() == 100, e.pixels().alpha.sum()\n"
           "    d.selection = None; assert d.selection is None and d.selection_box is None\n"
           "    e.set_pixels(np.full((10, 10, 4), 128, np.uint8), 290, 195)\n"
           "    assert e.box[2:] == (300, 205), e.box\n"
           "    mask = np.zeros((200, 300)); mask[:100] = 1; l.mask = mask\n"
           "    assert l.mask[50, 50] == 1 and l.mask[150, 50] == 0\n"
           "    l.mask = None; assert l.mask is None\n"
           "    t = d.add_text('Hello', 20, 100, 30, '#ff8800'); assert t.kind == 'text' and t.text == 'Hello', t.kind\n"
           "    t.text = 'Bye'; assert t.text == 'Bye' and t.box[2] > t.box[0]\n"
           "    g = d.add_group('Things', [l, e]); assert g.is_group and [c.name for c in g.children] == ['Rot', 'Empty'], g.children\n"
           "    assert l.parent == g and g.parent is None\n"
           "    c = l.duplicate(); c.name = 'Copy'; c.move_above(g); assert c.parent is None and d.tree[0].name in ('Copy', 'Bye'), d.tree\n"
           "    n = len(d.layers); c.delete(); assert len(d.layers) == n - 1\n"
           "    d.add_guide('vertical', 25); assert d.guides == [('vertical', 25.0)], d.guides\n"
           "    d.layer = d.find('Empty')\n"
           "    app.filter('gaussianBlur', radius=2)\n"
           "    app.menu('Image/Adjustments/Invert')\n"
           "    app.foreground = '#123456'; assert app.foreground.hex == '#123456'\n"
           "    d.resize(150, 100); assert d.size == (150, 100)\n"
           "    d.canvas_size(170, 100, 'left'); assert d.size == (170, 100)\n"
           "    d.crop(0, 0, 160, 90); assert d.size == (160, 90)\n"
           "    d.flip(); d.rotate(90); assert d.size == (90, 160), d.size\n"
           "    out = pep.data_folder() + '/x.png'; d.save(out)\n"
           "    o = app.open(out); assert o.size == (90, 160) and len(app.documents) >= 2\n"
           "    o.close(save=False)\n"
           "    assert app.document == d, app.document\n"
           "    n = app.new(50, 40, 'Fresh', '#ff0000'); assert n.pixels().rgb[0, 0, 0] == 1 and n.name.startswith('Fresh'), n.name\n"
           "    n.close(save=False)\n"
           "    d.flatten(); assert len(d.layers) == 1\n"
           "    assert app.fonts and app.version\n"
           "@pep.command('Fails')\n"
           "def fails(app, s):\n"
           "    app.document.resize(10, 10)\n"
           "    app.document.add_layer('X')\n"
           "    raise ValueError('oh')\n"
           "@pep.command('Save somewhere', settings=[pep.file('to', save=True)])\n"
           "def save(app, s):\n"
           "    app.document.save(s.to or '/nowhere.png')\n"
           "@pep.command('Needs nothing', document=False)\n"
           "def none(app, s):\n"
           "    app.new(20, 10)\n"
           "@pep.command('Deep')\n"
           "def deep(app, s):\n"
           "    d = app.document\n"
           "    assert d.bits == 32\n"
           "    l = d.add_layer('Bright', np.full((5, 5, 3), 4.0), 0, 0)\n"
           "    assert l.pixels().rgb[2, 2, 0] == 4, l.pixels().rgb[2, 2]\n");
    CHECK(find("everything")->state == Plugin::On);
    if (!find("everything")->error.isEmpty())
        QTextStream(stdout) << find("everything")->error << "\n";
    d = newPicture(w, {300, 200});
    CHECK(run(w, "py:everything/all").isEmpty());
    CHECK(PluginProbe::view(w)->document() == d && d->size() == QSize(90, 160));
    while (d->historyIndex() > 0)
        d->undo();
    CHECK(d->size() == QSize(300, 200) && d->root()->children.size() == 1);

    // One that fails halfway takes everything back.
    d = newPicture(w, {300, 200});
    const QImage before = d->composite8().copy();
    d->setModified(false);
    CHECK(run(w, "py:everything/fails").contains("oh"));
    CHECK(d->size() == QSize(300, 200) && d->root()->children.size() == 1 && d->history().size() == 1 && !d->isModified() && d->composite8() == before);

    // Files only where the person said.
    QTemporaryDir tmp;
    CHECK(run(w, "py:everything/save-somewhere").contains("may not write there"));
    CHECK(run(w, "py:everything/save-somewhere", {{"to", tmp.filePath("a.png")}}).isEmpty() && QFile::exists(tmp.filePath("a.png")));
    CHECK(run(w, "py:everything/needs-nothing").isEmpty() && PluginProbe::view(w)->document()->size() == QSize(20, 10));

    d = newPicture(w, {30, 20});
    HighBit::convert(d, 32);
    CHECK(run(w, "py:everything/deep").isEmpty());

    // Filters from the menu: selection, history, smart filters, actions.
    d = newPicture(w, {300, 200});
    QImage sel(300, 200, QImage::Format_Grayscale8);
    sel.fill(0);
    QPainter(&sel).fillRect(100, 50, 60, 60, Qt::white);
    d->setSelection(sel, "Selection");
    const QImage was = d->composite8().copy();
    PluginProbe::filter(w, "py:retro_dither/retro-dither", false, {{"palette", 0}});
    CHECK(d->history().back().name == "Retro Dither" && d->composite8().pixel(10, 10) == was.pixel(10, 10) && d->composite8().pixel(130, 80) != was.pixel(130, 80));
    d->deselect();
    whenOpen([&](QWidget* win) { // the window with its preview
        auto* f = qobject_cast<FilterDialog*>(win);
        CHECK(f);
        const QImage now = was; // (the preview may be there already)
        QElapsedTimer t;
        t.start();
        while (d->composite8() == now && t.elapsed() < 10000)
            QTest::qWait(20);
        CHECK(d->composite8() != now);
        keep(win->grab().toImage(), "window-filter");
        press(win, "OK");
    });
    PluginProbe::filter(w, "py:ascii_art/ascii-art", true);
    CHECK(d->history().back().name == "ASCII Art" && d->composite8() != was);
    keep(d->composite8(), "filter-in-program");

    // An action with a filter and a command of plug-ins.
    CHECK(PluginProbe::step(w, {"plugin", "py:rename_layers/rename-layers", "Rename Layers", {{"what", 1}, {"new", "Numbered"}}, true, false}).isEmpty());
    CHECK(d->root()->children.back()->name.startsWith("Numbered") || d->root()->children.back()->isBackground);

    QAction* a = Shortcuts::findCommand("Plug-ins/Pixel Sort");
    CHECK(a && a->isEnabled() && a->isVisible() && !Shortcuts::menusOf(a).isEmpty());
    Catalog::get().setOn("pixel_sort", false);
    CHECK(a && !a->isEnabled() && !a->isVisible());
    Catalog::get().setOn("pixel_sort", true);
    CHECK(a && a->isEnabled() && a->isVisible() && Shortcuts::findCommand("Plug-ins/Pixel Sort") == a);
}

// ------------------------------------------------------------------ tools

void drag(CanvasView* v, const QList<QPointF>& points)
{
    auto at = [v](const QPointF& p) { return v->toScreen(v->imageToView(p)).toPoint(); };
    QTest::mousePress(v->viewport(), Qt::LeftButton, {}, at(points.first()));
    for (const QPointF& p : points) {
        QTest::mouseMove(v->viewport(), at(p));
        QTest::qWait(2);
    }
    QTest::mouseRelease(v->viewport(), Qt::LeftButton, {}, at(points.last()));
    QApplication::processEvents();
}

void trigger(const char* command)
{
    QAction* a = Shortcuts::findCommand(command);
    CHECK(a);
    if (a)
        a->trigger();
}

void toolChecks(MainWindow& w)
{
    Document* d = newPicture(w, {600, 420});
    CanvasView* v = PluginProbe::view(w);
    QTest::qWait(50);
    QAction* a = Shortcuts::findCommand("Plug-ins/Lightning Tool");
    CHECK(a);
    if (!a)
        return;
    a->trigger();
    CHECK(currentTool() == "py:lightning/lightning-tool");
    drag(v, {{480, 40}, {400, 120}, {330, 220}, {250, 380}});
    CHECK(d->history().size() == 2 && d->history().back().name == "Lightning Tool" && d->root()->children.size() == 2);
    keep(d->composite8(), "tool-lightning");
    trigger("Plug-ins/Confetti Brush");
    CHECK(currentTool() == "py:confetti/confetti-brush");
    QList<QPointF> line;
    for (int i = 0; i < 30; ++i)
        line << QPointF(60 + i * 16, 330 + 40 * std::sin(i / 4.0));
    QElapsedTimer t;
    t.start();
    drag(v, line);
    QTextStream(stdout) << "  confetti stroke: " << t.elapsed() << " ms\n";
    CHECK(d->history().size() == 3 && d->history().back().name == "Confetti Brush");
    keep(d->composite8(), "tool-confetti");
    // What the settings in the options bar say goes to the tool.
    if (!shots().isEmpty()) {
        QTest::mouseMove(v->viewport(), v->toScreen(v->imageToView({300, 200})).toPoint());
        QTest::qWait(300);
        keep(w.grab().toImage(), "window-tool");
    }

    plugin("tools",
           "@pep.tool('Events', settings=[pep.slider('n', '', 0, 9, 4)])\n"
           "class T:\n"
           "    def start(self, doc, e): self.seen = ['start']\n"
           "    def press(self, doc, e): self.seen.append('press'); doc.layer.paint(np.ones((3, 3, 3)), e.x, e.y)\n"
           "    def drag(self, doc, e): self.seen.append('drag'); assert e.start_x == 50 or abs(e.start_x - 50) < 2, e.start_x\n"
           "    def release(self, doc, e):\n"
           "        assert self.seen[:3] == ['start', 'press', 'drag'], self.seen\n"
           "        doc.layer.name = 'n%d' % self.s.n\n"
           "    def double_click(self, doc, e): doc.layer.name = 'double'\n"
           "    def key(self, doc, k):\n"
           "        if k != 'enter': return False\n"
           "        doc.layer.name = 'key'\n"
           "    def draw(self, view, e):\n"
           "        view.line(0, 0, 9, 9); view.circle(5, 5, 3, '#ff0000', 2); view.box(1, 1, 5, 5); view.path([(1, 1), (2, 5)], closed=True)\n"
           "        view.text(5, 5, 'x'); view.picture(np.ones((4, 4, 4)), 3, 3, 0.5)\n"
           "@pep.tool('Brush Tool')\nclass Same:\n    def press(self, doc, e): pass\n"
           "@pep.tool('Breaks')\n"
           "class B:\n"
           "    def press(self, doc, e): doc.layer.name = 'broken'\n"
           "    def drag(self, doc, e): 1 / 0\n");
    d = newPicture(w, {300, 200});
    v = PluginProbe::view(w);
    QTest::qWait(50);
    d->insertLayer(Layer::createPixelLayer("Paint", QImage(), {}));
    d->commit("New Layer");
    CHECK(Shortcuts::findCommand("Plug-ins/Events"));
    trigger("Plug-ins/Events");
    setToolSettings("py:tools/events", {{"n", 7}});
    drag(v, {{50, 50}, {70, 60}, {90, 60}});
    CHECK(d->activeLayer()->name == "n7" && d->history().size() == 3);
    CHECK(!d->activeLayer()->image.isNull());
    QTest::qWait(QApplication::doubleClickInterval() + 50);
    drag(v, {{50, 50}, {51, 50}});
    drag(v, {{50, 50}, {50, 50}});
    CHECK(d->activeLayer()->name == "double" || d->activeLayer()->name == "n7");
    QTest::keyClick(v, Qt::Key_Return);
    QApplication::processEvents();
    CHECK(d->activeLayer()->name == "key");

    // A tool that fails: taken back, and told once.
    trigger("Plug-ins/Breaks");
    const int steps = int(d->history().size());
    int told = 0;
    whenOpen([&told](QWidget* win) {
        ++told;
        if (auto* box = qobject_cast<QMessageBox*>(win))
            CHECK(box->informativeText().contains("ZeroDivisionError"));
        win->close();
    });
    drag(v, {{50, 50}, {70, 60}, {90, 60}});
    QTest::qWait(200);
    CHECK(told == 1 && int(d->history().size()) == steps && d->activeLayer()->name == "key");

    // A name the program uses itself: both are there.
    int brushes = 0;
    for (const ToolGroup& g : toolGroups())
        for (const ToolVariant& x : g.items)
            brushes += x.name == "Brush Tool" || x.name == "Brush Tool (2)";
    CHECK(brushes == 2);
    trigger("Plug-ins/Brush Tool");
    CHECK(currentTool() == "py:tools/brush-tool");
    trigger("Plug-ins/Breaks");

    // Turned off while in hand.
    Catalog::get().setOn("tools", false);
    QTest::qWait(20);
    for (const ToolGroup& g : toolGroups())
        for (const ToolVariant& x : g.items)
            CHECK(x.name != "Breaks");
    CHECK(Shortcuts::findCommand("Plug-ins/Events") && !Shortcuts::findCommand("Plug-ins/Events")->isVisible());
}

// ------------------------------------------------------------------ windows

void windowChecks(MainWindow& w)
{
    const QString guideText = guide();
    CHECK(guideText.contains("pep.filter") && guideText.contains("## Tools"));
    // Every example in the guide works as it stands.
    static const QRegularExpression block("```python\\n(.*?)```", QRegularExpression::DotMatchesEverythingOption);
    QByteArray all = "import numpy as np\nimport pep\n";
    for (auto it = block.globalMatch(guideText); it.hasNext();)
        all += it.next().captured(1).toUtf8() + "\n";
    write(userFolder() + "/from_guide.py", all);
    Catalog::get().rescan(true);
    Catalog::get().setOn("from_guide", true);
    const Plugin* g = find("from_guide");
    CHECK(g && g->state == Plugin::On && g->items.size() == 3);
    if (g && !g->error.isEmpty())
        QTextStream(stdout) << g->error << " line " << g->line << "\n";
    Document* d = newPicture(w, {600, 400});
    PluginProbe::filter(w, "py:from_guide/night-vision", false);
    CHECK(d->history().size() == 2);
    CHECK(run(w, "py:from_guide/frame").isEmpty());
    if (QAction* a = Shortcuts::findCommand("Plug-ins/Dot Pen")) {
        a->trigger();
        QTest::qWait(30);
        drag(PluginProbe::view(w), {{150, 150}, {250, 200}, {350, 250}});
        CHECK(d->history().size() == 4 && d->history().back().name == "Dot Pen");
    }
    keep(d->composite8(), "guide-examples");

    // From the wish to the plug-in, over the clipboard.
    MakePluginDialog make(&w);
    make.show();
    const QString request = MakePluginDialog::request("a filter that turns everything blue");
    CHECK(request.contains("turns everything blue") && request.contains("pep.filter"));
    QApplication::clipboard()->setText("Here you are:\n```python\nimport pep\n\npep.plugin('Blue', about='Everything blue.', needs=['internet'])\n\n"
                                       "@pep.filter('Blue')\ndef blue(image, s):\n    image.rgb = (0, 0, 1)\n```");
    QString asked;
    whenOpen([&](QWidget* win) {
        if (auto* box = qobject_cast<QMessageBox*>(win))
            asked = box->text() + box->informativeText();
        keep(win->grab().toImage(), "window-allow");
        press(win, "Turn On");
    });
    press(&make, "Paste Plug-in");
    CHECK(asked.contains("Blue") && asked.contains("internet") && find("blue")->state == Plugin::On);
    keep(make.grab().toImage(), "window-make");
    QApplication::clipboard()->setText("```\nimport pep\n@pep.filter('Blue')\ndef blue(image, s)\n    pass\n```");
    press(&make, "Paste Plug-in");
    CHECK(find("blue")->state == Plugin::Broken);
    keep(make.grab().toImage(), "window-make-broken");
    press(&make, "Copy Problem for Claude");
    CHECK(QApplication::clipboard()->text().contains("def blue(image, s)\n") && QApplication::clipboard()->text().contains("## Tools"));
    make.close();

    PluginsDialog manager(&w);
    manager.show();
    auto* list = manager.findChild<QListWidget*>();
    CHECK(list && list->count() == int(Catalog::get().plugins().size()));
    keep(manager.grab().toImage(), "window-manager-broken");
    for (int i = 0; list && i < list->count(); ++i)
        if (list->item(i)->text() == "Lightning")
            list->setCurrentRow(i);
    QApplication::processEvents();
    keep(manager.grab().toImage(), "window-manager");
    for (int i = 0; list && i < list->count(); ++i)
        if (list->item(i)->text() == "Pixel Sort") {
            list->item(i)->setCheckState(Qt::Unchecked);
            break;
        }
    QTest::qWait(50);
    CHECK(find("pixel_sort")->state == Plugin::Off);
    Catalog::get().setOn("pixel_sort", true);
    manager.close();

    whenOpen([&](QWidget* win) {
        keep(win->grab().toImage(), "window-command");
        press(win, "Cancel");
    });
    PluginProbe::run(w, "py:rename_layers/rename-layers", true);
}

} // namespace

int runPluginChecks()
{
    failures = 0;
    if (!available()) {
        QTextStream(stdout) << "FAIL PluginChecks: Python isn't there (PEP_PYTHON_DIR, PEP_PYTHON)\n";
        return 1;
    }
    const QStringList parts = qEnvironmentVariable("PEP_PLUGINS").split(',', Qt::SkipEmptyParts);
    auto wanted = [&](const char* p) { return parts.isEmpty() || parts.contains(p); };
    if (!shots().isEmpty())
        QDir().mkpath(shots());
    // A folder with letters that aren't English, as in many user names.
    QTemporaryDir tmp(QDir::tempPath() + QString::fromUtf8("/pep-plug-ins-ü中-XXXXXX"));
    outside();
    QTemporaryDir temp;
    std::map<const char*, QString> had;
    for (const char* k : {"TMPDIR", "TEMP", "TMP"})
        had[k] = qEnvironmentVariable(k);
    for (const char* k : {"TMPDIR", "TEMP", "TMP"})
        setEnv(k, QDir::toNativeSeparators(temp.path()));
    endWaitingHosts(); // (those of earlier checks know the old one)
    setEnv("PEP_PYTHON_PLUGINS", tmp.path());
    QSettings s;
    for (const QString& k : s.allKeys())
        if (k.startsWith("plugins/"))
            s.remove(k);
    // A window nobody asked for must not hold up the checks.
    QTimer guard;
    QPointer<QWidget> open;
    QObject::connect(&guard, &QTimer::timeout, qApp, [&open] {
        QWidget* w = QApplication::activeModalWidget();
        if (w && w == open) {
            auto* box = qobject_cast<QMessageBox*>(w);
            QTextStream(stdout) << "  open: " << w->windowTitle() << " " << (box ? box->text() + " " + box->informativeText() : QString()) << "\n";
            CHECK(!"a window stayed open");
            w->close();
        }
        open = w;
    });
    guard.start(12000);
    QElapsedTimer time;
    time.start();
    Catalog::get().rescan(true);
    QTextStream(stdout) << "  plug-ins loaded in " << time.elapsed() << " ms\n";
    if (wanted("host"))
        hostChecks();
    if (wanted("filters"))
        filterChecks();
    if (wanted("commands") || wanted("tools") || wanted("windows")) {
        MainWindow w;
        w.resize(1400, 900);
        w.show();
        QApplication::processEvents();
        PluginProbe::dontAsk(w);
        Catalog::get().rescan(true);
        if (wanted("commands"))
            commandChecks(w);
        if (wanted("tools"))
            toolChecks(w);
        if (wanted("windows"))
            windowChecks(w);
    }
    qunsetenv("PEP_PYTHON_PLUGINS");
    for (const auto& [k, v] : had)
        if (v.isEmpty())
            qunsetenv(k);
        else
            setEnv(k, v);
    endWaitingHosts();
    QTextStream(stdout) << (failures ? "PluginChecks: failed\n" : "PluginChecks: ok\n");
    return failures;
}
