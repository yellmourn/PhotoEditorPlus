// Workspaces (Essentials and friends), the panel columns (PanelArea), the Adjustments panel,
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
#include "PanelArea.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <map>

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

// ---------------------------------------------------------------- panel columns

void MainWindow::createWorkspaceDocks(const std::function<QDockWidget*(const QString&, const QString&, QWidget*)>& makeDock)
{
    m_adjustments = new AdjustmentsPanel(this);
    m_adjustmentsDock = makeDock("Adjustments", "AdjustmentsDock", m_adjustments);
    connect(m_adjustments, &AdjustmentsPanel::adjustmentRequested, this, [this](int k) { newAdjustmentLayer(k); });
    connect(m_adjustments, &AdjustmentsPanel::presetRequested, this, &MainWindow::applyAdjustmentPreset);

    m_panelArea = new PanelArea(this);
    m_panelAreaDock = new QDockWidget("Panels", this);
    m_panelAreaDock->setObjectName("PanelAreaDock");
    m_panelAreaDock->setWidget(m_panelArea);
    m_panelAreaDock->setFeatures(QDockWidget::NoDockWidgetFeatures);
    m_panelAreaDock->setTitleBarWidget(new QWidget(m_panelAreaDock));
    connect(m_panelArea, &PanelArea::layoutChanged, this, [this] {
        if (!m_applyingLayout)
            QSettings().setValue("panels/layout", QJsonDocument(m_panelArea->layoutJson()).toJson(QJsonDocument::Compact));
    });
}

// Every panel (except the Timeline, which stays a bottom dock) moves into the panel columns.
// The QDockWidgets stay as hidden handles: their title names the panel.
void MainWindow::registerPanels()
{
    const std::vector<std::pair<QDockWidget*, QString>> icons = {
        {m_colorDock, "panel-color"}, {m_swatchesDock, "panel-swatches"}, {m_navigatorDock, "panel-navigator"},
        {m_infoDock, "info"}, {m_historyDock, "history"}, {m_brushesDock, "brush"},
        {m_brushSettingsDock, "panel-brush-settings"}, {m_layersDock, "panel-layers"}, {m_characterDock, "char-panel"},
        {m_paragraphDock, "glyph-para"}, {m_propertiesDock, "properties"}, {m_compsDock, "comps"},
        {m_pathsDock, "panel-paths"}, {m_channelsDock, "panel-channels"}, {m_actionsDock, "actions"},
        {m_adjustmentsDock, "adjustments"}};
    const std::map<QString, QString> library = {
        {"Gradients", "gradients"}, {"Patterns", "patterns"}, {"Shapes", "shapes"}, {"Styles", "styles"},
        {"Glyphs", "glyphs"}, {"Character Styles", "char-styles"}, {"Paragraph Styles", "para-styles"},
        {"Tool Presets", "tool-presets"}, {"Clone Source", "clone-source"}, {"Notes", "notes"},
        {"Measurement Log", "measure"}};
    auto add = [this](QDockWidget* d, const QString& icon) {
        QWidget* w = d->widget();
        if (!w)
            return;
        QSize size(280, 340);
        if (d == m_brushSettingsDock)
            size = QSize(460, 420);
        else if (d->objectName() == "MeasurementLogDock")
            size = QSize(620, 240);
        else if (d == m_paragraphDock)
            size = QSize(300, 240);
        d->setWidget(nullptr);
        m_panelArea->addPanel(d->windowTitle(), QIcon(":/icons/" + icon + ".svg"), w, size);
        d->hide();
    };
    for (const auto& [d, icon] : icons)
        add(d, icon);
    for (QDockWidget* d : m_libraryDocks) {
        auto it = library.find(d->windowTitle());
        add(d, it == library.end() ? QString("properties") : "panel-" + it->second);
    }
}

void MainWindow::showPanel(QDockWidget* d)
{
    if (!d)
        return;
    if (d == m_timelineDock) {
        d->show();
        d->raise();
        return;
    }
    if (m_panelArea)
        m_panelArea->showPanel(d->windowTitle());
}

bool MainWindow::isPanelShown(QDockWidget* d) const
{
    if (!d)
        return false;
    if (d == m_timelineDock)
        return d->isVisible();
    return m_panelArea && m_panelArea->isPanelOpen(d->windowTitle());
}

void MainWindow::hidePanel(QDockWidget* d)
{
    if (!d)
        return;
    if (d == m_timelineDock)
        d->hide();
    else if (m_panelArea)
        m_panelArea->closePanel(d->windowTitle());
}

namespace {

QJsonObject groupJ(const QStringList& panels, int height, int current = 0)
{
    QJsonObject o;
    o["panels"] = QJsonArray::fromStringList(panels);
    o["current"] = current;
    o["height"] = height;
    return o;
}

QJsonObject columnJ(bool iconic, const QJsonArray& groups, int width = 290, int iconWidth = 36)
{
    QJsonObject o;
    o["iconic"] = iconic;
    o["width"] = width;
    o["iconWidth"] = iconWidth;
    o["groups"] = groups;
    return o;
}

// The built-in workspaces, laid out like the 2023 editor's: a folded column of icons, then an open column.
QJsonObject workspaceLayout(int which)
{
    QJsonArray icons, main;
    switch (which) {
    case 1: // Painting
        icons = {groupJ({"Brush Settings", "Brushes", "Clone Source"}, 0), groupJ({"History", "Info"}, 0),
                 groupJ({"Character", "Paragraph", "Glyphs"}, 0), groupJ({"Tool Presets", "Actions"}, 0)};
        main = {groupJ({"Color", "Swatches", "Gradients", "Patterns"}, 260),
                groupJ({"Properties", "Adjustments"}, 260),
                groupJ({"Layers", "Channels", "Paths"}, 360)};
        break;
    case 2: // Photography
        icons = {groupJ({"Brushes", "Brush Settings"}, 0), groupJ({"Character", "Paragraph", "Glyphs"}, 0),
                 groupJ({"Actions", "Layer Comps"}, 0)};
        main = {groupJ({"Navigator", "Info", "History"}, 220),
                groupJ({"Adjustments", "Properties"}, 300),
                groupJ({"Layers", "Channels", "Paths"}, 360)};
        break;
    case 3: // Motion
        icons = {groupJ({"History", "Info", "Navigator"}, 0), groupJ({"Brush Settings", "Brushes"}, 0),
                 groupJ({"Character", "Paragraph", "Glyphs"}, 0)};
        main = {groupJ({"Color", "Swatches"}, 220), groupJ({"Properties", "Adjustments"}, 280),
                groupJ({"Layers", "Channels", "Paths"}, 360)};
        break;
    default: // Essentials
        icons = {groupJ({"History", "Info", "Navigator"}, 0), groupJ({"Brush Settings", "Brushes"}, 0),
                 groupJ({"Character", "Paragraph", "Glyphs"}, 0), groupJ({"Actions", "Layer Comps"}, 0)};
        main = {groupJ({"Color", "Swatches", "Gradients", "Patterns"}, 300),
                groupJ({"Properties", "Adjustments"}, 170, 1),
                groupJ({"Layers", "Channels", "Paths"}, 290)};
        break;
    }
    QJsonObject o;
    o["columns"] = QJsonArray{columnJ(true, icons), columnJ(false, main)};
    o["floaters"] = QJsonArray();
    return o;
}

} // namespace

void MainWindow::resetWorkspace()
{
    for (QDockWidget* d : {m_panelAreaDock, m_timelineDock}) {
        removeDockWidget(d);
        d->setFloating(false);
    }
    addDockWidget(Qt::RightDockWidgetArea, m_panelAreaDock);
    m_panelAreaDock->show();
    addDockWidget(Qt::BottomDockWidgetArea, m_timelineDock);
    m_timelineDock->hide(); // Window > Timeline
    // While the window is being built this is only the starting point: the saved layout comes next.
    m_applyingLayout = !isVisible();
    m_panelArea->setLayoutJson(workspaceLayout(0));
    m_applyingLayout = false;
    m_toolBox->show();
    m_optionsBar->show();
}

void MainWindow::applyWorkspace(int which)
{
    resetWorkspace();
    m_panelArea->setLayoutJson(workspaceLayout(which));
    if (which == 3) {
        m_timelineDock->show();
        m_timelineDock->raise();
    }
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
