// Sprite animation: what the Sprite Animation panel and Layer > Sprite Animation do (SpriteAnim.h).
#include "MainWindow.h"

#include "Actions.h"
#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "SpriteAnim.h"
#include "panels/SpritePanel.h"

#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QStatusBar>

void MainWindow::createSpriteMenu(QMenu* layer)
{
    QMenu* m = layer->addMenu("Sprite Animation");
    auto add = [&](const QString& text, const QString& what, const QString& tip, const QKeySequence& key = {}) {
        QAction* a = m->addAction(text, this, [this, what] { spriteCommand(what); });
        a->setToolTip(tip);
        if (!key.isEmpty())
            a->setShortcut(key);
        m_docActions << a;
    };
    add("New Animation", "start", "Another animation of the figure, with an empty frame");
    add("Animation from Layers", "layers", "The layers become the frames of an animation");
    m->addSeparator();
    add("New Frame", "new", "An empty frame after this one");
    add("Copy Frame", "copy", "A copy of this frame after it");
    add("Delete Frame", "delete", "Takes this frame away");
    m->addSeparator();
    add("Previous Frame", "previous", "Shows the frame before this one", QKeySequence("Alt+,"));
    add("Next Frame", "next", "Shows the frame after this one", QKeySequence("Alt+."));
    add("Play or Stop", "play", "Plays the animation in the Sprite Animation panel");
}

void MainWindow::spriteCommand(const QString& what)
{
    CanvasView* v = currentView();
    if (what == "panel") {
        showPanel(libraryDock("Sprite Animation"));
        return;
    }
    if (!v)
        return;
    const QString name = what.section(':', 0, 0);
    const int number = what.section(':', 1, 1).toInt();
    if (name == "behind") {
        v->viewport()->update();
        return;
    }
    v->finishTool();
    Document* d = v->document();
    if (name == "split") {
        splitSpriteSheet();
        return;
    }
    if (name == "sheet") {
        spriteSheet();
        return;
    }
    if (name == "start" || name == "layers") {
        if (name == "start")
            Sprites::start(d, Sprites::freeName(d));
        else if (!Sprites::canUseLayers(d))
            statusBar()->showMessage("There are no other layers to make frames from.", 5000);
        else
            Sprites::fromLayers(d, Sprites::freeName(d));
        showPanel(libraryDock("Sprite Animation"));
        m_spritePanel->refresh();
        return;
    }
    const Sprites::Place p = Sprites::current(d);
    if (!p.anim) {
        showPanel(libraryDock("Sprite Animation"));
        statusBar()->showMessage("This picture has no sprite animation yet. The Sprite Animation panel starts one.", 7000);
        return;
    }
    const int count = int(p.anim->children.size());
    // The panel knows which frames are selected, as long as it is the one being looked at.
    const std::vector<int> chosen = m_spritePanel->isVisible() ? m_spritePanel->selectedFrames() : std::vector<int>{p.frame};
    if (name == "anim") {
        const auto all = Sprites::all(d);
        if (number >= 0 && number < int(all.size()))
            Sprites::show(d, all[size_t(number)], 0);
    } else if (name == "frame") {
        Sprites::show(d, p.anim, number);
    } else if (name == "next" || name == "previous") {
        if (count > 0)
            Sprites::show(d, p.anim, (p.frame + (name == "next" ? 1 : count - 1)) % count);
    } else if (name == "play") {
        showPanel(libraryDock("Sprite Animation"));
        m_spritePanel->setPlaying(!m_spritePanel->playing());
    } else if (name == "new") {
        Sprites::newFrame(d);
    } else if (name == "copy") {
        Sprites::copyFrames(d, chosen);
    } else if (name == "delete") {
        Sprites::removeFrames(d, chosen);
    } else if (name == "move") {
        Sprites::moveFrame(d, number, what.section(':', 2, 2).toInt());
    } else if (name == "count") {
        int drawn = 0;
        for (int i = std::max(1, number); i < count; ++i)
            drawn += !Sprites::isEmpty(p.anim->children[size_t(i)].get());
        if (drawn == 0 || ActionManager::get().playing()
            || QMessageBox::question(this, "Number of Frames", QString("%1 with a drawing would go away. Continue?\n\nEdit > Undo brings them back.")
                                                                   .arg(drawn == 1 ? QString("1 frame") : QString("%1 frames").arg(drawn))) == QMessageBox::Yes)
            Sprites::setCount(d, number);
    } else if (name == "speed") {
        Sprites::setSpeed(d, number);
    } else if (name == "way") {
        Sprites::setWay(d, Sprites::Way(number));
    } else if (name == "rename") {
        bool ok = false;
        const QString to = QInputDialog::getText(this, "Rename Animation", "Name:", QLineEdit::Normal, p.anim->name, &ok);
        if (ok)
            Sprites::rename(d, to);
    } else if (name == "duplicate") {
        Sprites::duplicate(d);
    } else if (name == "fromFrames") {
        Sprites::fromFrames(d, chosen);
    } else if (name == "remove") {
        Sprites::remove(d);
    } else if (name == "up" || name == "down") {
        Sprites::move(d, name == "up" ? -1 : 1);
    }
    m_spritePanel->refresh();
}
