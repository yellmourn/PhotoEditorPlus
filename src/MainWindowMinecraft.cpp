// Minecraft addons, resource packs, mods and skins: opening them, editing their textures and saving those back.
#include "MainWindow.h"

#include "Actions.h"
#include "CanvasView.h"
#include "DocArea.h"
#include "Document.h"
#include "Layer.h"
#include "OptionsBar.h"
#include "Pages.h"
#include "ToolBox.h"
#include "minecraft/Addon.h"
#include "model/ModelDoc.h"
#include "model/ModelView.h"
#include "panels/AddonPanel.h"
#include "SafeFile.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QJsonDocument>
#include <QMenu>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTimer>
#include <QUrl>

namespace {

struct Wait {
    Wait() { QApplication::setOverrideCursor(Qt::WaitCursor); }
    ~Wait() { QApplication::restoreOverrideCursor(); }
};

// Every page of a document knows the texture it stands for: meta()["minecraft"] = {addon, entry}. An entry with "+" in front
// is a picture of the game that isn't in the addon yet.
struct Link {
    QString addon, entry;
    bool valid() const { return !addon.isEmpty() && !entry.isEmpty(); }
};
Link linkOf(const Document* d, quint64 page)
{
    const QJsonObject o = (page == d->livePage() ? d->meta() : d->extrasOf(page).meta).value("minecraft").toObject();
    return {o.value("addon").toString(), o.value("entry").toString()};
}
QVector<quint64> pagesOf(const Document* d)
{
    QVector<quint64> out;
    if (d->hasPages())
        for (const DocPagePtr& p : d->pageList()->pages)
            out << p->id;
    else
        out << d->livePage();
    return out;
}

QString key(const QByteArray& b) { return QString::fromLatin1(QCryptographicHash::hash(b, QCryptographicHash::Sha1).toHex()); }

bool writeFile(const QString& path, const QByteArray& bytes)
{
    QSaveFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size() && f.commit();
}

std::shared_ptr<Addon> addonAt(const QString& path, QString* error)
{
    return !QFileInfo(path).isDir() && !Addon::canOpen(path) ? Addon::skin(path) : Addon::open(path, error);
}

} // namespace

void MainWindow::createAddonMenu(QMenu* file)
{
    QMenu* m = file->addMenu("&Minecraft");
    m->setToolTipsVisible(true);
    auto add = [&](const QString& text, const QString& what, const QString& tip) {
        QAction* a = m->addAction(text, this, [this, what] { addonCommand(what); });
        a->setToolTip(tip);
        a->setProperty("pepSelfRecord", true);
        return a;
    };
    add("Open Addon, Resource Pack or Mod…", "open", "Bedrock (.mcaddon, .mcpack) and Java (.zip, .jar)");
    add("Open Addon Folder…", "folder", "An addon that isn't packed into one file");
    add("Open Player Skin…", "skin", "Paint a skin right on the player");
    m->addSeparator();
    QAction* save = add("Save Texture into Addon", "save", "The same as File > Save while a texture of an addon is open");
    QAction* tryIt = add("Try in Minecraft", "try", "Hands the addon with your textures to the game");
    QAction* copy = add("Save a Copy of the Addon…", "copy", "The whole addon with your textures, as a new file");
    QAction* pack = add("Make Resource Pack from Changes…", "pack", "Java: only the textures you changed, as a resource pack. The mod itself stays as it is.");
    m->addSeparator();
    add("Show Addon Panel", "panel", "The list of all textures");
    connect(m, &QMenu::aboutToShow, this, [this, save, tryIt, copy, pack] {
        const CanvasView* v = currentView();
        bool linked = false;
        if (v)
            for (quint64 p : pagesOf(v->document()))
                linked |= linkOf(v->document(), p).valid();
        save->setEnabled(linked);
        tryIt->setEnabled(bool(m_addon));
        copy->setEnabled(bool(m_addon));
        pack->setEnabled(m_addon && m_addon->java());
    });
}

bool MainWindow::openAddon(const QString& path)
{
    QString error;
    std::shared_ptr<Addon> addon;
    {
        const Wait wait;
        addon = Addon::open(path, &error);
    }
    m_openProblem = error;
    if (!addon) {
        if (m_unattended == 0)
            QMessageBox::warning(this, "Open", QString("Could not open \"%1\".\n\n%2").arg(QFileInfo(path).fileName(), error));
        return false;
    }
    m_addon = addon;
    m_addonPanel->setAddon(addon);
    addRecentFile(addon->path());
    // One texture is opened right away, best one that shows itself on a model.
    QString first;
    {
        const Wait wait;
        int tried = 0;
        for (const Addon::Texture& t : addon->textures()) {
            if (++tried > 60)
                break;
            const QImage img = addon->picture(t.entry);
            if (img.isNull())
                continue;
            if (first.isEmpty())
                first = t.entry;
            if (!addon->shapesFor(t.entry).isEmpty()) {
                first = t.entry;
                break;
            }
        }
    }
    if (first.isEmpty()) {
        if (m_unattended == 0)
            QMessageBox::warning(this, "Open", "The textures of this addon can't be read.");
        return false;
    }
    openAddonTexture(addon, first, 0);
    showPanel(libraryDock("Minecraft Addon"));
    m_addonPanel->select(first);
    statusBar()->showMessage("Double-click a texture in the Minecraft Addon panel to edit it. File > Save puts it back into the addon.", 12000);
    return true;
}

// `shape`: which of the models it is shown on; -1 = none.
bool MainWindow::openAddonTexture(const std::shared_ptr<Addon>& addon, const QString& entry, int shape)
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        Document* d = static_cast<CanvasView*>(m_tabs->widget(i))->document();
        for (quint64 page : pagesOf(d))
            if (const Link l = linkOf(d, page); l.addon == addon->path() && l.entry == entry) {
                m_tabs->setCurrentIndex(i);
                d->showPage(page);
                return true;
            }
    }
    const Wait wait;
    const QImage img = addon->picture(entry);
    if (img.isNull()) {
        QApplication::setOverrideCursor(Qt::ArrowCursor);
        QMessageBox::warning(this, "Open Texture", QString("\"%1\" can't be read.").arg(entry));
        QApplication::restoreOverrideCursor();
        return false;
    }
    std::unique_ptr<Document> doc;
    bool layers = false;
    // The layers of the last time, unless somebody else changed the texture since.
    QFile note(addon->dataDir() + "/layers/" + key(entry.toUtf8()) + ".json");
    if (shape >= 0 && note.open(QIODevice::ReadOnly)) {
        const QJsonObject o = QJsonDocument::fromJson(note.readAll()).object(), files = o.value("files").toObject();
        bool same = !files.isEmpty();
        for (auto it = files.begin(); it != files.end(); ++it)
            same &= key(addon->files().read(it.key())) == it.value().toString();
        if (same) {
            doc.reset(Document::load(addon->dataDir() + "/layers/" + o.value("psd").toString(), nullptr));
            if (doc) {
                doc->setFilePath(QString());
                for (quint64 page : pagesOf(doc.get()))
                    if (linkOf(doc.get(), page).entry == entry)
                        doc->showPage(page);
                layers = true;
            }
        }
    }
    if (!doc) {
        QVector<Addon::Shape> shapes;
        if (shape >= 0)
            shapes = addon->shapesFor(entry);
        QStringList entries;
        std::shared_ptr<Model3d> model;
        for (int i = shape; !model && i >= 0 && i < shapes.size(); ++i)
            model = addon->build(shapes[i], entry, &entries);
        auto link = [&](const QString& e) { return QJsonObject{{"addon", addon->path()}, {"entry", e}}; };
        if (model) {
            ModelDoc::Options options;
            options.size = 16;
            options.paintLayer = false;
            doc.reset(ModelDoc::create(model, options));
        }
        if (doc && model) {
            doc->meta()["minecraft"] = link(entries.first());
            if (doc->hasPages()) {
                // Each page is one of the textures.
                auto set = std::make_shared<PageSet>(*doc->pages());
                for (DocPagePtr& p : set->pages) {
                    auto page = std::make_shared<DocPage>(*p);
                    DocPage::Extras extras = doc->extrasOf(p->id);
                    const ModelDoc::Place at = ModelDoc::placeOf(doc.get(), p->id);
                    if (at.valid() && at.material < entries.size() && !entries[at.material].isEmpty())
                        extras.meta["minecraft"] = link(entries[at.material]);
                    page->setExtras(extras);
                    p = page;
                }
                doc->adoptPages(set, doc->livePage());
            }
        } else {
            doc = std::make_unique<Document>(img);
            doc->root()->children[0]->name = doc->root()->children[0]->isBackground ? "Background" : "Texture";
            doc->meta()["minecraft"] = link(entry);
        }
    }
    doc->setUntitledName(entry.section('/', -1).section('!', -1));
    const QSize size = doc->size(), frame = addon->frame(entry, size);
    Document* d = doc.release();
    addDocument(d, false);
    d->setModified(false);
    if (m_unattended == 0 && !ActionManager::get().playing() && std::max(size.width(), size.height()) <= 512) {
        // Pixel by pixel: the Pencil, and an eraser that doesn't wipe everything at once.
        m_toolBox->selectTool(ToolId::Pencil);
        if (m_settings.eraser.size > std::min(size.width(), size.height()) / 4) {
            m_settings.eraser.size = 1;
            m_settings.eraser.hardness = 100;
        }
        m_optionsBar->refresh();
    }
    // Once the window has settled: such small pictures are of no use at 100%.
    QTimer::singleShot(0, currentView(), [v = currentView()] {
        if (ModelView* side = ModelView::of(v))
            side->stage()->reset();
        v->fitOnScreen();
    });
    if (frame != size)
        statusBar()->showMessage(QString("This texture is animated: its %1 pictures lie side by side in one strip.").arg(size.width() / frame.width() * (size.height() / frame.height())), 9000);
    else if (layers)
        statusBar()->showMessage("Opened with the layers you had when you saved it.", 6000);
    return true;
}

bool MainWindow::isAddonTexture(const Document* d) const
{
    for (quint64 p : pagesOf(d))
        if (linkOf(d, p).valid())
            return true;
    return false;
}

bool MainWindow::saveToAddon(CanvasView* view)
{
    Document* d = view->document();
    view->finishTool();
    QString path;
    for (quint64 p : pagesOf(d))
        if (const Link l = linkOf(d, p); l.valid())
            path = l.addon;
    std::shared_ptr<Addon> addon = m_addon && m_addon->path() == path ? m_addon : nullptr;
    QString error = "It is not there any more.";
    if (!QFileInfo::exists(path) || (!addon && !(addon = addonAt(path, &error)))) {
        if (m_unattended == 0)
            QMessageBox::warning(this, "Save", QString("The addon \"%1\" can't be opened.\n\n%2\n\nSave the texture as a file of its own instead.").arg(QDir::toNativeSeparators(path), error));
        return m_unattended == 0 && saveDocumentAs(view, true);
    }
    QMap<QString, QByteArray> files;
    QStringList entries, unreadable;
    {
        const Wait wait;
        for (quint64 p : pagesOf(d)) {
            const Link l = linkOf(d, p);
            if (!l.valid() || l.addon != path)
                continue;
            QImage img;
            if (p == d->livePage()) {
                img = d->composite8();
            } else {
                const PageSetPtr set = d->pages();
                const std::unique_ptr<Document> page(d->pageDocument(*set, set->find(p)));
                if (page) {
                    page->refresh();
                    img = page->composite8();
                }
            }
            const bool fresh = l.entry.startsWith('+');
            const QString entry = fresh ? l.entry.mid(1) : l.entry;
            if (img.isNull()) {
                unreadable << entry;
                continue;
            }
            // Pictures nobody painted on stay as they are.
            const QByteArray before = addon->files().read(entry);
            QImage was = Addon::decode(before, entry);
            if (fresh && was.isNull())
                if (const ModelDoc::Place at = ModelDoc::placeOf(d, p); at.valid())
                    was = ModelDoc::picture(d->model()->materials[at.material].maps[size_t(at.map)]);
            const auto soft = [](const QImage& i) { return i.convertToFormat(QImage::Format_ARGB32_Premultiplied); };
            if (!was.isNull() && was.size() == img.size() && soft(was) == soft(img)) {
                if (!fresh)
                    entries << entry;
                continue;
            }
            const QByteArray bytes = Addon::encode(img, entry, before, &error);
            if (bytes.isEmpty()) {
                unreadable << entry;
                continue;
            }
            files.insert(entry, bytes);
            entries << entry;
        }
        if (unreadable.isEmpty() && addon->write(files, &error))
            unreadable.clear();
        else if (unreadable.isEmpty())
            unreadable << QString();
    }
    if (!unreadable.isEmpty()) {
        if (m_unattended == 0)
            QMessageBox::warning(this, "Save", "The texture could not be saved into the addon.\n\n" + error);
        return false;
    }
    // Layers don't fit into the game's files: they are kept beside, for the next time.
    int layers = 1;
    for (quint64 p : pagesOf(d))
        layers = std::max(layers, p == d->livePage() ? d->layerCount() : int(d->pages()->find(p)->tree()->children.size()));
    const QString dir = addon->dataDir() + "/layers";
    QDir().mkpath(dir);
    const QString psd = key(entries.join('\n').toUtf8()) + ".psd";
    QJsonObject about;
    if (layers > 1) {
        const Wait wait;
        QJsonObject sums;
        for (const QString& e : std::as_const(entries))
            sums[e] = key(addon->files().read(e));
        if (d->save(dir + "/" + psd, 100, &error, true))
            about = QJsonObject{{"psd", psd}, {"files", sums}};
    }
    for (const QString& e : std::as_const(entries)) {
        const QString note = dir + "/" + key(e.toUtf8()) + ".json";
        if (about.isEmpty())
            QFile::remove(note);
        else
            writeFile(note, QJsonDocument(about).toJson());
    }
    d->setModified(false);
    updateTabTitle(view);
    if (addon == m_addon)
        m_addonPanel->refresh(files.keys());
    statusBar()->showMessage(files.isEmpty() ? QString("Nothing changed, so the addon stays as it is.")
                             : addon->isSkin() ? QString("Saved the skin")
                                               : QString("Saved %1 into \"%2\"").arg(files.size() == 1 ? files.firstKey().section('/', -1) : QString("%1 textures").arg(files.size()), QFileInfo(path).fileName()), 6000);
    return true;
}

void MainWindow::addonCommand(const QString& what, const QStringList& entries)
{
    QSettings s;
    const QString lastDir = s.value("minecraft/dir", QStandardPaths::writableLocation(QStandardPaths::DownloadLocation)).toString();
    if (what == "open") {
        QStringList patterns;
        for (const QString& e : Addon::suffixes())
            patterns << "*." + e;
        const QString path = QFileDialog::getOpenFileName(this, "Open Minecraft Addon", lastDir, QString("Minecraft Addons, Resource Packs and Mods (%1);;All Files (*)").arg(patterns.join(' ')));
        if (path.isEmpty())
            return;
        s.setValue("minecraft/dir", QFileInfo(path).absolutePath());
        openAddon(path);
        return;
    }
    if (what == "folder") {
        QString start = s.value("minecraft/folder").toString();
        if (start.isEmpty())
            start = MinecraftHome::bedrockData();
        const QString path = QFileDialog::getExistingDirectory(this, "Open Addon Folder", start.isEmpty() ? lastDir : start);
        if (path.isEmpty())
            return;
        s.setValue("minecraft/folder", QFileInfo(path).absolutePath());
        openAddon(path);
        return;
    }
    if (what == "skin") {
        const QString path = QFileDialog::getOpenFileName(this, "Open Player Skin", lastDir, "Player Skins (*.png)");
        if (path.isEmpty())
            return;
        s.setValue("minecraft/dir", QFileInfo(path).absolutePath());
        openSkin(path);
        return;
    }
    if (what == "panel") {
        showPanel(libraryDock("Minecraft Addon"));
        return;
    }
    if (what == "save") {
        if (CanvasView* v = currentView(); v && isAddonTexture(v->document()))
            saveToAddon(v);
        return;
    }
    if (!m_addon)
        return;
    const std::shared_ptr<Addon> addon = m_addon;
    if (what == "edit" || what.startsWith("edit:")) {
        const QString how = what.section(':', 1);
        const int shape = how == "flat" ? -1 : how.toInt();
        if (entries.size() > 12 && QMessageBox::question(this, "Edit Textures", QString("Open %1 textures at once?").arg(entries.size())) != QMessageBox::Yes)
            return;
        for (const QString& e : entries)
            openAddonTexture(addon, e, shape);
        return;
    }
    // What still waits in the tabs belongs to the addon as well.
    auto openTabs = [&](const QStringList& wanted) {
        QVector<CanvasView*> out;
        for (int i = 0; i < m_tabs->count(); ++i) {
            auto* v = static_cast<CanvasView*>(m_tabs->widget(i));
            for (quint64 p : pagesOf(v->document()))
                if (const Link l = linkOf(v->document(), p); l.addon == addon->path() && (wanted.isEmpty() || wanted.contains(l.entry))) {
                    out << v;
                    break;
                }
        }
        return out;
    };
    if (what == "replace" || what == "restore" || what == "restoreAll") {
        const QStringList chosen = what == "restoreAll" ? addon->changed() : entries;
        if (chosen.isEmpty())
            return;
        if (!openTabs(chosen).isEmpty()) {
            QMessageBox::information(this, "Minecraft Addon", chosen.size() == 1 ? "This texture is open. Close it first." : "Some of these textures are open. Close them first.");
            return;
        }
        QString error;
        bool ok = false;
        if (what == "replace") {
            const QString path = QFileDialog::getOpenFileName(this, "Replace with Picture", s.value("lastDir").toString(), openFilter(), nullptr, QFileDialog::HideNameFilterDetails);
            if (path.isEmpty())
                return;
            const std::unique_ptr<Document> pic(Document::load(path, &error));
            if (!pic) {
                QMessageBox::warning(this, "Replace with Picture", QString("Could not open \"%1\".\n\n%2").arg(QFileInfo(path).fileName(), error));
                return;
            }
            QImage img = pic->composite8();
            const QSize size = addon->picture(chosen.first()).size();
            if (!size.isEmpty() && img.size() != size) {
                const auto answer = QMessageBox::question(this, "Replace with Picture",
                    QString("The picture is %1 × %2 pixels, the texture %3 × %4.\n\nMake the picture fit? With No it keeps its size.").arg(img.width()).arg(img.height()).arg(size.width()).arg(size.height()),
                    QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes);
                if (answer == QMessageBox::Cancel)
                    return;
                if (answer == QMessageBox::Yes)
                    img = img.scaled(size, Qt::IgnoreAspectRatio, img.width() > size.width() ? Qt::SmoothTransformation : Qt::FastTransformation);
            }
            const Wait wait;
            const QByteArray bytes = Addon::encode(img, chosen.first(), addon->files().read(chosen.first()), &error);
            ok = !bytes.isEmpty() && addon->write({{chosen.first(), bytes}}, &error);
        } else {
            if (what == "restoreAll" && QMessageBox::question(this, "Bring Back All Originals", QString("Undo your changes to %1 in this addon?").arg(chosen.size() == 1 ? "the one texture" : QString("all %1 textures").arg(chosen.size()))) != QMessageBox::Yes)
                return;
            const Wait wait;
            ok = addon->restore(chosen, &error);
        }
        if (!ok)
            QMessageBox::warning(this, "Minecraft Addon", "The addon could not be changed.\n\n" + error);
        m_addonPanel->refresh(chosen);
        return;
    }
    if (what == "export" && !entries.isEmpty()) {
        const QString path = QFileDialog::getSaveFileName(this, "Save Picture As", QDir(s.value("lastSaveDir").toString()).filePath(entries.first().section('/', -1).section('.', 0, -2) + ".png"), "PNG (*.png)");
        if (!path.isEmpty() && !SafeFile::save(addon->picture(entries.first()), path, "PNG"))
            QMessageBox::warning(this, "Save Picture As", "The picture could not be written.");
        return;
    }
    if (what == "show") {
        QDesktopServices::openUrl(QUrl::fromLocalFile(addon->files().isFolder() ? addon->path() : QFileInfo(addon->path()).absolutePath()));
        return;
    }
    // From here on everything that was painted has to be in the addon.
    for (CanvasView* v : openTabs({}))
        if (v->document()->isModified() && !saveToAddon(v))
            return;
    const QString base = QFileInfo(addon->path()).isDir() ? QFileInfo(addon->path()).fileName() : QFileInfo(addon->path()).completeBaseName();
    if (what == "copy") {
        const QString suffix = !addon->files().isFolder() ? QFileInfo(addon->path()).suffix() : addon->java() ? "zip" : addon->packs().size() > 1 ? "mcaddon" : "mcpack";
        const QString path = QFileDialog::getSaveFileName(this, "Save a Copy of the Addon", QDir(lastDir).filePath(base + " (copy)." + suffix), QString("Minecraft (*.%1)").arg(suffix));
        if (path.isEmpty() || QFileInfo(path) == QFileInfo(addon->path()))
            return;
        const Wait wait;
        QFile from(addon->path());
        const QByteArray bytes = addon->files().isFolder() ? addon->files().zipped() : from.open(QIODevice::ReadOnly) ? from.readAll() : QByteArray();
        const bool ok = !bytes.isEmpty() && writeFile(path, bytes);
        QApplication::setOverrideCursor(Qt::ArrowCursor);
        if (ok)
            statusBar()->showMessage("Saved " + QDir::toNativeSeparators(path), 6000);
        else
            QMessageBox::warning(this, "Save a Copy of the Addon", "The copy could not be written.");
        QApplication::restoreOverrideCursor();
        return;
    }
    if (what == "pack" || (what == "try" && addon->java())) {
        const bool mod = addon->packs()[0].kind == Addon::Pack::JavaMod;
        const QString home = MinecraftHome::java();
        QByteArray bytes;
        QString name = base;
        if (what == "try" && !mod) { // the resource pack itself
            QFile f(addon->path());
            if (QFileInfo(addon->path()).absolutePath() == home + "/resourcepacks") {
                QMessageBox::information(this, "Try in Minecraft", "This resource pack is in Minecraft's folder already. In the game press F3 + T to load it again.");
                return;
            }
            bytes = addon->files().isFolder() ? addon->files().zipped() : f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
        } else {
            name = addon->packs()[0].name + " textures";
            bytes = addon->changesAsPack(name);
            if (bytes.isEmpty()) {
                QMessageBox::information(this, "Resource Pack", "No texture was changed yet.");
                return;
            }
        }
        name.remove(QRegularExpression("[\\\\/:*?\"<>|]"));
        QString path = home + "/resourcepacks/" + name + ".zip";
        if (what == "pack" || home.isEmpty()) {
            path = QFileDialog::getSaveFileName(this, "Save Resource Pack", QDir(home.isEmpty() ? lastDir : home + "/resourcepacks").filePath(name + ".zip"), "Resource Pack (*.zip)");
            if (path.isEmpty())
                return;
        } else {
            QDir().mkpath(home + "/resourcepacks");
            if (QFileInfo::exists(path) && QMessageBox::question(this, "Try in Minecraft", QString("Replace the resource pack \"%1\" in Minecraft's folder?").arg(name)) != QMessageBox::Yes)
                return;
        }
        if (!writeFile(path, bytes))
            QMessageBox::warning(this, "Resource Pack", "The resource pack could not be written to\n" + QDir::toNativeSeparators(path) + "\n\nIf Minecraft is using it, switch it off there first.");
        else if (what == "try")
            QMessageBox::information(this, "Try in Minecraft", QString("The resource pack \"%1\" is in Minecraft's folder now.\n\nIn the game choose it under Options > Resource Packs. When it is switched on already, press F3 + T to load it again.").arg(name));
        else
            statusBar()->showMessage("Saved " + QDir::toNativeSeparators(path), 6000);
        return;
    }
    if (what == "try") {
        QString path = addon->path();
        if (addon->files().isFolder()) {
            const QString data = MinecraftHome::bedrockData();
            if (!data.isEmpty() && (path + "/").startsWith(data + "/", Qt::CaseInsensitive)) {
                QMessageBox::information(this, "Try in Minecraft", "This folder belongs to Minecraft already. Leave the world and open it again to see your textures.");
                return;
            }
        }
        const QString suffix = QFileInfo(path).suffix().toLower();
        if (addon->files().isFolder() || suffix == "zip") {
            // Minecraft wants to see one of its own endings.
            const QString made = QDir::tempPath() + "/PhotoEditorPlus/" + base + (addon->packs().size() > 1 ? ".mcaddon" : ".mcpack");
            QDir().mkpath(QFileInfo(made).absolutePath());
            QFile f(path);
            if (!writeFile(made, addon->files().isFolder() ? addon->files().zipped() : f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray())) {
                QMessageBox::warning(this, "Try in Minecraft", "The addon could not be packed.");
                return;
            }
            path = made;
        }
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path))) {
            QMessageBox::information(this, "Try in Minecraft", "Minecraft did not take the file. Is Minecraft for Windows installed?\n\nThe addon is here:\n" + QDir::toNativeSeparators(path));
            return;
        }
        addon->raiseVersionAgain(); // (the game takes this one now, and next time only a newer one)
        statusBar()->showMessage("Minecraft takes the addon now. Choose the new version in the settings of your world.", 9000);
    }
}

bool MainWindow::openSkin(const QString& path)
{
    const std::shared_ptr<Addon> skin = Addon::skin(path);
    const QString entry = skin->textures().first().entry;
    if (skin->shapesFor(entry).isEmpty()) {
        QMessageBox::warning(this, "Open Player Skin", "This picture is not a player skin. Skins are 64 × 64 pixels, old ones 64 × 32, or the same several times bigger.");
        return false;
    }
    addRecentFile(skin->path());
    return openAddonTexture(skin, entry, 0);
}
