#include "MainWindow.h"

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
constexpr int kStateVersion = 1;
constexpr int kMaxRecent = 10;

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
    m_optionsBar = new OptionsBar(this);
    addToolBar(Qt::TopToolBarArea, m_optionsBar);

    connect(m_toolBox, &ToolBox::toolChanged, this, &MainWindow::onToolChanged);
    connect(m_optionsBar, &OptionsBar::actualPixelsRequested, this, [this] { if (auto* v = currentView()) v->actualPixels(); });
    connect(m_optionsBar, &OptionsBar::fitScreenRequested, this, [this] { if (auto* v = currentView()) v->fitOnScreen(); });
    connect(m_optionsBar, &OptionsBar::fillScreenRequested, this, [this] { if (auto* v = currentView()) v->fillScreen(); });
    connect(m_optionsBar, &OptionsBar::eyedropperRadiusChanged, this, [this](int r) {
        m_eyedropperRadius = r;
        for (int i = 0; i < m_tabs->count(); ++i)
            static_cast<CanvasView*>(m_tabs->widget(i))->setEyedropperRadius(r);
    });

    createDocks();
    createMenus();
    createStatusBar();
    m_layers->setContextActions({m_layerActions.duplicate, m_layerActions.remove, nullptr, m_layerActions.group,
                                 m_layerActions.clip, nullptr, m_layerActions.mergeDown, m_layerActions.flatten});

    ColorSwatches* sw = m_toolBox->swatches();
    connect(sw, &ColorSwatches::foregroundChanged, m_colorPanel, &ColorPanel::setColor);
    connect(m_colorPanel, &ColorPanel::colorEdited, sw, &ColorSwatches::setForeground);
    auto* swapShortcut = new QShortcut(QKeySequence("X"), this);
    connect(swapShortcut, &QShortcut::activated, sw, &ColorSwatches::swap);
    auto* resetShortcut = new QShortcut(QKeySequence("D"), this);
    connect(resetShortcut, &QShortcut::activated, sw, &ColorSwatches::reset);

    resetWorkspace();
    restoreSettings();
    rebuildRecentMenus();
    updateActions();
    updateWindowTitle();
}

// ---------------------------------------------------------------- setup

QWidget* MainWindow::createWelcomePage()
{
    auto* page = new QWidget(this);
    page->setStyleSheet("QWidget#welcome { background: #282828; }");
    page->setObjectName("welcome");

    auto* title = new QLabel("PhotoEditorPlus", page);
    title->setStyleSheet("font-size: 28px; font-weight: 300; color: #f0f0f0;");
    auto* subtitle = new QLabel("Create a new image or open one to get started. You can also drag files onto this window.", page);
    subtitle->setStyleSheet("color: #9a9a9a; font-size: 13px;");

    auto* newBtn = new QPushButton("New file…", page);
    auto* openBtn = new QPushButton("Open…", page);
    newBtn->setStyleSheet("QPushButton { background: #2d7de0; color: white; border: none; padding: 8px 22px; font-size: 13px; }"
                          "QPushButton:hover { background: #3b8cf0; }");
    openBtn->setStyleSheet("QPushButton { padding: 8px 22px; font-size: 13px; }");
    connect(newBtn, &QPushButton::clicked, this, &MainWindow::newDocument);
    connect(openBtn, &QPushButton::clicked, this, &MainWindow::openDialog);

    auto* buttons = new QHBoxLayout;
    buttons->addWidget(newBtn);
    buttons->addWidget(openBtn);
    buttons->addStretch();

    auto* recentLabel = new QLabel("Recent", page);
    recentLabel->setStyleSheet("color: #d8d8d8; font-size: 14px; margin-top: 18px;");
    m_welcomeRecent = new QListWidget(page);
    m_welcomeRecent->setStyleSheet("QListWidget { background: transparent; border: none; font-size: 13px; }"
                                   "QListWidget::item { padding: 6px; color: #c8c8c8; }"
                                   "QListWidget::item:hover { background: #333; }");
    m_welcomeRecent->setMaximumWidth(700);
    connect(m_welcomeRecent, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
        openFile(item->data(Qt::UserRole).toString());
    });
    connect(m_welcomeRecent, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        openFile(item->data(Qt::UserRole).toString());
    });

    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(60, 50, 60, 40);
    lay->setSpacing(10);
    lay->addWidget(title);
    lay->addWidget(subtitle);
    lay->addSpacing(12);
    lay->addLayout(buttons);
    lay->addWidget(recentLabel);
    lay->addWidget(m_welcomeRecent, 1);
    return page;
}

void MainWindow::createDocks()
{
    auto makeDock = [this](const QString& title, const QString& name, QWidget* w) {
        auto* d = new QDockWidget(title, this);
        d->setObjectName(name);
        d->setWidget(w);
        d->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable | QDockWidget::DockWidgetClosable);
        d->setMinimumWidth(240);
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
    addDockWidget(Qt::RightDockWidgetArea, m_colorDock);
    splitDockWidget(m_colorDock, m_infoDock, Qt::Vertical);
    splitDockWidget(m_infoDock, m_layersDock, Qt::Vertical);
    tabifyDockWidget(m_colorDock, m_navigatorDock);
    tabifyDockWidget(m_infoDock, m_historyDock);
    for (QDockWidget* d : docks)
        d->show();
    m_colorDock->raise();
    m_infoDock->raise();
    resizeDocks({m_colorDock, m_infoDock, m_layersDock}, {200, 170, 320}, Qt::Vertical);
    resizeDocks({m_colorDock}, {280}, Qt::Horizontal);
    m_toolBox->show();
    m_optionsBar->show();
}

void MainWindow::restoreSettings()
{
    QSettings s;
    if (!restoreGeometry(s.value("window/geometry").toByteArray()))
        resize(1400, 860);
    restoreState(s.value("window/state").toByteArray(), kStateVersion);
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
    placeholder(edit, "Undo", "Step 3", QKeySequence::Undo);
    placeholder(edit, "Redo", "Step 3", QKeySequence("Shift+Ctrl+Z"));
    edit->addSeparator();
    placeholder(edit, "Cut", "Step 3", QKeySequence::Cut);
    docAction(edit->addAction("&Copy", QKeySequence::Copy, this, &MainWindow::copyImage));
    edit->addAction("Paste as &New Document", QKeySequence("Ctrl+V"), this, &MainWindow::pasteAsNewDocument);
    edit->addSeparator();
    placeholder(edit, "Fill…", "Step 3", QKeySequence("Shift+F5"));
    placeholder(edit, "Free Transform", "Step 4", QKeySequence("Ctrl+T"));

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
    placeholder(adj, "Brightness/Contrast…", "Step 3");
    placeholder(adj, "Levels…", "Step 3", QKeySequence("Ctrl+L"));
    placeholder(adj, "Curves…", "Step 3", QKeySequence("Ctrl+M"));
    placeholder(adj, "Hue/Saturation…", "Step 3", QKeySequence("Ctrl+U"));
    image->addSeparator();
    placeholder(image, "Image Size…", "Step 3", QKeySequence("Alt+Ctrl+I"));
    placeholder(image, "Canvas Size…", "Step 3", QKeySequence("Alt+Ctrl+C"));
    placeholder(image, "Image Rotation", "Step 3");
    placeholder(image, "Crop", "Step 3");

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
    placeholder(select, "All", "Step 3", QKeySequence::SelectAll);
    placeholder(select, "Deselect", "Step 3", QKeySequence("Ctrl+D"));
    placeholder(select, "Inverse", "Step 3", QKeySequence("Shift+Ctrl+I"));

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
    auto* view = new CanvasView(doc, m_tabs);
    doc->setParent(view);
    view->setTool(m_toolBox->currentTool());
    view->setEyedropperRadius(m_eyedropperRadius);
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
    m_central->setCurrentWidget(m_tabs);
    m_history->setDocumentName(doc->displayName(), isNew);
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
        m_central->setCurrentIndex(0);
    return true;
}

bool MainWindow::closeAll()
{
    while (m_tabs->count() > 0)
        if (!closeTab(m_tabs->count() - 1))
            return false;
    return true;
}

void MainWindow::copyImage()
{
    if (auto* v = currentView())
        QApplication::clipboard()->setImage(v->document()->image());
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
        m_history->setDocumentName(view->document()->displayName(), view->document()->isUntitled());
        m_info->setDocumentInfo(view->document()->size(), view->document()->dpi());
        m_statusZoom->setText(zoomText(view->zoom()));
        m_statusSize->setText(QString("%1 x %2 px").arg(view->document()->width()).arg(view->document()->height()));
    } else {
        m_history->clear();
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

void MainWindow::updateLayerActions()
{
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
    rebuildRecentMenus();
}

void MainWindow::rebuildRecentMenus()
{
    const QStringList recent = QSettings().value("recentFiles").toStringList();
    m_recentMenu->clear();
    m_welcomeRecent->clear();
    for (const QString& path : recent) {
        m_recentMenu->addAction(QFileInfo(path).fileName(), this, [this, path] { openFile(path); })->setToolTip(path);
        auto* item = new QListWidgetItem(QString("%1    —    %2").arg(QFileInfo(path).fileName(), QFileInfo(path).path()),
                                         m_welcomeRecent);
        item->setData(Qt::UserRole, path);
    }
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

void MainWindow::onToolChanged(ToolId id)
{
    m_optionsBar->setTool(id);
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
