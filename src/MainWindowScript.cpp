// .jsx scripts (File > Scripts > Browse, Script.h) and Edit > Customize Toolbar.
#include "MainWindow.h"
#include "cloud/CloudSync.h"

#include "Actions.h"
#include "CanvasView.h"
#include "ColorSwatches.h"
#include "DocArea.h"
#include "Document.h"
#include "Preferences.h"
#include "Script.h"
#include "ToolBox.h"
#include "ToolLayout.h"
#include "dialogs/ToolbarDialog.h"

#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QPointer>

#include <algorithm>

// What scripts and plug-ins can ask of the program.
Script::App MainWindow::scriptApp()
{
    auto viewOf = [this](const Document* d) -> CanvasView* {
        if (currentView() && currentView()->document() == d)
            return currentView();
        for (int i = 0; i < m_tabs->count(); ++i)
            if (auto* v = static_cast<CanvasView*>(m_tabs->widget(i)); v->document() == d)
                return v;
        return nullptr;
    };
    Script::App app;
    app.window = this;
    app.documents = [this] {
        std::vector<Document*> out;
        for (int i = 0; i < m_tabs->count(); ++i) {
            Document* d = static_cast<CanvasView*>(m_tabs->widget(i))->document();
            if (std::find(out.begin(), out.end(), d) == out.end())
                out.push_back(d);
        }
        return out;
    };
    app.active = [this]() -> Document* { return currentView() ? currentView()->document() : nullptr; };
    app.activate = [this, viewOf](Document* d) {
        if (CanvasView* v = viewOf(d))
            m_tabs->setCurrentIndex(m_tabs->indexOf(v));
    };
    app.open = [this](const QString& p, QString* why) -> Document* {
        if (!openFile(p) || !currentView()) {
            *why = m_openProblem;
            return nullptr;
        }
        return currentView()->document();
    };
    app.add = [this](Document* d) {
        addDocument(d, true);
        showHome(false);
    };
    app.close = [this, viewOf](Document* d, int how) {
        if (how == 0 && d->isModified() && !d->isUntitled()) {
            QString why;
            if (saveFile(d, d->filePath(), 92, &why)) {
                d->setModified(false);
                CloudSync::instance()->saved(d->filePath());
            }
        } else if (how == 1) {
            d->setModified(false);
        }
        const QPointer<Document> doc = d;
        while (CanvasView* v = doc ? viewOf(d) : nullptr) {
            const QPointer<CanvasView> view = v;
            if (!closeTab(m_tabs->indexOf(v)))
                return; // kept open by the person
            QCoreApplication::sendPostedEvents(view, QEvent::DeferredDelete); // free its memory now
        }
    };
    app.settle = [viewOf](Document* d) {
        if (CanvasView* v = viewOf(d))
            v->finishTool();
    };
    app.play = [this](const ActionStep& s) { return playStep(s, nullptr); };
    app.playAction = [this](const QString& set, const QString& action) {
        const ActionManager& m = ActionManager::get();
        for (const ActionSet& s : m.sets)
            if (s.name == set)
                for (size_t a = 0; a < s.actions.size(); ++a)
                    if (s.actions[a].name == action)
                        return playSteps(s, int(a), 0);
        return QString("There is no action \"%1\" in a set \"%2\".").arg(action, set);
    };
    app.color = [this](bool fg) { return fg ? m_settings.foreground : m_settings.background; };
    app.setColor = [this](bool fg, const QColor& c) {
        if (fg)
            m_toolBox->swatches()->setForeground(c);
        else
            m_toolBox->swatches()->setBackground(c);
    };
    return app;
}

QString MainWindow::runJsx(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return "Could not read " + path;
    ActionManager& m = ActionManager::get();
    const bool wasPlaying = m.playing();
    m.setPlaying(true); // commands don't get recorded and use their saved settings
    ++m_quietOpen;
    ++m_unattended;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const Script::Result r = Script::run(QString::fromUtf8(f.readAll()), QFileInfo(path).absoluteFilePath(), scriptApp());
    QApplication::restoreOverrideCursor();
    --m_unattended;
    --m_quietOpen;
    m.setPlaying(wasPlaying);
    if (r.stopped)
        return kStopped;
    return r.ok ? QString() : r.error.isEmpty() ? QString("The script stopped with an error.") : r.error;
}

void MainWindow::customizeToolbar()
{
    ToolbarDialog dlg(this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const auto groups = dlg.groups();
    if (ToolLayout::toJson(groups) == ToolLayout::toJson(ToolLayout::standard()))
        ToolLayout::reset();
    else
        ToolLayout::set(groups);
    m_toolBox->reloadGroups();
    arrangeMenus(Preferences::get().uiStyle); // the Tools menu of some styles lists them too
}
