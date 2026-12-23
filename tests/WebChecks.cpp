// Self-checks for slices, image assets, artboards and splitting scans. Run alone with PEP_ONLY_WEB=1 layerops.
#include "CanvasView.h"
#include "Document.h"
#include "ExportFiles.h"
#include "ImageAssets.h"
#include "ImageOps.h"
#include "Layer.h"
#include "PhotoSplit.h"
#include "PsdFormat.h"
#include "Slices.h"
#include "ToolSettings.h"
#include "VectorPath.h"
#include "tools/ArtboardTool.h"
#include "tools/SliceTools.h"

#include <QDir>
#include <QFile>
#include <QImageReader>
#include <QPainter>
#include <QTemporaryDir>
#include <QTextStream>

#include <cmath>
#include <memory>

namespace {
int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL WebChecks line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

ToolEvent at(double x, double y, Qt::KeyboardModifiers m = Qt::NoModifier)
{
    ToolEvent e;
    e.pos = QPointF(x, y);
    e.modifiers = m | Qt::ControlModifier; // no snapping
    e.button = Qt::LeftButton;
    e.buttons = Qt::LeftButton;
    return e;
}

Layer* box(Document* d, const QString& name, const QRect& r, const QColor& c)
{
    QImage img(r.size(), QImage::Format_ARGB32_Premultiplied);
    img.fill(c);
    auto l = Layer::createPixelLayer(name, img, r.topLeft());
    Layer* raw = l.get();
    d->root()->addChild(l);
    d->setActiveLayer(raw);
    return raw;
}

int area(const std::vector<Slices::Cell>& cells)
{
    int a = 0;
    for (const auto& c : cells)
        a += c.rect.width() * c.rect.height();
    return a;
}

void slices()
{
    std::unique_ptr<Document> d(Document::createBlank(400, 300, Qt::white, 72, "Page"));
    Layer* red = box(d.get(), "Logo", QRect(20, 10, 100, 40), Qt::red);
    d->commit("box");
    SliceList l;
    auto add = [&](const QRect& r) -> Slice& {
        Slice s;
        s.id = l.nextId();
        s.rect = r;
        l.items.push_back(s);
        return l.items.back();
    };
    add(QRect(100, 60, 200, 100)).name = "banner";
    l.items[0].url = "https://example.com/?a=1&b=2";
    l.items[0].target = "_blank";
    l.items[0].alt = "A \"big\" banner";
    add(QRect(250, 120, 100, 100)); // over a corner of the first
    Slice& follow = add(QRect());
    follow.layer = red->id();
    Slice& text = add(QRect(0, 250, 400, 50));
    text.image = false;
    text.text = "<b>Hello</b>";
    text.background = QColor(10, 20, 30);
    Slices::set(d.get(), l, "Slices");

    std::vector<Slices::Cell> cells = Slices::cells(d.get());
    CHECK(area(cells) == 400 * 300); // the page is covered, nothing twice
    for (size_t i = 0; i < cells.size(); ++i) {
        CHECK(cells[i].number == int(i) + 1);
        for (size_t j = i + 1; j < cells.size(); ++j)
            CHECK(!cells[i].rect.intersects(cells[j].rect));
    }
    // The layer based slice goes with its layer.
    CHECK(Slices::rect(d.get(), l.items[2]) == QRect(20, 10, 100, 40));
    red->offset += QPoint(5, 5);
    CHECK(Slices::rect(d.get(), l.items[2]) == QRect(25, 15, 100, 40));
    red->offset -= QPoint(5, 5);
    // Undo takes slices along.
    d->undo();
    CHECK(Slices::list(d.get()).items.empty());
    d->redo();
    CHECK(Slices::list(d.get()).items.size() == 4);

    QTemporaryDir tmp;
    for (bool own : {true, false}) {
        QString why;
        const QString path = tmp.filePath("s.psd");
        CHECK(Psd::write(*d, path, &why));
        Psd::setIgnoreOwnData(!own);
        std::unique_ptr<Document> back(Psd::read(path, &why));
        Psd::setIgnoreOwnData(false);
        CHECK(back != nullptr);
        if (!back)
            continue;
        const SliceList b = Slices::list(back.get());
        CHECK(b.items.size() == 4);
        if (b.items.size() != 4)
            continue;
        CHECK(b.items[0].rect == QRect(100, 60, 200, 100) && b.items[0].name == "banner" && b.items[0].url == l.items[0].url);
        CHECK(b.items[0].alt == l.items[0].alt && b.items[0].target == "_blank");
        CHECK(Slices::rect(back.get(), b.items[2]) == QRect(20, 10, 100, 40));
        CHECK((b.items[2].layer != 0) == own);
        CHECK(!b.items[3].image && b.items[3].text == "<b>Hello</b>" && b.items[3].background == QColor(10, 20, 30));
    }

    // Exported: every picture is the right piece of the page, and links are written safely.
    auto writer = [](const QImage& img, const QString& path, int quality, QString* why) {
        return ExportFiles::writeImage(img, path, quality, 72, why);
    };
    const QImage page = d->composite8();
    for (bool table : {false, true}) {
        Slices::WebOptions o;
        o.folder = tmp.filePath(table ? "table" : "boxes");
        o.table = table;
        o.title = "My <page>";
        QString why;
        const QStringList files = Slices::exportWeb(d.get(), page, o, writer, &why);
        CHECK(why.isEmpty() && files.size() > 3);
        QFile f(QDir(o.folder).filePath("index.html"));
        CHECK(f.open(QIODevice::ReadOnly));
        const QString html = QString::fromUtf8(f.readAll());
        CHECK(html.contains("href=\"https://example.com/?a=1&amp;b=2\" target=\"_blank\""));
        CHECK(html.contains("My &lt;page&gt;") && html.contains("<b>Hello</b>") && html.contains("A &quot;big&quot; banner"));
        CHECK(html.count("<img ") == files.size() - 1);
        const QImage banner(QDir(o.folder).filePath("images/banner.png"));
        CHECK(!banner.isNull());
        if (table)
            CHECK(html.count("<tr>") == html.count("</tr>"));
    }
    Slices::WebOptions mine;
    mine.folder = tmp.filePath("mine");
    mine.html = false;
    mine.which = 2;
    mine.selected = {l.items[2].id};
    mine.format = "jpg";
    QString why;
    const QStringList one = Slices::exportWeb(d.get(), page, mine, writer, &why);
    CHECK(one.size() == 1);
    if (one.size() == 1) {
        const QImage img(one[0]);
        CHECK(img.size() == QSize(100, 40) && qRed(img.pixel(50, 20)) > 240 && qGreen(img.pixel(50, 20)) < 20);
    }

    // Dividing, guides, and image size changes.
    SliceList div;
    Slice s;
    s.id = 7;
    div.items.push_back(s);
    Slices::divide(div, 7, QRect(0, 0, 100, 31), 3, 2);
    CHECK(div.items.size() == 6);
    int sum = 0;
    for (const Slice& p : div.items)
        sum += p.rect.width() * p.rect.height();
    CHECK(sum == 3100);
    d->setGuides({{true, 100}, {false, 50}, {true, 100}, {true, 900}});
    CHECK(Slices::fromGuides(d.get()).items.size() == 4);
    ImageOps::resizeImage(d.get(), QSize(200, 150), true);
    CHECK(Slices::list(d.get()).items[0].rect == QRect(50, 30, 100, 50));
    ImageOps::crop(d.get(), QRect(10, 10, 100, 100), false, Qt::white);
    CHECK(Slices::list(d.get()).items[0].rect.topLeft() == QPoint(40, 20));
}

void sliceTools()
{
    std::unique_ptr<Document> d(Document::createBlank(400, 300, Qt::white, 72, "Page"));
    ToolSettings st;
    CanvasView view(d.get(), &st);
    view.resize(600, 500);
    view.setTool(ToolId::Slice);
    Tool* t = view.currentTool();
    ToolEvent a = at(50, 40), b = at(150, 100);
    a.modifiers = b.modifiers = Qt::NoModifier;
    const bool snap = CanvasView::viewOptions().snap;
    CanvasView::viewOptions().snap = false;
    t->press(a);
    t->move(b);
    t->release(b);
    CHECK(Slices::list(d.get()).items.size() == 1);
    CHECK(Slices::list(d.get()).items[0].rect == QRect(50, 40, 100, 60));
    view.setTool(ToolId::SliceSelect);
    t = view.currentTool();
    t->press(at(80, 60));
    t->move(at(100, 70));
    t->release(at(100, 70));
    CHECK(Slices::list(d.get()).items[0].rect == QRect(70, 50, 100, 60));
    // By its bottom right corner.
    t->press(at(170, 110));
    t->move(at(220, 160));
    t->release(at(220, 160));
    CHECK(Slices::list(d.get()).items[0].rect == QRect(70, 50, 150, 110));
    // An automatic slice gets chosen too (minus its number).
    t->press(at(5, 5));
    t->release(at(5, 5));
    CHECK(view.selectedSlices().size() == 1 && view.selectedSlices().first() < 0);
    CanvasView::viewOptions().snap = snap;
}

void assets()
{
    using namespace ImageAssets;
    auto p = parse("200% icons/logo@2x.png + 42x? logo.jpg80% , just a name");
    CHECK(p.size() == 2);
    if (p.size() == 2) {
        CHECK(p[0].folder == "icons" && p[0].file == "logo@2x.png" && p[0].scale == 2);
        CHECK(p[1].file == "logo.jpg" && p[1].quality == 80 && p[1].size == QSizeF(42, 0));
    }
    CHECK(parse("Layer 1").empty() && parse("notes.txt").empty());
    CHECK(parse("a.jpg8")[0].quality == 80 && parse("a.png24")[0].bits == 24);
    CHECK(parse("1in x 2in b.gif", 100)[0].size == QSizeF(100, 200));
    CHECK(parse("../../evil.png")[0].path() == "evil.png" && parse("/etc/x.png")[0].path() == "etc/x.png");
    CHECK(parse("..\\..\\evil.png")[0].path() == "evil.png");

    QTemporaryDir tmp;
    std::unique_ptr<Document> d(Document::createBlank(200, 100, Qt::white, 72, "Kit"));
    d->setFilePath(tmp.filePath("Kit.psd"));
    Layer* logo = box(d.get(), "logo.png + 200% big/logo@2x.png", QRect(10, 10, 40, 20), Qt::blue);
    const quint64 id = logo->id();
    d->commit("logo");
    CHECK(!enabled(d.get()));
    setEnabled(d.get(), true);
    Watcher* w = Watcher::of(d.get());
    CHECK(w->runNow() == 2);
    const QDir dir(tmp.filePath("Kit-assets"));
    CHECK(QImage(dir.filePath("logo.png")).size() == QSize(40, 20));
    CHECK(QImage(dir.filePath("big/logo@2x.png")).size() == QSize(80, 40));
    CHECK(w->runNow() == 0); // nothing changed
    // A change in another layer leaves the pictures alone; a change in this one redoes them.
    box(d.get(), "other", QRect(0, 0, 10, 10), Qt::green);
    d->commit("other");
    CHECK(w->runNow() == 0);
    d->findLayer(id)->image.fill(Qt::red);
    d->commit("paint");
    CHECK(w->runNow() == 2);
    CHECK(qRed(QImage(dir.filePath("logo.png")).pixel(5, 5)) == 255);
    // Renamed: the old picture goes, files made by someone else stay.
    QFile other(dir.filePath("mine.png"));
    CHECK(other.open(QIODevice::WriteOnly));
    other.close();
    d->setLayerName(d->findLayer(id), "badge.svg");
    CHECK(w->runNow() == 1);
    CHECK(!QFile::exists(dir.filePath("logo.png")) && QFile::exists(dir.filePath("mine.png")) && QFile::exists(dir.filePath("badge.svg")));

    // SVG: a shape stays a shape and looks the same when it is drawn again.
    auto shape = Layer::createPixelLayer("shape", QImage(1, 1, QImage::Format_ARGB32_Premultiplied), QPoint());
    Layer* sl = shape.get();
    d->root()->addChild(shape);
    for (int align : {0, 1, 2}) {
        ShapeData sd;
        QPainterPath circle;
        circle.addEllipse(QRectF(60, 20, 60, 50));
        sd.path = VectorPath::fromPainterPath(circle);
        sd.fill.color = QColor(200, 100, 0);
        sd.stroke.enabled = true;
        sd.stroke.width = 6;
        sd.stroke.align = align;
        sd.stroke.color = QColor(0, 60, 160);
        Shapes::render(sl, sd, d->size());
        const QByteArray data = svg(d.get(), sl, true);
        CHECK(data.contains("<path") && !data.contains("<image"));
        if (align == 0) // (Qt's own SVG reader leaves out clip paths)
            continue;
        QFile f(tmp.filePath("shape.svg"));
        CHECK(f.open(QIODevice::WriteOnly) && f.write(data) > 0);
        f.close();
        const QImage drawn = QImageReader(f.fileName()).read().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        const QImage ours = ExportFiles::renderAlone(d.get(), sl, true);
        CHECK(drawn.size() == ours.size());
        if (drawn.size() != ours.size())
            continue;
        int off = 0;
        for (int y = 0; y < ours.height(); ++y)
            for (int x = 0; x < ours.width(); ++x)
                off += std::abs(qAlpha(drawn.pixel(x, y)) - qAlpha(ours.pixel(x, y))) > 90 || std::abs(qRed(drawn.pixel(x, y)) - qRed(ours.pixel(x, y))) > 90;
        CHECK(off < 12);
    }
}

void artboards()
{
    std::unique_ptr<Document> d(Document::createBlank(400, 300, Qt::white, 72, "Boards"));
    ToolSettings st;
    CanvasView view(d.get(), &st);
    view.resize(900, 700);
    const bool snap = CanvasView::viewOptions().snap;
    CanvasView::viewOptions().snap = false;
    view.setTool(ToolId::Artboard);
    Tool* t = view.currentTool();
    auto drag = [&](QPointF a, QPointF b) {
        t->press(at(a.x(), a.y()));
        t->move(at((a.x() + b.x()) / 2, (a.y() + b.y()) / 2));
        t->move(at(b.x(), b.y()));
        t->release(at(b.x(), b.y()));
    };
    drag({50, 50}, {200, 200});
    Layer* a = ArtboardTool::active(d.get());
    CHECK(a && a->artboard == QRect(50, 50, 150, 150));
    if (!a)
        return;
    auto pic = Layer::createPixelLayer("pic", QImage(20, 20, QImage::Format_ARGB32_Premultiplied), QPoint(60, 60));
    pic->image.fill(Qt::red);
    const quint64 id = pic->id();
    a->addChild(pic);
    d->commit("pic");
    drag({120, 120}, {150, 130}); // moves with what is on it
    a = ArtboardTool::active(d.get());
    CHECK(a && a->artboard == QRect(80, 60, 150, 150) && d->findLayer(id)->offset == QPoint(90, 70));
    drag({230, 210}, {260, 250}); // by the corner
    a = ArtboardTool::active(d.get());
    CHECK(a && a->artboard == QRect(80, 60, 180, 190) && d->findLayer(id)->offset == QPoint(90, 70));
    // Off the left edge: the canvas grows and everything keeps its place on the artboard.
    drag({200, 200}, {100, 200});
    a = ArtboardTool::active(d.get());
    CHECK(d->width() == 420 && a && a->artboard == QRect(0, 60, 180, 190) && d->findLayer(id)->offset == QPoint(10, 70));
    // Next to it, past one that is there already.
    ArtboardTool::add(d.get(), QRect(280, 60, 100, 100), Qt::white, Qt::white);
    CHECK(ArtboardTool::beside(d.get(), QRect(0, 60, 180, 190), {1, 0}, QSize(180, 190)) == QRect(480, 60, 180, 190));
    const int steps = d->historyIndex();
    d->undo();
    CHECK(d->historyIndex() == steps - 1);
    CanvasView::viewOptions().snap = snap;
}

void scans()
{
    QImage scan(1200, 900, QImage::Format_ARGB32_Premultiplied);
    scan.fill(QColor(246, 246, 244));
    QPainter p(&scan);
    p.setRenderHint(QPainter::Antialiasing);
    struct Photo { QPointF centre; QSizeF size; double angle; QColor color; };
    const Photo photos[] = {{{300, 220}, {380, 260}, 4, QColor(60, 90, 140)}, {{860, 230}, {400, 280}, -7, QColor(140, 60, 40)},
                            {{420, 660}, {300, 360}, 2.5, QColor(40, 120, 60)}};
    for (const Photo& ph : photos) {
        p.save();
        p.translate(ph.centre);
        p.rotate(ph.angle);
        const QRectF r(-ph.size.width() / 2, -ph.size.height() / 2, ph.size.width(), ph.size.height());
        p.fillRect(r, ph.color);
        p.fillRect(QRectF(r.left() + 20, r.top() + 20, 60, 40), QColor(250, 250, 250)); // a bright part inside
        p.restore();
    }
    p.fillRect(1100, 700, 4, 3, Qt::black); // dust
    p.end();
    const std::vector<QPolygonF> found = PhotoSplit::find(scan);
    CHECK(found.size() == 3);
    for (size_t i = 0; i < std::min<size_t>(3, found.size()); ++i) {
        const QImage cut = PhotoSplit::cut(scan, found[i]);
        CHECK(std::abs(cut.width() - photos[i].size.width()) <= 6 && std::abs(cut.height() - photos[i].size.height()) <= 6);
        // Straight: the photo's own colour reaches all four corners.
        for (const QPoint& c : {QPoint(3, 3), QPoint(cut.width() - 4, 3), QPoint(3, cut.height() - 4), QPoint(cut.width() - 4, cut.height() - 4)})
            CHECK(std::abs(qRed(cut.pixel(c)) - photos[i].color.red()) < 40);
    }
    QImage blank(300, 200, QImage::Format_RGB32);
    blank.fill(Qt::white);
    CHECK(PhotoSplit::find(blank).empty());
}
} // namespace

int runWebChecks()
{
    failures = 0;
    slices();
    sliceTools();
    assets();
    artboards();
    scans();
    QTextStream(stdout) << "WebChecks: " << (failures ? "FAILED" : "passed") << "\n";
    return failures;
}
