// Workspaces (Essentials and friends), the panel columns (PanelArea), the Adjustments panel,
// command search (Ctrl+F) and screen modes.
#include "ai/AiEdit.h"
#include "looks/Icons.h"
#include "MainWindow.h"

#include "Adjustments.h"
#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "ToolBox.h"
#include "ContextTaskBar.h"
#include "tools/CropTool.h"
#include "tools/FillTools.h"
#include "OptionsBar.h"
#include "panels/AdjustmentsPanel.h"
#include "PanelArea.h"
#include "DocArea.h"
#include "Shortcuts.h"
#include "UiStyle.h"
#include "looks/Look.h"
#include "looks/TopBar.h"
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QCheckBox>
#include <QInputDialog>
#include <QMessageBox>
#include <QComboBox>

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
    // The other end of the window: only some workspace styles have panels there.
    m_leftDock = new QDockWidget("Panels on the Left", this);
    m_leftDock->setObjectName("LeftPanelAreaDock");
    m_leftDock->setWidget(m_panelArea->leftHost());
    m_leftDock->setFeatures(QDockWidget::NoDockWidgetFeatures);
    m_leftDock->setTitleBarWidget(new QWidget(m_leftDock));
    connect(m_panelArea, &PanelArea::layoutChanged, this, [this] {
        m_leftDock->setVisible(m_panelArea->hasLeft() && !m_homeHiding);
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
        {"Measurement Log", "measure"}, {"Histogram", "histogram"}, {"Color Wheel", "wheel"}, {"Pages", "pages"},
        {"Pixel Art", "pixel-art"}, {"Sprite Animation", "sprite"}, {"Minecraft Addon", "addon"},
        {"Materials", "materials"}};
    auto add = [this](QDockWidget* d, const QString& icon) {
        QWidget* w = d->widget();
        if (!w)
            return;
        QSize size(280, 340);
        if (d == m_brushSettingsDock)
            size = QSize(430, 520);
        else if (d == m_brushesDock)
            size = QSize(300, 520);
        else if (d->objectName() == "MeasurementLogDock")
            size = QSize(620, 240);
        else if (d->objectName() == "MaterialsDock" || d->objectName() == "SpriteDock")
            size = QSize(300, 560);
        else if (d == m_paragraphDock)
            size = QSize(300, 240);
        d->setWidget(nullptr);
        m_panelArea->addPanel(d->windowTitle(), Icons::get(":/icons/" + icon + ".svg"), w, size);
        d->hide();
    };
    for (const auto& [d, icon] : icons)
        add(d, icon);
    for (QDockWidget* d : m_libraryDocks) {
        auto it = library.find(d->windowTitle());
        add(d, it == library.end() ? QString("properties") : "panel-" + it->second);
    }
    m_panelArea->setHome("Pages", {"Color", "Brushes", "Properties"});
    m_panelArea->setHome("Pixel Art", {"Color", "Brushes", "Properties"});
    m_panelArea->setHome("Materials", {"Properties", "Adjustments", "Color", "Layers"});
    m_panelArea->setOwnColumn("Materials", 300);
    m_panelArea->setHome("Sprite Animation", {"Properties", "Adjustments", "Color", "Layers"});
    m_panelArea->setOwnColumn("Sprite Animation", 300);
    m_panelArea->setHome("Minecraft Addon", {"Properties", "Adjustments", "Color"});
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
        main = {groupJ({"Color", "Color Wheel", "Swatches", "Gradients", "Patterns"}, 260),
                groupJ({"Properties", "Adjustments"}, 260),
                groupJ({"Layers", "Channels", "Paths"}, 360)};
        break;
    case 2: // Photography
        icons = {groupJ({"Brushes", "Brush Settings"}, 0), groupJ({"Character", "Paragraph", "Glyphs"}, 0),
                 groupJ({"Actions", "Layer Comps"}, 0)};
        main = {groupJ({"Histogram", "Navigator", "Info", "History"}, 220),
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
    for (QDockWidget* d : {m_panelAreaDock, m_leftDock, m_timelineDock}) {
        removeDockWidget(d);
        d->setFloating(false);
    }
    addDockWidget(Qt::RightDockWidgetArea, m_panelAreaDock);
    m_panelAreaDock->show();
    addDockWidget(Qt::LeftDockWidgetArea, m_leftDock);
    addDockWidget(Qt::BottomDockWidgetArea, m_timelineDock);
    m_timelineDock->hide(); // Window > Timeline
    // While the window is being built this is only the starting point: the saved layout comes next.
    m_applyingLayout = !isVisible();
    m_panelArea->setLayoutJson(workspaceLayout(0));
    m_applyingLayout = false;
    m_leftDock->setVisible(m_panelArea->hasLeft());
    m_toolBox->show();
    m_optionsBar->setVisible(Look::standard() || Look::light() || Look::style() == UiStyle::Affinity);
}

void MainWindow::applyWorkspace(int which)
{
    static const char* names[] = {"Essentials", "Painting", "Photography", "Motion"};
    QSettings().setValue("workspace/current", names[std::clamp(which, 0, 3)]);
    resetWorkspace();
    if (which == 0 && m_appliedStyle > 0) {
        m_panelArea->setLayoutJson(UiStyle::panelLayout(m_appliedStyle)); // the style's own layout
    } else {
        m_panelArea->setLayoutJson(workspaceLayout(which));
    }
    if (which == 3) {
        m_timelineDock->show();
        m_timelineDock->raise();
    }
}

// ---------------------------------------------------------------- Window > Arrange

void MainWindow::buildArrangeMenu(QMenu* m)
{
    auto docs = [this] { return m_tabs->count() > 0; };
    auto add = [this, m, docs](const QString& text, std::function<void()> fn) {
        QAction* a = m->addAction(text, this, fn);
        connect(m, &QMenu::aboutToShow, a, [a, docs] { a->setEnabled(docs()); });
        return a;
    };
    add("Consolidate All to Tabs", [this] { m_tabs->arrange(DocArea::Tabs); });
    m->addSeparator();
    add("2-up Horizontal", [this] { m_tabs->arrange(DocArea::TwoUpHorizontal); });
    add("2-up Vertical", [this] { m_tabs->arrange(DocArea::TwoUpVertical); });
    add("3-up Horizontal", [this] { m_tabs->arrange(DocArea::ThreeUpHorizontal); });
    add("3-up Vertical", [this] { m_tabs->arrange(DocArea::ThreeUpVertical); });
    add("3-up Stacked", [this] { m_tabs->arrange(DocArea::ThreeUpStacked); });
    add("4-up", [this] { m_tabs->arrange(DocArea::FourUp); });
    add("6-up", [this] { m_tabs->arrange(DocArea::SixUp); });
    m->addSeparator();
    add("Tile All Vertically", [this] { m_tabs->arrange(DocArea::TileVertically); });
    add("Tile All Horizontally", [this] { m_tabs->arrange(DocArea::TileHorizontally); });
    add("Tile All in Grid", [this] { m_tabs->arrange(DocArea::TileGrid); });
    m->addSeparator();
    add("Cascade", [this] { m_tabs->cascade(); });
    add("Tile", [this] { m_tabs->tileWindows(); });
    QAction* flt = add("Float in Window", [this] {
        if (CanvasView* v = currentView())
            m_tabs->floatView(v);
    });
    connect(m, &QMenu::aboutToShow, flt, [this, flt] {
        flt->setEnabled(currentView() && !m_tabs->isFloating(currentView()));
    });
    add("Float All in Windows", [this] { m_tabs->floatAll(); });
    m->addSeparator();
    add("Match Zoom", [this] { matchViews(true, false); });
    add("Match Location", [this] { matchViews(false, true); });
    add("Match All", [this] { matchViews(true, true); });
    m->addSeparator();
    QAction* nw = add("New Window", [this] { newWindowFor(currentView()); });
    connect(m, &QMenu::aboutToShow, nw, [this, nw] {
        CanvasView* v = currentView();
        nw->setText(v ? "New Window for " + v->document()->displayName() : QString("New Window"));
    });
    m->addSeparator();
    add("Minimize", [this] { m_tabs->minimizeCurrent(); });
    add("Bring All to Front", [this] { m_tabs->bringAllToFront(); });
}

void MainWindow::matchViews(bool zoom, bool location)
{
    CanvasView* src = currentView();
    if (!src)
        return;
    const QRectF vis = src->visibleImageRect();
    const QSizeF size = src->document()->size();
    const QPointF rel(vis.center().x() / std::max(1.0, size.width()), vis.center().y() / std::max(1.0, size.height()));
    for (int i = 0; i < m_tabs->count(); ++i) {
        auto* v = static_cast<CanvasView*>(m_tabs->widget(i));
        if (v == src)
            continue;
        if (zoom)
            v->setZoomCentered(src->zoom());
        if (location) {
            const QSizeF s = v->document()->size();
            v->centerOn(QPointF(rel.x() * s.width(), rel.y() * s.height()));
        }
    }
}

void MainWindow::newWindowFor(CanvasView* view)
{
    if (!view)
        return;
    CanvasView* v = createView(view->document());
    v->setZoomCentered(view->zoom());
    v->centerOn(view->visibleImageRect().center());
}

// ---------------------------------------------------------------- saved workspaces

namespace {
const QStringList kBuiltInWorkspaces = {"Essentials", "Painting", "Photography", "Motion"};

QStringList savedWorkspaces()
{
    QSettings s;
    s.beginGroup("workspaces");
    QStringList names = s.childGroups();
    s.endGroup();
    QStringList out;
    for (const QString& key : names)
        out << QSettings().value("workspaces/" + key + "/name").toString();
    out.removeAll(QString());
    out.sort(Qt::CaseInsensitive);
    return out;
}

QString workspaceKey(const QString& name)
{
    return QString::fromLatin1(name.toUtf8().toHex());
}
} // namespace

void MainWindow::fillWorkspaceMenu(QMenu* m)
{
    m->clear();
    const QString current = QSettings().value("workspace/current", "Essentials").toString();
    auto addWs = [this, m, current](const QString& label, const QString& name, std::function<void()> fn) {
        QAction* a = m->addAction(label, this, fn);
        a->setCheckable(true);
        a->setChecked(name == current);
    };
    addWs(m_appliedStyle > 0 ? UiStyle::name(m_appliedStyle) + " (Default)" : QString("Essentials (Default)"), "Essentials",
          [this] { applyWorkspace(0); });
    addWs("Painting", "Painting", [this] { applyWorkspace(1); });
    addWs("Photography", "Photography", [this] { applyWorkspace(2); });
    addWs("Motion", "Motion", [this] { applyWorkspace(3); });
    const QStringList saved = savedWorkspaces();
    if (!saved.isEmpty())
        m->addSeparator();
    for (const QString& n : saved)
        addWs(n, n, [this, n] { applySavedWorkspace(n); });
    m->addSeparator();
    const QString shown = current == "Essentials" ? QString("Essentials") : current;
    m->addAction("Reset " + shown, this, [this, current] {
        const int builtIn = int(kBuiltInWorkspaces.indexOf(current));
        if (builtIn >= 0)
            applyWorkspace(builtIn);
        else
            applySavedWorkspace(current);
    });
    m->addAction("New Workspace...", this, &MainWindow::newWorkspace);
    QAction* del = m->addAction("Delete Workspace...", this, &MainWindow::deleteWorkspace);
    del->setEnabled(!saved.isEmpty());
    m->addSeparator();
    fillStyleMenu(m->addMenu("Style"));
    QAction* lock = m->addAction("Lock Workspace");
    lock->setCheckable(true);
    lock->setChecked(m_panelArea->isLocked());
    connect(lock, &QAction::toggled, this, [this](bool on) {
        m_panelArea->setLocked(on);
        QSettings().setValue("workspace/locked", on);
    });
}

void MainWindow::newWorkspace()
{
    QDialog dlg(this);
    dlg.setWindowTitle("New Workspace");
    auto* form = new QFormLayout(&dlg);
    auto* name = new QLineEdit(&dlg);
    auto* shortcuts = new QCheckBox("Keyboard Shortcuts", &dlg);
    auto* tools = new QCheckBox("Toolbar and Options Bar", &dlg);
    tools->setChecked(true);
    auto* note = new QLabel("Panel locations will be saved in this workspace. Keyboard shortcuts are "
                            "optional.", &dlg);
    note->setWordWrap(true);
    note->setStyleSheet("color: #9a9a9a;");
    form->addRow("Name:", name);
    form->addRow(note);
    form->addRow("Capture:", shortcuts);
    form->addRow("", tools);
    auto* bb = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dlg);
    form->addRow(bb);
    connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QString n = name->text().trimmed();
    if (n.isEmpty())
        return;
    if (kBuiltInWorkspaces.contains(n, Qt::CaseInsensitive)) {
        QMessageBox::warning(this, "New Workspace", "That name is used by a built-in workspace. Choose another name.");
        return;
    }
    if (savedWorkspaces().contains(n)
        && QMessageBox::question(this, "New Workspace", "A workspace named \"" + n + "\" exists. Replace it?")
               != QMessageBox::Yes)
        return;
    QSettings s;
    const QString base = "workspaces/" + workspaceKey(n) + "/";
    s.remove("workspaces/" + workspaceKey(n));
    s.setValue(base + "name", n);
    s.setValue(base + "panels", QJsonDocument(m_panelArea->layoutJson()).toJson(QJsonDocument::Compact));
    s.setValue(base + "timeline", isPanelShown(m_timelineDock));
    if (tools->isChecked()) {
        s.setValue(base + "toolbar", m_toolBox->isVisible());
        s.setValue(base + "optionsBar", m_optionsBar->isVisible());
    }
    if (shortcuts->isChecked()) {
        // Every shortcut as it is now (menu path → key).
        QJsonObject keys;
        for (const Shortcuts::MenuCommand& c : Shortcuts::menuCommands()) {
            QJsonArray list;
            for (const QKeySequence& k : c.action->shortcuts())
                list.append(k.toString(QKeySequence::PortableText));
            keys[c.id] = list;
        }
        s.setValue(base + "shortcuts", QJsonDocument(keys).toJson(QJsonDocument::Compact));
    }
    s.setValue("workspace/current", n);
    statusBar()->showMessage("Workspace \"" + n + "\" saved", 3000);
}

void MainWindow::applySavedWorkspace(const QString& name)
{
    QSettings s;
    const QString base = "workspaces/" + workspaceKey(name) + "/";
    const QJsonDocument panels = QJsonDocument::fromJson(s.value(base + "panels").toByteArray());
    if (!panels.isObject())
        return;
    resetWorkspace();
    m_panelArea->setLayoutJson(panels.object());
    if (s.value(base + "timeline", false).toBool())
        showPanel(m_timelineDock);
    if (s.contains(base + "toolbar"))
        m_toolBox->setVisible(s.value(base + "toolbar").toBool());
    if (s.contains(base + "optionsBar"))
        m_optionsBar->setVisible(s.value(base + "optionsBar").toBool());
    const QJsonObject keys = QJsonDocument::fromJson(s.value(base + "shortcuts").toByteArray()).object();
    if (!keys.isEmpty())
        for (const Shortcuts::MenuCommand& c : Shortcuts::menuCommands()) {
            if (!keys.contains(c.id))
                continue;
            QList<QKeySequence> list;
            for (const QJsonValue& v : keys.value(c.id).toArray())
                list << QKeySequence(v.toString(), QKeySequence::PortableText);
            Shortcuts::setMenuShortcuts(c.id, list);
        }
    s.setValue("workspace/current", name);
}

void MainWindow::deleteWorkspace()
{
    const QStringList saved = savedWorkspaces();
    if (saved.isEmpty())
        return;
    bool ok = false;
    const QString n = QInputDialog::getItem(this, "Delete Workspace", "Workspace:", saved, 0, false, &ok);
    if (!ok || n.isEmpty())
        return;
    if (QMessageBox::question(this, "Delete Workspace", "Delete the workspace \"" + n + "\"?") != QMessageBox::Yes)
        return;
    QSettings s;
    s.remove("workspaces/" + workspaceKey(n));
    if (s.value("workspace/current").toString() == n)
        s.setValue("workspace/current", "Essentials");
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
        m_topBar->show();
        if (isFullScreen())
            showNormal();
        break;
    case 1: // full screen with menu bar
        m_topBar->show();
        showFullScreen();
        break;
    case 2: // full screen: the image only (Tab, F or Esc brings the panels back)
        showFullScreen();
        m_topBar->hide();
        statusBar()->showMessage("Full Screen Mode: press F to switch back", 4000);
        break;
    }
}

// ---------------------------------------------------------------- Contextual Task Bar

void MainWindow::maskCommand(CanvasView* view, const QString& c)
{
    Document* d = view->document();
    Layer* l = d->activeLayer();
    if (!l || l->mask.isNull())
        return;
    if (c == "invert") {
        l->mask.ensureCovers(QRect(QPoint(), d->size()));
        l->mask.image.invertPixels();
        l->mask.defaultColor = uchar(255 - l->mask.defaultColor);
        d->commit("Invert Mask");
    } else if (c == "disable") {
        l->mask.enabled = !l->mask.enabled;
        d->commit(l->mask.enabled ? "Enable Layer Mask" : "Disable Layer Mask");
    } else if (c == "select") {
        QImage sel(d->size(), QImage::Format_Grayscale8);
        for (int y = 0; y < sel.height(); ++y) {
            uchar* line = sel.scanLine(y);
            for (int x = 0; x < sel.width(); ++x)
                line[x] = l->mask.valueAt(x, y);
        }
        d->setSelection(sel, "Load Selection");
    } else if (c == "apply") {
        if (l->isSpecial() || l->image.isNull())
            return;
        QImage img = l->image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        const LayerMask baked = l->mask.baked(); // with its density and feather
        for (int y = 0; y < img.height(); ++y) {
            QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = 0; x < img.width(); ++x) {
                const int m = l->mask.enabled ? baked.valueAt(x + l->offset.x(), y + l->offset.y()) : 255;
                const QRgb p = line[x];
                line[x] = qRgba(qRed(p) * m / 255, qGreen(p) * m / 255, qBlue(p) * m / 255, qAlpha(p) * m / 255);
            }
        }
        l->image = img;
        l->mask = LayerMask();
        d->setMaskEditing(false);
        d->commit("Apply Layer Mask");
    } else if (c == "delete") {
        l->mask = LayerMask();
        if (l->isSpecial()) {
            l->mask.image = QImage(d->size(), QImage::Format_Grayscale8);
            l->mask.image.fill(255);
        } else {
            d->setMaskEditing(false);
        }
        d->commit("Delete Layer Mask");
    } else if (c == "leave") {
        d->setMaskEditing(false);
    }
}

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
        else if (cmd == "ai/generate") aiGenerate(false);
        else if (cmd == "ai/remove") aiRemoveSelection();
        else if (cmd == "ai/subject") AiEdit::selectSubject(d, this);
        else if (cmd == "edit/transform") startTransform(0, false);
        else if (cmd.startsWith("panel/")) showPanelByName(cmd.mid(6));
        else if (cmd.startsWith("mask/")) maskCommand(view, cmd.mid(5));
        else if (cmd == "type/edit") m_toolBox->selectTool(ToolId::Type);
        else if (cmd == "type/warp") warpText();
        else if (cmd == "type/rasterize") rasterizeType();
        else if (cmd.startsWith("crop/")) {
            auto* crop = dynamic_cast<CropTool*>(view->currentTool());
            const QString c = cmd.mid(5);
            if (c == "done" && crop) crop->commit();
            else if (c == "cancel" && crop) crop->cancel();
            else if (c == "delete") m_settings.cropDeletePixels = !m_settings.cropDeletePixels;
            else if (c == "ca") m_settings.cropContentAware = !m_settings.cropContentAware;
            else if (c.startsWith("ratio/")) {
                const QString r = c.mid(6);
                if (r == "Original") {
                    m_settings.cropRatioMode = 2;
                } else {
                    m_settings.cropRatioMode = 0;
                    const QStringList parts = r.split(':');
                    m_settings.cropW = parts.size() == 2 ? parts[0].toDouble() : 0;
                    m_settings.cropH = parts.size() == 2 ? parts[1].toDouble() : 0;
                }
                if (crop)
                    crop->applyRatio();
            }
            m_optionsBar->refresh();
        } else if (cmd.startsWith("grad/")) {
            const QString c = cmd.mid(5);
            if (c.startsWith("style/")) m_settings.gradientStyle = c.mid(6).toInt();
            else if (c == "reverse") m_settings.gradientReverse = !m_settings.gradientReverse;
            else if (c == "edit") {
                if (auto* g = dynamic_cast<GradientTool*>(view->currentTool()))
                    g->editLast();
            }
            m_optionsBar->refresh();
            if (auto* g = dynamic_cast<GradientTool*>(view->currentTool()))
                g->settingsChanged();
        }
        view->setFocus();
    };
    auto checked = [this, view](const QString& cmd) -> bool {
        Document* d = view->document();
        Layer* l = d->activeLayer();
        if (cmd == "crop/delete") return m_settings.cropDeletePixels;
        if (cmd == "crop/ca") return m_settings.cropContentAware;
        if (cmd == "crop/ratio/Original") return m_settings.cropRatioMode == 2;
        if (cmd.startsWith("crop/ratio/")) {
            const QString r = cmd.mid(11);
            if (m_settings.cropRatioMode != 0)
                return false;
            if (r == "Free")
                return m_settings.cropW <= 0 || m_settings.cropH <= 0;
            const QStringList parts = r.split(':');
            return parts.size() == 2 && m_settings.cropW == parts[0].toDouble() && m_settings.cropH == parts[1].toDouble();
        }
        if (cmd.startsWith("grad/style/")) return m_settings.gradientStyle == cmd.mid(11).toInt();
        if (cmd == "mask/disable") return l && !l->mask.enabled;
        return false;
    };
    auto adjustments = [this](QMenu* m) {
        for (int k = 0; k < int(AdjKind::Count); ++k)
            if (Adjustments::canBeLayer(AdjKind(k)))
                m->addAction(Adjustments::name(AdjKind(k)) + "…", this, [this, k] { newAdjustmentLayer(k); });
    };
    new ContextTaskBar(view, run, adjustments, checked);
}
