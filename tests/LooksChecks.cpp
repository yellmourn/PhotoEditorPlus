// The workspace styles (src/looks, MainWindowLooks.cpp): everything their tool boxes and bars name exists, no command or
// tool gets lost, and switching back and forth leaves the window as it was.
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
#include "ToolLayout.h"
#include "UiStyle.h"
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
#include <QSet>
#include <QSettings>
#include <QStackedWidget>
#include <QStatusBar>
#include <QSvgRenderer>
#include <QTextStream>
#include <QToolButton>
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
            for (const ToolGroup& g : toolGroups())
                for (const ToolVariant& v : g.items)
                    there << v.name;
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

int runLooksChecks()
{
    s_failed = 0;
    LooksChecks::run();
    QTextStream(stdout) << (s_failed ? "looks: FAILED\n" : "looks: ok\n");
    return s_failed;
}
