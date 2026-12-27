// The workspace styles (src/looks, MainWindowLooks.cpp): everything their tool boxes and bars name exists, no command or
// tool gets lost, and switching back and forth leaves the window as it was.
// PEP_MENU_TREE=1 prints all menus, PEP_MENU_SHOTS=<folder> keeps a picture of each.
// PEP_LOOK_SHOTS=<folder> keeps a picture of the window for every style and tool.
#include "CanvasView.h"
#include "Document.h"
#include "DocArea.h"
#include "Layer.h"
#include "MainWindow.h"
#include "OptionsBar.h"
#include "PanelArea.h"
#include "Preferences.h"
#include "Shortcuts.h"
#include "ToolBox.h"
#include "PyPlugins.h"
#include "ToolLayout.h"
#include "UiStyle.h"
#include "ai/AiCatalog.h"
#include "looks/Look.h"
#include "panels/LookPanels.h"

#include <QApplication>
#include <QDir>
#include <QDirIterator>
#include <QDockWidget>
#include <QFile>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QScreen>
#include <QSet>
#include <QSettings>
#include <QStackedWidget>
#include <QStatusBar>
#include <QSvgRenderer>
#include <QTextStream>
#include <QToolBar>
#include <QToolButton>
#include <QWindow>
#include <QtTest/QTest>

namespace {
int s_failed = 0;

void collect(const QMenu* m, QSet<QAction*>* out)
{
    for (QAction* a : m->actions()) {
        if (a->isSeparator())
            continue;
        if (a->menu())
            collect(a->menu(), out);
        else
            out->insert(a);
    }
}

// Parts of the window that have a window of their own (the canvas drawn by the graphics card brings some along) must stand
// where the program thinks they are: otherwise they are drawn a second time in the wrong place. Returns what is wrong.
QStringList misplaced()
{
    QStringList out;
    for (QWidget* w : QApplication::allWidgets()) {
        if (w->isWindow() || !w->internalWinId() || !w->isVisible())
            continue;
        const QWidget* host = w->nativeParentWidget();
        const QWindow* own = w->windowHandle();
        if (!host || !own || w->size().isEmpty())
            continue;
        const QRect want(w->mapTo(host, QPoint(0, 0)), w->size());
        if (own->geometry() != want)
            out << QString("%1 '%2' is at %3,%4 %5x%6 instead of %7,%8 %9x%10").arg(w->metaObject()->className(), w->objectName())
                       .arg(own->x()).arg(own->y()).arg(own->width()).arg(own->height()).arg(want.x()).arg(want.y()).arg(want.width()).arg(want.height());
    }
    return out;
}

// Panels are drawn by the window they are in. One with a window of its own gets drawn twice after a move.
QStringList ownWindows()
{
    QStringList out;
    for (const QWidget* host : QApplication::allWidgets()) {
        if (!QStringList{"PanelFloat", "PanelAreaDock", "LeftPanelAreaDock"}.contains(host->objectName()))
            continue;
        for (const QWidget* c : host->findChildren<QWidget*>())
            if (!c->isWindow() && c->testAttribute(Qt::WA_NativeWindow))
                out << QString("a window of its own: %1 '%2' in '%3'").arg(c->metaObject()->className(), c->objectName(), c->parentWidget()->objectName());
    }
    return out;
}
} // namespace

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            QTextStream(stderr) << "FAILED " << __FILE__ << ":" << __LINE__ << ": " #cond "\n"; \
            ++s_failed;                                                                  \
        }                                                                                \
    } while (0)
#define CHECK_THAT(cond, what)                                                           \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            QTextStream(stderr) << "FAILED " << __FILE__ << ":" << __LINE__ << ": " << (what) << "\n"; \
            ++s_failed;                                                                  \
        }                                                                                \
    } while (0)

class LooksChecks // (a friend of MainWindow)
{
public:
    static void run();
    static void startAgain();
};

void LooksChecks::run()
{
    const int before = Preferences::get().uiStyle;
    auto use = [](int style) {
        Prefs p = Preferences::get();
        p.uiStyle = style;
        Preferences::instance()->set(p);
        QTest::qWait(60);
    };
    use(UiStyle::Standard);
    MainWindow w;
    w.resize(1700, 950);
    w.show();
    QTest::qWait(100);

    // Every picture made for a style can be drawn.
    for (QDirIterator it(":/looks", {"*.svg"}, QDir::Files, QDirIterator::Subdirectories); it.hasNext();) {
        const QString file = it.next();
        CHECK_THAT(QSvgRenderer(file).isValid(), "broken picture " + file);
    }

    // What the tool boxes name.
    QSet<QString> tools;
    for (const ToolGroup& g : defaultToolGroups())
        for (const ToolVariant& v : g.items)
            tools << v.name;
    for (int style = 1; style < UiStyle::kCount; ++style)
        for (int persona = 0; persona < (style == UiStyle::Affinity ? 4 : 1); ++persona) {
            QSet<QString> seen;
            for (const QString& cell : UiStyle::toolCells(style, persona).cells) {
                if (cell.isEmpty() || cell == "-")
                    continue;
                const QStringList parts = cell.split('|');
                if (cell.startsWith("cmd:")) {
                    CHECK_THAT(Shortcuts::findCommand(parts[0].mid(4)), "no command " + parts[0]);
                    CHECK_THAT(QFile::exists(QString(":/looks/common/%1.svg").arg(parts.value(1))), "no picture " + parts.value(1));
                    continue;
                }
                for (const QString& name : parts) {
                    CHECK_THAT(tools.contains(name), "no tool " + name);
                    CHECK_THAT(!seen.contains(name), "twice: " + name);
                    seen << name;
                }
            }
        }

    // The menus (MainWindowMenus.cpp): every command has a place, and none of them is too long for a glance.
    for (const QString& what : w.m_menuProblems)
        CHECK_THAT(false, what);
    CHECK(w.m_aiMenu && w.m_aiMenu->menuAction()->isVisible() == AiCatalog::runtimeInstalled());
    for (const char* id : {"Edit/Generative Fill", "Image/Upscale", "Select/Subject", "Filter/Neural Filters"})
        CHECK_THAT(Shortcuts::menusOf(Shortcuts::findCommand(id)) == QStringList{"AI"}, QString("not in the AI menu: ") + id + " but in " + Shortcuts::menusOf(Shortcuts::findCommand(id)).join(" > "));
    CHECK((Shortcuts::menusOf(Shortcuts::findCommand("Edit/Puppet Warp")) == QStringList{"Edit", "Warp and Scale"}));
    CHECK((Shortcuts::menusOf(Shortcuts::findCommand("Edit/Preferences/Local Models")) == QStringList{"Edit", "Preferences"}));
    {
        const bool tree = qEnvironmentVariableIsSet("PEP_MENU_TREE");
        std::function<void(const QMenu*, int)> print = [&](const QMenu* m, int depth) {
            for (const QAction* a : m->actions()) {
                if (tree)
                    QTextStream(stdout) << QString(depth * 4, ' ') << (a->isSeparator() ? QString("-") : a->text()) << (a->isVisible() ? "" : "  (hidden)") << "\n";
                if (a->menu() && depth < 2)
                    print(a->menu(), depth + 1);
            }
        };
        for (const QAction* a : w.menuBar()->actions()) {
            int n = 0;
            for (const QAction* c : a->menu()->actions())
                n += !c->isSeparator();
            if (tree)
                QTextStream(stdout) << a->text() << "  " << n << (a->isVisible() ? "" : "  (hidden)") << "\n";
            print(a->menu(), 1);
            if (const QString dir = qEnvironmentVariable("PEP_MENU_SHOTS"); !dir.isEmpty() && a->isVisible()) {
                a->menu()->popup(QPoint(0, 0));
                a->menu()->grab().save(dir + "/menu-" + Shortcuts::cleanText(a->text()) + ".png");
                a->menu()->close();
            }
            CHECK_THAT(n > 0 && n <= 32, QString("the %1 menu has %2 entries").arg(a->text()).arg(n));
        }
    }

    QSet<QAction*> all;
    for (QAction* a : w.menuBar()->actions())
        collect(a->menu(), &all);
    std::vector<std::pair<QPointer<QAction>, QString>> commands;
    for (QAction* a : all)
        commands.push_back({a, a->text()});
    CHECK(commands.size() > 400);

    // Without a picture, then with two.
    const QString shots = qEnvironmentVariable("PEP_LOOK_SHOTS");
    QImage standard;
    for (int round = 0; round < 2; ++round) {
        if (round == 1) {
            for (int i = 0; i < 2; ++i) {
                QImage pic(600, 400, QImage::Format_RGB32);
                pic.fill(i ? QColor(200, 120, 60) : QColor(60, 120, 200));
                w.addDocument(new Document(pic), true);
            }
            Document* d = w.currentView()->document();
            d->addLayer();
            d->addGroup();
            QTest::qWait(300);
        }
        for (int style : {1, 2, 3, 4, 0, 3, 1, 4, 2, 0}) {
            use(style);
            CHECK(Look::style() == style && w.m_appliedStyle == style);
            if (const QString dir = qEnvironmentVariable("PEP_LOOK_SCREEN"); !dir.isEmpty()) {
                QTest::qWait(300);
                static int shot = 0;
                w.screen()->grabWindow(0).save(QString("%1/switch-%2-to-%3.png").arg(dir).arg(++shot, 2, 10, QChar('0')).arg(style));
            }
            QTest::qWait(30);
            const QRect middle(w.centralWidget()->mapToGlobal(QPoint(0, 0)), w.centralWidget()->size());
            for (const QWidget* t : QApplication::topLevelWidgets())
                if (t->objectName() == "PanelFloat" && t->isVisible())
                    CHECK_THAT(middle.contains(t->geometry()), QString("style %1: a floating panel stands over the bars around the canvas").arg(style));
            for (const QString& what : misplaced() + ownWindows())
                CHECK_THAT(false, QString("style %1, round %2: ").arg(style).arg(round) + what);
            CHECK(w.toolsInPanel() == (style == UiStyle::Gimp || style == UiStyle::PaintNet));
            QSet<QAction*> now;
            for (QAction* a : w.menuBar()->actions())
                collect(a->menu(), &now);
            for (const auto& [a, text] : commands) // (lists such as Open Recent are made anew now and then)
                if (a && !now.contains(a))
                    CHECK_THAT(false, QString("style %1 has no menu entry for %2").arg(style).arg(text));
            for (const QToolButton* b : w.findChildren<QToolButton*>())
                CHECK_THAT(!b->property("pepMissing").isValid(), "a button without its command: " + b->property("pepMissing").toString());
            QSet<QString> there;
            size_t ofPlugins = 0; // (they aren't among the program's own)
            for (const ToolGroup& g : toolGroups())
                for (const ToolVariant& v : g.items) {
                    if (v.id == ToolId::Plugin)
                        ++ofPlugins;
                    else
                        there << v.name;
                }
            CHECK_THAT(ofPlugins == PyPlugins::Catalog::get().items(PyPlugins::Item::Tool).size(), QString("style %1 lost a plug-in's tool").arg(style));
            CHECK_THAT(there == tools, QString("style %1 lost a tool").arg(style));
            const bool home = round == 0;
            CHECK(w.m_optionsBar->isVisible() == (!home && style != UiStyle::Gimp && style != UiStyle::Krita));
            CHECK(w.m_toolBox->isVisible() == (!home || style == UiStyle::Gimp));
            CHECK(w.statusBar()->isVisible() == !home);
            CHECK(w.m_leftDock->isVisible() == (style == UiStyle::Gimp));
            if (round == 1 && style == 0) { // as it was the first time
                w.m_toolBox->selectTool(ToolId::Move);
                w.m_tabs->setCurrentIndex(1);
                QTest::qWait(700);
                const QImage pic = w.grab().toImage();
                if (!shots.isEmpty())
                    pic.save(QString("%1/standard%2.png").arg(shots).arg(standard.isNull() ? 1 : 2));
                if (!standard.isNull())
                    CHECK(standard.size() == pic.size());
                standard = pic;
            }
        }
    }

    // Every tool in every style, with a stroke on the picture.
    if (!shots.isEmpty())
        QDir().mkpath(shots);
    for (int style = 0; style < UiStyle::kCount; ++style) {
        if (qEnvironmentVariableIsSet("PEP_LOOK") && qEnvironmentVariableIntValue("PEP_LOOK") != style)
            continue; // (just one of them)
        use(style);
        if (style == UiStyle::Krita)
            w.m_panelArea->showPanel("Tool Options"); // (behind the color selector)
        QTest::qWait(60);
        for (QWidget* clip : w.findChildren<QWidget*>("PanelScroll")) // panels fill their place and no more
            if (clip->isVisible())
                for (const QWidget* c : clip->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
                    if (!c->inherits("QScrollBar"))
                        CHECK_THAT(c->width() == std::max(clip->width() - (c->minimumSizeHint().height() > clip->height() ? 16 : 0), c->minimumSizeHint().width()),
                                   QString("style %1: %2 is %3 wide in %4").arg(style).arg(c->metaObject()->className()).arg(c->width()).arg(clip->width()));
        for (const QString& name : tools) {
            CHECK_THAT(w.m_toolBox->selectTool(name), "can't pick " + name);
            QApplication::processEvents();
            const QWidget* page = w.m_optionsBar->pages()->currentWidget();
            CHECK_THAT(page && page->isVisible() && page->width() > 60, QString("style %1: no options for %2").arg(style).arg(name));
            if (page && (style == UiStyle::Gimp || style == UiStyle::Krita)) {
                CHECK(w.m_optionsBar->pageHeight(170) > 0);
                CHECK(w.m_toolOptions->isAncestorOf(page));
            } else {
                CHECK(w.m_optionsBar->isAncestorOf(page));
            }
            if (!shots.isEmpty()) {
                QTest::qWait(20);
                w.grab().save(QString("%1/%2-%3.png").arg(shots).arg(style).arg(QString(name).replace(' ', '_')));
            }
        }
    }
    use(before);
    for (int i = 0; i < w.m_tabs->count(); ++i)
        static_cast<CanvasView*>(w.m_tabs->widget(i))->document()->setModified(false);
}

// Leave the program in one style, start it again in another, make a picture: the bars must be in their places.
void LooksChecks::startAgain()
{
    auto start = [](int style, const QString& what, bool maximized = false) {
        Prefs p = Preferences::get();
        p.uiStyle = style;
        Preferences::instance()->set(p);
        MainWindow w;
        w.show();
        if (maximized)
            w.showMaximized();
        else
            w.setGeometry(QRect(QPoint(0, 0), QSize(1700, 950).boundedTo(w.screen()->size() - QSize(0, 40))));
        QTest::qWait(maximized ? 600 : 150);
        QImage pic(600, 400, QImage::Format_RGB32);
        pic.fill(Qt::white);
        w.addDocument(new Document(pic), true);
        QTest::qWait(300);
        const QString where = QString("%1, style %2: ").arg(what).arg(style);
        for (const QToolBar* bar : w.findChildren<QToolBar*>(QString(), Qt::FindDirectChildrenOnly))
            if (bar->isVisible() && bar->orientation() == Qt::Horizontal)
                CHECK_THAT(bar->width() == w.width() && bar->y() >= w.menuWidget()->height(),
                           where + QString("%1 at %2,%3 is %4 wide").arg(bar->objectName()).arg(bar->x()).arg(bar->y()).arg(bar->width()));
        CHECK_THAT(w.m_styleBar->isVisible() == (style == UiStyle::Krita || style == UiStyle::Affinity), where + "style bar");
        int floating = 0;
        const QRect middle(w.centralWidget()->mapToGlobal(QPoint(0, 0)), w.centralWidget()->size());
        for (const QWidget* t : QApplication::topLevelWidgets())
            if (t->objectName() == "PanelFloat" && t->isVisible()) {
                ++floating;
                CHECK_THAT(middle.contains(t->geometry()), where + "a floating panel stands over the bars around the canvas");
            }
        CHECK_THAT(floating == (style == UiStyle::PaintNet ? 4 : 0), where + QString("%1 floating panels").arg(floating));
        // A panel opened from the column of icons shows in front of the canvas.
        if (QToolButton* icon = style == UiStyle::Standard ? w.findChild<QToolButton*>("PanelIconButton") : nullptr) {
            icon->click();
            QTest::qWait(150);
            const auto* fly = w.findChild<QWidget*>("PanelFlyout");
            CHECK(fly && fly->isVisible() && fly->internalWinId());
        }
        for (const QString& m : misplaced())
            CHECK_THAT(false, where + m);
        for (const QString& m : ownWindows())
            CHECK_THAT(false, where + m);
        if (const QString shots = qEnvironmentVariable("PEP_LOOK_SHOTS"); !shots.isEmpty())
            w.grab().save(QString("%1/start-%2-%3.png").arg(shots, QString(what).replace(' ', '-')).arg(style));
        if (const QString dir = qEnvironmentVariable("PEP_LOOK_SCREEN"); !dir.isEmpty()) // what really is on the screen
            w.screen()->grabWindow(0).save(QString("%1/%2-%3.png").arg(dir, QString(what).replace(' ', '-')).arg(style));
        w.currentView()->document()->setModified(false);
        w.close();
        QTest::qWait(20);
    };
    // A window that fills the screen: Qt puts its saved layout back a second time when it gets its real size.
    for (int style : {1, 2, 3, 4}) {
        start(0, "before", true);
        start(style, "filling the screen after Standard", true);
        start(style, "filling the screen again", true);
    }
    for (int style : {1, 2, 3, 4}) {
        start(0, "before");
        start(style, "after Standard");
        start(style, "the same again");
    }
}

int runLooksChecks()
{
    s_failed = 0;
    if (!qEnvironmentVariableIsSet("PEP_LOOK"))
        LooksChecks::startAgain();
    LooksChecks::run();
    QTextStream(stdout) << (s_failed ? "looks: FAILED\n" : "looks: ok\n");
    return s_failed;
}
