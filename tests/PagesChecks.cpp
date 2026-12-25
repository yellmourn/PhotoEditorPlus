// Self-checks for documents with several pages: undo, master pages, page numbers, saving, booklets, PDF.
// PEP_PAGE_SHOTS=<folder> writes pictures to look at.
#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "Lessons.h"
#include "Pages.h"
#include "MainWindow.h"
#include "NewDocumentDialog.h"
#include "Preferences.h"
#include "PsdFormat.h"
#include "TextEngine.h"
#include "Theme.h"
#include "dialogs/PagesDialogs.h"
#include "dialogs/PdfDialog.h"
#include "panels/PagesPanel.h"
#include "tools/TextTool.h"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPrintPreviewDialog>
#include <QPrintPreviewWidget>
#include <QScreen>
#include <QScrollBar>
#include <QSettings>
#include <QTabBar>
#include <QTimer>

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

// A practice picture that fills the rectangle.
Layer* photo(Document* d, const QRect& r, const QString& picture)
{
    const auto from = Lessons::practice(picture);
    from->refresh();
    const QImage img = from->image().scaled(r.size(), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    Layer* l = d->addLayer();
    l->name = "Photo";
    QPainter p(&l->image);
    p.setClipRect(r.translated(-l->offset));
    p.drawImage(r.topLeft() - l->offset - QPoint((img.width() - r.width()) / 2, (img.height() - r.height()) / 2), img);
    p.end();
    d->refresh();
    d->commit("Photo");
    return l;
}

// The panel, the two-page view, the menu's commands and the windows.
class PagesUiChecks
{
public:
    static void run();
};

void PagesUiChecks::run()
{
    QTemporaryDir tmp;
    QSettings().setValue("pages/format", 0);
    {
        Prefs p = Preferences::get();
        p.uiStyle = 0;
        Preferences::instance()->set(p);
    }
    Theme::apply(*qApp);
    MainWindow w;
    w.applyUiStyle(0, true);
    w.resize(1500, 940);
    w.show();
    Document* d = Document::createBlank(874, 1240, Qt::white, 150, "Garden booklet", &w);
    const auto wait = [](int ms) {
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < ms)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    };
    w.addDocument(d, true);
    CanvasView* v = w.currentView();
    const QStringList pictures = {"scene", "sign", "scene", "dull", "logo", "layers"};
    const QStringList titles = {"Garden", "Spring", "Summer", "Autumn", "Winter", "Thanks"};
    w.showPanel(w.libraryDock("Pages"));
    photo(d, QRect(60, 60, 754, 620), "scene");
    typeLayer(d, titles[0], QPointF(80, 800));
    for (int i = 1; i < 6; ++i) {
        w.pageCommand("add");
        CHECK(Pages::current(d) == i && Pages::count(d) == i + 1);
        photo(d, i % 2 ? QRect(60, 60, 754, 500 + 20 * i) : QRect(0, 0, 874, 700), pictures[i]);
        typeLayer(d, titles[i] + "\nPage {page} of {pages}", QPointF(80, 860));
    }
    w.pageCommand("facing");
    CHECK(d->pageList()->facing);
    w.pageCommand("newMaster");
    CHECK(Pages::current(d) == -1);
    square(d, QRect(0, 1200, 874, 40), QColor(0x2f, 0x6f, 0x4f), "Band");
    w.pageCommand("masterAll");
    CHECK(d->pages()->pages[3]->usesMaster == d->livePage());
    w.pageCommand("next");
    w.pageCommand("next");
    w.pageCommand("next");
    CHECK(Pages::current(d) == 2);
    CHECK(w.m_pagesPanel->window() == &w);
    wait(100);
    v->fitOnScreen();
    // The small pictures are drawn one after the other, which takes longer on a busy machine.
    for (int i = 0; i < 100 && (i < 12 || !w.m_pagesPanel->sizesReady()); ++i)
        wait(100);
    CHECK(w.m_pagesPanel->sizesReady());
    CHECK(w.m_statusSize->text().contains("page 3 of 6"));
    shot("window", w.grab().toImage());
    const auto screen = [&](const QString& name) { // what really is on the screen, the graphics card's canvas included
        if (const QString dir = qEnvironmentVariable("PEP_LOOK_SCREEN"); !dir.isEmpty())
            w.screen()->grabWindow(0).save(dir + "/pages-" + name + ".png");
    };
    screen("spread");

    // Both pages are in view, and a click on the other one works on it without moving anything.
    const QRectF other = Pages::facingRect(d);
    CHECK(other.left() < 0);
    const QPointF there = v->imageToView(other.center());
    CHECK(v->viewport()->rect().contains(there.toPoint()));
    const QPointF corner = v->imageToView(QPointF(0, 0));
    const auto mouse = [&](QEvent::Type t, const QPointF& p) {
        QMouseEvent e(t, p, v->viewport()->mapToGlobal(p), t == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                      t == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(v->viewport(), &e);
    };
    const int steps = int(d->history().size());
    mouse(QEvent::MouseButtonPress, there);
    CHECK(Pages::current(d) == 2);
    mouse(QEvent::MouseButtonRelease, there);
    CHECK(Pages::current(d) == 1 && int(d->history().size()) == steps);
    CHECK(QLineF(v->imageToView(QPointF(874, 0)), corner).length() < 2);
    // A drag that starts there still belongs to the tool.
    v->setTool(ToolId::RectMarquee);
    const QPointF from = v->imageToView(Pages::facingRect(d).topLeft() + QPointF(200, 200));
    mouse(QEvent::MouseButtonPress, from);
    mouse(QEvent::MouseMove, from + QPointF(-60, 40));
    mouse(QEvent::MouseMove, v->imageToView(QPointF(600, 500)));
    mouse(QEvent::MouseButtonRelease, v->imageToView(QPointF(600, 500)));
    CHECK(Pages::current(d) == 1 && d->hasSelection());
    d->undo();
    v->setTool(ToolId::Move);
    // Zoomed in, the spread scrolls from the left edge of one page to the right edge of the other.
    v->setZoomCentered(1.0);
    v->horizontalScrollBar()->setValue(0);
    CHECK(v->imageToView(QPointF(0, 0)).x() > 0);
    v->horizontalScrollBar()->setValue(v->horizontalScrollBar()->maximum());
    CHECK(v->imageToView(QPointF(2 * 874, 0)).x() < v->viewport()->width());
    v->fitOnScreen();

    // A layer that goes on across the fold.
    square(d, QRect(700, 900, 400, 120), QColor(0xc0, 0x20, 0x20), "Ribbon");
    CHECK(d->activeLayer()->bounds().right() <= 873);
    Layer* ribbon = d->addLayer();
    ribbon->name = "Wide";
    ribbon->image = QImage(400, 80, QImage::Format_ARGB32_Premultiplied);
    ribbon->image.fill(QColor(0xf0, 0xc0, 0x20));
    ribbon->offset = QPoint(674, 1040);
    d->refresh();
    d->commit("Wide");
    w.pageCommand("continue");
    CHECK(like(Pages::render(d, 2).pixelColor(100, 1080), QColor(0xf0, 0xc0, 0x20)));
    wait(700);
    shot("across", w.grab().toImage());
    screen("across");

    // Panel: click, drag to another place.
    QWidget* grid = w.m_pagesPanel->findChild<QAbstractScrollArea*>()->viewport();
    CHECK(grid->isVisible());
    w.pageCommand("previous");
    CHECK(Pages::current(d) == 0);
    const quint64 first = Pages::idAt(d, 0);
    Pages::move(d, {first}, 3);
    CHECK(Pages::idAt(d, 2) == first && Pages::current(d) == 2);
    d->undo();
    CHECK(Pages::idAt(d, 0) == first);
    QMenu menu;
    w.m_pagesPanel->fillPanelMenu(&menu);
    CHECK(menu.actions().size() > 12);
    shot("panel-menu", menu.grab().toImage());

    // Exporting.
    QString why;
    CHECK(w.writePages(d, tmp.filePath("g.png"), {0, 1, 2}, Pages::Layout::Single, 90, &why) == 3);
    CHECK(QImage(tmp.filePath("g-02.png")).size() == QSize(874, 1240));
    CHECK(w.writePages(d, tmp.filePath("s.jpg"), {0, 1, 2, 3}, Pages::Layout::Spreads, 90, &why) == 3);
    CHECK(QImage(tmp.filePath("s-02.jpg")).size() == QSize(1748, 1240));
    CHECK(w.writePages(d, tmp.filePath("b.png"), {0, 1, 2, 3, 4, 5}, Pages::Layout::Booklet, 90, &why) == 4);
    shot("booklet-side", QImage(tmp.filePath("b-03.png")));
    CHECK(d->save(tmp.filePath("all.pdf"), 90, &why, true));
    {
        QFile f(tmp.filePath("all.pdf"));
        CHECK(f.open(QIODevice::ReadOnly) && f.readAll().count("/Type /Page\n") == 6);
    }
    ExportPagesDialog ex(d, &w);
    CHECK(ex.pages().size() == 6);
    ex.choose(ExportPagesDialog::Pdf, Pages::Layout::Booklet, "");
    ex.show();
    wait(50);
    shot("export", ex.grab().toImage());
    ex.choose(ExportPagesDialog::Png, Pages::Layout::Single, "1-9");
    CHECK(ex.pages().empty());
    ex.choose(ExportPagesDialog::Jpeg, Pages::Layout::Single, "2-3");
    CHECK(ex.pages() == (std::vector<int>{1, 2}));
    ex.hide();
    AddPagesDialog more(d, &w);
    CHECK(more.howMany() == 2 && more.at() == 1);
    shot("add", more.grab().toImage());

    // The print window, as a booklet.
    QSettings().setValue("print/pages", 3);
    QTimer::singleShot(400, &w, [&] {
        for (QWidget* top : QApplication::topLevelWidgets())
            if (auto* p = qobject_cast<QPrintPreviewDialog*>(top)) {
                CHECK(p->findChild<QPrintPreviewWidget*>()->pageCount() == 4);
                shot("print", p->grab().toImage());
                p->reject();
            }
    });
    w.printDocument(false);
    QSettings().remove("print/pages");

    // Files as pages.
    const int had = Pages::count(d);
    w.insertPageFiles(d, {tmp.filePath("g-01.png"), tmp.filePath("g-02.png")});
    CHECK(Pages::count(d) == had + 2);
    d->undo();
    CHECK(Pages::count(d) == had);

    // A PDF as one document (PEP_PDFIUM=<libpdfium.so>).
    if (qEnvironmentVariableIsSet("PEP_PDFIUM")) {
        QSettings().remove("pdf/as");
        QTimer::singleShot(300, &w, [&] {
            for (QWidget* top : QApplication::topLevelWidgets())
                if (auto* p = qobject_cast<PdfDialog*>(top)) {
                    CHECK(p->asPages());
                    p->findChild<QListWidget*>()->selectAll();
                    shot("pdf", p->grab().toImage());
                    p->accept();
                }
        });
        CHECK(w.openPdf(tmp.filePath("all.pdf")));
        Document* opened = w.currentView()->document();
        CHECK(opened != d && Pages::count(opened) == 6 && Pages::current(opened) == 0 && opened->history().size() == 1);
        const QImage page = Pages::render(opened, 3), was = Pages::render(d, 3);
        CHECK(std::abs(double(page.width()) / page.height() - double(was.width()) / was.height()) < 0.01);
        CHECK(like(page.pixelColor(page.width() / 2, page.height() - 6), was.pixelColor(was.width() / 2, was.height() - 6), 12));
    }

    // File > New with pages.
    NewDocumentDialog fresh("Untitled-1", Qt::white, &w);
    fresh.show();
    for (QTabBar* bar : fresh.findChildren<QTabBar*>())
        for (int i = 0; i < bar->count(); ++i)
            if (bar->tabText(i) == "Print")
                bar->setCurrentIndex(i);
    for (QListWidget* list : fresh.findChildren<QListWidget*>())
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->text().startsWith("Folded Brochure, A4"))
                list->setCurrentRow(i);
    CHECK(fresh.pages() == 2 && fresh.panels() == 3 && !fresh.facingPages());
    wait(100);
    shot("new", fresh.grab().toImage());
    fresh.hide();
    for (Document* one : w.findChildren<Document*>())
        one->setModified(false);
}

// Just the windows, for CI on real Windows (lookscheck --pages).
int runPagesUiChecks()
{
    failures = 0;
    PagesUiChecks::run();
    QTextStream(stdout) << (failures ? "Pages: " + QString::number(failures) + " FAILED\n" : QString("Pages OK\n"));
    return failures;
}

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

    PagesUiChecks::run();

    // Deleting down to one page keeps an ordinary document.
    Pages::remove(d, {Pages::idAt(d, 0), Pages::idAt(d, 1), Pages::idAt(d, 2)});
    CHECK(Pages::count(d) == 1);
    QTextStream(stdout) << (failures ? "PagesChecks: " + QString::number(failures) + " failed\n" : QString("PagesChecks OK\n"));
    return failures;
}
