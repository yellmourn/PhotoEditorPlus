#include "MainWindow.h"

#include "HomePage.h"
#include "tools/TransformTool.h"
#include <QTimer>

#include "CanvasView.h"
#include "ColorSwatches.h"
#include "Document.h"
#include "NewDocumentDialog.h"
#include "OptionsBar.h"
#include "ToolBox.h"
#include "panels/ColorPanel.h"
#include "panels/HistoryPanel.h"
#include "panels/InfoPanel.h"
#include "panels/LayersPanel.h"
#include "panels/NavigatorPanel.h"
#include "ImageOps.h"
#include "dialogs/AdjustmentDialogs.h"
#include "dialogs/SizeDialogs.h"
#include "tools/CropTool.h"
#include "Layer.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDir>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QImageReader>
#include <QImageWriter>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QShortcut>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>

namespace {
constexpr int kStateVersion = 2;
constexpr int kMaxRecent = 40;     // shown on the Home screen
constexpr int kMaxRecentMenu = 10; // shown in File > Open Recent

QString zoomText(double z)
{
    return QString::number(z * 100.0, 'f', z < 0.1 ? 1 : (z < 1.0 ? 1 : 0)).remove(QRegularExpression("\\.0$")) + "%";
}

QString openFilter()
{
    QStringList patterns;
    for (const QByteArray& f : QImageReader::supportedImageFormats())
        patterns << "*." + QString::fromLatin1(f);
    patterns << "*.psd" << "*.psb";
    return QString("All Supported Images (%1);;Photoshop (*.psd *.psb);;PNG (*.png);;JPEG (*.jpg *.jpeg);;All Files (*)")
        .arg(patterns.join(' '));
}
} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent)
{
    setObjectName("MainWindow");
    setAcceptDrops(true);
    setDockOptions(AnimatedDocks | AllowTabbedDocks | AllowNestedDocks | GroupedDragging);
    setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);
    setDocumentMode(true);

    m_tabs = new QTabWidget(this);
    m_tabs->setDocumentMode(true);
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(true);
    m_tabs->setElideMode(Qt::ElideMiddle);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this, [this](int i) { closeTab(i); });
    connect(m_tabs, &QTabWidget::currentChanged, this, &MainWindow::currentTabChanged);

    m_central = new QStackedWidget(this);
    m_central->addWidget(createWelcomePage());
    m_central->addWidget(m_tabs);
    setCentralWidget(m_central);

    m_toolBox = new ToolBox(this);
    addToolBar(Qt::LeftToolBarArea, m_toolBox);
    m_optionsBar = new OptionsBar(&m_settings, this);
    addToolBar(Qt::TopToolBarArea, m_optionsBar);

    connect(m_toolBox, &ToolBox::toolChanged, this, &MainWindow::onToolChanged);
    connect(m_toolBox, &ToolBox::variantChosen, this, [this](ToolId id, int variant) {
        if (id == ToolId::RectMarquee)
            m_settings.marqueeShape = MarqueeShape(variant);
    });
    connect(m_optionsBar, &OptionsBar::homeRequested, this, [this] {
        // Toggle between the home screen and the open documents.
        showHome(m_central->currentWidget() == m_tabs);
    });
    connect(m_optionsBar, &OptionsBar::actualPixelsRequested, this, [this] { if (auto* v = currentView()) v->actualPixels(); });
    connect(m_optionsBar, &OptionsBar::fitScreenRequested, this, [this] { if (auto* v = currentView()) v->fitOnScreen(); });
    connect(m_optionsBar, &OptionsBar::fillScreenRequested, this, [this] { if (auto* v = currentView()) v->fillScreen(); });
    connect(m_optionsBar, &OptionsBar::cropCommitRequested, this, [this] {
        if (auto* v = currentView())
            if (auto* crop = dynamic_cast<CropTool*>(v->currentTool()))
                crop->commit();
    });
    connect(m_optionsBar, &OptionsBar::transformValuesEdited, this, [this](double x, double y, double w, double h, double a) {
        if (auto* v = currentView())
            v->transformTool()->setValues({x, y, w, h, a});
    });
    connect(m_optionsBar, &OptionsBar::transformCommitRequested, this, [this] { if (auto* v = currentView()) v->transformTool()->commit(); });
    connect(m_optionsBar, &OptionsBar::transformCancelRequested, this, [this] { if (auto* v = currentView()) v->transformTool()->cancel(); });
    connect(m_optionsBar, &OptionsBar::cropCancelRequested, this, [this] {
        if (auto* v = currentView())
            if (auto* crop = dynamic_cast<CropTool*>(v->currentTool()))
                crop->cancel();
    });

    createDocks();
    createMenus();
    createStatusBar();
    m_layers->setContextActions({m_layerActions.duplicate, m_layerActions.remove, nullptr, m_layerActions.group,
                                 m_layerActions.clip, nullptr, m_layerActions.mergeDown, m_layerActions.flatten});

    ColorSwatches* sw = m_toolBox->swatches();
    connect(sw, &ColorSwatches::foregroundChanged, m_colorPanel, &ColorPanel::setColor);
    connect(sw, &ColorSwatches::foregroundChanged, this, [this](const QColor& c) { m_settings.foreground = c; });
    connect(sw, &ColorSwatches::backgroundChanged, this, [this](const QColor& c) { m_settings.background = c; });
    connect(m_colorPanel, &ColorPanel::colorEdited, sw, &ColorSwatches::setForeground);
    auto* swapShortcut = new QShortcut(QKeySequence("X"), this);
    connect(swapShortcut, &QShortcut::activated, sw, &ColorSwatches::swap);
    auto* resetShortcut = new QShortcut(QKeySequence("D"), this);
    connect(resetShortcut, &QShortcut::activated, sw, &ColorSwatches::reset);

    resetWorkspace();
    restoreSettings();
    rebuildRecentMenus();
    showHome(true);
    updateActions();
    updateWindowTitle();
}

// ---------------------------------------------------------------- setup

QWidget* MainWindow::createWelcomePage()
{
    m_home = new HomePage(this);
    connect(m_home, &HomePage::newFileRequested, this, &MainWindow::newDocument);
    connect(m_home, &HomePage::openRequested, this, &MainWindow::openDialog);
    connect(m_home, &HomePage::openFileRequested, this, [this](const QString& path) { openFile(path); });
    connect(m_home, &HomePage::backRequested, this, [this] { showHome(false); });
    connect(m_home, &HomePage::clearRecentRequested, this, [this] {
        QSettings().remove("recentFiles");
        rebuildRecentMenus();
    });
    return m_home;
}

// The Home screen hides the tools and panels (like the familiar editor) and brings
// them back when a document is shown.
void MainWindow::showHome(bool on)
{
    if (!on && m_tabs->count() == 0)
        return; // nothing else to show
    if (on) {
        m_central->setCurrentIndex(0);
        m_home->setHasDocuments(m_tabs->count() > 0);
        if (m_homeHiding)
            return;
        for (QWidget* w : workspaceWidgets())
            if (!w->isHidden()) {
                m_hiddenForHome << w;
                w->hide();
            }
        statusBar()->hide();
        m_homeHiding = true;
    } else {
        m_central->setCurrentWidget(m_tabs);
        if (!m_homeHiding)
            return;
        for (QWidget* w : m_hiddenForHome)
            if (w)
                w->show();
        m_hiddenForHome.clear();
        statusBar()->show();
        m_homeHiding = false;
        QTimer::singleShot(0, this, &MainWindow::updateDockTitles);
    }
}

QList<QWidget*> MainWindow::workspaceWidgets() const
{
    return {m_colorDock, m_navigatorDock, m_infoDock, m_historyDock, m_layersDock, m_toolBox, m_optionsBar};
}

void MainWindow::createDocks()
{
    auto makeDock = [this](const QString& title, const QString& name, QWidget* w) {
        auto* d = new QDockWidget(title, this);
        d->setObjectName(name);
        d->setWidget(w);
        d->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable | QDockWidget::DockWidgetClosable);
        d->setMinimumWidth(200);
        connect(d, &QDockWidget::dockLocationChanged, this, [this] { QTimer::singleShot(0, this, &MainWindow::updateDockTitles); });
        connect(d, &QDockWidget::topLevelChanged, this, [this] { QTimer::singleShot(0, this, &MainWindow::updateDockTitles); });
        return d;
    };
    m_colorPanel = new ColorPanel(this);
    m_navigator = new NavigatorPanel(this);
    m_info = new InfoPanel(this);
    m_history = new HistoryPanel(this);
    m_layers = new LayersPanel(this);
    m_colorDock = makeDock("Color", "ColorDock", m_colorPanel);
    m_navigatorDock = makeDock("Navigator", "NavigatorDock", m_navigator);
    m_infoDock = makeDock("Info", "InfoDock", m_info);
    m_historyDock = makeDock("History", "HistoryDock", m_history);
    m_layersDock = makeDock("Layers", "LayersDock", m_layers);
}

void MainWindow::resetWorkspace()
{
    const QList<QDockWidget*> docks = {m_colorDock, m_navigatorDock, m_infoDock, m_historyDock, m_layersDock};
    for (QDockWidget* d : docks) {
        removeDockWidget(d);
        d->setFloating(false);
    }
    // Two columns on the right: a narrow one with History/Info, and the main one
    // with Color/Navigator above Layers.
    addDockWidget(Qt::RightDockWidgetArea, m_historyDock);
    splitDockWidget(m_historyDock, m_colorDock, Qt::Horizontal);
    splitDockWidget(m_colorDock, m_layersDock, Qt::Vertical);
    tabifyDockWidget(m_colorDock, m_navigatorDock);
    tabifyDockWidget(m_historyDock, m_infoDock);
    for (QDockWidget* d : docks)
        d->show();
    m_colorDock->raise();
    m_historyDock->raise();
    resizeDocks({m_historyDock, m_colorDock}, {220, 300}, Qt::Horizontal);
    resizeDocks({m_colorDock, m_layersDock}, {330, 500}, Qt::Vertical);
    updateDockTitles();
    m_toolBox->show();
    m_optionsBar->show();
}

// Panels grouped in tabs show only their tabs (no extra title bar), like the familiar
// editor; a panel on its own keeps its title bar so it can still be dragged.
void MainWindow::updateDockTitles()
{
    if (m_homeHiding)
        return; // hidden panels don't report their tab groups
    for (QDockWidget* d : {m_colorDock, m_navigatorDock, m_infoDock, m_historyDock, m_layersDock}) {
        const bool tabbed = !d->isFloating() && !tabifiedDockWidgets(d).isEmpty();
        QWidget* current = d->titleBarWidget();
        if (tabbed && !current) {
            auto* empty = new QWidget(d);
            empty->setFixedHeight(0);
            d->setTitleBarWidget(empty);
        } else if (!tabbed && current) {
            d->setTitleBarWidget(nullptr);
            current->deleteLater();
        }
    }
}

void MainWindow::restoreSettings()
{
    QSettings s;
    if (!restoreGeometry(s.value("window/geometry").toByteArray()))
        resize(1400, 860);
    restoreState(s.value("window/state").toByteArray(), kStateVersion);
    updateDockTitles();
}

void MainWindow::createMenus()
{
    QMenuBar* mb = menuBar();
    auto docAction = [this](QAction* a) { m_docActions << a; return a; };
    auto placeholder = [](QMenu* m, const QString& text, const QString& step, const QKeySequence& ks = {}) {
        QAction* a = m->addAction(text);
        a->setShortcut(ks);
        a->setEnabled(false);
        a->setToolTip("Coming in " + step);
        a->setStatusTip("Coming in " + step);
        return a;
    };

    // File
    QMenu* file = mb->addMenu("&File");
    file->addAction("&New…", QKeySequence::New, this, &MainWindow::newDocument);
    file->addAction("&Open…", QKeySequence::Open, this, &MainWindow::openDialog);
    m_recentMenu = file->addMenu("Open &Recent");
    file->addSeparator();
    docAction(file->addAction("&Close", QKeySequence("Ctrl+W"), this, [this] { closeTab(m_tabs->currentIndex()); }));
    docAction(file->addAction("Close A&ll", QKeySequence("Alt+Ctrl+W"), this, [this] { closeAll(); }));
    file->addSeparator();
    docAction(file->addAction("&Save", QKeySequence::Save, this, [this] { saveDocument(currentView()); }));
    docAction(file->addAction("Save &As…", QKeySequence("Shift+Ctrl+S"), this, [this] { saveDocumentAs(currentView(), false); }));
    docAction(file->addAction("&Export As…", QKeySequence("Alt+Shift+Ctrl+W"), this, [this] { saveDocumentAs(currentView(), true); }));
    file->addSeparator();
    file->addAction("E&xit", QKeySequence("Ctrl+Q"), this, &QWidget::close);

    // Edit
    QMenu* edit = mb->addMenu("&Edit");
    QAction* undo = docAction(edit->addAction("Undo", QKeySequence("Ctrl+Z"), this, [this] {
        if (auto* v = currentView()) { v->finishTool(); v->document()->undo(); }
    }));
    QAction* redo = docAction(edit->addAction("Redo", this, [this] {
        if (auto* v = currentView()) { v->finishTool(); v->document()->redo(); }
    }));
    redo->setShortcuts({QKeySequence("Shift+Ctrl+Z"), QKeySequence("Ctrl+Y")});
    m_undoActions = {undo, redo};
    edit->addSeparator();
    docAction(edit->addAction("Cu&t", QKeySequence::Cut, this, [this] {
        auto* v = currentView();
        if (!v) return;
        QPoint at;
        const QImage img = ImageOps::copySelection(v->document(), false, &at);
        if (img.isNull()) return;
        QApplication::clipboard()->setImage(img.convertToFormat(QImage::Format_ARGB32));
        m_pasteOrigin = at;
        m_pasteSize = img.size();
        if (v->document()->hasSelection())
            ImageOps::clearSelection(v->document(), m_settings.background);
    }));
    docAction(edit->addAction("&Copy", QKeySequence::Copy, this, [this] {
        auto* v = currentView();
        if (!v) return;
        QPoint at;
        const QImage img = ImageOps::copySelection(v->document(), false, &at);
        if (img.isNull()) { statusBar()->showMessage("Select a pixel layer to copy from.", 3000); return; }
        QApplication::clipboard()->setImage(img.convertToFormat(QImage::Format_ARGB32));
        m_pasteOrigin = at;
        m_pasteSize = img.size();
    }));
    docAction(edit->addAction("Copy Merged", QKeySequence("Shift+Ctrl+C"), this, [this] {
        auto* v = currentView();
        if (!v) return;
        QPoint at;
        const QImage img = ImageOps::copySelection(v->document(), true, &at);
        QApplication::clipboard()->setImage(img.convertToFormat(QImage::Format_ARGB32));
        m_pasteOrigin = at;
        m_pasteSize = img.size();
    }));
    edit->addAction("&Paste", QKeySequence::Paste, this, &MainWindow::editPaste);
    edit->addAction("Paste as &New Document", QKeySequence("Alt+Ctrl+V"), this, &MainWindow::pasteAsNewDocument);
    edit->addSeparator();
    docAction(edit->addAction("&Fill…", QKeySequence("Shift+F5"), this, &MainWindow::editFill));
    QAction* clear = docAction(edit->addAction("Clear", this, [this] {
        if (auto* v = currentView()) {
            if (!v->document()->hasSelection())
                statusBar()->showMessage("Make a selection first, then press Delete to clear it.", 3000);
            else
                ImageOps::clearSelection(v->document(), m_settings.background);
        }
    }));
    clear->setShortcuts({QKeySequence(Qt::Key_Delete), QKeySequence(Qt::Key_Backspace)});
    docAction(edit->addAction("Fill with Foreground Color", QKeySequence("Alt+Backspace"), this, [this] {
        if (auto* v = currentView())
            ImageOps::fillSelection(v->document(), m_settings.foreground, 1.0, "Fill");
    }));
    docAction(edit->addAction("Fill with Background Color", QKeySequence("Ctrl+Backspace"), this, [this] {
        if (auto* v = currentView())
            ImageOps::fillSelection(v->document(), m_settings.background, 1.0, "Fill");
    }));
    docAction(edit->addAction("Free &Transform", QKeySequence("Ctrl+T"), this, [this] { startTransform(0, false); }));
    QMenu* tr = edit->addMenu("Transfor&m");
    const char* trNames[] = {"Scale", "Rotate", "Skew", "Distort", "Perspective"};
    for (int i = 0; i < 5; ++i)
        docAction(tr->addAction(trNames[i], this, [this, i] { startTransform(i + 1, false); }));
    tr->addSeparator();
    docAction(tr->addAction("Rotate 180°", this, [this] { quickTransform(180, 0); }));
    docAction(tr->addAction("Rotate 90° Clockwise", this, [this] { quickTransform(90, 0); }));
    docAction(tr->addAction("Rotate 90° Counter Clockwise", this, [this] { quickTransform(-90, 0); }));
    tr->addSeparator();
    docAction(tr->addAction("Flip Horizontal", this, [this] { quickTransform(0, 1); }));
    docAction(tr->addAction("Flip Vertical", this, [this] { quickTransform(0, 2); }));

    // Image
    QMenu* image = mb->addMenu("&Image");
    QMenu* mode = image->addMenu("Mode");
    QAction* rgb = mode->addAction("RGB Color");
    rgb->setCheckable(true);
    rgb->setChecked(true);
    rgb->setEnabled(false);
    QAction* bits = mode->addAction("8 Bits/Channel");
    bits->setCheckable(true);
    bits->setChecked(true);
    bits->setEnabled(false);
    image->addSeparator();
    QMenu* adj = image->addMenu("Adjustments");
    docAction(adj->addAction("Brightness/Contrast…", this, [this] { runAdjustment<BrightnessContrastDialog>(); }));
    adj->addSeparator();
    docAction(adj->addAction("Levels…", QKeySequence("Ctrl+L"), this, [this] { runAdjustment<LevelsDialog>(); }));
    docAction(adj->addAction("Curves…", QKeySequence("Ctrl+M"), this, [this] { runAdjustment<CurvesDialog>(); }));
    adj->addSeparator();
    docAction(adj->addAction("Hue/Saturation…", QKeySequence("Ctrl+U"), this, [this] { runAdjustment<HueSaturationDialog>(); }));
    docAction(adj->addAction("Desaturate", QKeySequence("Shift+Ctrl+U"), this, [this] {
        auto* v = currentView();
        if (!v || !AdjustmentDialog::canAdjust(v->document(), this)) return;
        Layer* l = v->document()->activeLayer();
        l->image = ImageOps::applyDesaturate(l->image, l, v->document());
        v->document()->commit("Desaturate");
    }));
    adj->addSeparator();
    docAction(adj->addAction("Invert", QKeySequence("Ctrl+I"), this, [this] {
        auto* v = currentView();
        if (!v || !AdjustmentDialog::canAdjust(v->document(), this)) return;
        Layer* l = v->document()->activeLayer();
        ImageOps::Lut inv;
        for (int i = 0; i < 256; ++i) inv[size_t(i)] = uchar(255 - i);
        l->image = ImageOps::applyLuts(l->image, {inv, inv, inv}, l, v->document());
        v->document()->commit("Invert");
    }));
    image->addSeparator();
    docAction(image->addAction("Image Size…", QKeySequence("Alt+Ctrl+I"), this, [this] {
        auto* v = currentView();
        if (!v) return;
        v->finishTool();
        ImageSizeDialog dlg(v->document()->size(), this);
        if (dlg.exec() == QDialog::Accepted && dlg.newSize() != v->document()->size()) {
            QApplication::setOverrideCursor(Qt::WaitCursor);
            ImageOps::resizeImage(v->document(), dlg.newSize(), dlg.smooth());
            QApplication::restoreOverrideCursor();
        }
    }));
    docAction(image->addAction("Canvas Size…", QKeySequence("Alt+Ctrl+C"), this, [this] {
        auto* v = currentView();
        if (!v) return;
        v->finishTool();
        CanvasSizeDialog dlg(v->document()->size(), this);
        if (dlg.exec() == QDialog::Accepted && dlg.newSize() != v->document()->size())
            ImageOps::resizeCanvas(v->document(), dlg.newSize(), dlg.anchor(), m_settings.background);
    }));
    QMenu* rotation = image->addMenu("Image Rotation");
    docAction(rotation->addAction("180°", this, [this] { if (auto* v = currentView()) { v->finishTool(); ImageOps::rotateCanvas(v->document(), 180); } }));
    docAction(rotation->addAction("90° Clockwise", this, [this] { if (auto* v = currentView()) { v->finishTool(); ImageOps::rotateCanvas(v->document(), 90); } }));
    docAction(rotation->addAction("90° Counter Clockwise", this, [this] { if (auto* v = currentView()) { v->finishTool(); ImageOps::rotateCanvas(v->document(), -90); } }));
    rotation->addSeparator();
    docAction(rotation->addAction("Flip Canvas Horizontal", this, [this] { if (auto* v = currentView()) { v->finishTool(); ImageOps::flipCanvas(v->document(), true); } }));
    docAction(rotation->addAction("Flip Canvas Vertical", this, [this] { if (auto* v = currentView()) { v->finishTool(); ImageOps::flipCanvas(v->document(), false); } }));
    docAction(image->addAction("Crop", this, [this] {
        auto* v = currentView();
        if (!v) return;
        if (!v->document()->hasSelection()) {
            statusBar()->showMessage("Make a selection first, or use the Crop tool (C).", 3000);
            return;
        }
        v->finishTool();
        ImageOps::cropToSelection(v->document(), m_settings.background);
    }));

    // Layer
    QMenu* layer = mb->addMenu("&Layer");
    auto layerAction = [&](QMenu* m, const QString& text, const QKeySequence& ks, auto fn) {
        QAction* a = m->addAction(text, this, [this, fn] {
            if (CanvasView* v = currentView())
                fn(v->document());
        });
        a->setShortcut(ks);
        return docAction(a);
    };
    QMenu* newMenu = layer->addMenu("New");
    m_layerActions.newLayer = layerAction(newMenu, "Layer", QKeySequence("Shift+Ctrl+N"), [](Document* d) { d->addLayer(); });
    m_layerActions.newGroup = layerAction(newMenu, "Group", QKeySequence(), [](Document* d) { d->addGroup(); });
    m_layerActions.duplicate = layerAction(layer, "Duplicate Layer", QKeySequence("Ctrl+J"),
                                           [](Document* d) { d->duplicateLayer(d->activeLayer()); });
    m_layerActions.remove = layerAction(layer, "Delete Layer", QKeySequence(),
                                        [](Document* d) { d->deleteLayer(d->activeLayer()); });
    layerAction(layer, "Rename Layer…", QKeySequence(), [this](Document* d) {
        Layer* l = d->activeLayer();
        if (!l)
            return;
        bool ok = false;
        const QString name = QInputDialog::getText(this, "Rename Layer", "Name:", QLineEdit::Normal, l->name, &ok);
        if (ok)
            d->setLayerName(l, name);
    });
    layer->addSeparator();
    m_layerActions.group = layerAction(layer, "Group Layers", QKeySequence("Ctrl+G"),
                                       [](Document* d) { d->groupLayers(d->activeLayer()); });
    m_layerActions.clip = layerAction(layer, "Create/Release Clipping Mask", QKeySequence("Alt+Ctrl+G"), [](Document* d) {
        if (Layer* l = d->activeLayer())
            d->setLayerClipped(l, !l->clipped);
    });
    QMenu* arrange = layer->addMenu("Arrange");
    layerAction(arrange, "Bring Forward", QKeySequence("Ctrl+]"), [](Document* d) { d->raiseLayer(d->activeLayer()); });
    layerAction(arrange, "Send Backward", QKeySequence("Ctrl+["), [](Document* d) { d->lowerLayer(d->activeLayer()); });
    layer->addSeparator();
    m_layerActions.mergeDown = layerAction(layer, "Merge Down", QKeySequence("Ctrl+E"),
                                           [](Document* d) { d->mergeDown(d->activeLayer()); });
    layerAction(layer, "Merge Visible", QKeySequence("Shift+Ctrl+E"), [](Document* d) { d->mergeVisible(); });
    m_layerActions.flatten = layerAction(layer, "Flatten Image", QKeySequence(), [](Document* d) { d->flatten(); });

    // Select
    QMenu* select = mb->addMenu("&Select");
    docAction(select->addAction("All", QKeySequence::SelectAll, this, [this] { if (auto* v = currentView()) v->document()->selectAll(); }));
    docAction(select->addAction("Deselect", QKeySequence("Ctrl+D"), this, [this] { if (auto* v = currentView()) v->document()->deselect(); }));
    docAction(select->addAction("Reselect", QKeySequence("Shift+Ctrl+D"), this, [this] { if (auto* v = currentView()) v->document()->reselect(); }));
    docAction(select->addAction("Inverse", QKeySequence("Shift+Ctrl+I"), this, [this] { if (auto* v = currentView()) v->document()->invertSelection(); }));
    select->addSeparator();
    docAction(select->addAction("Transform Selection", this, [this] { startTransform(0, true); }));

    // Filter
    QMenu* filter = mb->addMenu("Fil&ter");
    placeholder(filter, "Blur", "Step 4");
    placeholder(filter, "Sharpen", "Step 4");
    placeholder(filter, "Noise", "Step 4");

    // View
    QMenu* view = mb->addMenu("&View");
    QAction* zin = docAction(view->addAction("Zoom &In", this, [this] { if (auto* v = currentView()) v->zoomIn(); }));
    zin->setShortcuts({QKeySequence("Ctrl+="), QKeySequence("Ctrl++")});
    docAction(view->addAction("Zoom &Out", QKeySequence("Ctrl+-"), this, [this] { if (auto* v = currentView()) v->zoomOut(); }));
    docAction(view->addAction("&Fit on Screen", QKeySequence("Ctrl+0"), this, [this] { if (auto* v = currentView()) v->fitOnScreen(); }));
    docAction(view->addAction("&100%", QKeySequence("Ctrl+1"), this, [this] { if (auto* v = currentView()) v->actualPixels(); }));
    docAction(view->addAction("&200%", QKeySequence("Ctrl+2"), this, [this] { if (auto* v = currentView()) v->setZoomCentered(2.0); }));
    view->addSeparator();
    m_pixelGridAction = view->addAction("Pixel &Grid");
    m_pixelGridAction->setCheckable(true);
    m_pixelGridAction->setChecked(QSettings().value("view/pixelGrid", true).toBool());
    connect(m_pixelGridAction, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue("view/pixelGrid", on);
        for (int i = 0; i < m_tabs->count(); ++i)
            static_cast<CanvasView*>(m_tabs->widget(i))->setPixelGridVisible(on);
    });
    view->addSeparator();
    QAction* full = view->addAction("Full &Screen", QKeySequence("F11"), this, [this] {
        isFullScreen() ? showNormal() : showFullScreen();
    });
    full->setShortcutContext(Qt::ApplicationShortcut);

    // Window
    QMenu* window = mb->addMenu("&Window");
    QMenu* workspace = window->addMenu("Workspace");
    workspace->addAction("Reset Workspace", this, &MainWindow::resetWorkspace);
    window->addSeparator();
    for (QDockWidget* d : {m_colorDock, m_historyDock, m_infoDock, m_layersDock, m_navigatorDock})
        window->addAction(d->toggleViewAction());
    window->addSeparator();
    QAction* opts = m_optionsBar->toggleViewAction();
    opts->setText("Options");
    window->addAction(opts);
    QAction* tools = m_toolBox->toggleViewAction();
    tools->setText("Tools");
    window->addAction(tools);

    // Help
    QMenu* help = mb->addMenu("&Help");
    help->addAction("Keyboard Shortcuts", this, [this] {
        QMessageBox::information(this, "Keyboard Shortcuts",
            "<b>Tools</b><br>V Move · M Marquee · L Lasso · C Crop · I Eyedropper<br>"
            "B Brush · E Eraser · K Paint Bucket · G Gradient · T Type · H Hand · Z Zoom<br><br>"
            "<b>Colours</b><br>X swap foreground/background · D reset to black/white<br><br>"
            "<b>View</b><br>Ctrl + / Ctrl - zoom · Ctrl+0 fit on screen · Ctrl+1 100%<br>"
            "Ctrl+scroll or Alt+scroll zooms at the cursor · Shift+scroll scrolls sideways<br>"
            "Hold Space and drag, or drag with the middle mouse button, to pan<br>"
            "F11 full screen");
    });
    help->addAction("About PhotoEditorPlus", this, [this] {
        QMessageBox::about(this, "About PhotoEditorPlus",
            QString("<h3>PhotoEditorPlus %1</h3><p>A native image editor for Windows.</p>"
                    "<p>Built with Qt %2.</p>").arg(APP_VERSION, qVersion()));
    });
}

void MainWindow::createStatusBar()
{
    m_statusZoom = new QLabel(this);
    m_statusSize = new QLabel(this);
    m_statusPos = new QLabel(this);
    m_statusZoom->setMinimumWidth(70);
    m_statusSize->setMinimumWidth(150);
    m_statusPos->setMinimumWidth(110);
    statusBar()->addWidget(m_statusZoom);
    statusBar()->addWidget(m_statusSize);
    statusBar()->addWidget(m_statusPos);
}

// ---------------------------------------------------------------- documents

void MainWindow::newDocument()
{
    NewDocumentDialog dlg(QString("Untitled-%1").arg(m_untitledCounter + 1), m_toolBox->swatches()->background(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    Document* doc = Document::createBlank(dlg.pixelWidth(), dlg.pixelHeight(), dlg.fillColor(), dlg.resolution(),
                                          dlg.documentName(), this);
    QApplication::restoreOverrideCursor();
    if (!doc) {
        QMessageBox::warning(this, "New Document", "There isn't enough memory to create an image that large.");
        return;
    }
    ++m_untitledCounter;
    addDocument(doc, true);
}

void MainWindow::openDialog()
{
    QSettings s;
    const QString dir = s.value("lastDir", QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).toString();
    const QStringList files = QFileDialog::getOpenFileNames(this, "Open", dir, openFilter());
    if (files.isEmpty())
        return;
    s.setValue("lastDir", QFileInfo(files.first()).absolutePath());
    openFiles(files);
}

void MainWindow::openFiles(const QStringList& paths)
{
    for (const QString& p : paths)
        openFile(p);
}

bool MainWindow::openFile(const QString& path)
{
    const QString abs = QFileInfo(path).absoluteFilePath();
    // Already open? Just switch to it.
    for (int i = 0; i < m_tabs->count(); ++i) {
        auto* v = static_cast<CanvasView*>(m_tabs->widget(i));
        if (v->document()->filePath() == abs) {
            m_tabs->setCurrentIndex(i);
            return true;
        }
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString error;
    Document* doc = Document::load(path, &error, this);
    QApplication::restoreOverrideCursor();
    if (!doc) {
        QMessageBox::warning(this, "Open",
            QString("Could not open \"%1\".\n\n%2").arg(QFileInfo(path).fileName(), error));
        return false;
    }
    addDocument(doc, false);
    addRecentFile(abs);
    if (!doc->loadWarnings().isEmpty())
        QMessageBox::information(this, "Open", QString("\"%1\" opened with some notes:\n\n• %2")
                                     .arg(doc->displayName(), doc->loadWarnings().join("\n• ")));
    return true;
}

void MainWindow::addDocument(Document* doc, bool isNew)
{
    auto* view = new CanvasView(doc, &m_settings, m_tabs);
    doc->setParent(view);
    doc->resetHistory(isNew ? "New" : "Open");
    view->setTool(m_toolBox->currentTool());
    connect(view, &CanvasView::statusMessage, this, [this](const QString& m) { statusBar()->showMessage(m, 4000); });
    connect(view, &CanvasView::transformChanged, this, [this, view] {
        if (view != currentView())
            return;
        const auto val = view->transformTool()->values();
        m_optionsBar->setTransformValues(val.x, val.y, val.w, val.h, val.angle);
    });
    connect(view, &CanvasView::transformFinished, this, [this, view] {
        // Back to the tool that was in use before Ctrl+T.
        view->setTool(m_toolBox->currentTool());
        if (view == currentView())
            onToolChanged(m_toolBox->currentTool());
    });
    connect(view, &CanvasView::toolSettingsChanged, m_optionsBar, &OptionsBar::refresh);
    connect(doc, &Document::historyChanged, this, [this] { updateUndoActions(); });
    connect(doc, &Document::sizeChanged, this, [this, view] {
        if (view == currentView()) {
            m_statusSize->setText(QString("%1 x %2 px").arg(view->document()->width()).arg(view->document()->height()));
            m_info->setDocumentInfo(view->document()->size(), view->document()->dpi());
        }
    });
    view->setPixelGridVisible(m_pixelGridAction->isChecked());

    connect(view, &CanvasView::zoomChanged, this, [this, view] {
        updateTabTitle(view);
        if (view == currentView()) {
            m_statusZoom->setText(zoomText(view->zoom()));
            updateWindowTitle();
        }
    });
    connect(view, &CanvasView::cursorMoved, this, &MainWindow::onCursorMoved);
    connect(view, &CanvasView::cursorLeft, this, [this] {
        m_info->clearPixel();
        m_statusPos->clear();
    });
    connect(view, &CanvasView::colorPicked, this, [this](const QColor& c, bool fg) {
        QColor opaque = c;
        opaque.setAlpha(255);
        fg ? m_toolBox->swatches()->setForeground(opaque) : m_toolBox->swatches()->setBackground(opaque);
    });
    connect(doc, &Document::modifiedChanged, this, [this, view] { updateTabTitle(view); updateWindowTitle(); });
    connect(doc, &Document::activeLayerChanged, this, [this, view] { updateTabTitle(view); updateLayerActions(); });
    connect(doc, &Document::layersChanged, this, [this, view] { updateTabTitle(view); updateLayerActions(); });

    const int index = m_tabs->addTab(view, doc->displayName());
    m_tabs->setTabToolTip(index, doc->isUntitled() ? doc->displayName() : doc->filePath());
    m_tabs->setCurrentIndex(index);
    showHome(false);
    updateTabTitle(view);
    view->setFocus();
}

bool MainWindow::saveDocument(CanvasView* view)
{
    if (!view)
        return false;
    Document* doc = view->document();
    if (doc->isUntitled())
        return saveDocumentAs(view, false);
    const QString suffix = QFileInfo(doc->filePath()).suffix().toLower();
    const bool writable = suffix == "psd" || QImageWriter::supportedImageFormats().contains(suffix.toLatin1());
    // Saving layers over a flat file would lose them: ask where to save instead.
    if (!writable || (suffix != "psd" && doc->layerCount() > 1))
        return saveDocumentAs(view, false);
    int quality = 92;
    if (suffix == "jpg" || suffix == "jpeg")
        quality = QSettings().value("jpegQuality", 92).toInt();
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString error;
    const bool ok = doc->save(doc->filePath(), quality, &error);
    QApplication::restoreOverrideCursor();
    if (!ok) {
        QMessageBox::warning(this, "Save", "Could not save the file.\n\n" + error);
        return false;
    }
    statusBar()->showMessage(QString("Saved %1").arg(doc->displayName()), 3000);
    updateTabTitle(view);
    return true;
}

bool MainWindow::saveDocumentAs(CanvasView* view, bool asCopy)
{
    if (!view)
        return false;
    Document* doc = view->document();
    QSettings s;
    QString base = doc->isUntitled()
        ? QDir(s.value("lastSaveDir", QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).toString())
              .filePath(doc->displayName())
        : doc->filePath();
    base = QFileInfo(base).path() + "/" + QFileInfo(base).completeBaseName();

    const QString psdFilter = "Photoshop (*.psd)";
    const QString pngFilter = "PNG (*.png)";
    const QString jpgFilter = "JPEG (*.jpg *.jpeg)";
    const QString bmpFilter = "BMP (*.bmp)";
    const QString tifFilter = "TIFF (*.tif *.tiff)";
    const QString webpFilter = "WebP (*.webp)";
    QStringList filters = {psdFilter, pngFilter, jpgFilter, bmpFilter};
    if (QImageWriter::supportedImageFormats().contains("tiff"))
        filters << tifFilter;
    if (QImageWriter::supportedImageFormats().contains("webp"))
        filters << webpFilter;
    auto extFor = [&](const QString& f) {
        return f == psdFilter ? ".psd" : f == jpgFilter ? ".jpg" : f == bmpFilter ? ".bmp"
             : f == tifFilter ? ".tif" : f == webpFilter ? ".webp" : ".png";
    };

    QString selected;
    if (asCopy)
        selected = s.value("lastExportFilter", pngFilter).toString();
    else if (doc->layerCount() > 1 || doc->isPsd())
        selected = psdFilter;
    else
        selected = doc->hasAlpha() ? pngFilter : s.value("lastSaveFilter", pngFilter).toString();
    if (!filters.contains(selected))
        selected = pngFilter;

    QString path = QFileDialog::getSaveFileName(this, asCopy ? "Export As" : "Save As", base + extFor(selected),
                                                filters.join(";;"), &selected);
    if (path.isEmpty())
        return false;
    if (QFileInfo(path).suffix().isEmpty())
        path += extFor(selected);
    s.setValue("lastSaveDir", QFileInfo(path).absolutePath());
    s.setValue(asCopy ? "lastExportFilter" : "lastSaveFilter", selected);

    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix != "psd" && doc->layerCount() > 1 && !asCopy) {
        const auto answer = QMessageBox::question(this, "Save As",
            "This format can't store layers, so the saved file will be flattened into one image.\n\n"
            "Your layers stay intact here, but to keep them in a file, save as Photoshop (.psd).\n\nContinue?",
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
        if (answer != QMessageBox::Yes)
            return false;
    }
    int quality = s.value("jpegQuality", 92).toInt();
    if (suffix == "jpg" || suffix == "jpeg") {
        bool ok = false;
        quality = QInputDialog::getInt(this, "JPEG Options",
            doc->hasAlpha() ? "Quality (0 to 100). Transparent areas will become white."
                            : "Quality (0 to 100):",
            quality, 0, 100, 1, &ok);
        if (!ok)
            return false;
        s.setValue("jpegQuality", quality);
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString error;
    const bool ok = doc->save(path, quality, &error, asCopy);
    QApplication::restoreOverrideCursor();
    if (!ok) {
        QMessageBox::warning(this, "Save", "Could not save the file.\n\n" + error);
        return false;
    }
    if (!asCopy) {
        const int i = m_tabs->indexOf(view);
        m_tabs->setTabToolTip(i, doc->filePath());
        updateTabTitle(view);
        updateWindowTitle();
    }
    statusBar()->showMessage(QString("Saved %1").arg(QFileInfo(path).fileName()), 3000);
    addRecentFile(QFileInfo(path).absoluteFilePath());
    return true;
}

bool MainWindow::maybeSave(CanvasView* view)
{
    if (!view || !view->document()->isModified())
        return true;
    m_tabs->setCurrentWidget(view);
    const auto answer = QMessageBox::question(this, "PhotoEditorPlus",
        QString("Save changes to \"%1\" before closing?").arg(view->document()->displayName()),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Cancel)
        return false;
    if (answer == QMessageBox::Save)
        return saveDocument(view);
    return true;
}

bool MainWindow::closeTab(int index)
{
    auto* view = static_cast<CanvasView*>(m_tabs->widget(index));
    if (!view || !maybeSave(view))
        return false;
    m_tabs->removeTab(index);
    view->deleteLater();
    if (m_tabs->count() == 0)
        showHome(true);
    return true;
}

bool MainWindow::closeAll()
{
    while (m_tabs->count() > 0)
        if (!closeTab(m_tabs->count() - 1))
            return false;
    return true;
}

void MainWindow::editPaste()
{
    const QImage img = QApplication::clipboard()->image();
    if (img.isNull()) {
        statusBar()->showMessage("The clipboard doesn't contain an image.", 3000);
        return;
    }
    CanvasView* v = currentView();
    if (!v) {
        pasteAsNewDocument();
        return;
    }
    v->finishTool();
    Document* d = v->document();
    // Paste where it was copied from if that fits, otherwise centred in view.
    QPoint at = m_pasteOrigin;
    if (!QRect(at, img.size()).intersects(QRect(QPoint(0, 0), d->size())) || img.size() != m_pasteSize)
        at = (v->visibleImageRect().center() - QPointF(img.width() / 2.0, img.height() / 2.0)).toPoint();
    ImageOps::pasteAsLayer(d, img.convertToFormat(QImage::Format_ARGB32_Premultiplied), at);
}

void MainWindow::editFill()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    bool ok = false;
    const QStringList items = {"Foreground Color", "Background Color", "Black", "50% Gray", "White"};
    const QString choice = QInputDialog::getItem(this, "Fill", "Contents:", items, 0, false, &ok);
    if (!ok)
        return;
    QColor c = choice == items[0] ? m_settings.foreground : choice == items[1] ? m_settings.background
             : choice == items[2] ? QColor(Qt::black) : choice == items[3] ? QColor(128, 128, 128) : QColor(Qt::white);
    if (!ImageOps::fillSelection(v->document(), c, 1.0, "Fill"))
        statusBar()->showMessage("Select a pixel layer to fill.", 3000);
}

template <typename Dialog>
void MainWindow::runAdjustment()
{
    CanvasView* v = currentView();
    if (!v || !AdjustmentDialog::canAdjust(v->document(), this))
        return;
    v->finishTool();
    Dialog dlg(v->document(), this);
    dlg.exec();
}

void MainWindow::pasteAsNewDocument()
{
    const QImage img = QApplication::clipboard()->image();
    if (img.isNull()) {
        statusBar()->showMessage("The clipboard doesn't contain an image.", 3000);
        return;
    }
    auto* doc = new Document(img, this);
    doc->setUntitledName(QString("Untitled-%1").arg(++m_untitledCounter));
    addDocument(doc, true);
}

// ---------------------------------------------------------------- state

CanvasView* MainWindow::currentView() const
{
    return static_cast<CanvasView*>(m_tabs->currentWidget());
}

void MainWindow::currentTabChanged()
{
    CanvasView* view = currentView();
    m_navigator->setView(view);
    m_layers->setDocument(view ? view->document() : nullptr);
    if (view) {
        m_history->setDocument(view->document());
        m_info->setDocumentInfo(view->document()->size(), view->document()->dpi());
        m_statusZoom->setText(zoomText(view->zoom()));
        m_statusSize->setText(QString("%1 x %2 px").arg(view->document()->width()).arg(view->document()->height()));
    } else {
        m_history->setDocument(nullptr);
        m_info->clearDocumentInfo();
        m_statusZoom->clear();
        m_statusSize->clear();
        m_statusPos->clear();
    }
    updateActions();
    updateWindowTitle();
}

void MainWindow::updateTabTitle(CanvasView* view)
{
    const int i = m_tabs->indexOf(view);
    if (i < 0)
        return;
    Document* d = view->document();
    const QString layerName = d->activeLayer() ? d->activeLayer()->name + ", " : QString();
    m_tabs->setTabText(i, QString("%1 @ %2 (%3RGB/8)%4").arg(d->displayName(), zoomText(view->zoom()), layerName,
                                                             d->isModified() ? "*" : ""));
}

void MainWindow::updateWindowTitle()
{
    CanvasView* v = currentView();
    if (!v)
        setWindowTitle("PhotoEditorPlus");
    else
        setWindowTitle(QString("%1%2 @ %3 - PhotoEditorPlus")
                           .arg(v->document()->displayName(), v->document()->isModified() ? "*" : "",
                                zoomText(v->zoom())));
}

void MainWindow::updateActions()
{
    const bool hasDoc = currentView() != nullptr;
    for (QAction* a : m_docActions)
        a->setEnabled(hasDoc);
    updateLayerActions();
}

void MainWindow::updateUndoActions()
{
    CanvasView* v = currentView();
    if (m_undoActions.size() < 2)
        return;
    Document* d = v ? v->document() : nullptr;
    QAction* undo = m_undoActions[0];
    QAction* redo = m_undoActions[1];
    undo->setEnabled(d && d->canUndo());
    redo->setEnabled(d && d->canRedo());
    undo->setText(d && d->canUndo() ? QString("Undo %1").arg(d->history()[size_t(d->historyIndex())].name) : "Undo");
    redo->setText(d && d->canRedo() ? QString("Redo %1").arg(d->history()[size_t(d->historyIndex() + 1)].name) : "Redo");
}

void MainWindow::updateLayerActions()
{
    updateUndoActions();
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    Layer* l = d->activeLayer();
    const bool hasLayer = l != nullptr;
    const bool hasBelow = hasLayer && l->indexInParent() > 0 && !l->parent->children[size_t(l->indexInParent() - 1)]->isGroup;
    m_layerActions.duplicate->setEnabled(hasLayer);
    m_layerActions.remove->setEnabled(hasLayer && d->layerCount() > 1);
    m_layerActions.group->setEnabled(hasLayer && !l->isBackground);
    m_layerActions.clip->setEnabled(hasLayer && !l->isBackground && l->indexInParent() > 0);
    m_layerActions.mergeDown->setEnabled(hasBelow);
}

void MainWindow::addRecentFile(const QString& path)
{
    QSettings s;
    QStringList recent = s.value("recentFiles").toStringList();
    recent.removeAll(path);
    recent.prepend(path);
    while (recent.size() > kMaxRecent)
        recent.removeLast();
    s.setValue("recentFiles", recent);
    QVariantMap times = s.value("recentTimes").toMap();
    times.insert(path, QDateTime::currentDateTime());
    for (auto it = times.begin(); it != times.end();)
        it = recent.contains(it.key()) ? std::next(it) : times.erase(it);
    s.setValue("recentTimes", times);
    rebuildRecentMenus();
}

void MainWindow::rebuildRecentMenus()
{
    const QStringList recent = QSettings().value("recentFiles").toStringList();
    m_recentMenu->clear();
    for (int i = 0; i < recent.size() && i < kMaxRecentMenu; ++i) {
        const QString path = recent[i];
        m_recentMenu->addAction(QFileInfo(path).fileName(), this, [this, path] { openFile(path); })->setToolTip(path);
    }
    QHash<QString, QDateTime> times;
    const QVariantMap stored = QSettings().value("recentTimes").toMap();
    for (auto it = stored.begin(); it != stored.end(); ++it)
        times.insert(it.key(), it.value().toDateTime());
    m_home->setRecentFiles(recent, times);
    if (recent.isEmpty()) {
        m_recentMenu->addAction("(none)")->setEnabled(false);
    } else {
        m_recentMenu->addSeparator();
        m_recentMenu->addAction("Clear Recent File List", this, [this] {
            QSettings().remove("recentFiles");
            rebuildRecentMenus();
        });
    }
}

void MainWindow::onCursorMoved(const QPoint& pos, bool inside)
{
    CanvasView* v = currentView();
    if (!v || !inside) {
        m_info->clearPixel();
        m_statusPos->clear();
        return;
    }
    m_info->setPixel(pos, v->document()->sampleColor(pos.x(), pos.y()));
    m_statusPos->setText(QString("X: %1  Y: %2").arg(pos.x()).arg(pos.y()));
}

// mode: 0 free, 1 scale, 2 rotate, 3 skew, 4 distort, 5 perspective
bool MainWindow::startTransform(int mode, bool selectionOnly)
{
    CanvasView* v = currentView();
    if (!v)
        return false;
    TransformTool* t = v->transformTool();
    if (t->active())
        return true;
    v->finishTool();
    if (!t->begin(TransformTool::Mode(mode), selectionOnly))
        return false;
    v->setTool(ToolId::Transform);
    m_optionsBar->setTool(ToolId::Transform);
    const auto val = t->values();
    m_optionsBar->setTransformValues(val.x, val.y, val.w, val.h, val.angle);
    return true;
}

// Rotate/flip straight from the menu: in a running transform it changes the box,
// otherwise it applies to the layer (or selected pixels) at once.
void MainWindow::quickTransform(int degrees, int flip)
{
    CanvasView* v = currentView();
    if (!v)
        return;
    TransformTool* t = v->transformTool();
    const bool wasActive = t->active();
    if (!wasActive && !startTransform(0, false))
        return;
    if (degrees)
        t->rotateBy(degrees);
    if (flip)
        t->flip(flip == 1);
    if (!wasActive)
        t->commit();
}

void MainWindow::onToolChanged(ToolId id)
{
    m_optionsBar->setTool(id);
    const ToolVariant& v = m_toolBox->currentEntry();
    if (v.id == id)
        m_optionsBar->setToolIcon(v.iconPath, v.name);
    m_optionsBar->refresh();
    for (int i = 0; i < m_tabs->count(); ++i)
        static_cast<CanvasView*>(m_tabs->widget(i))->setTool(id);
}

// ---------------------------------------------------------------- events

void MainWindow::closeEvent(QCloseEvent* event)
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (!maybeSave(static_cast<CanvasView*>(m_tabs->widget(i)))) {
            event->ignore();
            return;
        }
    }
    // Don't remember the panels as hidden just because the Home screen is showing.
    for (QWidget* w : m_hiddenForHome)
        if (w)
            w->show();
    m_hiddenForHome.clear();
    QSettings s;
    s.setValue("window/geometry", saveGeometry());
    s.setValue("window/state", saveState(kStateVersion));
    event->accept();
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event)
{
    if (event->mimeData()->hasUrls() || event->mimeData()->hasImage())
        event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* event)
{
    const QMimeData* md = event->mimeData();
    if (md->hasUrls()) {
        QStringList paths;
        for (const QUrl& url : md->urls())
            if (url.isLocalFile())
                paths << url.toLocalFile();
        openFiles(paths);
    } else if (md->hasImage()) {
        auto* doc = new Document(qvariant_cast<QImage>(md->imageData()), this);
        doc->setUntitledName(QString("Untitled-%1").arg(++m_untitledCounter));
        addDocument(doc, true);
    }
    event->acceptProposedAction();
}
