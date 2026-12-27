// The Plug-ins menu: small Python programs that add filters, commands and tools (PyPlugins.h).
#include "MainWindow.h"

#include "Actions.h"
#include "CanvasView.h"
#include "Document.h"
#include "Preferences.h"
#include "PyPlugins.h"
#include "Shortcuts.h"
#include "ToolBox.h"
#include "ToolLayout.h"
#include "UiStyle.h"
#include "dialogs/PluginsDialog.h"
#include "dialogs/StopWindow.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFileSystemWatcher>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>
#include <QTimer>
#include <QUrl>

#include <algorithm>

using PyPlugins::Catalog;
using PyPlugins::Item;
using PyPlugins::Plugin;

void MainWindow::createPluginMenu(QMenu* menu)
{
    QAction* make = menu->addAction("&Make a Plug-in…", this, [this] { makePlugin(); });
    make->setToolTip("Describe what you want, let Claude write it, and paste the answer here");
    QAction* add = menu->addAction("&Add Plug-in File…", this, [this] {
        addPlugins(QFileDialog::getOpenFileNames(this, "Add Plug-in", QString(), "Plug-ins (*.py)"));
    });
    add->setToolTip("A plug-in is a small text file that ends in .py");
    QAction* manage = menu->addAction("Plug-in Ma&nager…", this, [this] { managePlugins(); });
    manage->setToolTip("Turn plug-ins on or off, remove them, see what went wrong");
    QAction* open = menu->addAction("&Open Plug-in Folder", this, [] { QDesktopServices::openUrl(QUrl::fromLocalFile(PyPlugins::userFolder())); });
    for (QAction* a : {make, add, manage, open})
        a->setProperty("pepSelfRecord", true);
}

void MainWindow::setUpPlugins()
{
    // The commands of the plug-ins come first, in three groups (they are there once a plug-in needs them).
    QAction* make = Shortcuts::findCommand("Plug-ins/Make a Plug-in");
    if (auto* menu = make ? qobject_cast<QMenu*>(make->associatedObjects().value(0)) : nullptr) {
        const char* titles[] = {"&Filters", "&Commands", "&Tools"};
        for (int i = 0; i < 3; ++i) {
            m_pluginMenus[i] = new QMenu(titles[i], menu);
            m_pluginMenus[i]->setToolTipsVisible(true);
            menu->insertMenu(make, m_pluginMenus[i]);
        }
        menu->insertSeparator(make);
    }
    PyPlugins::Window& w = PyPlugins::window();
    w.app = [this] { return scriptApp(); };
    w.problem = [this](const Item& i, const QVariantMap& a) { pluginProblem(i, a); };
    w.quiet = [this](bool on) {
        ActionManager& m = ActionManager::get();
        if (on && m_pluginQuiet++ == 0) {
            m_pluginWasPlaying = m.playing();
            m.setPlaying(true);
            ++m_quietOpen;
            ++m_unattended;
        } else if (!on && --m_pluginQuiet == 0) {
            --m_unattended;
            --m_quietOpen;
            m.setPlaying(m_pluginWasPlaying);
        }
    };
    connect(&Catalog::get(), &Catalog::changed, this, &MainWindow::pluginsChanged);
    if (!PyPlugins::available()) {
        pluginsChanged();
        return;
    }
    // Files that are put into the folder by hand show up by themselves.
    auto* late = new QTimer(this);
    late->setSingleShot(true);
    late->setInterval(800);
    connect(late, &QTimer::timeout, this, [] { Catalog::get().rescan(); });
    auto* watch = new QFileSystemWatcher({PyPlugins::userFolder()}, this);
    connect(watch, &QFileSystemWatcher::directoryChanged, late, qOverload<>(&QTimer::start));
    connect(watch, &QFileSystemWatcher::fileChanged, late, qOverload<>(&QTimer::start));
    connect(&Catalog::get(), &Catalog::changed, watch, [watch] {
        for (const Plugin& p : Catalog::get().plugins())
            if (!p.builtIn && !watch->files().contains(p.path))
                watch->addPath(p.path);
    });
    Catalog::get().rescan();
}

void MainWindow::pluginsChanged()
{
    const Catalog& all = Catalog::get();
    for (QMenu* m : m_pluginMenus)
        if (m)
            m->clear();
    for (QAction* a : std::as_const(m_pluginActions)) {
        a->setVisible(false);
        a->setEnabled(false);
        a->setData(QVariant());
    }
    const QList<QAction*> before = m_docActions;
    for (const Item::Kind kind : {Item::Filter, Item::Command, Item::Tool}) {
        QMenu* menu = m_pluginMenus[kind];
        if (!menu)
            continue;
        const std::vector<Item> items = all.items(kind);
        for (const Item& i : items) {
            const QString name = QString("Plug-ins/%1").arg(i.name);
            QAction*& a = m_pluginActions[name];
            const bool twice = a && a->data().isValid(); // two plug-ins with the same name for it: both work, one has the shortcut
            QAction* use = a;
            if (!a || twice) {
                use = new QAction(this);
                use->setProperty("pepSelfRecord", true);
                connect(use, &QAction::triggered, this, [this, use] {
                    const QString id = use->data().toString();
                    const Item* i = Catalog::get().item(id);
                    if (!i)
                        return;
                    if (i->kind == Item::Filter)
                        runFilter(id, true);
                    else if (i->kind == Item::Command)
                        runPlugin(id, true);
                    else
                        selectPluginTool(id);
                });
                if (twice)
                    use->setParent(menu);
                if (!twice)
                    a = use;
            }
            use->setText(QString(i.name).replace("&", "&&") + (kind != Item::Tool && !i.settings.isEmpty() ? "…" : ""));
            use->setData(i.id);
            use->setToolTip(i.about.section('\n', 0, 0));
            use->setVisible(true);
            const bool needsDoc = kind == Item::Filter || (kind == Item::Command && i.needsDocument);
            m_docActions.removeAll(use);
            use->setEnabled(!needsDoc || currentView());
            if (needsDoc)
                m_docActions << use;
            menu->addAction(use);
            if (!twice && !Shortcuts::findCommand(name)) {
                const QKeySequence key(i.shortcut);
                bool free = !key.isEmpty();
                for (const Shortcuts::MenuCommand& c : Shortcuts::menuCommands())
                    free = free && !c.action->shortcuts().contains(key);
                if (free) // (never takes a key away from the program)
                    use->setShortcut(key);
                Shortcuts::registerExtra(name, use);
            }
        }
        menu->menuAction()->setVisible(!items.empty());
    }
    // The tool in hand may be gone, or have other settings now.
    const QString tool = m_toolBox->currentTool() == ToolId::Plugin ? PyPlugins::currentTool() : QString();
    QStringList names;
    for (const Item& i : all.items(Item::Tool))
        names << i.id + i.name;
    if (names != m_pluginToolNames) {
        m_pluginToolNames = names;
        if (!tool.isEmpty())
            m_toolBox->selectTool(ToolId::Move);
        m_toolBox->reloadGroups();
        if (m_appliedStyle == UiStyle::Gimp || m_appliedStyle == UiStyle::Krita)
            arrangeMenus(m_appliedStyle); // their Tools menu
    }
    if (!tool.isEmpty() && all.item(tool))
        selectPluginTool(tool);
    if (!m_askingAboutPlugins)
        QTimer::singleShot(0, this, &MainWindow::askAboutPlugins);
}

void MainWindow::selectPluginTool(const QString& id)
{
    const std::vector<Item> tools = Catalog::get().items(Item::Tool);
    const int number = int(std::find_if(tools.begin(), tools.end(), [&](const Item& i) { return i.id == id; }) - tools.begin());
    for (int g = 0; g < int(toolGroups().size()); ++g)
        for (int n = 0; n < int(toolGroups()[size_t(g)].items.size()); ++n)
            if (const ToolVariant& v = toolGroups()[size_t(g)].items[size_t(n)]; v.id == ToolId::Plugin && v.variant == number) {
                m_toolBox->selectEntry(g, n);
                onToolChanged(ToolId::Plugin); // (it may have been another plug-in's before)
                return;
            }
}

void MainWindow::askAboutPlugins()
{
    if (m_askingAboutPlugins || QApplication::activeModalWidget())
        return; // (the Plug-in Manager shows them too)
    m_askingAboutPlugins = true;
    const std::vector<Plugin> now = Catalog::get().plugins();
    for (Plugin p : now) {
        if (p.state != Plugin::New && p.state != Plugin::Changed)
            continue;
        if (PluginsDialog::allow(p, this)) {
            Catalog::get().setOn(p.key, true);
            const Plugin* on = Catalog::get().find(p.key);
            if (on && on->state == Plugin::On)
                statusBar()->showMessage(QString("“%1” is in the Plug-ins menu now.").arg(on->name), 8000);
            else if (on)
                PluginsDialog::showProblem(*on, {{"error", on->error}, {"details", on->details}, {"line", on->line}}, this);
        } else {
            Catalog::get().setSeen(p.key);
        }
    }
    m_askingAboutPlugins = false;
}

void MainWindow::addPlugins(const QStringList& paths)
{
    if (paths.isEmpty())
        return;
    if (!PyPlugins::available()) {
        managePlugins(); // it says why
        return;
    }
    for (const QString& p : paths) {
        QString why;
        if (Catalog::get().add(p, &why).isEmpty())
            QMessageBox::warning(this, "Add Plug-in", why);
    }
    askAboutPlugins();
}

void MainWindow::managePlugins()
{
    PluginsDialog dlg(this);
    connect(&dlg, &PluginsDialog::makeRequested, &dlg, [this] { makePlugin(); });
    dlg.exec();
}

void MainWindow::makePlugin()
{
    MakePluginDialog dlg(this);
    m_askingAboutPlugins = true; // the window asks by itself
    dlg.exec();
    m_askingAboutPlugins = false;
}

void MainWindow::pluginProblem(const Item& item, const QVariantMap& answer)
{
    const Plugin* p = Catalog::get().find(item.plugin);
    if (!p)
        return;
    Plugin copy = *p;
    copy.name = item.name;
    PluginsDialog::showProblem(copy, answer, this);
}

QString MainWindow::runPlugin(const QString& id, bool showDialog, const QJsonObject& given)
{
    const Item* found = Catalog::get().item(id);
    if (!found)
        return QString("The plug-in “%1” isn't here or is turned off.").arg(id.section('/', -1));
    const Item item = *found;
    if (item.needsDocument && !currentView())
        return "No document is open.";
    QJsonObject settings = PyPlugins::toolSettings(id);
    for (auto it = given.begin(); it != given.end(); ++it)
        settings[it.key()] = it.value();
    if (showDialog && !item.settings.isEmpty()) {
        PluginSettingsDialog dlg(item, settings, this);
        if (dlg.exec() != QDialog::Accepted)
            return {};
        settings = dlg.settings();
        PyPlugins::setToolSettings(id, settings);
    }
    if (CanvasView* v = currentView())
        v->finishTool();
    ActionManager& m = ActionManager::get();
    const bool alone = !m.playing(); // else the action tells what went wrong
    PyPlugins::window().quiet(true);
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QVariantMap a;
    {
        StopWindow wait(this, "Plug-in", item.name);
        a = PyPlugins::runCommand(item, settings, scriptApp(), wait.asker(), [&wait](const QString& fn) {
            if (PyPlugins::opensWindow(fn))
                wait.finish();
        });
    }
    QApplication::restoreOverrideCursor();
    PyPlugins::window().quiet(false);
    updateActions();
    if (a.value("stopped").toBool()) {
        statusBar()->showMessage(QString("Stopped “%1”. Nothing was changed.").arg(item.name), 5000);
        return {};
    }
    if (!a.value("ok").toBool()) {
        if (!alone)
            return PyPlugins::problemText(a);
        pluginProblem(item, a);
        return {};
    }
    m.record({"plugin", id, item.name, settings, true, false});
    return {};
}
