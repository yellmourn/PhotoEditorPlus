// Workspaces (Essentials and friends), the collapsed panel icon strip, the Adjustments panel,
// command search (Ctrl+F) and screen modes.
#include "MainWindow.h"

#include "Adjustments.h"
#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "ToolBox.h"
#include "ContextTaskBar.h"
#include "OptionsBar.h"
#include "panels/AdjustmentsPanel.h"

#include <QApplication>
#include <QDockWidget>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QLineEdit>
#include <QListWidget>
#include <QMenuBar>
#include <QScreen>
#include <QStatusBar>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFrame>
#include <QResizeEvent>

namespace {
QImage selectionOrWhite(Document* d)
{
    if (d->hasSelection())
        return d->selection().copy();
    QImage m(d->size(), QImage::Format_Grayscale8);
    m.fill(255);
    return m;
}
} // namespace

// ---------------------------------------------------------------- panel icon strip

// A narrow column of panel icons next to the main panels. Clicking an icon opens that panel
// beside the strip (and closes the other strip panels); clicking it again closes it. The header's
// arrows expand the strip's panels into a docked column, or collapse the main panels to icons.
// Made wider (drag its edge), the strip shows the panel names next to the icons.
class PanelStrip : public QWidget
{
public:
    PanelStrip(MainWindow* win, QWidget* parent)
        : QWidget(parent), m_win(win)
    {
        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
        outer->setSpacing(0);
        auto* header = new QWidget(this);
        header->setObjectName("PanelStripHeader");
        header->setFixedHeight(14);
        auto* hl = new QHBoxLayout(header);
        hl->setContentsMargins(0, 0, 0, 0);
        hl->setSpacing(0);
        m_expand = headerButton(header, "Expand panels");
        m_collapse = headerButton(header, "Collapse the panels to icons");
        hl->addWidget(m_expand);
        hl->addStretch();
        hl->addWidget(m_collapse);
        outer->addWidget(header);
        m_lay = new QVBoxLayout;
        m_lay->setContentsMargins(2, 4, 2, 4);
        m_lay->setSpacing(2);
        m_lay->addStretch();
        outer->addLayout(m_lay, 1);
        setMinimumWidth(34);
        setStates(false, false);
    }
    QToolButton* expandButton() const { return m_expand; }
    QToolButton* collapseButton() const { return m_collapse; }
    void setStates(bool stripExpanded, bool mainCollapsed)
    {
        m_expand->setText(stripExpanded ? QString::fromUtf8("\u00bb") : QString::fromUtf8("\u00ab"));
        m_expand->setToolTip(stripExpanded ? "Collapse these panels to icons" : "Expand these panels");
        m_collapse->setText(mainCollapsed ? QString::fromUtf8("\u00ab") : QString::fromUtf8("\u00bb"));
        m_collapse->setToolTip(mainCollapsed ? "Expand the main panels" : "Collapse the main panels to icons");
        for (auto& it : m_items)
            if (it.main)
                it.button->setVisible(mainCollapsed);
        for (QFrame* line : m_mainLines)
            line->setVisible(mainCollapsed);
    }
    void addSeparator(bool main = false)
    {
        auto* line = new QFrame(this);
        line->setFixedHeight(1);
        line->setStyleSheet("background: #444;");
        m_lay->insertWidget(m_lay->count() - 1, line);
        if (main)
            m_mainLines.push_back(line);
    }
    // main: a panel of the main column, listed only while that column is collapsed to icons.
    void add(QDockWidget* dock, const QString& icon, bool main = false)
    {
        auto* b = new QToolButton(this);
        b->setObjectName("BarIconButton");
        b->setIcon(QIcon(icon));
        b->setIconSize(QSize(18, 18));
        b->setText(dock->windowTitle());
        b->setToolTip(dock->windowTitle());
        b->setCheckable(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        b->setFixedHeight(26);
        b->setStyleSheet("QToolButton { text-align: left; padding-left: 4px; } QToolButton:checked { background: #1d1d1d; border: 1px solid #555; }");
        m_lay->insertWidget(m_lay->count() - 1, b);
        m_items.push_back({dock, b, main});
        if (main)
            b->setVisible(false);
        connect(b, &QToolButton::clicked, this, [this, dock, b] { toggle(dock, b); });
        connect(dock, &QDockWidget::visibilityChanged, b, [dock, b] {
            QSignalBlocker block(b);
            b->setChecked(dock->isVisible() && dock->isFloating());
        });
        updateLabels();
    }
    std::vector<QDockWidget*> stripDocks() const
    {
        std::vector<QDockWidget*> out;
        for (const auto& it : m_items)
            if (!it.main)
                out.push_back(it.dock);
        return out;
    }

protected:
    void resizeEvent(QResizeEvent* e) override
    {
        QWidget::resizeEvent(e);
        updateLabels();
    }

private:
    struct Item {
        QDockWidget* dock;
        QToolButton* button;
        bool main;
    };
    static QToolButton* headerButton(QWidget* parent, const QString& tip)
    {
        auto* b = new QToolButton(parent);
        b->setObjectName("PanelStripArrow");
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setFixedSize(16, 14);
        b->setToolTip(tip);
        return b;
    }
    void updateLabels()
    {
        // Wide enough for words: icon and name, like the familiar editor.
        const bool text = width() >= 96;
        for (auto& it : m_items)
            it.button->setToolButtonStyle(text ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonIconOnly);
    }
    void toggle(QDockWidget* dock, QToolButton* b)
    {
        if (!dock->isFloating() && dock->isVisible()) {
            // Docked with the other panels: just bring it to the front.
            dock->raise();
            b->setChecked(false);
            return;
        }
        if (dock->isVisible()) {
            dock->hide();
            return;
        }
        for (const auto& it : m_items)
            if (it.dock != dock && it.dock->isFloating())
                it.dock->hide();
        dock->setFloating(true);
        QSize size = dock->size();
        if (size.width() < 220 || size.height() < 160)
            size = QSize(260, 340);
        dock->resize(size);
        const QPoint at = b->mapToGlobal(QPoint(-size.width() - 6, 0));
        dock->move(at);
        dock->show();
        dock->raise();
        dock->activateWindow();
    }

    MainWindow* m_win;
    QVBoxLayout* m_lay;
    QToolButton* m_expand;
    QToolButton* m_collapse;
    std::vector<Item> m_items;
    std::vector<QFrame*> m_mainLines;
};

void MainWindow::createWorkspaceDocks(const std::function<QDockWidget*(const QString&, const QString&, QWidget*)>& makeDock)
{
    m_adjustments = new AdjustmentsPanel(this);
    m_adjustmentsDock = makeDock("Adjustments", "AdjustmentsDock", m_adjustments);
    connect(m_adjustments, &AdjustmentsPanel::adjustmentRequested, this, [this](int k) { newAdjustmentLayer(k); });
    connect(m_adjustments, &AdjustmentsPanel::presetRequested, this, &MainWindow::applyAdjustmentPreset);

    m_strip = new PanelStrip(this, this);
    m_stripDock = new QDockWidget("Panels", this);
    m_stripDock->setObjectName("PanelStripDock");
    m_stripDock->setWidget(m_strip);
    m_stripDock->setFeatures(QDockWidget::NoDockWidgetFeatures);
    m_stripDock->setTitleBarWidget(new QWidget(m_stripDock));
    m_stripDock->setMinimumWidth(34);
    m_stripDock->setMaximumWidth(200);
    connect(m_strip->expandButton(), &QToolButton::clicked, this, [this] { setStripExpanded(!m_stripExpanded); });
    connect(m_strip->collapseButton(), &QToolButton::clicked, this, [this] { setMainPanelsCollapsed(!m_mainCollapsed); });
}

void MainWindow::fillPanelStrip()
{
    m_strip->add(m_historyDock, ":/icons/history.svg");
    m_strip->add(m_infoDock, ":/icons/info.svg");
    m_strip->add(m_brushesDock, ":/icons/brush.svg");
    m_strip->add(m_characterDock, ":/icons/char-panel.svg");
    m_strip->add(m_paragraphDock, ":/icons/glyph-para.svg");
    m_strip->add(m_actionsDock, ":/icons/actions.svg");
    m_strip->add(m_compsDock, ":/icons/comps.svg");
    for (const auto& [title, icon] : std::vector<std::pair<QString, QString>>{{"Gradients", "gradients"}, {"Patterns", "patterns"},
                                                                         {"Shapes", "shapes"}, {"Styles", "styles"},
                                                                         {"Glyphs", "glyphs"}, {"Clone Source", "clone-source"},
                                                                         {"Tool Presets", "tool-presets"}, {"Notes", "notes"},
                                                                         {"Measurement Log", "measure"}})
        if (QDockWidget* d = libraryDock(title))
            m_strip->add(d, ":/icons/panel-" + icon + ".svg");
    // The main column's panels, shown here while that column is collapsed to icons.
    m_strip->addSeparator(true);
    m_strip->add(m_colorDock, ":/icons/panel-color.svg", true);
    m_strip->add(m_swatchesDock, ":/icons/panel-swatches.svg", true);
    m_strip->add(m_navigatorDock, ":/icons/panel-navigator.svg", true);
    m_strip->addSeparator(true);
    m_strip->add(m_propertiesDock, ":/icons/properties.svg", true);
    m_strip->add(m_adjustmentsDock, ":/icons/adjustments.svg", true);
    m_strip->addSeparator(true);
    m_strip->add(m_layersDock, ":/icons/panel-layers.svg", true);
    m_strip->add(m_channelsDock, ":/icons/panel-channels.svg", true);
    m_strip->add(m_pathsDock, ":/icons/panel-paths.svg", true);
}

// The strip's own panels (History, Info, Brushes...) as a docked column left of the main panels.
void MainWindow::setStripExpanded(bool expand)
{
    if (expand == m_stripExpanded)
        return;
    if (m_mainCollapsed)
        setMainPanelsCollapsed(false);
    m_stripExpanded = expand;
    const std::vector<QDockWidget*> docks = m_strip->stripDocks();
    if (expand) {
        // Rebuild the layout with a second column between the icon strip and the main panels,
        // in three groups like the familiar editor's.
        resetWorkspace();
        m_stripExpanded = true;
        for (QDockWidget* d : docks) {
            d->setFloating(false);
            removeDockWidget(d);
        }
        QDockWidget* tops[3] = {docks[0], docks[3], docks[5]};
        splitDockWidget(m_stripDock, tops[0], Qt::Horizontal);
        splitDockWidget(tops[0], tops[1], Qt::Vertical);
        splitDockWidget(tops[1], tops[2], Qt::Vertical);
        for (size_t i = 0; i < docks.size(); ++i) {
            QDockWidget* d = docks[i];
            const int group = i < 3 ? 0 : i < 5 ? 1 : 2;
            if (d != tops[group])
                tabifyDockWidget(tops[group], d);
            d->show();
        }
        for (QDockWidget* d : tops)
            d->raise();
        resizeDocks({tops[0]}, {250}, Qt::Horizontal);
        resizeDocks({tops[0], tops[1], tops[2]}, {360, 220, 220}, Qt::Vertical);
    } else {
        for (QDockWidget* d : docks) {
            d->setFloating(true);
            d->hide();
        }
    }
    updateDockTitles();
    m_strip->setStates(m_stripExpanded, m_mainCollapsed);
}

// The main column (Color, Adjustments, Layers...) folded into icons on the strip; expanding puts
// the panels back exactly as they were.
void MainWindow::setMainPanelsCollapsed(bool collapse)
{
    if (collapse == m_mainCollapsed)
        return;
    const QList<QDockWidget*> main = {m_colorDock, m_swatchesDock, m_navigatorDock, m_propertiesDock, m_adjustmentsDock,
                                      m_layersDock, m_channelsDock, m_pathsDock};
    if (collapse) {
        m_beforeCollapse = saveState();
        m_mainCollapsed = true;
        for (QDockWidget* d : main)
            if (!d->isFloating())
                d->hide();
        resizeDocks({m_stripDock}, {118}, Qt::Horizontal);
    } else {
        m_mainCollapsed = false;
        if (!m_beforeCollapse.isEmpty())
            restoreState(m_beforeCollapse);
        for (QDockWidget* d : main)
            if (d->isFloating() && d->isVisible())
                d->hide();
        m_beforeCollapse.clear();
    }
    updateDockTitles();
    m_strip->setStates(m_stripExpanded, m_mainCollapsed);
}

void MainWindow::resetWorkspace()
{
    m_stripExpanded = false;
    m_mainCollapsed = false;
    m_beforeCollapse.clear();
    if (m_strip)
        m_strip->setStates(false, false);
    const QList<QDockWidget*> docks = allDocks();
    for (QDockWidget* d : docks) {
        removeDockWidget(d);
        d->setFloating(false);
    }
    removeDockWidget(m_stripDock);
    // Essentials: an icon strip, then one column of three panel groups:
    // Color / Swatches / Navigator, Adjustments / Properties, Layers / Channels / Paths.
    addDockWidget(Qt::RightDockWidgetArea, m_stripDock);
    splitDockWidget(m_stripDock, m_colorDock, Qt::Horizontal);
    splitDockWidget(m_colorDock, m_adjustmentsDock, Qt::Vertical);
    splitDockWidget(m_adjustmentsDock, m_layersDock, Qt::Vertical);
    tabifyDockWidget(m_colorDock, m_swatchesDock);
    tabifyDockWidget(m_swatchesDock, m_navigatorDock);
    tabifyDockWidget(m_adjustmentsDock, m_propertiesDock);
    tabifyDockWidget(m_layersDock, m_channelsDock);
    tabifyDockWidget(m_channelsDock, m_pathsDock);
    for (QDockWidget* d : {m_colorDock, m_swatchesDock, m_navigatorDock, m_adjustmentsDock, m_propertiesDock,
                           m_layersDock, m_channelsDock, m_pathsDock})
        d->show();
    m_stripDock->show();
    // Panels on the icon strip float next to it when opened.
    const QPoint origin = geometry().topLeft();
    for (QDockWidget* d : {m_historyDock, m_infoDock, m_brushesDock, m_characterDock, m_paragraphDock, m_actionsDock,
                           m_compsDock}) {
        addDockWidget(Qt::RightDockWidgetArea, d);
        d->setFloating(true);
        d->resize(d == m_paragraphDock ? QSize(300, 220) : QSize(280, 340));
        d->move(origin + QPoint(width() - 640, 120));
        d->hide();
    }
    // Library panels (Gradients, Patterns, Styles, Notes...) open floating from the Window menu.
    int k = 0;
    for (QDockWidget* d : m_libraryDocks) {
        addDockWidget(Qt::RightDockWidgetArea, d);
        d->setFloating(true);
        d->resize(d->objectName() == "MeasurementLogDock" ? QSize(620, 240) : QSize(280, 320));
        d->move(origin + QPoint(width() - 700 + (k % 4) * 24, 140 + (k % 4) * 24));
        d->hide();
        ++k;
    }
    addDockWidget(Qt::BottomDockWidgetArea, m_timelineDock);
    m_timelineDock->hide(); // Window > Timeline
    // Brush Settings opens as a floating panel (F5 or the button next to the brush picker).
    addDockWidget(Qt::RightDockWidgetArea, m_brushSettingsDock);
    m_brushSettingsDock->setFloating(true);
    m_brushSettingsDock->resize(460, 400);
    m_brushSettingsDock->move(origin + QPoint(260, 120));
    m_brushSettingsDock->hide();
    m_colorDock->raise();
    m_adjustmentsDock->raise();
    m_layersDock->raise();
    resizeDocks({m_colorDock}, {290}, Qt::Horizontal);
    resizeDocks({m_colorDock, m_adjustmentsDock, m_layersDock}, {220, 360, 300}, Qt::Vertical);
    updateDockTitles();
    m_toolBox->show();
    m_optionsBar->show();
}

void MainWindow::applyWorkspace(int which)
{
    resetWorkspace();
    auto dockInto = [this](QDockWidget* group, QDockWidget* d) {
        d->setFloating(false);
        tabifyDockWidget(group, d);
        d->show();
        d->raise();
    };
    switch (which) {
    case 1: // Painting: brushes up front, Brush Settings open
        dockInto(m_colorDock, m_brushesDock);
        m_brushSettingsDock->show();
        m_swatchesDock->raise();
        break;
    case 2: // Photography: navigator, history and info at hand
        m_navigatorDock->raise();
        dockInto(m_adjustmentsDock, m_historyDock);
        dockInto(m_adjustmentsDock, m_infoDock);
        m_propertiesDock->raise();
        break;
    case 3: // Motion: the timeline
        m_timelineDock->show();
        m_timelineDock->raise();
        break;
    default:
        break;
    }
    updateDockTitles();
}

// ---------------------------------------------------------------- adjustment presets

void MainWindow::applyAdjustmentPreset(int index)
{
    CanvasView* v = currentView();
    const auto& list = AdjustmentsPanel::presets();
    if (!v || index < 0 || index >= int(list.size()))
        return;
    v->finishTool();
    Document* d = v->document();
    const AdjustmentsPanel::Preset& p = list[size_t(index)];
    LayerPtr group = Layer::createGroup(d->nextLayerName(p.name));
    group->mask.image = selectionOrWhite(d);
    for (const AdjustmentData& a : p.layers) {
        auto l = std::make_shared<Layer>();
        l->name = Adjustments::name(a.kind);
        l->adjustment = std::make_shared<AdjustmentData>(a);
        group->addChild(l);
    }
    Layer* g = d->insertLayer(group);
    d->setActiveLayer(g);
    d->commit("Adjustment Preset: " + p.name);
}

// ---------------------------------------------------------------- command search (Ctrl+F)

namespace {

struct Command {
    QString path;   // "Filter > Blur > Gaussian Blur…"
    QString name;
    QString shortcut;
    QAction* action = nullptr;
};

void collect(QMenu* menu, const QString& prefix, std::vector<Command>& out)
{
    for (QAction* a : menu->actions()) {
        if (a->isSeparator())
            continue;
        const QString text = QString(a->text()).remove('&');
        if (a->menu()) {
            collect(a->menu(), prefix + text + " › ", out);
            continue;
        }
        if (text.isEmpty())
            continue;
        out.push_back({prefix + text, text, a->shortcut().toString(QKeySequence::NativeText), a});
    }
}

class SearchPopup : public QWidget
{
public:
    SearchPopup(QMenuBar* bar, const std::function<void(QAction*)>& run, QWidget* parent)
        : QWidget(parent, Qt::Popup), m_run(run)
    {
        setAttribute(Qt::WA_DeleteOnClose);
        for (QAction* a : bar->actions())
            if (a->menu())
                collect(a->menu(), QString(a->text()).remove('&') + " › ", m_all);
        setStyleSheet("SearchPopup, QWidget#SearchBox { background: #2b2b2b; border: 1px solid #555; }");
        setObjectName("SearchBox");
        auto* lay = new QVBoxLayout(this);
        lay->setContentsMargins(10, 10, 10, 10);
        lay->setSpacing(6);
        auto* title = new QLabel("Search", this);
        title->setStyleSheet("font-weight: bold; color: #e8e8e8;");
        m_edit = new QLineEdit(this);
        m_edit->setPlaceholderText("Search commands, filters, adjustments, panels…");
        m_edit->setClearButtonEnabled(true);
        m_list = new QListWidget(this);
        m_list->setStyleSheet("QListWidget { background: #262626; border: none; }"
                              "QListWidget::item { padding: 4px 6px; }"
                              "QListWidget::item:selected { background: #2d7de0; color: white; }");
        lay->addWidget(title);
        lay->addWidget(m_edit);
        lay->addWidget(m_list, 1);
        resize(520, 420);
        connect(m_edit, &QLineEdit::textChanged, this, [this] { refill(); });
        connect(m_list, &QListWidget::itemActivated, this, [this](QListWidgetItem*) { runCurrent(); });
        m_edit->installEventFilter(this);
        refill();
    }
    void popup(const QPoint& topRight)
    {
        move(topRight - QPoint(width(), 0));
        show();
        m_edit->setFocus();
    }

protected:
    bool eventFilter(QObject* o, QEvent* e) override
    {
        if (o == m_edit && e->type() == QEvent::KeyPress) {
            auto* k = static_cast<QKeyEvent*>(e);
            if (k->key() == Qt::Key_Down || k->key() == Qt::Key_Up) {
                const int n = m_list->count();
                if (n) {
                    const int step = k->key() == Qt::Key_Down ? 1 : -1;
                    m_list->setCurrentRow((m_list->currentRow() + step + n) % n);
                }
                return true;
            }
            if (k->key() == Qt::Key_Return || k->key() == Qt::Key_Enter) {
                runCurrent();
                return true;
            }
        }
        return QWidget::eventFilter(o, e);
    }

private:
    void refill()
    {
        m_list->clear();
        const QStringList words = m_edit->text().simplified().split(' ', Qt::SkipEmptyParts);
        std::vector<std::pair<int, const Command*>> hits;
        for (const Command& c : m_all) {
            int score = 0;
            bool all = true;
            for (const QString& w : words) {
                if (c.name.startsWith(w, Qt::CaseInsensitive))
                    score += 3;
                else if (c.name.contains(w, Qt::CaseInsensitive))
                    score += 2;
                else if (c.path.contains(w, Qt::CaseInsensitive))
                    score += 1;
                else
                    all = false;
            }
            if (all)
                hits.push_back({score, &c});
        }
        std::stable_sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (size_t i = 0; i < hits.size() && i < 200; ++i) {
            const Command* c = hits[i].second;
            QString text = c->path;
            if (!c->shortcut.isEmpty())
                text += "     " + c->shortcut;
            auto* it = new QListWidgetItem(c->action->icon(), text, m_list);
            it->setData(Qt::UserRole, QVariant::fromValue(static_cast<void*>(c->action)));
            if (!c->action->isEnabled())
                it->setForeground(QColor(120, 120, 120));
        }
        if (m_list->count())
            m_list->setCurrentRow(0);
    }
    void runCurrent()
    {
        QListWidgetItem* it = m_list->currentItem();
        if (!it)
            return;
        auto* a = static_cast<QAction*>(it->data(Qt::UserRole).value<void*>());
        if (!a || !a->isEnabled())
            return;
        close();
        QTimer::singleShot(0, a, [a, run = m_run] { run(a); });
    }

    std::function<void(QAction*)> m_run;
    std::vector<Command> m_all;
    QLineEdit* m_edit;
    QListWidget* m_list;
};

} // namespace

void MainWindow::showCommandSearch()
{
    auto* p = new SearchPopup(menuBar(), [](QAction* a) { a->trigger(); }, this);
    const QPoint topRight = m_optionsBar->mapToGlobal(QPoint(m_optionsBar->width() - 8, m_optionsBar->height()));
    p->popup(topRight);
}

// ---------------------------------------------------------------- screen modes (F)

void MainWindow::setScreenMode(int mode)
{
    m_screenMode = ((mode % 3) + 3) % 3;
    switch (m_screenMode) {
    case 0:
        menuBar()->show();
        if (isFullScreen())
            showNormal();
        break;
    case 1: // full screen with menu bar
        menuBar()->show();
        showFullScreen();
        break;
    case 2: // full screen: the image only (Tab, F or Esc brings the panels back)
        showFullScreen();
        menuBar()->hide();
        statusBar()->showMessage("Full Screen Mode: press F to switch back", 4000);
        break;
    }
}

// ---------------------------------------------------------------- Contextual Task Bar

void MainWindow::attachTaskBar(CanvasView* view)
{
    auto run = [this, view](const QString& cmd) {
        if (view != currentView())
            return;
        Document* d = view->document();
        if (cmd == "select/expand") modifySelection(2);
        else if (cmd == "select/contract") modifySelection(3);
        else if (cmd == "select/feather") modifySelection(4);
        else if (cmd == "select/smooth") modifySelection(1);
        else if (cmd == "select/border") modifySelection(0);
        else if (cmd == "select/mask") selectAndMask();
        else if (cmd == "select/invert") d->invertSelection();
        else if (cmd == "select/none") d->deselect();
        else if (cmd == "select/all") d->selectAll();
        else if (cmd == "select/colorrange") colorRange();
        else if (cmd == "layer/mask") addLayerMask(d->hasSelection() ? 2 : 0);
        else if (cmd == "edit/fill") editFill();
        else if (cmd == "edit/cafill") contentAwareFillDialog();
        else if (cmd == "edit/transform") startTransform(0, false);
        view->setFocus();
    };
    auto adjustments = [this](QMenu* m) {
        for (int k = 0; k < int(AdjKind::Count); ++k)
            if (Adjustments::canBeLayer(AdjKind(k)))
                m->addAction(Adjustments::name(AdjKind(k)) + "…", this, [this, k] { newAdjustmentLayer(k); });
    };
    new ContextTaskBar(view, run, adjustments);
}
