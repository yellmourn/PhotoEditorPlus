// Drawing and comics: Auto Color, Comic Panel and Drawing Guide commands.
#include "MainWindow.h"

#include "CanvasView.h"
#include "Comic.h"
#include "Document.h"
#include "DrawGuides.h"
#include "OptionsBar.h"
#include "tools/AutoColorTool.h"
#include "tools/ComicPanelTool.h"
#include "tools/DrawGuideTool.h"

#include <QStatusBar>

void MainWindow::drawCommand(const QString& what)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    if (what.startsWith("autoColor")) {
        if (auto* t = dynamic_cast<AutoColorTool*>(v->currentTool()))
            what == "autoColorClear" ? t->clearStrokes() : what == "autoColorFinish" ? t->finish() : t->update();
    } else if (what == "comicPage") {
        v->finishTool();
        if (!Comic::addPage(d, m_settings.comicLayout, ComicPanelTool::look(m_settings)))
            statusBar()->showMessage("The margin leaves no room for panels. Make it smaller.", 5000);
    } else if (what == "comicBorder") {
        v->finishTool();
        if (Comic::setBorder(d, m_settings.comicBorder))
            d->commit("Panel Borders");
    } else if (what == "guideRemove") {
        if (auto* t = dynamic_cast<DrawGuideTool*>(v->currentTool()))
            t->removeActive();
        m_optionsBar->refresh();
    } else if (what == "guideClear") {
        DrawGuides::Set s = DrawGuides::load(d);
        s.list.clear();
        DrawGuides::save(d, s);
        m_optionsBar->refresh();
    }
}
