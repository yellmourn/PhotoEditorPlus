// Documents with several pages: Image > Pages, the Pages panel's commands, exporting pages.
#include "MainWindow.h"

#include "Actions.h"
#include "CanvasView.h"
#include "Document.h"
#include "ExportFiles.h"
#include "Pages.h"
#include "dialogs/PagesDialogs.h"
#include "panels/PagesPanel.h"

#include <QApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QProgressDialog>
#include <QSettings>
#include <QStatusBar>

#include <functional>

void MainWindow::createPagesMenu(QMenu* image)
{
    QMenu* menu = image->addMenu("Pages");
    const auto add = [&](const QString& text, const char* what, const QKeySequence& key = {}) {
        QAction* a = menu->addAction(text, this, [this, what] { pageCommand(what); });
        if (!key.isEmpty())
            a->setShortcut(key);
        m_docActions << a;
        return a;
    };
    add("Add Page", "add");
    add("Add Pages…", "addMany");
    add("Insert Pages from File…", "insertFile");
    add("Duplicate Page", "duplicate");
    QAction* remove = add("Delete Page", "remove");
    menu->addSeparator();
    QAction* back = add("Previous Page", "previous", QKeySequence("Alt+PgUp"));
    QAction* on = add("Next Page", "next", QKeySequence("Alt+PgDown"));
    QAction* go = add("Go to Page…", "goTo");
    menu->addSeparator();
    QAction* facing = add("Facing Pages", "facing");
    QAction* cover = add("First Page Is a Cover", "cover");
    facing->setCheckable(true);
    cover->setCheckable(true);
    QAction* along = add("Continue Layer on Facing Page", "continue");
    menu->addSeparator();
    add("New Master Page", "newMaster");
    add("New Master from This Page", "masterFromPage");
    QAction* detach = add("Unlink from Master Page", "detach");
    menu->addSeparator();
    add("Export Pages…", "export")->setProperty("pepSelfRecord", true);
    connect(menu, &QMenu::aboutToShow, this, [=, this] {
        CanvasView* v = currentView();
        Document* d = v ? v->document() : nullptr;
        const bool many = d && d->hasPages();
        const PageSetPtr set = many ? d->pageList() : nullptr;
        const int at = Pages::current(d), n = Pages::count(d);
        remove->setEnabled(many && (n > 1 || at < 0));
        back->setEnabled(many && at > 0);
        on->setEnabled(many && at >= 0 && at + 1 < n);
        go->setEnabled(many);
        facing->setChecked(many && set->facing);
        cover->setChecked(!many || set->cover);
        cover->setEnabled(many && set->facing);
        along->setEnabled(many && !Pages::facingRect(d).isEmpty() && d->activeLayer());
        const DocPagePtr live = many ? set->find(d->livePage()) : nullptr;
        detach->setEnabled(live && live->usesMaster);
    });
    // Shortcuts must work again after the menu greyed something out.
    connect(menu, &QMenu::aboutToHide, this, [=, this] {
        for (QAction* a : {remove, back, on, go, cover, along, detach})
            a->setEnabled(currentView() != nullptr);
    });
}

void MainWindow::connectPagesPanel()
{
    connect(m_pagesPanel, &PagesPanel::command, this, &MainWindow::pageCommand);
    connect(m_pagesPanel, &PagesPanel::openPage, this, [this](quint64 id) {
        CanvasView* v = currentView();
        if (!v || v->document()->livePage() == id)
            return;
        v->finishTool();
        QApplication::setOverrideCursor(Qt::WaitCursor);
        v->document()->showPage(id);
        QApplication::restoreOverrideCursor();
    });
    connect(m_pagesPanel, &PagesPanel::movePages, this, [this](const std::vector<quint64>& ids, int before) {
        if (CanvasView* v = currentView()) {
            v->finishTool();
            Pages::move(v->document(), ids, before);
        }
    });
}

void MainWindow::pageCommand(const QString& what)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    const int now = Pages::current(d), n = Pages::count(d);
    // What is highlighted in the panel; the page being worked on when the panel is closed.
    std::vector<quint64> ids = m_pagesPanel->isVisible() ? m_pagesPanel->selected() : std::vector<quint64>{d->livePage()};
    const PageSetPtr set = d->hasPages() ? d->pageList() : nullptr;
    const auto masterOf = [&]() -> quint64 { // the highlighted master page
        for (quint64 id : ids)
            if (set && set->indexOf(id) < 0)
                return id;
        return 0;
    };
    // New pages get the master page of the page before them.
    const auto usual = [&](int before) -> quint64 {
        const DocPagePtr p = set && !set->pages.empty() ? set->pages[size_t(std::clamp(before - 1, 0, int(set->pages.size()) - 1))] : nullptr;
        return p ? p->usesMaster : 0;
    };
    const auto say = [this](const QString& text) { statusBar()->showMessage(text, 6000); };
    QApplication::setOverrideCursor(Qt::WaitCursor);
    struct Restore { ~Restore() { QApplication::restoreOverrideCursor(); } };
    const auto ask = [](auto&& fn) { // windows get the normal pointer
        QApplication::setOverrideCursor(Qt::ArrowCursor);
        const Restore back;
        return fn();
    };
    const Restore restore;
    // The first extra page: this is where the others are found from now on.
    struct Reveal {
        std::function<void()> fn;
        ~Reveal() { fn(); }
    } reveal{[&] {
        if (!set && d->hasPages() && !ActionManager::get().playing())
            showPanel(libraryDock("Pages"));
    }};

    if (what == "add") {
        const int at = now < 0 ? n : now + 1;
        Pages::add(d, at, 1, usual(at));
    } else if (what == "addMany") {
        QJsonObject rec;
        if (ActionManager::get().takePlayback(&rec)) {
            Pages::add(d, rec.value("at").toInt(), rec.value("count").toInt(1), usual(rec.value("at").toInt()));
            return;
        }
        AddPagesDialog dlg(d, this);
        if (ask([&] { return dlg.exec(); }) != QDialog::Accepted)
            return;
        ActionManager::get().setPendingParams({{"at", dlg.at()}, {"count", dlg.howMany()}});
        Pages::add(d, dlg.at(), dlg.howMany(), dlg.master());
    } else if (what == "insertFile") {
        QSettings s;
        const QStringList files = ask([&] {
            return QFileDialog::getOpenFileNames(this, "Insert Pages from File", s.value("lastDir").toString(), openFilter(), nullptr,
                                                 QFileDialog::HideNameFilterDetails);
        });
        if (files.isEmpty())
            return;
        s.setValue("lastDir", QFileInfo(files.first()).absolutePath());
        insertPageFiles(d, files);
    } else if (what == "duplicate") {
        if (masterOf())
            say("Highlight ordinary pages to duplicate them. New Master from This Page copies a master page.");
        else
            Pages::duplicate(d, ids);
    } else if (what == "remove") {
        if (!set || (int(ids.size()) >= n && !masterOf()))
            say("A document keeps at least one page.");
        else
            Pages::remove(d, ids);
    } else if (what == "previous" || what == "next") {
        const int to = now < 0 ? 0 : now + (what == "next" ? 1 : -1);
        if (!set || to < 0 || to >= n)
            return say(!set ? "This document has one page. Image > Pages > Add Page adds more." : to < 0 ? "This is the first page." : "This is the last page.");
        d->showPage(Pages::idAt(d, to));
        say(QString("Page %1 of %2").arg(to + 1).arg(n));
    } else if (what == "goTo") {
        bool ok = false;
        const int to = ask([&] { return QInputDialog::getInt(this, "Go to Page", QString("Page (1 to %1):").arg(n), now + 1, 1, n, 1, &ok); });
        if (ok && set)
            d->showPage(Pages::idAt(d, to - 1));
    } else if (what == "facing") {
        Pages::setFacing(d, !(set && set->facing), !set || set->cover);
    } else if (what == "cover") {
        if (set && set->facing)
            Pages::setFacing(d, true, !set->cover);
    } else if (what == "continue") {
        QString why;
        if (Pages::continueOnFacing(d, d->activeLayer(), &why))
            say("The layer now goes on across the fold: there is a copy of it on the facing page.");
        else
            say(why);
    } else if (what == "newMaster" || what == "masterFromPage") {
        Pages::newMaster(d, what == "masterFromPage");
        say("This is a master page. Right-click it in the Pages panel to use it on pages.");
        showPanel(libraryDock("Pages"));
    } else if (what == "renameMaster") {
        const quint64 id = masterOf();
        if (!id)
            return;
        bool ok = false;
        const QString name = ask([&] {
            return QInputDialog::getText(this, "Rename Master Page", "Name:", QLineEdit::Normal, set->find(id)->name, &ok);
        });
        if (ok)
            Pages::renameMaster(d, id, name);
    } else if (what.startsWith("useMaster:")) {
        Pages::applyMaster(d, ids, what.mid(10).toULongLong());
    } else if (what == "masterAll" || what == "masterLeft" || what == "masterRight") {
        const quint64 id = masterOf();
        if (!id)
            return;
        std::vector<quint64> pages;
        if (what == "masterAll") {
            for (const DocPagePtr& p : set->pages)
                pages.push_back(p->id);
        } else {
            for (const auto& spread : set->spreads()) {
                const int i = spread[what == "masterLeft" ? 0 : 1];
                if (i >= 0)
                    pages.push_back(set->pages[size_t(i)]->id);
            }
        }
        Pages::applyMaster(d, pages, id);
        say(QString("%1 is now on %2 %3.").arg(set->find(id)->name).arg(pages.size()).arg(pages.size() == 1 ? "page" : "pages"));
    } else if (what == "detach") {
        Pages::detachMaster(d);
    } else if (what == "export") {
        ask([&] { exportPages(d); return 0; });
    }
}

// Each picture becomes a page of its own; documents and PDFs bring all their pages.
void MainWindow::insertPageFiles(Document* d, const QStringList& files)
{
    std::vector<std::unique_ptr<Document>> docs;
    QStringList failed;
    for (const QString& f : files) {
        QString why;
        std::unique_ptr<Document> one(Document::load(f, &why));
        if (one)
            docs.push_back(std::move(one));
        else
            failed << QFileInfo(f).fileName() + (why.isEmpty() ? QString() : ": " + why);
    }
    std::vector<Document*> from;
    for (const auto& one : docs)
        from.push_back(one.get());
    const int now = Pages::current(d);
    if (!from.empty())
        Pages::insert(d, now < 0 ? Pages::count(d) : now + 1, from, "Insert Pages");
    if (!failed.isEmpty())
        QMessageBox::warning(this, "Insert Pages from File", "These files could not be read:\n\n" + failed.join("\n"));
}

void MainWindow::exportPages(Document* d)
{
    ExportPagesDialog dlg(d, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const bool pdf = dlg.format() == ExportPagesDialog::Pdf;
    const QString ext = pdf ? "pdf" : dlg.format() == ExportPagesDialog::Png ? "png" : "jpg";
    QString path = QDir(ExportFiles::docDir(d)).filePath(ExportFiles::docBase(d) + (dlg.layout() == Pages::Layout::Booklet ? " booklet." : ".") + ext);
    path = QFileDialog::getSaveFileName(this, "Export Pages", path, pdf ? "PDF (*.pdf)" : ext == "png" ? "PNG (*.png)" : "JPEG (*.jpg)");
    if (path.isEmpty())
        return;
    if (!path.endsWith("." + ext, Qt::CaseInsensitive))
        path += "." + ext;
    QString why;
    const int done = writePages(d, path, dlg.pages(), dlg.layout(), dlg.quality(), &why);
    if (done < 0) {
        if (!why.isEmpty())
            QMessageBox::warning(this, "Export Pages", "The pages could not be saved.\n\n" + why);
        return;
    }
    statusBar()->showMessage(pdf ? "Saved " + QFileInfo(path).fileName()
                                 : QString("%1 %2 saved to %3").arg(done).arg(done == 1 ? "picture" : "pictures", QDir::toNativeSeparators(QFileInfo(path).absolutePath())), 7000);
}

// A PDF, or numbered pictures next to `path`. The number of files written; -1 = stopped (`why` empty) or failed.
int MainWindow::writePages(Document* d, const QString& path, const std::vector<int>& pages, Pages::Layout layout, int quality, QString* why)
{
    QProgressDialog wait("Saving the pages…", "Cancel", 0, 1, this);
    wait.setWindowModality(Qt::WindowModal);
    wait.setMinimumDuration(700);
    const auto progress = [&wait](int at, int all) {
        wait.setMaximum(all);
        wait.setValue(at);
        return !wait.wasCanceled();
    };
    const QFileInfo to(path);
    if (to.suffix().compare("pdf", Qt::CaseInsensitive) == 0)
        return Pages::writePdf(d, path, pages, layout, why, progress) ? 1 : -1;
    const std::vector<Pages::Sheet> all = Pages::sheets(d, pages, layout);
    const double dpi = d->dpi() > 0 ? d->dpi() : 72;
    // Asked once for all of them; the file window only knows about the first name.
    const int digits = std::max(2, int(QString::number(all.size()).size()));
    QStringList names;
    for (size_t i = 0; i < all.size(); ++i) {
        const int number = layout == Pages::Layout::Single ? all[i].pages.front() + 1 : int(i) + 1;
        names << to.dir().filePath(QString("%1-%2.%3").arg(to.completeBaseName()).arg(number, digits, 10, QChar('0')).arg(to.suffix()));
    }
    if (all.size() == 1)
        names = {path};
    QStringList there;
    for (const QString& f : names)
        if (all.size() > 1 && QFile::exists(f))
            there << QFileInfo(f).fileName();
    if (!there.isEmpty() && m_unattended == 0
        && QMessageBox::question(this, "Export Pages", QString("These files are already there. Replace them?\n\n%1").arg(QStringList(there.mid(0, 10)).join("\n") + (there.size() > 10 ? "\n…" : "")))
               != QMessageBox::Yes)
        return -1;
    for (size_t i = 0; i < all.size(); ++i) {
        if (!progress(int(i), int(all.size())))
            return -1;
        QImage img;
        double res = dpi;
        if (all[i].pages.size() == 1) { // exactly the pixels of the page
            img = Pages::render(d, all[i].pages.front());
            if (all[i].inches.width() > 0)
                res = img.width() / all[i].inches.width();
        } else {
            img = QImage((all[i].inches * dpi).toSize(), QImage::Format_ARGB32_Premultiplied);
            if (!img.isNull()) {
                img.fill(Qt::white);
                QPainter p(&img);
                Pages::paint(d, all[i], p, QRectF(img.rect()));
            }
        }
        if (img.isNull() || !ExportFiles::writeImage(img, names[int(i)], quality, res, why)) {
            if (why->isEmpty())
                *why = "There isn't enough memory for a picture this large.";
            return -1;
        }
    }
    return int(all.size());
}
