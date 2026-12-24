// Self-checks for documents with several pages: undo, master pages, page numbers, saving, booklets, PDF.
// PEP_PAGE_SHOTS=<folder> writes pictures to look at.
#include "Document.h"
#include "Layer.h"
#include "Pages.h"
#include "PsdFormat.h"
#include "TextEngine.h"
#include "tools/TextTool.h"

#include <QFile>
#include <QImage>
#include <QPainter>
#include <QTemporaryDir>
#include <QTextStream>

#include <memory>

namespace {
int failures = 0;
#define CHECK(cond) do { if (!(cond)) { QTextStream(stdout) << "FAIL PagesChecks line " << __LINE__ << ": " #cond "\n"; ++failures; } } while (0)

QColor at(Document* d, int x, int y)
{
    d->refresh();
    return d->image().pixelColor(x, y);
}

bool like(const QColor& a, const QColor& b, int by = 3)
{
    return qAbs(a.red() - b.red()) <= by && qAbs(a.green() - b.green()) <= by && qAbs(a.blue() - b.blue()) <= by;
}

Layer* square(Document* d, const QRect& r, const QColor& c, const QString& name)
{
    Layer* l = d->addLayer();
    l->name = name;
    QPainter p(&l->image);
    p.fillRect(r.translated(-l->offset), c);
    p.end();
    d->refresh();
    d->commit(name);
    return l;
}

void shot(const QString& name, const QImage& img)
{
    const QString dir = qEnvironmentVariable("PEP_PAGE_SHOTS");
    if (!dir.isEmpty())
        img.save(dir + "/" + name + ".png");
}

int dark(const QImage& img, const QRect& r)
{
    int n = 0;
    for (int y = r.top(); y <= r.bottom(); ++y)
        for (int x = r.left(); x <= r.right(); ++x)
            n += img.pixelColor(x, y).lightness() < 128;
    return n;
}

Layer* typeLayer(Document* d, const QString& s, const QPointF& at)
{
    TextData t;
    CharStyle c;
    c.family = "Liberation Sans";
    c.style = "Regular";
    c.size = 30;
    c.color = Qt::black;
    t.typingStyle = c;
    t.insert(0, s, c);
    t.normalize();
    t.transform = QTransform::fromTranslate(at.x(), at.y());
    Layer* l = d->addLayer();
    l->name = s;
    TextTool::renderInto(d, l, t);
    l->text = std::make_shared<TextData>(t);
    d->refresh();
    d->commit("Type");
    return l;
}
} // namespace

int runPagesChecks()
{
    std::unique_ptr<Document> doc(Document::createBlank(200, 280, Qt::white, 72, "booklet"));
    Document* d = doc.get();
    CHECK(!d->hasPages() && Pages::count(d) == 1);
    square(d, QRect(10, 10, 50, 50), Qt::red, "red");
    Pages::add(d, 1, 3);
    CHECK(d->hasPages() && Pages::count(d) == 4);
    CHECK(Pages::current(d) == 1);
    CHECK(like(at(d, 20, 20), Qt::white));
    square(d, QRect(10, 10, 50, 50), Qt::blue, "blue");
    d->showPage(Pages::idAt(d, 0));
    CHECK(Pages::current(d) == 0 && like(at(d, 20, 20), Qt::red));
    d->showPage(Pages::idAt(d, 1));
    CHECK(like(at(d, 20, 20), Qt::blue));

    // Undo goes to the page where the change was made.
    d->showPage(Pages::idAt(d, 3));
    d->undo();
    CHECK(Pages::current(d) == 1 && like(at(d, 20, 20), Qt::white));
    d->redo();
    CHECK(Pages::current(d) == 1 && like(at(d, 20, 20), Qt::blue));
    d->undo(); // its pixels
    d->undo(); // the new layer
    d->undo(); // the pages themselves
    CHECK(Pages::count(d) == 1);
    CHECK(like(at(d, 20, 20), Qt::red));
    for (int i = 0; i < 3; ++i)
        d->redo();
    CHECK(Pages::count(d) == 4);
    CHECK(Pages::current(d) == 1 && like(at(d, 20, 20), Qt::blue));

    // Order.
    const quint64 blue = Pages::idAt(d, 1);
    Pages::move(d, {blue}, 4);
    CHECK(Pages::idAt(d, 3) == blue && Pages::count(d) == 4);
    Pages::move(d, {blue}, 1);
    CHECK(Pages::idAt(d, 1) == blue);
    Pages::duplicate(d, {blue});
    CHECK(Pages::count(d) == 5 && like(at(d, 20, 20), Qt::blue));
    Pages::remove(d, {Pages::idAt(d, 2)});
    CHECK(Pages::count(d) == 4);
    d->undo();
    CHECK(Pages::count(d) == 5);
    d->redo();
    CHECK(Pages::count(d) == 4);

    // A master page with a page number.
    d->showPage(Pages::idAt(d, 2));
    const quint64 master = Pages::newMaster(d, false);
    CHECK(master && Pages::current(d) == -1);
    square(d, QRect(0, 250, 200, 5), Qt::darkGreen, "line");
    typeLayer(d, "{page} of {pages}", QPointF(20, 240));
    d->showPage(Pages::idAt(d, 0));
    CHECK(like(at(d, 100, 252), Qt::white));
    std::vector<quint64> every;
    for (int i = 0; i < 4; ++i)
        every.push_back(Pages::idAt(d, i));
    Pages::applyMaster(d, every, master);
    CHECK(like(at(d, 100, 252), Qt::darkGreen));
    CHECK(like(at(d, 20, 20), Qt::red));
    QImage first = Pages::render(d, 0), last = Pages::render(d, 3);
    CHECK(like(last.pixelColor(100, 252), Qt::darkGreen));
    const QRect number(15, 205, 120, 40);
    shot("first", first);
    shot("last", last);
    CHECK(dark(first, number) > 40 && dark(last, number) > 40);
    CHECK(first.copy(number) != last.copy(number)); // 1 of 4 and 4 of 4
    // Changing the master changes the pages.
    d->showPage(master);
    square(d, QRect(150, 0, 50, 20), Qt::magenta, "corner");
    d->showPage(Pages::idAt(d, 3));
    CHECK(like(at(d, 170, 10), Qt::magenta));
    CHECK(like(Pages::render(d, 1).pixelColor(170, 10), Qt::magenta));
    CHECK(like(Pages::render(d, 1).pixelColor(20, 20), Qt::blue));

    // Saving: other programs see the first page, we see them all.
    QTemporaryDir tmp;
    QString why;
    Pages::setFacing(d, true, true);
    const QString path = tmp.filePath("booklet.psd");
    CHECK(Psd::write(*d, path, &why));
    std::unique_ptr<Document> back(Psd::read(path, &why));
    CHECK(back != nullptr);
    if (back) {
        CHECK(Pages::count(back.get()) == 4);
        CHECK(back->pages()->facing && back->pages()->cover && back->pages()->masters.size() == 1);
        for (int i = 0; i < 4; ++i) {
            const QImage a = Pages::render(d, i), b = Pages::render(back.get(), i);
            CHECK(a.size() == b.size());
            CHECK(like(a.pixelColor(20, 20), b.pixelColor(20, 20)) && like(b.pixelColor(170, 10), Qt::magenta));
            CHECK(a.copy(number) == b.copy(number));
        }
        // The master is still a master after opening.
        const quint64 m = back->pages()->masters.front()->id;
        back->showPage(m);
        CHECK(back->livePage() == m && Pages::current(back.get()) == -1);
        square(back.get(), QRect(150, 100, 50, 20), Qt::cyan, "more");
        CHECK(like(at(back.get(), 170, 110), Qt::cyan));
        for (int i = 0; i < 4; ++i)
            CHECK(like(Pages::render(back.get(), i).pixelColor(170, 110), Qt::cyan));
        back->showPage(Pages::idAt(back.get(), 2));
        const QString again = tmp.filePath("again.psd");
        CHECK(Psd::write(*back, again, &why));
        std::unique_ptr<Document> third(Psd::read(again, &why));
        CHECK(third && Pages::count(third.get()) == 4 && like(Pages::render(third.get(), 3).pixelColor(170, 110), Qt::cyan));
    }
    Psd::setIgnoreOwnData(true);
    std::unique_ptr<Document> others(Psd::read(path, &why));
    CHECK(others && like(others->image().pixelColor(20, 20), Qt::red) && like(others->image().pixelColor(170, 10), Qt::magenta));
    Psd::setIgnoreOwnData(false);

    // Facing pages: 1 | 2 3 | 4.
    const auto spreads = d->pages()->spreads();
    CHECK(spreads.size() == 3 && spreads[1] == (std::vector<int>{1, 2}));
    d->showPage(Pages::idAt(d, 1));
    CHECK(Pages::facingRect(d) == QRectF(200, 0, 200, 280));
    d->showPage(Pages::idAt(d, 2));
    CHECK(Pages::facingRect(d) == QRectF(-200, 0, 200, 280));
    CHECK(like(Pages::facingPicture(d).pixelColor(20, 20), Qt::blue));

    // Booklet order, ranges.
    const auto sides = Pages::bookletSides(6);
    CHECK(sides.size() == 4);
    if (sides.size() == 4) {
        CHECK(sides[0].left == -1 && sides[0].right == 0);
        CHECK(sides[1].left == 1 && sides[1].right == -1);
        CHECK(sides[2].left == 5 && sides[2].right == 2);
        CHECK(sides[3].left == 3 && sides[3].right == 4);
    }
    CHECK(Pages::parseRange("1-2, 4-", 6) == (std::vector<int>{0, 1, 3, 4, 5}));
    CHECK(Pages::parseRange("9", 6).empty() && Pages::parseRange("a", 6).empty());

    // PDF.
    for (const auto layout : {Pages::Layout::Single, Pages::Layout::Spreads, Pages::Layout::Booklet}) {
        const QString pdf = tmp.filePath(QString("out%1.pdf").arg(int(layout)));
        CHECK(Pages::writePdf(d, pdf, {0, 1, 2, 3}, layout, &why));
        QFile f(pdf);
        CHECK(f.open(QIODevice::ReadOnly));
        const QByteArray all = f.readAll();
        const int n = int(all.count("/Type /Page\n"));
        CHECK(n == (layout == Pages::Layout::Single ? 4 : layout == Pages::Layout::Spreads ? 3 : 2));
        if (qEnvironmentVariableIsSet("PEP_PAGE_SHOTS"))
            QFile::copy(pdf, qEnvironmentVariable("PEP_PAGE_SHOTS") + QString("/out%1.pdf").arg(int(layout)));
    }

    // Deleting down to one page keeps an ordinary document.
    Pages::remove(d, {Pages::idAt(d, 0), Pages::idAt(d, 1), Pages::idAt(d, 2)});
    CHECK(Pages::count(d) == 1);
    QTextStream(stdout) << (failures ? "PagesChecks: " + QString::number(failures) + " failed\n" : QString("PagesChecks OK\n"));
    return failures;
}
