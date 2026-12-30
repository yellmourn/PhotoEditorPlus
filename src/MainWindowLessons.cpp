// Help > PhotoEditorPlus Help (F1), Lessons and Show Me This Tool.
#include "MainWindow.h"
#include "model/ModelView.h"

#include "CanvasView.h"
#include "ColorSwatches.h"
#include "Document.h"
#include "HomePage.h"
#include "LessonCoach.h"
#include "Lessons.h"
#include "OptionsBar.h"
#include "PanelArea.h"
#include "Shortcuts.h"
#include "ToolBox.h"
#include "dialogs/HelpWindow.h"
#include "dialogs/LessonsDialog.h"
#include "dialogs/PhotoBrowser.h"

#include <QAbstractButton>
#include <QApplication>
#include <QJsonDocument>
#include <QLabel>
#include <QDockWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMenuBar>
#include <QSettings>
#include <QStackedWidget>
#include <QTimer>

namespace {

QRect onScreen(const QWidget* w)
{
    return w && w->isVisible() ? QRect(w->mapToGlobal(QPoint()), w->size()) : QRect();
}

// The menus a command sits in now, outermost first: the workspace styles move them around.
QList<QMenu*> menusOf(QAction* a, const QMenuBar* bar)
{
    QList<QMenu*> out;
    for (int depth = 0; a && depth < 6; ++depth) {
        QMenu* in = nullptr;
        for (QObject* o : a->associatedObjects()) {
            if (o == bar)
                return out;
            if (auto* m = qobject_cast<QMenu*>(o); m && !in)
                in = m;
        }
        if (!in)
            return {};
        out.prepend(in);
        a = in->menuAction();
    }
    return {};
}

const ToolVariant* variantOf(const QString& name)
{
    for (const ToolGroup& g : toolGroups())
        for (const ToolVariant& v : g.items)
            if (v.name == name)
                return &v;
    return nullptr;
}

// A control in the options bar by its words (or tooltip); a label comes with the field after it.
QRect optionRect(OptionsBar* bar, const QString& words)
{
    const auto* stack = bar->findChild<QStackedWidget*>();
    QWidget* page = stack ? stack->currentWidget() : nullptr;
    if (!page || !page->isVisible())
        return {};
    const bool first = words == "0";
    QWidget* best = nullptr;
    for (QWidget* w : page->findChildren<QWidget*>()) {
        if (!w->isVisible() || w->width() < 3)
            continue;
        if (first) {
            if (w->parentWidget() == page && !qobject_cast<QLabel*>(w) && (!best || w->mapTo(page, QPoint()).x() < best->mapTo(page, QPoint()).x()))
                best = w;
            continue;
        }
        const auto* l = qobject_cast<QLabel*>(w);
        const auto* b = qobject_cast<QAbstractButton*>(w);
        if ((l && !l->property("pepHint").toBool() && l->text().startsWith(words))
            || (b && (b->text().startsWith(words) || b->toolTip().startsWith(words)))) {
            best = w;
            break;
        }
    }
    QRect r = onScreen(best);
    if (best && qobject_cast<QLabel*>(best)) {
        const QWidget* next = nullptr;
        for (const QWidget* w : best->parentWidget()->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
            if (w->isVisible() && w->x() >= best->x() + best->width() && (!next || w->x() < next->x()))
                next = w;
        if (next)
            r |= onScreen(next);
    }
    return r;
}

} // namespace

void MainWindow::createLessonUi(QMenu* help)
{
    help->addAction("PhotoEditorPlus Help", QKeySequence("F1"), this, [this] { showHelp(); })->setProperty("pepSelfRecord", true);
    help->addAction("Lessons…", this, [this] { showLessons(); })->setProperty("pepSelfRecord", true);
    help->addAction("Show Me This Tool", this, [this] {
        const CanvasView* v = currentView();
        const Lesson* l = v ? Lessons::forTool(toolInfo(v->toolId()).name) : nullptr; // Free Transform and the like
        if (!l || !l->steps.first().spot.startsWith("menu:"))
            l = Lessons::forTool(m_toolBox->currentEntry().name);
        if (l)
            startLesson(*l, true);
    })->setProperty("pepSelfRecord", true);
    help->addSeparator();
}

void MainWindow::showLessons()
{
    LessonsDialog dlg(currentView() != nullptr, {}, this);
    if (dlg.exec() == QDialog::Accepted && dlg.chosen())
        startLesson(*dlg.chosen(), dlg.practice());
}

LessonCoach::Host MainWindow::lessonHost()
{
    LessonCoach::Host h;
    h.state = [this] {
        LessonCoach::State s;
        const CanvasView* v = currentView();
        if (!v)
            return s;
        const Document* d = v->document();
        s.document = true;
        s.tool = m_toolBox->currentEntry().name;
        s.viewTool = toolInfo(v->toolId()).name;
        const auto& step = d->history()[size_t(d->historyIndex())];
        s.history = QString("%1 %2 %3 %4").arg(d->historyIndex()).arg(d->history().size()).arg(quintptr(step.root.get())).arg(step.name);
        s.selection = d->hasSelection();
        s.canRedo = d->canRedo();
        s.zoom = v->zoom();
        s.angle = v->rotation();
        s.center = v->visibleImageRect().center();
        s.color = m_settings.foreground;
        s.layer = d->activeLayer() ? d->activeLayer()->id() : 0;
        s.meta = QString("%1 %2 %3 ").arg(quintptr(d->root()->slices.get())).arg(quintptr(d->root()->paths.get())).arg(d->guides().size())
                 + QString::fromUtf8(QJsonDocument(d->meta()).toJson(QJsonDocument::Compact));
        return s;
    };
    h.rect = [this](const QString& spot) -> QRect {
        const QString what = spot.section(':', 1);
        if (spot == "tools")
            return onScreen(m_toolBox);
        if (spot == "model")
            return onScreen(ModelView::of(currentView()));
        if (spot == "swatches")
            return onScreen(m_toolBox->swatches());
        if (spot == "browser")
            return onScreen(m_browser);
        if (spot.startsWith("tool:"))
            return onScreen(m_toolBox->slotOf(what));
        if (spot.startsWith("option:"))
            return optionRect(m_optionsBar, what);
        if (spot == "panel:Timeline") // at the bottom, not among the others
            return m_timelineDock && m_timelineDock->isVisible() ? onScreen(m_timelineDock) : QRect();
        if (spot.startsWith("panel:"))
            return m_panelArea && m_panelArea->isPanelVisible(what) ? onScreen(m_panelArea->content(what)) : QRect();
        if (spot.startsWith("menu:")) {
            const auto menus = menusOf(Shortcuts::findCommand(what), menuBar());
            if (menus.isEmpty() || !menuBar()->isVisible())
                return {};
            const QRect r = menuBar()->actionGeometry(menus.first()->menuAction());
            return QRect(menuBar()->mapToGlobal(r.topLeft()), r.size());
        }
        return {};
    };
    h.show = [this](const QString& spot) {
        const QString what = spot.section(':', 1);
        if (spot.startsWith("tool:")) {
            m_toolBox->selectTool(what);
        } else if (spot == "panel:Timeline") {
            showPanel(m_timelineDock);
        } else if (spot.startsWith("panel:")) {
            if (!m_panelArea || !m_panelArea->isPanelVisible(what))
                showPanelByName(what);
        } else if (spot.startsWith("menu:")) {
            QAction* a = Shortcuts::findCommand(what);
            const auto menus = menusOf(a, menuBar());
            if (menus.isEmpty())
                return;
            activateWindow();
            menuBar()->setActiveAction(menus.first()->menuAction());
            // Then one level after the other, once the one before is open.
            for (int i = 0; i < menus.size(); ++i) {
                const QPointer<QMenu> m = menus[i];
                const QPointer<QAction> next = i + 1 < menus.size() ? menus[i + 1]->menuAction() : a;
                QTimer::singleShot(60 + i * 260, this, [m, next] {
                    if (m && m->isVisible() && next)
                        m->setActiveAction(next);
                });
            }
        }
    };
    h.word = [this](const QString& kind, const QString& what) -> QString {
        if (kind == "tool")
            return what;
        if (kind == "key") {
            const ToolVariant* v = variantOf(what);
            const QString key = v ? Shortcuts::toolKey(*v) : QString();
            return key.isEmpty() ? QString() : " (its key is " + key + ")";
        }
        QAction* a = Shortcuts::findCommand(what);
        if (kind == "keys" && a && !a->shortcut().isEmpty())
            return a->shortcut().toString(QKeySequence::NativeText);
        QStringList names;
        auto shown = [](QString t) { // (ids leave out every "&", people read the one in "Black & White")
            const QChar mark(0x01);
            return Shortcuts::cleanText(t.replace("&&", mark)).replace(mark, QChar('&'));
        };
        for (const QMenu* m : menusOf(a, menuBar()))
            names << shown(m->title());
        names << (a ? shown(a->text()) : what.section('/', -1));
        return names.join(" > ");
    };
    h.canvas = [this] { return currentView() ? onScreen(currentView()->viewport()) : onScreen(this); };
    h.browser = [this]() -> QWidget* { return m_browser; };
    h.canvasWidget = [this]() -> QWidget* { return currentView() ? currentView()->viewport() : nullptr; };
    return h;
}

void MainWindow::showHelp(const QString& page)
{
    if (!m_help) {
        const LessonCoach::Host look = lessonHost();
        HelpWindow::Host h;
        h.word = look.word;
        h.show = [this, look](const QString& spot) {
            activateWindow();
            QTimer::singleShot(80, this, [look, spot] { look.show(spot); }); // a menu only stays open in the window in front
        };
        h.lesson = [this](const QString& id) {
            if (const Lesson* l = Lessons::find(id)) {
                m_help->hide(); // it would cover what the lesson points at
                startLesson(*l, true);
            }
        };
        h.tool = [this] { return m_toolBox->currentEntry().name; };
        m_help = new HelpWindow(h, this);
    } else if (!m_help->isVisible()) {
        m_help->openHome(); // always from the start, not where it was closed
    }
    if (!page.isEmpty())
        m_help->openPage(page);
    m_help->show();
    m_help->raise();
    m_help->activateWindow();
}

void MainWindow::lessonFiles(const QString& set)
{
    QSettings s;
    // Back to where the person was, unless they went somewhere else in the meantime.
    for (auto it = m_lessonDirs.cbegin(); it != m_lessonDirs.cend(); ++it)
        if (s.value(it.key()).toString() == m_lessonFolder) {
            if (it.value().isValid())
                s.setValue(it.key(), it.value());
            else
                s.remove(it.key());
        }
    m_lessonDirs.clear();
    m_lessonFolder.clear();
    if (set.isEmpty())
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    m_lessonFolder = Lessons::practiceFolder(set);
    QApplication::restoreOverrideCursor();
    if (m_lessonFolder.isEmpty()) {
        QMessageBox::information(this, "Lessons", "The practice files could not be written. You can still do this lesson with files of your own.");
        return;
    }
    for (const char* key : {"lastDir", "browser/folder", "minecraft/dir", "lastAudioDir"}) {
        m_lessonDirs.insert(key, s.value(key));
        s.setValue(key, m_lessonFolder);
    }
    if (m_browser)
        static_cast<PhotoBrowser*>(m_browser.data())->showFolder(m_lessonFolder);
}

void MainWindow::startLesson(const Lesson& lesson, bool practice)
{
    if (CanvasView* v = currentView())
        v->finishTool();
    if (practice || !currentView()) {
        addDocument(Lessons::practice(lesson.picture).release(), true);
        currentView()->document()->setModified(false);
    }
    showHome(false);
    lessonFiles({});
    lessonFiles(lesson.files);
    if (!m_coach) {
        m_coach = new LessonCoach(this, lessonHost());
        connect(m_coach, &LessonCoach::anotherRequested, this, &MainWindow::showLessons);
        connect(m_coach, &LessonCoach::stopped, this, [this] { lessonFiles({}); });
    }
    const Lesson copy = lesson;
    QTimer::singleShot(0, this, [this, copy] { m_coach->start(copy); }); // after the picture has its place
}
