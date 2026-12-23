// Workspace styles (UiStyle.h): menus, panel layout, shortcuts and the extras each style brings
// (GIMP Tools / Colors menus, Krita pop-up palette, Affinity persona bar, Paint.NET command bar).
#include "MainWindow.h"
#include "looks/Icons.h"

#include "ColorSwatches.h"
#include "OptionsBar.h"
#include "PanelArea.h"
#include "PopupPalette.h"
#include "Preferences.h"
#include "Shortcuts.h"
#include "ToolBox.h"
#include "Tools.h"
#include "UiStyle.h"
#include "panels/BrushPanels.h"

#include <QAction>
#include <QActionGroup>
#include <QJsonDocument>
#include <QMenu>
#include <QMenuBar>
#include <QSettings>
#include <QToolBar>
#include <QToolButton>

namespace {
QAction* command(const QString& id) { return Shortcuts::findCommand(id); }
} // namespace

// Swap / default colours, command search and screen modes were plain shortcuts; as actions they
// can take each style's keys and show up in Edit > Keyboard Shortcuts.
void MainWindow::createStyleActions(ColorSwatches* sw)
{
    auto make = [this](const QString& id, const QString& text, const QString& key) {
        auto* a = new QAction(text, this);
        a->setShortcut(QKeySequence(key));
        a->setShortcutContext(Qt::WindowShortcut);
        addAction(a);
        Shortcuts::registerExtra(id, a);
        return a;
    };
    connect(make("Keys/Swap Colors", "Swap Colors", "X"), &QAction::triggered, sw, &ColorSwatches::swap);
    connect(make("Keys/Default Colors", "Default Colors", "D"), &QAction::triggered, sw, &ColorSwatches::reset);
    connect(make("Keys/Command Search", "Command Search", "Ctrl+F"), &QAction::triggered, this, &MainWindow::showCommandSearch);
    connect(make("Keys/Screen Mode", "Next Screen Mode", "F"), &QAction::triggered, this, [this] { setScreenMode(m_screenMode + 1); });
}

void MainWindow::applyUiStyle(int style, bool relayout)
{
    style = std::clamp(style, 0, UiStyle::kCount - 1);
    m_appliedStyle = style;
    Shortcuts::setStyle(style);
    m_toolBox->rebuildShortcuts();
    arrangeMenus(style);
    buildStyleBar(style);
    if (relayout) {
        m_toolBox->setTwoColumns(UiStyle::twoColumnTools(style));
        QSettings().setValue("workspace/current", "Essentials");
        resetWorkspace();
        if (style != UiStyle::Standard) {
            m_panelArea->setLayoutJson(UiStyle::panelLayout(style, geometry()));
        }
    }
    QSettings().setValue("ui/appliedStyle", style);
}

void MainWindow::arrangeMenus(int style)
{
    QMenuBar* bar = menuBar();
    if (m_stdMenus.isEmpty()) {
        for (QAction* a : bar->actions())
            if (a->menu())
                m_stdMenus.push_back({a->menu(), a->menu()->title()});
        for (const auto& [m, title] : m_stdMenus)
            if (Shortcuts::cleanText(title) == "Image") {
                m_imageMenu = m;
                for (QAction* a : m->actions())
                    if (a->menu() && Shortcuts::cleanText(a->text()) == "Adjustments")
                        m_adjMenuAction = a;
            }
    }
    // Back to the Standard arrangement first.
    for (QAction* a : bar->actions())
        bar->removeAction(a);
    for (const auto& [m, inserted] : m_styleInserted)
        m->removeAction(inserted);
    m_styleInserted.clear();
    qDeleteAll(m_styleMenus);
    m_styleMenus.clear();
    QMenu* adj = m_adjMenuAction ? m_adjMenuAction->menu() : nullptr;
    if (m_imageMenu && m_adjMenuAction && !m_imageMenu->actions().contains(m_adjMenuAction)) {
        // Put Adjustments back where it was (after Mode).
        QAction* before = nullptr;
        const auto acts = m_imageMenu->actions();
        for (int i = 0; i < acts.size(); ++i)
            if (acts[i]->menu() && Shortcuts::cleanText(acts[i]->text()) == "Mode" && i + 1 < acts.size())
                before = acts[i + 1];
        m_imageMenu->insertAction(before, m_adjMenuAction);
    }
    if (adj)
        adj->setTitle("&Adjustments");
    QHash<QString, QMenu*> menus;
    for (const auto& [m, title] : m_stdMenus) {
        m->setTitle(title);
        menus.insert(Shortcuts::cleanText(title), m);
    }
    auto top = [bar](QMenu* m, const QString& title = QString()) {
        if (!m)
            return;
        if (!title.isEmpty())
            m->setTitle(title);
        bar->addMenu(m);
    };
    auto nest = [this](QMenu* into, QMenu* m, const QString& title) {
        if (!into || !m)
            return;
        into->addSeparator();
        m->setTitle(title);
        QAction* a = into->addMenu(m);
        m_styleInserted.push_back({into, a});
    };
    auto takeAdjustments = [this, adj]() -> QMenu* {
        if (m_imageMenu && m_adjMenuAction)
            m_imageMenu->removeAction(m_adjMenuAction);
        return adj;
    };
    // A Tools menu listing every tool with its key (GIMP, Krita).
    auto toolsMenu = [this] {
        auto* m = new QMenu("&Tools", this);
        m_styleMenus << m;
        const auto& groups = toolGroups();
        for (int g = 0; g < int(groups.size()); ++g) {
            if (g > 0 && groups[g].separatorBefore)
                m->addSeparator();
            for (int i = 0; i < int(groups[g].items.size()); ++i) {
                const ToolVariant& v = groups[g].items[i];
                if (!v.implemented)
                    continue;
                QString text = v.name;
                text.replace(" Tool", "");
                const QString key = Shortcuts::toolKey(v);
                if (!key.isEmpty())
                    text += "\t" + QKeySequence(key).toString(QKeySequence::NativeText);
                QAction* a = m->addAction(Icons::get(v.iconPath), text, this, [this, g, i] { m_toolBox->selectEntry(g, i); });
                a->setIconVisibleInMenu(true);
            }
        }
        return m;
    };
    const QStringList standardOrder = {"File", "Edit", "Image", "Layer", "Type", "Select", "Filter", "View", "Window", "Help"};
    switch (style) {
    case UiStyle::Gimp: {
        top(menus.value("File"));
        top(menus.value("Edit"));
        top(menus.value("Select"));
        top(menus.value("View"));
        top(menus.value("Image"));
        top(menus.value("Layer"));
        nest(menus.value("Layer"), menus.value("Type"), "Te&xt");
        top(takeAdjustments(), "&Colors");
        top(toolsMenu());
        top(menus.value("Filter"), "Filte&rs");
        top(menus.value("Window"), "&Windows");
        top(menus.value("Help"));
        break;
    }
    case UiStyle::Krita: {
        top(menus.value("File"));
        top(menus.value("Edit"));
        top(menus.value("View"));
        top(menus.value("Image"));
        top(menus.value("Layer"));
        nest(menus.value("Layer"), menus.value("Type"), "Te&xt");
        top(menus.value("Select"));
        top(menus.value("Filter"));
        top(toolsMenu());
        auto* settings = new QMenu("Setti&ngs", this);
        m_styleMenus << settings;
        for (const QString& id : {QString("Edit/Keyboard Shortcuts"), QString("Edit/Color Settings")})
            if (QAction* a = command(id))
                settings->addAction(a);
        if (QAction* prefs = command("Edit/Preferences/General"))
            settings->addAction("Configure PhotoEditorPlus…", prefs, &QAction::trigger);
        top(settings);
        top(menus.value("Window"));
        top(menus.value("Help"));
        break;
    }
    case UiStyle::Affinity:
        top(menus.value("File"));
        top(menus.value("Edit"));
        top(menus.value("Type"), "&Text");
        top(menus.value("Image"), "&Document");
        top(menus.value("Layer"));
        top(menus.value("Select"));
        top(menus.value("Filter"), "Filte&rs");
        top(menus.value("View"));
        top(menus.value("Window"));
        top(menus.value("Help"));
        break;
    case UiStyle::PaintNet:
        top(menus.value("File"));
        top(menus.value("Edit"));
        nest(menus.value("Edit"), menus.value("Select"), "&Selection");
        top(menus.value("View"));
        top(menus.value("Image"));
        top(menus.value("Layer"), "&Layers");
        nest(menus.value("Layer"), menus.value("Type"), "Te&xt");
        top(takeAdjustments(), "&Adjustments");
        top(menus.value("Filter"), "Effe&cts");
        top(menus.value("Window"));
        top(menus.value("Help"));
        break;
    default:
        for (const auto& [m, title] : m_stdMenus)
            top(m);
        break;
    }
    Q_UNUSED(standardOrder);
}

void MainWindow::buildStyleBar(int style)
{
    if (!m_styleBar) {
        m_styleBar = new QToolBar("Style Bar", this);
        m_styleBar->setObjectName("StyleBar");
        m_styleBar->setMovable(false);
        m_styleBar->setIconSize(QSize(18, 18));
        insertToolBar(m_optionsBar, m_styleBar);
        insertToolBarBreak(m_optionsBar);
    }
    m_styleBar->clear();
    auto run = [](const QString& id) {
        if (QAction* a = Shortcuts::findCommand(id))
            if (a->isEnabled())
                a->trigger();
    };
    if (style == UiStyle::PaintNet) {
        struct B { const char* icon; const char* tip; const char* id; };
        const B buttons[] = {{"cmd-new", "New", "File/New"}, {"folder", "Open", "File/Open"}, {"cmd-save", "Save", "File/Save"},
                             {"cmd-print", "Print", "File/Print"}, {nullptr, nullptr, nullptr},
                             {"cmd-cut", "Cut", "Edit/Cut"}, {"duplicate", "Copy", "Edit/Copy"}, {"cmd-paste", "Paste", "Edit/Paste"},
                             {nullptr, nullptr, nullptr}, {"crop", "Crop to Selection", "Image/Crop"},
                             {"cmd-deselect", "Deselect", "Select/Deselect"}, {nullptr, nullptr, nullptr},
                             {"cmd-undo", "Undo", "Edit/Undo"}, {"cmd-redo", "Redo", "Edit/Redo"}};
        for (const B& b : buttons) {
            if (!b.icon) {
                m_styleBar->addSeparator();
                continue;
            }
            QAction* src = command(b.id);
            QString tip = b.tip;
            if (src && !src->shortcut().isEmpty())
                tip += " (" + src->shortcut().toString(QKeySequence::NativeText) + ")";
            const QString id = b.id;
            QAction* a = m_styleBar->addAction(Icons::get(QString(":/icons/%1.svg").arg(b.icon)), tip, this, [run, id] { run(id); });
            a->setToolTip(tip);
        }
        m_styleBar->show();
    } else if (style == UiStyle::Affinity) {
        // The persona bar: each persona opens the matching window of this app.
        struct P { const char* name; const char* tip; const char* id; };
        const P personas[] = {{"Photo", "Edit the photo (the normal window)", nullptr},
                              {"Liquify", "Push and pull pixels (Liquify)", "Filter/Liquify"},
                              {"Develop", "Develop the photo (Camera Raw)", "Filter/Camera Raw Filter"},
                              {"Tone Mapping", "Tone map the image (HDR Toning)", "Image/Adjustments/HDR Toning"},
                              {"Export", "Export the image (Export As)", "File/Export/Export As"}};
        auto* group = new QActionGroup(m_styleBar);
        QAction* photo = nullptr;
        for (const P& p : personas) {
            const QString id = p.id ? QString(p.id) : QString();
            QAction* a = m_styleBar->addAction(p.name);
            a->setToolTip(p.tip);
            a->setCheckable(true);
            group->addAction(a);
            if (!photo)
                photo = a;
            connect(a, &QAction::triggered, this, [run, id, photo] {
                if (!id.isEmpty())
                    run(id);
                photo->setChecked(true); // the windows return to the Photo persona when they close
            });
        }
        photo->setChecked(true);
        m_styleBar->show();
    } else {
        m_styleBar->hide();
    }
}

void MainWindow::fillStyleMenu(QMenu* m)
{
    auto* group = new QActionGroup(m);
    for (int s = 0; s < UiStyle::kCount; ++s) {
        QAction* a = m->addAction(UiStyle::name(s), this, [s] {
            Prefs p = Preferences::get();
            p.uiStyle = s;
            Preferences::instance()->set(p); // MainWindow follows Preferences::changed
        });
        a->setCheckable(true);
        a->setChecked(s == m_appliedStyle);
        a->setToolTip(UiStyle::description(s));
        group->addAction(a);
    }
    m->setToolTipsVisible(true);
}

void MainWindow::showPopupPalette(const QPoint& global)
{
    ColorSwatches* sw = m_toolBox->swatches();
    auto* pal = new PopupPalette(sw->foreground(), this);
    connect(pal, &PopupPalette::colorChanged, sw, &ColorSwatches::setForeground);
    connect(pal, &PopupPalette::presetChosen, this, [this](int index) {
        const ToolId t = m_toolBox->currentTool();
        if (t != ToolId::Brush && t != ToolId::Pencil && t != ToolId::Eraser && t != ToolId::MixerBrush)
            m_toolBox->selectTool(ToolId::Brush);
        m_brushes->apply(index);
    });
    pal->popup(global);
}
