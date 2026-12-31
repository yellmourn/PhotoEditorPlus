#include "MainWindow.h"
#include "LessonCoach.h"
#include "cloud/CloudSync.h"
#include "ExportFiles.h"
#include "tools/FillTools.h"

#include "BoxFormats.h"
#include "PsdFormat.h"
#include "dialogs/AboutDialog.h"
#include "dialogs/MissingFontsDialog.h"
#include "Animation.h"
#include "CameraRaw.h"
#include "CameraRawPresets.h"
#include "PanelArea.h"
#include "CrashLog.h"
#include "ExtraFormats.h"
#include "panels/ScopePanels.h"
#include "panels/MaterialsPanel.h"
#include "panels/PixelArtPanel.h"
#include "panels/SpritePanel.h"
#include "panels/LibraryPanels.h"
#include "tools/AnnotateTools.h"
#include "WindowFrame.h"
#include "looks/Look.h"
#include "looks/TopBar.h"
#include "panels/LookPanels.h"
#include "UiStyle.h"
#include "Video.h"
#include "ContextTaskBar.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include "Actions.h"
#include "ColorProfiles.h"
#include "FileFormats.h"
#include "Channels.h"
#include "LayerAlign.h"

#include "dialogs/PreferencesDialog.h"
#include "dialogs/GuideLayoutDialog.h"
#include "panels/TypePanels.h"
#include <QKeyEvent>
#include "tools/TextTool.h"
#include "dialogs/ShortcutsDialog.h"
#include "Shortcuts.h"
#include "ai/AiCatalog.h"
#include "ai/AiEdit.h"
#include "Filters.h"
#include "Preferences.h"
#include <QPixmapCache>
#include "Theme.h"
#include "Versions.h"

#include "Pdf.h"
#include "HomePage.h"
#include "tools/TransformTool.h"
#include "tools/PuppetTool.h"
#include "tools/CageTool.h"
#include "tools/RelightTool.h"
#include "tools/BlurGalleryTool.h"
#include "SmartObject.h"
#include "SelectOps.h"
#include "dialogs/SelectDialogs.h"
#include "dialogs/EditDialogs.h"
#include "BrushLibrary.h"
#include "PsPresets.h"
#include "Patterns.h"
#include "panels/BrushPanels.h"
#include "panels/SwatchesPanel.h"
#include "TimeLapse.h"
#include "tools/PaintTool.h"
#include <algorithm>
#include <QInputDialog>
#include <QFormLayout>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QRadioButton>
#include <QPainter>
#include <QTimer>

#include "CanvasView.h"
#include "ColorSwatches.h"
#include "Clones.h"
#include "RawDecode.h"
#include "dialogs/ReferenceImageWindow.h"
#include "Document.h"
#include "NewDocumentDialog.h"
#include "Pages.h"
#include "minecraft/Addon.h"
#include "panels/PagesPanel.h"
#include "OptionsBar.h"
#include "ToolBox.h"
#include "panels/ColorPanel.h"
#include "panels/HistoryPanel.h"
#include "AutoSave.h"
#include "DocArea.h"
#include "panels/InfoPanel.h"
#include "panels/LayersPanel.h"
#include "panels/NavigatorPanel.h"
#include "ImageAssets.h"
#include "ImageOps.h"
#include "Resample.h"
#include "dialogs/AdjustmentDialogs.h"
#include "dialogs/SizeDialogs.h"
#include "tools/CropTool.h"
#include "Layer.h"
#include "formats/Jpeg2000.h"
#include "formats/LayeredFiles.h"
#include "model/ModelImport.h"
#include "model/ModelView.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDir>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFile>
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
#include <QSet>
#include <QShortcut>
#include <QStackedWidget>
#include <QDesktopServices>
#include <QStandardPaths>
#include <QUrl>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QVBoxLayout>

namespace {
constexpr int kStateVersion = 14;
constexpr int kMaxRecent = 40;     // shown on the Home screen
int maxRecentMenu() { return Preferences::get().recentFiles; } // File > Open Recent (Preferences)

QString zoomText(double z)
{
    return QString::number(z * 100.0, 'f', z < 0.1 ? 1 : (z < 1.0 ? 1 : 0)).remove(QRegularExpression("\\.0$")) + "%";
}

} // namespace

QString MainWindow::openFilter()
{
    QStringList patterns;
    for (const QByteArray& f : QImageReader::supportedImageFormats())
        patterns << "*." + QString::fromLatin1(f);
    patterns << "*.psd" << "*.psb" << "*.xcf";
    for (const QString& e : LayeredFiles::suffixes())
        patterns << "*." + e;
    for (const QString& e : ExtraFormats::readableSuffixes())
        if (!patterns.contains("*." + e))
            patterns << "*." + e;
    QStringList raw;
    for (const QString& e : ExtraFormats::rawSuffixes())
        raw << "*." + e;
    QStringList video;
    if (VideoIO::supported())
        for (const QString& v : VideoIO::readableSuffixes())
            video << "*." + v;
    patterns << video;
    QStringList models;
    for (const QString& e : ModelImport::suffixes())
        if (!patterns.contains("*." + e) && !raw.contains("*." + e))
            models << "*." + e;
    patterns << models;
    QStringList addons;
    for (const QString& e : Addon::suffixes())
        addons << "*." + e;
    patterns << addons;
    return QString("All Supported Files (%1);;Photoshop (*.psd *.psb);;PNG (*.png);;JPEG (*.jpg *.jpeg);;"
                   "%6;;Camera Raw (%3);;Textures (*.dds *.tga *.blp);;HEIC/AVIF (*.heic *.heif *.avif);;JPEG 2000 (*.%7);;3D Models (%4);;Minecraft (%5);;%2All Files (*)")
        .arg(patterns.join(' '), video.isEmpty() ? QString() : "Video (" + video.join(' ') + ");;", raw.join(' '), models.join(' '), addons.join(' '),
             LayeredFiles::fileFilter(), Jpeg2000::suffixes().join(" *."));
}

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent)
{
    setObjectName("MainWindow");
    setAcceptDrops(true);
    setDockOptions(AnimatedDocks | AllowTabbedDocks | AllowNestedDocks | GroupedDragging);
    setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);
    setDocumentMode(true);
    m_topBar = new TopBar(this);
    setMenuWidget(m_topBar);

    m_tabs = new DocArea(this);
    m_tabs->setShortcutSource(this);
    connect(m_tabs, &DocArea::tabCloseRequested, this, [this](int i) { closeTab(i); });
    connect(m_tabs, &DocArea::currentChanged, this, &MainWindow::currentTabChanged);

    m_central = new QStackedWidget(this);
    m_central->addWidget(createWelcomePage());
    m_central->addWidget(m_tabs);
    m_center = new QWidget(this);
    auto* center = new QVBoxLayout(m_center);
    center->setContentsMargins(0, 0, 0, 0);
    center->setSpacing(0);
    center->addWidget(m_central, 1);
    setCentralWidget(m_center);
    m_statusBar = QMainWindow::statusBar();

    m_toolBox = new ToolBox(this);
    addToolBar(Qt::LeftToolBarArea, m_toolBox);
    m_optionsBar = new OptionsBar(&m_settings, this);
    addToolBar(Qt::TopToolBarArea, m_optionsBar);

    connect(m_toolBox, &ToolBox::customizeRequested, this, &MainWindow::customizeToolbar);
    connect(m_toolBox, &ToolBox::toolChanged, this, &MainWindow::onToolChanged);
    connect(m_toolBox, &ToolBox::variantChosen, this, [this](ToolId id, int variant) {
        if (id == ToolId::RectMarquee)
            m_settings.marqueeShape = MarqueeShape(variant);
        if (id == ToolId::Type)
            m_settings.typeVariant = variant;
        if (id == ToolId::Pen)
            m_settings.penVariant = variant;
        if (id == ToolId::PathSelect)
            m_settings.pathSelectVariant = variant;
        if (id == ToolId::Shape)
            m_settings.shapeKind = variant;
        if (id == ToolId::Plugin)
            PyPlugins::setCurrentTool(variant);
    });
    connect(m_optionsBar, &OptionsBar::alignRequested, this, [this](int what) { alignLayers(what); });
    connect(m_optionsBar, &OptionsBar::shapeStyleEdited, this, [this] { applyShapeOptions(); });
    connect(m_optionsBar, &OptionsBar::pathOperationRequested, this, [this](int) { combineShapes(); });
    connect(m_optionsBar, &OptionsBar::homeRequested, this, [this] {
        // Toggle between the home screen and the open documents.
        showHome(m_central->currentWidget() == m_tabs);
    });
    m_optionsBar->viewTurn = [this] {
        CanvasView* v = currentView();
        return v ? std::pair<double, bool>(v->rotation(), v->flipped()) : std::pair<double, bool>(0, false);
    };
    connect(m_optionsBar, &OptionsBar::rotationRequested, this, [this](double a) { if (auto* v = currentView()) v->setRotation(a); });
    connect(m_optionsBar, &OptionsBar::flipViewRequested, this, [this](bool on) { if (auto* v = currentView()) v->setFlipped(on); });
    connect(m_optionsBar, &OptionsBar::perspectiveToolRequested, this, [this] { m_toolBox->selectTool(ToolId::PerspectiveGuide); });
    connect(m_optionsBar, &OptionsBar::actualPixelsRequested, this, [this] { if (auto* v = currentView()) v->actualPixels(); });
    connect(m_optionsBar, &OptionsBar::fitScreenRequested, this, [this] { if (auto* v = currentView()) v->fitOnScreen(); });
    connect(m_optionsBar, &OptionsBar::fillScreenRequested, this, [this] { if (auto* v = currentView()) v->fillScreen(); });
    connect(m_optionsBar, &OptionsBar::cropCommitRequested, this, [this] {
        if (auto* v = currentView())
            if (auto* crop = dynamic_cast<CropTool*>(v->currentTool()))
                crop->commit();
            else if (auto* pc = dynamic_cast<PerspectiveCropTool*>(v->currentTool()))
                pc->commit();
    });
    m_optionsBar->docProvider = [this]() -> Document* {
        CanvasView* v = currentView();
        return v ? v->document() : nullptr;
    };
    connect(m_optionsBar, &OptionsBar::annotationRequested, this, &MainWindow::annotationAction);
    connect(m_optionsBar, &OptionsBar::transformValuesEdited, this, [this](double x, double y, double w, double h, double a) {
        if (auto* v = currentView())
            v->transformTool()->setValues({x, y, w, h, a});
    });
    connect(m_optionsBar, &OptionsBar::warpToggled, this, [this](bool on) {
        auto* v = currentView();
        if (!v)
            return;
        TransformTool* t = v->transformTool();
        if (!t->setWarp(on)) {
            // The grid was changed: apply the warp, then carry on with a normal transform.
            const bool sel = t->selectionOnly();
            t->commit();
            startTransform(0, sel);
        }
    });
    connect(m_optionsBar, &OptionsBar::warpPresetEdited, this, [this](const TextWarp& w) {
        if (auto* v = currentView())
            if (w.style != WarpStyle::None)
                v->transformTool()->setWarpPreset(w);
    });
    connect(m_optionsBar, &OptionsBar::transformCommitRequested, this, [this] { if (auto* v = currentView()) v->transformTool()->commit(); });
    connect(m_optionsBar, &OptionsBar::gradientEdited, this, [this] {
        if (CanvasView* v = currentView())
            if (auto* g = dynamic_cast<GradientTool*>(v->currentTool()))
                g->settingsChanged();
        if (m_gradientsPanel)
            m_gradientsPanel->reload();
    });
    connect(m_optionsBar, &OptionsBar::selectAndMaskRequested, this, [this] { selectAndMask(); });
    connect(m_optionsBar, &OptionsBar::puppetRequested, this, [this](int what) {
        CanvasView* v = currentView();
        if (!v)
            return;
        PuppetTool* t = v->puppetTool();
        if (what == 0)
            t->optionsChanged();
        else if (what == 1)
            t->removeAllPins();
        else if (what == 2)
            t->cancel();
        else
            t->apply();
    });
    connect(m_optionsBar, &OptionsBar::relightRequested, this, [this](int what) {
        CanvasView* v = currentView();
        if (!v)
            return;
        RelightTool* t = v->relightTool();
        if (what == 0) {
            if (m_settings.relight.value("depth").toBool())
                ensureDepthMap(v->document());
            t->optionsChanged();
        }
        else if (what == 2)
            t->cancel();
        else
            t->apply();
    });
    connect(m_optionsBar, &OptionsBar::cageRequested, this, [this](int what) {
        CanvasView* v = currentView();
        if (!v)
            return;
        CageTool* t = v->cageTool();
        if (what == 0)
            t->optionsChanged();
        else if (what == 1)
            t->reset();
        else if (what == 2)
            t->cancel();
        else
            t->apply();
    });
    connect(m_optionsBar, &OptionsBar::blurGalleryRequested, this, [this](int what) {
        CanvasView* v = currentView();
        if (!v)
            return;
        BlurGalleryTool* t = v->blurGalleryTool();
        if (what == 0)
            t->optionsChanged();
        else if (what == 1)
            t->removeAllPins();
        else if (what == 2)
            t->cancel();
        else
            t->apply();
    });
    connect(m_optionsBar, &OptionsBar::transformCancelRequested, this, [this] { if (auto* v = currentView()) v->transformTool()->cancel(); });
    connect(m_optionsBar, &OptionsBar::cropCancelRequested, this, [this] {
        if (auto* v = currentView())
            if (auto* crop = dynamic_cast<CropTool*>(v->currentTool()))
                crop->cancel();
            else if (auto* pc = dynamic_cast<PerspectiveCropTool*>(v->currentTool()))
                pc->cancel();
    });

    createDocks();
    createMenus();
    WindowFrame::install(this, m_topBar);
    createStatusBar();
    setupCloud();
    connect(m_layers, &LayersPanel::contextMenuRequested, this, &MainWindow::showLayerContextMenu);

    ColorSwatches* sw = m_toolBox->swatches();
    connect(sw, &ColorSwatches::foregroundChanged, m_colorPanel, &ColorPanel::setColor);
    connect(sw, &ColorSwatches::foregroundChanged, this, [this](const QColor& c) { m_settings.foreground = c; });
    connect(sw, &ColorSwatches::backgroundChanged, this, [this](const QColor& c) { m_settings.background = c; });
    connect(sw, &ColorSwatches::foregroundChanged, m_colorWheel, &ColorWheelPanel::setColor);
    connect(m_colorWheel, &ColorWheelPanel::colorEdited, sw, &ColorSwatches::setForeground);
    connect(m_pixelPanel, &PixelArtPanel::colorPicked, sw, &ColorSwatches::setForeground);
    connect(sw, &ColorSwatches::foregroundChanged, m_pixelPanel, &PixelArtPanel::refresh);
    connect(sw, &ColorSwatches::foregroundChanged, this, [this] { // choosing a color puts the material down
        if (!m_settings.paintMaterial.isEmpty())
            m_materialsPanel->take({});
    });
    connect(m_colorWheel, &ColorWheelPanel::backgroundPicked, sw, &ColorSwatches::setBackground);
    connect(m_colorPanel, &ColorPanel::colorEdited, sw, &ColorSwatches::setForeground);
    connect(sw, &ColorSwatches::foregroundChanged, m_swatches, &SwatchesPanel::setForeground);
    connect(m_swatches, &SwatchesPanel::foregroundPicked, sw, &ColorSwatches::setForeground);
    connect(m_swatches, &SwatchesPanel::backgroundPicked, sw, &ColorSwatches::setBackground);
    auto brushChanged = [this] {
        m_optionsBar->refresh();
        m_brushes->refresh();
        m_brushSettings->refresh();
        if (CanvasView* v = currentView())
            v->viewport()->update();
    };
    connect(m_brushes, &BrushesPanel::brushChanged, this, brushChanged);
    connect(m_brushes, &BrushesPanel::importRequested, this, [this] { importPresets({}, PsPresets::Brushes); });
    connect(m_optionsBar, &OptionsBar::brushPicked, this, brushChanged);
    connect(m_brushSettings, &BrushSettingsPanel::brushChanged, this, [this] {
        m_optionsBar->refresh();
        m_brushes->refresh();
        if (CanvasView* v = currentView())
            v->viewport()->update();
    });
    connect(m_optionsBar, &OptionsBar::typeCharEdited, this, &MainWindow::applyTypeChar);
    connect(m_optionsBar, &OptionsBar::typeParaEdited, this, &MainWindow::applyTypePara);
    connect(m_optionsBar, &OptionsBar::typeAntiAliasEdited, this, &MainWindow::applyTypeAntiAlias);
    connect(m_optionsBar, &OptionsBar::typeOrientationToggled, this, &MainWindow::toggleTypeOrientation);
    connect(m_optionsBar, &OptionsBar::warpTextRequested, this, &MainWindow::warpText);
    connect(m_optionsBar, &OptionsBar::typePanelsRequested, this, &MainWindow::showTypePanels);
    connect(m_optionsBar, &OptionsBar::typeCommitRequested, this, [this] { if (auto* t = editingTextTool()) t->commit(); });
    connect(m_optionsBar, &OptionsBar::typeCancelRequested, this, [this] { if (auto* t = editingTextTool()) t->cancel(); });
    connect(m_optionsBar, &OptionsBar::brushSettingsRequested, this, [this] {
        showPanel(m_brushSettingsDock);
    });
    createStyleActions(sw); // X, D, Ctrl+F, F (keys change with the workspace style)

    registerPanels();
    createLooks();
    prepareLook(Preferences::get().uiStyle);
    resetWorkspace();
    restoreSettings();
    connect(m_optionsBar, &OptionsBar::searchRequested, this, &MainWindow::showCommandSearch);
    connect(m_toolBox, &ToolBox::quickMaskRequested, this, [this] {
        if (m_quickMaskAction && m_quickMaskAction->isEnabled())
            m_quickMaskAction->trigger();
        if (CanvasView* v = currentView())
            m_toolBox->setQuickMaskChecked(v->document()->quickMask());
    });
    connect(m_toolBox, &ToolBox::screenModeRequested, this, [this] { setScreenMode(m_screenMode + 1); });
    rebuildRecentMenus();
    Shortcuts::registerMenus(menuBar());
    tidyMenus();
    updateAiActions();
    {
        // The workspace style: laid out afresh only when it changed (e.g. picked in the installer).
        const int style = Preferences::get().uiStyle;
        // The other styles were drawn anew once (looks/): lay them out afresh then too.
        const bool newLook = style != UiStyle::Standard && QSettings().value("ui/lookVersion", 0).toInt() < 2;
        QSettings().setValue("ui/lookVersion", 2);
        applyUiStyle(style, newLook || QSettings().value("ui/appliedStyle", 0).toInt() != style);
    }
    if (qEnvironmentVariableIsSet("PEP_DUMP_MENUS")) {
        // Developer aid: every menu command id with its keys (used to write the style shortcut tables).
        QFile f(qEnvironmentVariable("PEP_DUMP_MENUS"));
        if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
            QTextStream out(&f);
            for (const auto& c : Shortcuts::menuCommands()) {
                QStringList k;
                for (const QKeySequence& q : c.standard)
                    k << q.toString(QKeySequence::PortableText);
                out << c.id << "\t" << k.join(", ") << "\n";
            }
        }
    }
    setUpPlugins();
    installActionRecorder();
    m_touchUi = Preferences::get().touchUi;
    connect(Preferences::instance(), &Preferences::changed, this, [this] {
        updateAiActions();
        if (Preferences::get().uiStyle != m_appliedStyle)
            applyUiStyle(Preferences::get().uiStyle, true);
        Theme::apply(*qApp);
        if (m_touchUi != Preferences::get().touchUi) {
            m_touchUi = !m_touchUi;
            m_toolBox->reloadGroups();
        }
        QPixmapCache::clear();
        rebuildRecentMenus();
        for (int i = 0; i < m_tabs->count(); ++i)
            if (auto* v = qobject_cast<CanvasView*>(m_tabs->widget(i)))
                v->viewport()->update();
    });
    showHome(true);
    updateActions();
    updateWindowTitle();
}

// ---------------------------------------------------------------- setup

QWidget* MainWindow::createWelcomePage()
{
    m_home = new HomePage(this);
    connect(m_home, &HomePage::newFileRequested, this, &MainWindow::newDocument);
    connect(m_home, &HomePage::templatesRequested, this, &MainWindow::newFromTemplate);
    connect(m_home, &HomePage::openRequested, this, &MainWindow::openDialog);
    connect(m_home, &HomePage::updateRequested, this, [this] { checkForUpdates(); });
    connect(m_home, &HomePage::browseRequested, this, [this] { browsePhotos(); });
    connect(m_home, &HomePage::lessonsRequested, this, [this] { showLessons(); });
    connect(m_home, &HomePage::cloudRequested, this, [this] { openFromCloud(); });
    connect(m_home, &HomePage::openFileRequested, this, [this](const QString& path) { openFile(path); });
    connect(m_home, &HomePage::backRequested, this, [this] { showHome(false); });
    connect(m_home, &HomePage::versionsRequested, this, [this](const QString& path) { versionHistory(path); });
    connect(m_home, &HomePage::clearRecentRequested, this, &MainWindow::clearRecent);
    connect(m_home, &HomePage::removeRecentRequested, this, [this](const QString& path) {
        QSettings s;
        QStringList recent = s.value("recentFiles").toStringList();
        recent.removeAll(path);
        s.setValue("recentFiles", recent);
        // Later: the list this came from is rebuilt.
        QTimer::singleShot(0, this, [this] { rebuildRecentMenus(); });
        statusBar()->showMessage("Removed from Recent. The file itself is still there.", 4000);
    });
    return m_home;
}

// The Home screen hides the tools and panels (like the familiar editor) and brings
// them back when a document is shown.
void MainWindow::showHome(bool on, bool asked)
{
    if (!on && m_tabs->count() == 0)
        return; // nothing else to show
    if (on && !asked && Look::style() == UiStyle::Gimp && m_tabs->count() == 0) {
        // That style keeps its tools and panels around an empty window.
        m_central->setCurrentWidget(m_emptyPage);
        leaveHome();
        statusBar()->hide();
        return;
    }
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
        if (m_panelArea)
            m_panelArea->setSuspended(true);
        m_homeHiding = true;
    } else {
        m_central->setCurrentWidget(m_tabs);
        leaveHome();
        if (Look::style() == UiStyle::Gimp)
            statusBar()->show(); // (the empty window had none)
    }
}

void MainWindow::leaveHome()
{
    if (!m_homeHiding)
        return;
    m_homeHiding = false;
    for (QWidget* w : m_hiddenForHome)
        if (w)
            w->show();
    m_hiddenForHome.clear();
    statusBar()->show();
    if (m_panelArea)
        m_panelArea->setSuspended(false);
}

QList<QWidget*> MainWindow::workspaceWidgets() const
{
    QList<QWidget*> list = {m_styleBar, m_optionsBar, m_panelAreaDock, m_leftDock, m_timelineDock};
    if (!toolsInPanel())
        list << m_toolBox;
    list.removeAll(nullptr);
    return list;
}

QList<QDockWidget*> MainWindow::allDocks() const
{
    QList<QDockWidget*> list = {m_colorDock, m_swatchesDock, m_navigatorDock, m_infoDock, m_historyDock, m_brushesDock,
            m_brushSettingsDock, m_layersDock, m_characterDock, m_paragraphDock, m_propertiesDock, m_compsDock, m_pathsDock,
            m_channelsDock, m_actionsDock, m_timelineDock, m_adjustmentsDock};
    list << m_libraryDocks;
    return list;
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
    {
        // Linked smart objects follow their files: look for changed files every two seconds.
        auto* linkTimer = new QTimer(this);
        connect(linkTimer, &QTimer::timeout, this, [this] { checkLinkedFiles(); });
        linkTimer->start(2000);
    }
    m_autoSave = new AutoSave(this);
    connect(m_autoSave, &AutoSave::saved, this, [this](const QString& name) {
        statusBar()->showMessage("Recovery information saved for " + name, 3000);
    });
    m_history = new HistoryPanel(this);
    connect(m_history, &HistoryPanel::newDocumentRequested, this, [this](Document* doc) {
        if (doc)
            addDocument(doc, true);
    });
    m_layers = new LayersPanel(this);
    m_colorDock = makeDock("Color", "ColorDock", m_colorPanel);
    m_navigatorDock = makeDock("Navigator", "NavigatorDock", m_navigator);
    m_infoDock = makeDock("Info", "InfoDock", m_info);
    m_historyDock = makeDock("History", "HistoryDock", m_history);
    m_layersDock = makeDock("Layers", "LayersDock", m_layers);
    m_swatches = new SwatchesPanel(this);
    m_brushes = new BrushesPanel(&m_settings, this);
    m_brushSettings = new BrushSettingsPanel(&m_settings, this);
    m_swatchesDock = makeDock("Swatches", "SwatchesDock", m_swatches);
    m_brushesDock = makeDock("Brushes", "BrushesDock", m_brushes);
    m_brushSettingsDock = makeDock("Brush Settings", "BrushSettingsDock", m_brushSettings);
    m_character = new CharacterPanel(this);
    m_paragraph = new ParagraphPanel(this);
    m_characterDock = makeDock("Character", "CharacterDock", m_character);
    m_paragraphDock = makeDock("Paragraph", "ParagraphDock", m_paragraph);
    connect(m_layers, &LayersPanel::editRecipeRequested, this, [this](Layer* l) { editRecipe(l); });
    connect(m_layers, &LayersPanel::editTextRequested, this, [this](Layer* l) {
        CanvasView* v = currentView();
        if (!v)
            return;
        m_toolBox->selectTool(ToolId::Type);
        if (TextTool* t = v->textTool()) {
            t->startEditing(l, 0);
            // Select all the text, like the familiar editor.
            QKeyEvent selectAll(QEvent::KeyPress, Qt::Key_A, Qt::ControlModifier);
            t->key(&selectAll);
        }
        v->setFocus();
    });
    createLayerDocks(makeDock);
    createWorkspaceDocks(makeDock);
    createLibraryDocks(makeDock);
    connect(m_character, &CharacterPanel::charEdited, this, &MainWindow::applyTypeChar);
    connect(m_character, &CharacterPanel::antiAliasEdited, this, &MainWindow::applyTypeAntiAlias);
    connect(m_paragraph, &ParagraphPanel::paraEdited, this, &MainWindow::applyTypePara);
}

// Panels grouped in tabs show only their tabs (no extra title bar), like the familiar
// editor; a panel on its own keeps its title bar so it can still be dragged.
void MainWindow::updateDockTitles()
{
    if (m_homeHiding)
        return; // hidden panels don't report their tab groups
    for (QDockWidget* d : allDocks()) {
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
    // Earlier versions kept the last text typed in the AI windows.
    for (const char* key : {"ai/lastPrompt", "ai/lastNegative", "ai/lastChange", "ai/lastGlass"})
        s.remove(key);
    if (!restoreGeometry(s.value("window/geometry").toByteArray()))
        resize(1400, 860);
    // For a window that will open filling the screen, Qt (6.5 and later) keeps a copy of the saved layout and puts it back
    // once the window has its real size. The workspace style has moved bars and panels by then, and that copy doesn't know
    // about it: bars without a place, or a crash. So the window counts as a normal one while its layout is read.
    const Qt::WindowStates filling = windowState();
    setWindowState(filling & ~(Qt::WindowMaximized | Qt::WindowFullScreen));
    restoreState(s.value("window/state").toByteArray(), kStateVersion);
    setWindowState(filling);
    m_panelArea->setLocked(s.value("workspace/locked", false).toBool());
    const QJsonDocument panels = QJsonDocument::fromJson(s.value("panels/layout").toByteArray());
    // (In the Paint.NET style all panels are floating: a layout without any column.)
    const bool some = !panels.object()["columns"].toArray().isEmpty() || !panels.object()["floaters"].toArray().isEmpty();
    if (panels.isObject() && s.value("panels/version").toInt() == kStateVersion && some)
        m_panelArea->setLayoutJson(panels.object());
    s.setValue("panels/version", kStateVersion);
    m_panelAreaDock->show();
    updateDockTitles();
}

void MainWindow::createMenus()
{
    QMenuBar* mb = menuBar();
    auto docAction = [this](QAction* a) { m_docActions << a; return a; };

    // File
    QMenu* file = mb->addMenu("&File");
    file->addAction("&New…", QKeySequence::New, this, &MainWindow::newDocument);
    file->addAction("New from &Template…", this, &MainWindow::newFromTemplate)->setProperty("pepSelfRecord", true);
    file->addAction("&Open…", QKeySequence::Open, this, &MainWindow::openDialog);
    file->addAction("Browse P&hotos…", QKeySequence("Alt+Ctrl+O"), this, [this] { browsePhotos(); })->setProperty("pepSelfRecord", true);
    file->addAction("Open from Cloud…", this, [this] { openFromCloud(); })->setProperty("pepSelfRecord", true);
    file->addAction("Open in Camera Raw…", this, [this] {
        QStringList pats{"*.jpg", "*.jpeg", "*.png", "*.tif", "*.tiff", "*.webp", "*.heic", "*.heif", "*.avif", "*.jxl"};
        for (const QString& s : ExtraFormats::rawSuffixes())
            pats << "*." + s;
        openInCameraRaw(QFileDialog::getOpenFileNames(this, "Open in Camera Raw", {}, "Photos (" + pats.join(' ') + ")"));
    });
    m_recentMenu = file->addMenu("Open &Recent");
    file->addSeparator();
    docAction(file->addAction("Place Em&bedded…", this, [this] { placeEmbedded(); }));
    docAction(file->addAction("Place Lin&ked…", this, [this] { placeEmbedded(true); }));
    QMenu* importMenu = file->addMenu("&Import");
    importMenu->addAction("Video Frames to Layers…", this, [this] { importVideo(); });
    importMenu->addAction("Audio…", this, [this] { addAudio(); });
    importMenu->addSeparator();
    importMenu->addAction("Screenshot…", this, [this] { makerCommand("screenshot"); });
    importMenu->addAction("Webcam…", this, [this] { makerCommand("webcam"); });
    importMenu->addAction("Scanner…", this, [this] { makerCommand("scanner"); });
    importMenu->addSeparator();
    importMenu->addAction("Presets from Photoshop…", this, [this] { importPresets(); })->setProperty("pepSelfRecord", true);
    file->addSeparator();
    docAction(file->addAction("&Close", QKeySequence("Ctrl+W"), this, [this] { closeTab(m_tabs->currentIndex()); }));
    docAction(file->addAction("Close A&ll", QKeySequence("Alt+Ctrl+W"), this, [this] { closeAll(); }));
    file->addSeparator();
    docAction(file->addAction("&Save", QKeySequence::Save, this, [this] { saveDocument(currentView()); }));
    docAction(file->addAction("Save &As…", QKeySequence("Shift+Ctrl+S"), this, [this] { saveDocumentAs(currentView(), false); }));
    docAction(file->addAction("Save a Cop&y…", QKeySequence("Alt+Ctrl+S"), this, [this] { saveDocumentAs(currentView(), true); }));
    docAction(file->addAction("Save to Cloud…", this, [this] { saveToCloud(currentView()); }))->setProperty("pepSelfRecord", true);
    docAction(file->addAction("Save as Te&mplate…", this, &MainWindow::saveAsTemplate))->setProperty("pepSelfRecord", true);
    docAction(file->addAction("Re&vert", QKeySequence("F12"), this, [this] { revertDocument(); }));
    file->addAction("Version Histor&y…", this, [this] { versionHistory(); })->setProperty("pepSelfRecord", true);
    file->addSeparator();
    createExportMenu(file);
    createModelMenu(file);
    createAddonMenu(file);
    createTimeLapseUi(file);
    createGenerateMenu(file);
    file->addSeparator();
    QMenu* automate = file->addMenu("A&utomate");
    automate->addAction("&Batch…", this, &MainWindow::batchDialog);
    automate->addAction("Create &Droplet…", this, [this] { createDroplet(); });
    automate->addSeparator();
    automate->addAction("Contact Sheet…", this, [this] { contactSheet(); });
    docAction(automate->addAction("Crop and Straighten Photos", this, [this] { cropAndStraighten(); }));
    docAction(automate->addAction("Fit Image…", this, [this] { fitImage(); }));
    automate->addAction("Photomerge…", this, [this] { photomerge(); });
    automate->addAction("Merge to HDR…", this, [this] { mergeToHdr(); });
    automate->addAction("Best Faces for Group Photo…", this, [this] { groupPhoto(); })->setToolTip("From several shots of the same people: the best face of each, in one photo");
    automate->addAction("Collage…", this, [this] { makerCommand("collage"); })->setToolTip("Several photos on one page");
    automate->addAction("Sticker Maker…", this, [this] { makerCommand("stickers"); })->setToolTip("Pictures with a white border and a cut line, on sheets for Cricut and other cutting machines");
    automate->addAction("Sprite Sheet…", this, [this] { spriteSheet(); })->setToolTip("Many pictures on one sheet, with a list for games and web pages");
    docAction(automate->addAction("Split Sprite Sheet…", this, [this] { splitSpriteSheet(); }))->setToolTip("The pictures of a sheet as layers, an animation or files");
    docAction(automate->addAction("Mockup…", this, [this] { makerCommand("mockup"); }))->setToolTip("Shows your design on a shirt, a mug, a phone, a framed poster...");
    docAction(automate->addAction("Craft Pattern…", this, [this] { makerCommand("craft"); }))->setToolTip("Paint by number, a coloring page or a cross-stitch chart from your picture");
    automate->addAction("Sort a Photo Shoot…", this, [this] { sortShoot(); })->setToolTip("Finds blurry photos, closed eyes and near-duplicates, and suggests the best ones");
    automate->addAction("Stack Night Sky Photos…", this, [this] { stackNightSky(); });
    QMenu* scripts = file->addMenu("Scr&ipts");
    scripts->addAction("Image Processor…", this, [this] { imageProcessor(); });
    scripts->addSeparator();
    scripts->addAction("Load Files into Stack…", this, [this] { loadFilesIntoStack(); });
    scripts->addAction("Load Multiple Images into a Stack (focus stack)…", this, [this] { loadFilesIntoStack(true); });
    scripts->addSeparator();
    docAction(scripts->addAction("Export Layers to Files…", this, [this] { exportToFiles(2); }));
    scripts->addSeparator();
    scripts->addAction("Browse… (run a script file)", this, [this] { runScriptFile(QString()); })->setProperty("pepSelfRecord", true);
    m_scriptsMenu = scripts;
    file->addSeparator();
    createPrintMenu(file);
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
    redo->setShortcuts({QKeySequence("Shift+Ctrl+Z")}); // Ctrl+Y is Proof Colors
    m_undoActions = {undo, redo};
    docAction(edit->addAction("Fa&de…", QKeySequence("Shift+Ctrl+F"), this, [this] { fadeLastStep(); }));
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
        m_pasteProfile = Channels::setup(v->document()).icc;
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
        m_pasteProfile = Channels::setup(v->document()).icc;
    }));
    docAction(edit->addAction("Copy Merged", QKeySequence("Shift+Ctrl+C"), this, [this] {
        auto* v = currentView();
        if (!v) return;
        QPoint at;
        const QImage img = ImageOps::copySelection(v->document(), true, &at);
        QApplication::clipboard()->setImage(img.convertToFormat(QImage::Format_ARGB32));
        m_pasteOrigin = at;
        m_pasteSize = img.size();
        m_pasteProfile = Channels::setup(v->document()).icc;
    }));
    edit->addAction("&Paste", QKeySequence::Paste, this, &MainWindow::editPaste);
    {
        QMenu* special = edit->addMenu("Paste Special");
        docAction(special->addAction("Paste in Place", QKeySequence("Shift+Ctrl+V"), this, [this] { pasteSpecial(0); }));
        docAction(special->addAction("Paste Into", QKeySequence("Alt+Shift+Ctrl+V"), this, [this] { pasteSpecial(1); }));
        docAction(special->addAction("Paste Outside", this, [this] { pasteSpecial(2); }));
    }
    edit->addAction("Paste as &New Document", this, &MainWindow::pasteAsNewDocument);
    edit->addSeparator();
    docAction(edit->addAction("&Fill…", QKeySequence("Shift+F5"), this, &MainWindow::editFill));
    docAction(edit->addAction("Sky Replacement…", this, [this] { skyReplacement(); }));
    docAction(edit->addAction("Content-Aware Fill…", this, [this] { contentAwareFillDialog(); }));
    docAction(edit->addAction("Remove Selected Area", this, [this] { aiRemoveSelection(); }))
        ->setToolTip("Takes away what's selected and fills it in (offline AI when installed, otherwise Content-Aware)");
    m_aiActions << docAction(edit->addAction("Generative Fill…", this, [this] { aiGenerate(false); }));
    m_aiActions.last()->setData(QString(AiCatalog::kGenerate));
    // "runtime": shown when the AI helper is installed; the command itself says which pack it needs.
    m_aiActions << docAction(edit->addAction("Describe a Change…", this, [this] { aiDescribeChange(false); }));
    m_aiActions.last()->setData("runtime");
    m_aiActions.last()->setToolTip("Changes the picture from a sentence, for example \"make the car green\"");
    m_aiActions << docAction(edit->addAction("Draw a Change…", this, [this] { aiDrawChange(); }));
    m_aiActions.last()->setData("runtime");
    m_aiActions.last()->setToolTip("Draw arrows, colors and rough shapes on the picture, and the AI follows them");
    m_aiActions << docAction(edit->addAction("Harmonize", this, [this] { aiHarmonize(); }));
    m_aiActions.last()->setData(QString(AiCatalog::kHarmonize));
    m_aiActions.last()->setToolTip("Matches a pasted object's colors and light to the picture around it");
    m_aiActions << docAction(edit->addAction("Rotate Object…", this, [this] { aiRotateObject(); }));
    m_aiActions.last()->setData("runtime");
    m_aiActions.last()->setToolTip("Turns a flat object as if it were 3D");
    m_aiActions << docAction(edit->addAction("Remove Reflections…", this, [this] { aiDescribeChange(true); }));
    m_aiActions.last()->setData("runtime");
    m_aiActions << docAction(edit->addAction("Split into Layers…", this, [this] { splitIntoLayers(); }));
    m_aiActions.last()->setData("runtime");
    m_aiActions.last()->setToolTip("Takes a flat picture apart: text, people and things get layers of their own, and what was behind them is filled in");
    docAction(edit->addAction("Find Distractions…", this, [this] { findDistractions(); }))
        ->setToolTip("Finds people in the background, clutter and wires, and takes away the ones you tick");
    docAction(edit->addAction("Hide Private Things…", this, [this] { makerCommand("hide"); }))
        ->setToolTip("Finds faces, license plates and words in a photo, and blurs the ones you choose before you share it");
    docAction(edit->addAction("Remove Wires and Power Lines…", this, [this] { runFilter("removeWires", true); }));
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
    docAction(edit->addAction("Stro&ke…", this, &MainWindow::editStroke));
    edit->addSeparator();
    docAction(edit->addAction("Check Spelling…", this, &MainWindow::checkSpelling));
    docAction(edit->addAction("Find and Replace Text…", this, &MainWindow::findReplaceText));
    edit->addSeparator();
    docAction(edit->addAction("Define Brush Preset…", this, &MainWindow::defineBrush));
    docAction(edit->addAction("Define Pattern…", this, &MainWindow::definePattern));
    docAction(edit->addAction("Define Custom Shape…", this, &MainWindow::defineCustomShape));
    edit->addSeparator();
    createColorEditActions(edit);
    edit->addSeparator();
    edit->addAction("Customize Toolbar…", this, [this] { customizeToolbar(); });
    edit->addAction("Keyboard Shortcuts…", QKeySequence("Alt+Shift+Ctrl+K"), this, [this] {
        ShortcutsDialog dlg(this);
        if (dlg.exec() == QDialog::Accepted && dlg.toolsChanged())
            m_toolBox->rebuildShortcuts();
    });
    QMenu* prefs = edit->addMenu("Pre&ferences");
    const QStringList pages = PreferencesDialog::pageNames();
    for (int i = 0; i < pages.size(); ++i) {
        QAction* a = prefs->addAction(pages[i] + "…", this, [this, i] { showPreferences(i); });
        if (i == 0)
            a->setShortcut(QKeySequence("Ctrl+K"));
        if (i == 0)
            prefs->addSeparator();
    }
    edit->addSeparator();
    docAction(edit->addAction("Content-Aware Scale…", QKeySequence("Alt+Shift+Ctrl+C"), this, [this] { contentAwareScaleDialog(); }));
    docAction(edit->addAction("Auto-Align Layers…", this, [this] { autoAlignLayers(); }));
    docAction(edit->addAction("Auto-Blend Layers…", this, [this] { autoBlendLayers(); }));
    docAction(edit->addAction("Puppet Warp", this, [this] { startPuppetWarp(); }))->setProperty("pepSelfRecord", true);
    docAction(edit->addAction("Cage Warp", this, [this] { startCageWarp(); }))->setProperty("pepSelfRecord", true);
    docAction(edit->addAction("Perspective Warp", this, [this] { perspectiveWarp(); }));
    docAction(edit->addAction("Free &Transform", QKeySequence("Ctrl+T"), this, [this] { startTransform(0, false); }));
    QMenu* tr = edit->addMenu("Transfor&m");
    const char* trNames[] = {"Scale", "Rotate", "Skew", "Distort", "Perspective", "Warp"};
    for (int i = 0; i < 6; ++i)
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
    createModeMenu(mode);
    image->addSeparator();
    QMenu* adj = image->addMenu("Adjustments");
    createAdjustmentsMenu(adj);
    image->addSeparator();
    createAutoActions(image);
    image->addSeparator();
    createCalcActions(image);
    image->addSeparator();
    docAction(image->addAction("&Duplicate…", this, [this] { duplicateImage(); }));
    docAction(image->addAction("Image Size…", QKeySequence("Alt+Ctrl+I"), this, [this] {
        auto* v = currentView();
        if (!v) return;
        v->finishTool();
        Document* d = v->document();
        QSize size = d->size();
        ImageOps::ResizeOptions o;
        bool resample = true;
        QJsonObject rec;
        if (ActionManager::get().takePlayback(&rec)) {
            size = QSize(rec.value("w").toInt(), rec.value("h").toInt());
            // (older recordings only say smooth or not)
            o.method = rec.contains("method") ? rec.value("method").toInt()
                                              : rec.value("smooth").toBool(true) ? int(Resample::Automatic) : int(Resample::Nearest);
            o.noiseReduction = rec.value("noise").toInt();
            o.scaleStyles = rec.value("styles").toBool(true);
            o.dpi = rec.value("dpi").toDouble();
            resample = rec.value("resample").toBool(true);
        } else {
            ImageSizeDialog dlg(d->size(), d->dpi(), d->composite8(), this);
            if (dlg.exec() != QDialog::Accepted)
                return;
            size = dlg.newSize();
            o.method = dlg.method();
            o.noiseReduction = dlg.noiseReduction();
            o.scaleStyles = dlg.scaleStyles();
            o.dpi = dlg.dpi();
            resample = dlg.resample();
            ActionManager::get().setPendingParams({{"w", size.width()}, {"h", size.height()}, {"method", o.method}, {"dpi", o.dpi},
                                                   {"noise", o.noiseReduction}, {"styles", o.scaleStyles}, {"resample", resample}});
        }
        QApplication::setOverrideCursor(Qt::WaitCursor);
        if (resample && !size.isEmpty() && size != d->size())
            ImageOps::resizeImage(d, size, o);
        else if (o.dpi > 0)
            ImageOps::changeResolution(d, o.dpi);
        QApplication::restoreOverrideCursor();
    }));
    m_aiActions << docAction(image->addAction("Upscale…", this, [this] { aiUpscale(); }));
    m_aiActions.last()->setData(QString(AiCatalog::kUpscale));
    m_aiActions << docAction(image->addAction("Generative Expand…", this, [this] { aiGenerate(true); }));
    m_aiActions.last()->setData(QString(AiCatalog::kGenerate));
    docAction(image->addAction("Canvas Size…", QKeySequence("Alt+Ctrl+C"), this, [this] {
        auto* v = currentView();
        if (!v) return;
        v->finishTool();
        QSize size;
        QPoint anchor;
        QJsonObject rec;
        QColor extension = m_settings.background;
        if (ActionManager::get().takePlayback(&rec)) {
            if (rec.contains("color"))
                extension = QColor(rec.value("color").toString());
            size = QSize(rec.value("w").toInt(), rec.value("h").toInt());
            anchor = QPoint(rec.value("ax").toInt(), rec.value("ay").toInt());
        } else {
            CanvasSizeDialog dlg(v->document()->size(), v->document()->dpi(), m_settings.foreground, m_settings.background, this);
            if (dlg.exec() != QDialog::Accepted)
                return;
            size = dlg.newSize();
            anchor = dlg.anchor();
            extension = dlg.extension();
            ActionManager::get().setPendingParams({{"w", size.width()}, {"h", size.height()}, {"ax", anchor.x()}, {"ay", anchor.y()}, {"color", extension.name()}});
        }
        if (!size.isEmpty() && size != v->document()->size())
            ImageOps::resizeCanvas(v->document(), size, anchor, extension);
    }));
    docAction(image->addAction("Trim…", this, [this] {
        CanvasView* v = currentView();
        if (!v)
            return;
        v->finishTool();
        trimDocument(v->document());
    }));
    createPagesMenu(image);
    QMenu* rotation = image->addMenu("Image Rotation");
    docAction(rotation->addAction("180°", this, [this] { if (auto* v = currentView()) { v->finishTool(); ImageOps::rotateCanvas(v->document(), 180); } }));
    docAction(rotation->addAction("90° Clockwise", this, [this] { if (auto* v = currentView()) { v->finishTool(); ImageOps::rotateCanvas(v->document(), 90); } }));
    docAction(rotation->addAction("90° Counter Clockwise", this, [this] { if (auto* v = currentView()) { v->finishTool(); ImageOps::rotateCanvas(v->document(), -90); } }));
    docAction(rotation->addAction("Arbitrary…", this, [this] {
        CanvasView* v = currentView();
        if (!v)
            return;
        bool ok = false;
        const double a = QInputDialog::getDouble(this, "Rotate Canvas", "Angle (° clockwise; negative = counter-clockwise):", 0, -359.99, 359.99, 2, &ok);
        if (ok && a != 0) {
            v->finishTool();
            ImageOps::rotateCanvasArbitrary(v->document(), a, false, m_settings.background);
        }
    }));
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
    m_aiActions << layerAction(layer, "Remove Background", QKeySequence(), [this](Document* d) { AiEdit::removeBackground(d, this); });
    m_aiActions.last()->setData(QString(AiCatalog::kSubject));
    m_layerActions.newLayer = layerAction(newMenu, "Layer", QKeySequence("Shift+Ctrl+N"), [](Document* d) { d->addLayer(); });
    m_layerActions.newGroup = layerAction(newMenu, "Group", QKeySequence(), [](Document* d) { d->addGroup(); });
    layerAction(newMenu, "Layer via Copy", QKeySequence(), [this](Document* d) { layerViaSelection(d, false); });
    layerAction(newMenu, "Layer via Cut", QKeySequence("Shift+Ctrl+J"), [this](Document* d) { layerViaSelection(d, true); });
    layerAction(newMenu, "Clone Layer", QKeySequence(), [this](Document* d) {
        Layer* l = d->activeLayer();
        if (!l || l->isGroup || l->isSpecial()) {
            statusBar()->showMessage("Select a pixel, type, shape or smart object layer to clone.", 5000);
            return;
        }
        Clones::create(d, l);
        statusBar()->showMessage("The clone follows the original: paint on the original and the clone updates.", 6000);
    });
    layerAction(newMenu, "Unlink Clone", QKeySequence(), [this](Document* d) {
        Layer* l = d->activeLayer();
        if (!l || !l->cloneOf) {
            statusBar()->showMessage("The selected layer is not a clone.", 4000);
            return;
        }
        Clones::unlink(d, l);
    });
    // Ctrl+J: with a selection, copy the selected pixels to a new layer (like the reference app).
    m_layerActions.duplicate = layerAction(layer, "Duplicate Layer", QKeySequence("Ctrl+J"), [this](Document* d) {
        if (d->hasSelection() && d->activeLayer() && !d->activeLayer()->isGroup && layerViaSelection(d, false))
            return;
        d->duplicateSelectedLayers();
    });
    m_layerActions.remove = layerAction(layer, "Delete Layer", QKeySequence(),
                                        [](Document* d) { d->deleteSelectedLayers(); });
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
                                       [](Document* d) { d->groupSelectedLayers(); });
    m_layerActions.ungroup = layerAction(layer, "Ungroup Layers", QKeySequence("Shift+Ctrl+G"),
                                         [](Document* d) { d->ungroupSelected(); });
    layerAction(layer, "Hide/Show Layers", QKeySequence("Ctrl+,"), [this](Document*) { toggleLayerVisibility(); });
    layerAction(layer, "Lock/Unlock Layers", QKeySequence("Ctrl+/"), [this](Document*) { toggleLayerLocks(); });
    m_layerActions.clip = layerAction(layer, "Create/Release Clipping Mask", QKeySequence("Alt+Ctrl+G"), [](Document* d) {
        if (Layer* l = d->activeLayer())
            d->setLayerClipped(l, !l->clipped);
    });
    QMenu* arrange = layer->addMenu("Arrange");
    {
        QMenu* align = layer->addMenu("Align");
        QMenu* dist = layer->addMenu("Distribute");
        const char* an[6] = {"Left Edges", "Horizontal Centers", "Right Edges", "Top Edges", "Vertical Centers", "Bottom Edges"};
        const LayerAlign::Edge ae[6] = {LayerAlign::Edge::Left, LayerAlign::Edge::HCenter, LayerAlign::Edge::Right,
                                        LayerAlign::Edge::Top, LayerAlign::Edge::VCenter, LayerAlign::Edge::Bottom};
        for (int i = 0; i < 6; ++i) {
            const LayerAlign::Edge e = ae[i];
            docAction(align->addAction(an[i], this, [this, e] { alignLayers(int(e)); }));
            if (i == 2)
                align->addSeparator();
        }
        const char* dn[8] = {"Left Edges", "Horizontal Centers", "Right Edges", "Top Edges", "Vertical Centers",
                             "Bottom Edges", "Horizontally (equal spacing)", "Vertically (equal spacing)"};
        for (int i = 0; i < 8; ++i) {
            docAction(dist->addAction(dn[i], this, [this, i] { alignLayers(6 + i); }));
            if (i == 2 || i == 5)
                dist->addSeparator();
        }
    }
    using Arrange = Document::Arrange;
    layerAction(arrange, "Bring to Front", QKeySequence("Shift+Ctrl+]"), [](Document* d) { d->arrangeSelected(Arrange::Front); });
    layerAction(arrange, "Bring Forward", QKeySequence("Ctrl+]"), [](Document* d) { d->arrangeSelected(Arrange::Forward); });
    layerAction(arrange, "Send Backward", QKeySequence("Ctrl+["), [](Document* d) { d->arrangeSelected(Arrange::Backward); });
    layerAction(arrange, "Send to Back", QKeySequence("Shift+Ctrl+["), [](Document* d) { d->arrangeSelected(Arrange::Back); });
    layer->addSeparator();
    m_layerActions.mergeDown = layerAction(layer, "Merge Down", QKeySequence("Ctrl+E"),
                                           [](Document* d) {
        // Several selected layers: Merge Layers; otherwise Merge Down.
        d->selectedLayers().size() > 1 ? (void)d->mergeSelectedLayers() : (void)d->mergeDown(d->activeLayer());
    });
    layerAction(layer, "Merge Visible", QKeySequence("Shift+Ctrl+E"), [](Document* d) { d->mergeVisible(); });
    m_layerActions.flatten = layerAction(layer, "Flatten Image", QKeySequence(), [](Document* d) { d->flatten(); });
    layer->addSeparator();
    {
        QMenu* matting = layer->addMenu("Matting");
        docAction(matting->addAction("Color Decontaminate…", this, [this] { layerMatting(3); }));
        docAction(matting->addAction("Defringe…", this, [this] { layerMatting(0); }));
        docAction(matting->addAction("Remove Black Matte", this, [this] { layerMatting(1); }));
        docAction(matting->addAction("Remove White Matte", this, [this] { layerMatting(2); }));
    }
    QMenu* raster = layer->addMenu("Rasteri&ze");
    raster->addAction("Type", this, &MainWindow::rasterizeType);
    layerAction(layer, "Clean Up Layers…", QKeySequence(), [this](Document*) { cleanUpLayers(); })->setToolTip("Names layers by what's on them and removes empty ones");
    createLayerExtrasMenus(layer, newMenu, raster);

    // Select
    QMenu* select = mb->addMenu("&Select");
    docAction(select->addAction("All", QKeySequence::SelectAll, this, [this] { if (auto* v = currentView()) v->document()->selectAll(); }));
    docAction(select->addAction("Deselect", QKeySequence("Ctrl+D"), this, [this] { if (auto* v = currentView()) v->document()->deselect(); }));
    docAction(select->addAction("Reselect", QKeySequence("Shift+Ctrl+D"), this, [this] { if (auto* v = currentView()) v->document()->reselect(); }));
    docAction(select->addAction("Inverse", QKeySequence("Shift+Ctrl+I"), this, [this] { if (auto* v = currentView()) v->document()->invertSelection(); }));
    select->addSeparator();
    docAction(select->addAction("All Layers", QKeySequence("Alt+Ctrl+A"), this, [this] { selectAllLayers(); }));
    docAction(select->addAction("Find Layers", QKeySequence("Alt+Shift+Ctrl+F"), this, [this] { findLayers(false); }));
    m_isolateAction = docAction(select->addAction("Isolate Layers", this, [this] {
        findLayers(true);
        m_isolateAction->setChecked(m_layers->isolating());
    }));
    m_isolateAction->setCheckable(true);
    m_isolateAction->setToolTip("Show only the selected layers in the Layers panel");
    select->addSeparator();
    m_aiActions << docAction(select->addAction("Subject", this, [this] {
        if (auto* v = currentView()) {
            v->finishTool();
            AiEdit::selectSubject(v->document(), this);
        }
    }));
    m_aiActions.last()->setData(QString(AiCatalog::kSubject));
    m_aiActions << docAction(select->addAction("Select by Typing…", this, [this] { selectByTyping(); }));
    m_aiActions.last()->setData("runtime"); // offers its models when they aren't there yet
    m_aiActions.last()->setToolTip("Type what you want to select, like \"the red car\" or \"windows\"");
    docAction(select->addAction("Sky", this, [this] { selectSky(); }))->setToolTip("Finds the sky in the picture");
    docAction(select->addAction("Color Range…", this, [this] { colorRange(); }));
    docAction(select->addAction("Focus Area…", this, [this] { focusArea(); }))->setToolTip("Selects what's sharp in the photo");
    docAction(select->addAction("Select and Mask…", QKeySequence("Alt+Ctrl+R"), this, [this] { selectAndMask(); }));
    QMenu* modify = select->addMenu("Modify");
    docAction(modify->addAction("Border…", this, [this] { modifySelection(0); }));
    docAction(modify->addAction("Smooth…", this, [this] { modifySelection(1); }));
    docAction(modify->addAction("Expand…", this, [this] { modifySelection(2); }));
    docAction(modify->addAction("Contract…", this, [this] { modifySelection(3); }));
    docAction(modify->addAction("Feather…", QKeySequence("Shift+F6"), this, [this] { modifySelection(4); }));
    select->addSeparator();
    docAction(select->addAction("Grow", this, [this] { growSelection(true); }));
    docAction(select->addAction("Similar", this, [this] { growSelection(false); }));
    select->addSeparator();
    docAction(select->addAction("Transform Selection", this, [this] { startTransform(0, true); }));
    select->addSeparator();
    createChannelSelectActions(select);
    select->addSeparator();
    m_quickMaskAction = docAction(select->addAction("Edit in &Quick Mask Mode", QKeySequence("Q"), this, [this] {
        if (auto* v = currentView()) {
            v->finishTool();
            v->document()->setQuickMask(!v->document()->quickMask());
            m_quickMaskAction->setChecked(v->document()->quickMask());
        }
    }));
    m_quickMaskAction->setCheckable(true);

    // Filter
    QMenu* filter = mb->addMenu("Fil&ter");
    createFilterMenu(filter);

    // View
    QMenu* view = mb->addMenu("&View");
    QAction* zin = docAction(view->addAction("Zoom &In", this, [this] { if (auto* v = currentView()) v->zoomIn(); }));
    zin->setShortcuts({QKeySequence("Ctrl+="), QKeySequence("Ctrl++")});
    docAction(view->addAction("Zoom &Out", QKeySequence("Ctrl+-"), this, [this] { if (auto* v = currentView()) v->zoomOut(); }));
    docAction(view->addAction("&Fit on Screen", QKeySequence("Ctrl+0"), this, [this] { if (auto* v = currentView()) v->fitOnScreen(); }));
    docAction(view->addAction("&100%", QKeySequence("Ctrl+1"), this, [this] { if (auto* v = currentView()) v->actualPixels(); }));
    docAction(view->addAction("&200%", this, [this] { if (auto* v = currentView()) v->setScreenZoom(2.0); }));
    {
        QMenu* turn = view->addMenu("Rotate View");
        docAction(turn->addAction("15° Clockwise", this, [this] { if (auto* v = currentView()) v->setRotation(v->rotation() + 15); }));
        docAction(turn->addAction("15° Counterclockwise", this, [this] { if (auto* v = currentView()) v->setRotation(v->rotation() - 15); }));
        docAction(turn->addAction("90° Clockwise", this, [this] { if (auto* v = currentView()) v->setRotation(v->rotation() + 90); }));
        turn->addSeparator();
        docAction(turn->addAction("Reset View", this, [this] {
            if (auto* v = currentView()) {
                v->setFlipped(false);
                v->resetRotation();
            }
        }));
        QAction* flip = docAction(view->addAction("Flip View Horizontal", this, [this](bool on) { if (auto* v = currentView()) v->setFlipped(on); }));
        flip->setCheckable(true);
        flip->setToolTip("Mirror how the canvas is shown, to check a drawing with fresh eyes. The picture itself isn't changed.");
        connect(view, &QMenu::aboutToShow, flip, [this, flip] { flip->setChecked(currentView() && currentView()->flipped()); });
    }
    view->addSeparator();
    docAction(view->addAction("360° Photo…", this, [this] { panorama360(); }))->setToolTip("Look around in a 360° photo and retouch what you see");
    createProofActions(view);
    view->addSeparator();
    // Rulers, extras (guides and grid) and snapping.
    {
        ViewOptions& vo = CanvasView::viewOptions();
        QSettings st;
        vo.rulers = st.value("view/rulers", false).toBool();
        vo.snap = st.value("view/snap", true).toBool();
        auto refreshViews = [this] {
            for (int i = 0; i < m_tabs->count(); ++i)
                static_cast<CanvasView*>(m_tabs->widget(i))->viewOptionsChanged();
        };
        auto toggle = [refreshViews](QMenu* m, const QString& text, const QKeySequence& ks, bool* flag, const QString& key) {
            QAction* a = m->addAction(text);
            a->setShortcut(ks);
            a->setCheckable(true);
            a->setChecked(*flag);
            // (The menu can't be the receiver: Qt cuts that connection when tidyMenus() takes the command out of it.)
            QObject::connect(a, &QAction::toggled, a, [flag, key, refreshViews](bool on) {
                *flag = on;
                if (!key.isEmpty())
                    QSettings().setValue(key, on);
                refreshViews();
            });
            return a;
        };
        toggle(view, "E&xtras", QKeySequence("Ctrl+H"), &vo.extras, {});
        QMenu* show = view->addMenu("Show");
        toggle(show, "&Grid", QKeySequence("Ctrl+'"), &vo.grid, {});
        toggle(show, "G&uides", QKeySequence("Ctrl+;"), &vo.guides, {});
        vo.smartGuides = st.value("view/smartGuides", true).toBool();
        toggle(show, "&Perspective Guides", {}, &vo.perspective, {});
        toggle(show, "&Drawing Guides", {}, &vo.drawGuides, {});
        toggle(show, "&Slices", {}, &vo.slices, {});
        toggle(show, "S&mart Guides", {}, &vo.smartGuides, "view/smartGuides");
        toggle(view, "&Rulers", QKeySequence("Ctrl+R"), &vo.rulers, "view/rulers");
        toggle(view, "Pattern Preview", {}, &vo.patternPreview, {})
            ->setToolTip("Show the image repeated around itself; painting wraps around the edges");
        {
            QAction* split = view->addAction("Split View (Before / After)");
            split->setCheckable(true);
            split->setToolTip("Left of the divider: the image as it was (the History Brush source state)");
            docAction(split);
            connect(split, &QAction::triggered, this, [this](bool on) {
                if (CanvasView* v = currentView())
                    v->setSplitView(on);
            });
            connect(view, &QMenu::aboutToShow, split, [this, split] {
                CanvasView* v = currentView();
                split->setChecked(v && v->splitView());
            });
        }
        view->addSeparator();
        toggle(view, "Sna&p", QKeySequence("Shift+Ctrl+;"), &vo.snap, "view/snap");
        QMenu* snapTo = view->addMenu("Snap To");
        toggle(snapTo, "Guides", {}, &vo.snapGuides, {});
        toggle(snapTo, "Grid", {}, &vo.snapGrid, {});
        toggle(snapTo, "Document Bounds", {}, &vo.snapBounds, {});
        view->addSeparator();
        toggle(view, "Lock Guides", QKeySequence("Alt+Ctrl+;"), &vo.lockGuides, {});
        docAction(view->addAction("Clear Guides", this, [this] {
            if (auto* v = currentView())
                v->document()->setGuides({});
        }));
        docAction(view->addAction("New Guide Layout…", this, [this] {
            if (auto* v = currentView()) {
                CanvasView::viewOptions().guides = CanvasView::viewOptions().extras = true;
                GuideLayoutDialog::run(v->document(), this);
            }
        }));
        docAction(view->addAction("New Guides From Shape", this, [this] { guidesFromShape(); }));
        docAction(view->addAction("New Guide…", this, [this] {
            CanvasView* v = currentView();
            if (!v)
                return;
            QDialog dlg(this);
            dlg.setWindowTitle("New Guide");
            auto* horiz = new QRadioButton("Horizontal", &dlg);
            auto* vert = new QRadioButton("Vertical", &dlg);
            vert->setChecked(true);
            auto* pos = new QDoubleSpinBox(&dlg);
            pos->setRange(-100000, 100000);
            pos->setSuffix(" px");
            auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
            connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
            connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
            auto* lay = new QFormLayout(&dlg);
            lay->addRow("Orientation:", horiz);
            lay->addRow("", vert);
            lay->addRow("Position:", pos);
            lay->addRow(buttons);
            if (dlg.exec() == QDialog::Accepted) {
                CanvasView::viewOptions().guides = CanvasView::viewOptions().extras = true;
                v->document()->addGuide(vert->isChecked(), pos->value());
            }
        }));
        createSliceActions(view);
        view->addSeparator();
    }
    m_pixelGridAction = view->addAction("Pixel &Grid");
    m_pixelGridAction->setCheckable(true);
    m_pixelGridAction->setChecked(QSettings().value("view/pixelGrid", true).toBool());
    connect(m_pixelGridAction, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue("view/pixelGrid", on);
        for (int i = 0; i < m_tabs->count(); ++i)
            static_cast<CanvasView*>(m_tabs->widget(i))->setPixelGridVisible(on);
    });
    view->addSeparator();
    view->addAction("Reference Image…", this, [this] { openReferenceImage(); })
        ->setToolTip("Open a picture in a small floating window to look at (and pick colors from) while you work");
    view->addSeparator();
    QAction* full = view->addAction("Full &Screen", QKeySequence("F11"), this, [this] {
        isFullScreen() ? showNormal() : showFullScreen();
    });
    full->setShortcutContext(Qt::ApplicationShortcut);

    createTypeMenu(mb);

    // Window
    createPluginMenu(mb->addMenu("&Plug-ins"));
    QMenu* window = mb->addMenu("&Window");
    QAction* ctb = window->addAction("Contextual Task Bar");
    ctb->setCheckable(true);
    connect(window, &QMenu::aboutToShow, ctb, [ctb] { ctb->setChecked(ContextTaskBar::enabled()); });
    connect(ctb, &QAction::toggled, this, [](bool on) { ContextTaskBar::setEnabled(on); });
    QMenu* arrangeMenu = window->addMenu("Arrange");
    buildArrangeMenu(arrangeMenu);
    QMenu* workspace = window->addMenu("Workspace");
    connect(workspace, &QMenu::aboutToShow, this, [this, workspace] { fillWorkspaceMenu(workspace); });
    fillWorkspaceMenu(workspace); // so the commands exist for shortcuts and search
    m_optionsBar->setWorkspaceMenu(workspace);
    window->addSeparator();
    QList<QDockWidget*> sorted = allDocks();
    std::sort(sorted.begin(), sorted.end(), [](QDockWidget* a, QDockWidget* b) { return a->windowTitle() < b->windowTitle(); });
    for (QDockWidget* d : sorted) {
        QAction* a = new QAction(d->windowTitle(), window);
        a->setCheckable(true);
        connect(window, &QMenu::aboutToShow, a, [this, a, d] { a->setChecked(isPanelShown(d)); });
        connect(a, &QAction::triggered, this, [this, d] {
            if (d == m_timelineDock)
                d->setVisible(!d->isVisible());
            else
                m_panelArea->togglePanel(d->windowTitle());
        });
        if (d == m_brushSettingsDock)
            a->setShortcut(QKeySequence("F5"));
        else if (d == m_layersDock)
            a->setShortcut(QKeySequence("F7"));
        else if (d == m_colorDock)
            a->setShortcut(QKeySequence("F6"));
        else if (d == m_infoDock)
            a->setShortcut(QKeySequence("F8"));
        else if (d == m_actionsDock)
            a->setShortcut(QKeySequence("Alt+F9"));
        window->addAction(a);
    }
    window->addSeparator();
    QAction* opts = m_optionsBar->toggleViewAction();
    opts->setText("Options");
    window->addAction(opts);
    m_toolsAction = window->addAction("Tools", this, [this] {
        if (toolsInPanel())
            m_panelArea->togglePanel("Tools");
        else
            m_toolBox->setVisible(m_toolBox->isHidden());
    });
    m_toolsAction->setCheckable(true);
    connect(window, &QMenu::aboutToShow, m_toolsAction, [this, opts] {
        m_toolsAction->setChecked(toolsInPanel() ? m_panelArea->isPanelOpen("Tools") : !m_toolBox->isHidden());
        opts->setVisible(m_appliedStyle != UiStyle::Gimp && m_appliedStyle != UiStyle::Krita); // a panel there
    });

    // Help
    QMenu* help = mb->addMenu("&Help");
    createLessonUi(help);
    help->addAction("Keyboard Shortcuts", this, [this] { showHelp("keys:Tools"); });
    help->addSeparator();
    help->addAction("Send Crash Report…", this, [this] { CrashLog::showReports(this); });
    help->addAction("Open Crash Reports Folder", this, [] {
        QDesktopServices::openUrl(QUrl::fromLocalFile(CrashLog::folder()));
    });
    help->addAction("Save Diagnostic Report…", this, [this] {
        const QString path = QFileDialog::getSaveFileName(this, "Save Diagnostic Report",
            QStandardPaths::writableLocation(QStandardPaths::DesktopLocation) + "/PhotoEditorPlus-diagnostics.txt",
            "Text files (*.txt)");
        if (path.isEmpty())
            return;
        QFile f(path);
        if (f.open(QIODevice::WriteOnly | QIODevice::Text))
            f.write(CrashLog::diagnosticText().toUtf8());
    });
    help->addSeparator();
    createUpdateUi(help);
    help->addAction("About PhotoEditorPlus", this, [this] { AboutDialog(this).exec(); });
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
    createStatusInfo();
}

// ---------------------------------------------------------------- documents

void MainWindow::newDocument()
{
    NewDocumentDialog dlg(QString("Untitled-%1").arg(m_untitledCounter + 1), m_toolBox->swatches()->background(), this);
    const int answer = dlg.exec();
    if (answer == NewDocumentDialog::BrowseTemplates)
        return newFromTemplate();
    if (answer != QDialog::Accepted)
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
    {
        ColorSetup cs;
        cs.mode = ColorMode(dlg.colorMode());
        cs.icc = cs.mode == ColorMode::RGB ? dlg.profile() : QByteArray();
        if (cs.mode == ColorMode::CMYK)
            cs.cmykIcc = dlg.profile();
        if (cs.mode == ColorMode::Grayscale) // Gray Gamma 2.2 = the numbers as they are
            if (const QByteArray g = dlg.profile(); !g.isEmpty() && !ColorProfiles::sameColors(g, ColorProfiles::builtinGray(2.2)))
                cs.grayIcc = g;
        if (cs.mode != ColorMode::RGB || !cs.icc.isEmpty()) {
            if (cs.mode == ColorMode::Grayscale || cs.mode == ColorMode::Bitmap) {
                // Start with a grey (or black / white) background.
                Layer* bg = doc->root()->children.empty() ? nullptr : doc->root()->children.front().get();
                if (bg)
                    Channels::applyModeLook(cs, bg->image, bg->image.rect());
            }
            doc->root()->colorSetup = std::make_shared<const ColorSetup>(cs);
            doc->refresh();
        }
    }
    if (dlg.panels() > 1) { // where the paper gets folded
        std::vector<Guide> folds;
        for (int i = 1; i < dlg.panels(); ++i)
            folds.push_back({true, std::round(doc->width() * double(i) / dlg.panels())});
        doc->setGuides(folds);
    }
    if (dlg.pages() > 1) {
        // All of them with the same background as the first.
        Pages::insert(doc, 1, std::vector<Document*>(size_t(dlg.pages() - 1), doc), "New");
        if (dlg.facingPages())
            Pages::setFacing(doc, true, true);
        doc->showPage(Pages::idAt(doc, 0));
        doc->resetHistory("New");
        doc->setModified(false);
        showPanel(libraryDock("Pages"));
    }
    addDocument(doc, true);
}

void MainWindow::openDialog()
{
    QSettings s;
    const QString dir = s.value("lastDir", QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).toString();
    const QStringList files = QFileDialog::getOpenFileNames(this, "Open", dir, openFilter(), nullptr, QFileDialog::HideNameFilterDetails);
    if (files.isEmpty())
        return;
    s.setValue("lastDir", QFileInfo(files.first()).absolutePath());
    openFiles(files);
}

void MainWindow::openFiles(const QStringList& all)
{
    // Preset files (brushes, patterns, actions...) go to the panels.
    QStringList paths, presets;
    for (const QString& p : all)
        (PsPresets::kindOf(p) ? presets : paths) << p;
    if (!presets.isEmpty() && m_unattended == 0)
        importPresets(presets);
    // Two or more RAW photos share one Camera Raw window.
    QStringList raws, others;
    for (const QString& p : paths)
        (ExtraFormats::isRaw(QFileInfo(p).suffix()) ? raws : others) << p;
    if (raws.size() < 2 || m_quietOpen > 0 || ActionManager::get().playing()) {
        for (const QString& p : paths)
            openFile(p);
        return;
    }
    for (const QString& p : std::as_const(others))
        openFile(p);
    openInCameraRaw(raws);
}

bool MainWindow::openFile(const QString& path, const QJsonObject* develop)
{
    CrashLog::note("Open: " + QFileInfo(path).fileName());
    const QString abs = QFileInfo(path).absoluteFilePath();
    // Already open? Just switch to it.
    for (int i = 0; i < m_tabs->count(); ++i) {
        auto* v = static_cast<CanvasView*>(m_tabs->widget(i));
        if (v->document()->filePath() == abs) {
            m_tabs->setCurrentIndex(i);
            return true;
        }
    }

    freshenCloudCopy(abs);
    if (const QString s = QFileInfo(path).suffix().toLower(); (s == "pdf" || s == "ai") && Pdf::available() && m_quietOpen == 0 && m_unattended == 0 && !ActionManager::get().playing())
        return openPdf(abs);
    if (Addon::canOpen(abs) || QFileInfo(abs).isDir())
        return openAddon(abs);
    if (ModelImport::canRead(abs))
        return openModel(abs);
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString error;
    Document* doc = Document::load(path, &error, this);
    QApplication::restoreOverrideCursor();
    m_openProblem = error;
    if (!doc) {
        if (m_unattended == 0)
            QMessageBox::warning(this, "Open",
            QString("Could not open \"%1\".\n\n%2").arg(QFileInfo(path).fileName(), error));
        return false;
    }
    addDocument(doc, false);
    addRecentFile(abs);
    askAboutProfile(doc);
    if (develop) {
        QJsonObject p = *develop, crop;
        for (const char* k : {"cropL", "cropT", "cropR", "cropB", "cropAngle"})
            if (p.contains(k)) {
                crop[k] = p.value(k);
                p.remove(k);
            }
        if (!CameraRaw::isIdentity(p))
            runFilter("cameraRaw", false, p);
        if (CameraRaw::hasCrop(crop)) {
            QSize size;
            const QPolygonF quad = CameraRaw::cropQuad(crop, doc->size(), &size);
            ImageOps::perspectiveCrop(doc, quad, size, "Crop");
        }
    } else if (ExtraFormats::isRaw(QFileInfo(path).suffix()) && m_quietOpen == 0 && !ActionManager::get().playing()) {
        // Camera RAW files open in the Camera Raw window first, like the reference app.
        // A photo opened before carries on from its last settings; Cancel leaves the file closed.
        QFile f(path);
        m_rawInfo = QFileInfo(path).fileName();
        if (f.open(QIODevice::ReadOnly)) {
            const QString cam = RawDecode::cameraName(f.readAll());
            if (!cam.isEmpty())
                m_rawInfo += "  (" + cam + ")";
        }
        m_rawInfoDoc = doc;
        m_rawCrop = QJsonObject();
        QJsonObject start = CameraRawPresets::recall(path);
        start["seed"] = 7;
        runFilter("cameraRaw", true, start);
        m_rawInfoDoc = nullptr;
        if (m_filterAccepted) {
            QJsonObject used = m_lastFilterParams;
            for (auto it = m_rawCrop.begin(); it != m_rawCrop.end(); ++it)
                used[it.key()] = it.value();
            CameraRawPresets::remember(path, used);
        }
        if (m_filterAccepted && CameraRaw::hasCrop(m_rawCrop)) {
            QSize size;
            const QPolygonF quad = CameraRaw::cropQuad(m_rawCrop, doc->size(), &size);
            ImageOps::perspectiveCrop(doc, quad, size, "Crop");
        }
        m_rawCrop = QJsonObject();
        if (!m_filterAccepted) {
            for (int i = 0; i < m_tabs->count(); ++i)
                if (static_cast<CanvasView*>(m_tabs->widget(i))->document() == doc) {
                    closeTab(i);
                    break;
                }
            return true;
        }
    }
    if (!doc->loadWarnings().isEmpty() && m_unattended == 0)
        QMessageBox::information(this, "Open", QString("\"%1\" opened with some notes:\n\n• %2")
                                     .arg(doc->displayName(), doc->loadWarnings().join("\n• ")));
    if (m_quietOpen == 0 && !ActionManager::get().playing())
        MissingFontsDialog::ask(doc, this);
    return true;
}

void MainWindow::addDocument(Document* doc, bool isNew)
{
    doc->resetHistory(isNew ? "New" : "Open");
    m_autoSave->watch(doc);
    CanvasView* view = createView(doc);
    Q_UNUSED(view);
}

// A window on a document: the first one owns it; Window > Arrange > New Window adds more.
CanvasView* MainWindow::createView(Document* doc)
{
    auto* view = new CanvasView(doc, &m_settings, m_tabs);
    if (!doc->parent() || !qobject_cast<CanvasView*>(doc->parent()))
        doc->setParent(view);
    view->setTool(m_toolBox->currentTool());
    TimeLapse::instance().resume(view->document());
    connect(view->document(), &Document::notice, this, [this](const QString& m) { statusBar()->showMessage(m, 6000); });
    connect(view->document(), &Document::layerSelectionChanged, this, &MainWindow::updateLayerActions);
    connect(view->document(), &Document::maskEditingChanged, this, &MainWindow::updateLayerActions);
    connect(view, &CanvasView::statusMessage, this, [this](const QString& m) { statusBar()->showMessage(m, 4000); });
    connect(view, &CanvasView::transformChanged, this, [this, view] {
        if (view != currentView())
            return;
        const auto val = view->transformTool()->values();
        m_optionsBar->setTransformValues(val.x, val.y, val.w, val.h, val.angle);
        m_optionsBar->setWarpState(view->transformTool()->warping(), view->transformTool()->warpPreset());
    });
    connect(view, &CanvasView::transformRequested, this, [this] { startTransform(0, false); });
    connect(view, &CanvasView::undoRequested, this, [this, view](bool redo) {
        view->finishTool();
        if (redo)
            view->document()->redo();
        else
            view->document()->undo();
        statusBar()->showMessage(redo ? "Redo (three-finger tap)" : "Undo (two-finger tap)", 2000);
    });
    connect(view, &CanvasView::rotationChanged, m_optionsBar, &OptionsBar::refresh);
    connect(view, &CanvasView::framePictureRequested, this, [this](quint64 id) { chooseFramePicture(id); });
    connect(view, &CanvasView::panelRequested, this, [this](const QString& name) { showPanelByName(name); });
    connect(view, &CanvasView::canvasMenuRequested, this, [this, view](const QPoint& g, const QPointF& p) {
        showCanvasMenu(view, g, p);
    });
    connect(view, &CanvasView::penEraserChanged, this, &MainWindow::penEraserSwitched);
    connect(view->document(), &Document::annotationsChanged, this, [this, view] {
        if (view == currentView())
            annotationsUpdated();
    });
    connect(view, &CanvasView::transformFinished, this, [this, view] {
        // Back to the tool that was in use before Ctrl+T.
        view->setTool(m_toolBox->currentTool());
        if (view == currentView())
            onToolChanged(m_toolBox->currentTool());
    });
    connect(view, &CanvasView::blurGalleryFinished, this, [this, view](bool applied, const QJsonObject& params) {
        view->setTool(m_toolBox->currentTool());
        if (view == currentView())
            onToolChanged(m_toolBox->currentTool());
        if (m_blurReedit.layerId && m_blurReedit.view == view) {
            // Finished editing a Blur Gallery smart filter's pins.
            Document* d = view->document();
            Layer* l = d->findLayer(m_blurReedit.layerId);
            const BlurReedit re = m_blurReedit;
            m_blurReedit = {};
            if (!l)
                return;
            if (applied) {
                auto nd = std::make_shared<SmartObjectData>(*re.edited);
                QJsonObject f = nd->filters.at(re.index).toObject();
                f["params"] = params;
                nd->filters[re.index] = f;
                SmartObjects::apply(l, nd, d->size());
                d->commit("Edit Smart Filters");
            } else {
                SmartObjects::apply(l, std::make_shared<SmartObjectData>(*re.original), d->size());
                d->refresh();
            }
            return;
        }
        if (applied && view == currentView())
            runFilter("blurGallery", false, params);
    });
    connect(view, &CanvasView::relightFinished, this, [this, view](bool applied, const QJsonObject& params) {
        view->setTool(m_toolBox->currentTool());
        if (view == currentView())
            onToolChanged(m_toolBox->currentTool());
        if (applied && view == currentView())
            runFilter("relight", false, params);
    });
    connect(view, &CanvasView::toolCommand, this, [this, view](const QString& what) {
        if (view == currentView())
            annotationAction(what);
    }, Qt::QueuedConnection); // (after the mouse button is dealt with)
    connect(view, &CanvasView::cageFinished, this, [this, view](bool applied, const QJsonObject& params) {
        view->setTool(m_toolBox->currentTool());
        if (view == currentView())
            onToolChanged(m_toolBox->currentTool());
        if (applied && view == currentView())
            runFilter("cageWarp", false, params);
    });
    connect(view, &CanvasView::puppetFinished, this, [this, view](bool applied, const QJsonObject& params) {
        view->setTool(m_toolBox->currentTool());
        if (view == currentView())
            onToolChanged(m_toolBox->currentTool());
        if (applied && view == currentView())
            runFilter("puppetWarp", false, params);
    });
    connect(view, &CanvasView::toolSettingsChanged, m_optionsBar, &OptionsBar::refresh);
    connect(view, &CanvasView::toolSettingsChanged, this, [this] {
        if (m_cloneSourcePanel && m_cloneSourcePanel->isVisible())
            m_cloneSourcePanel->refresh();
    });
    connect(view->document(), &Document::imageChanged, this, [this, view] {
        // Colour sampler readouts follow edits (cheap: at most 10 points).
        if (view == currentView() && view->document()->meta().contains("annotations"))
            annotationsUpdated();
    });
    connect(view, &CanvasView::toolSettingsChanged, this, [this] {
        m_brushes->refresh();
        m_brushSettings->refresh();
    });
    connect(doc, &Document::historyChanged, this, [this] { updateUndoActions(); });
    connect(doc, &Document::sizeChanged, this, [this, view] {
        if (view == currentView()) {
            m_statusSize->setText(sizeText(view->document()));
            m_info->setDocumentInfo(view->document()->size(), view->document()->dpi());
        }
    });
    connect(doc, &Document::pagesChanged, this, [this, view] {
        if (view == currentView())
            m_statusSize->setText(sizeText(view->document()));
    });
    view->setPixelGridVisible(m_pixelGridAction->isChecked());
    attachTaskBar(view);
    attachModel(view);
    connect(doc, &Document::quickMaskChanged, this, [this, view](bool on) {
        if (view == currentView())
            m_toolBox->setQuickMaskChecked(on);
    });
    if (Video::has(doc) || Anim::has(doc)) { // video or frame animation (animated GIF, PSD frames)
        m_timelineDock->show();
        m_timelineDock->raise();
    }

    connect(view, &CanvasView::zoomChanged, this, [this, view] {
        updateTabTitle(view);
        if (view == currentView()) {
            m_statusZoom->setText(zoomText(view->screenZoom()));
            updateWindowTitle();
        }
    });
    connect(view, &CanvasView::cursorMoved, this, &MainWindow::onCursorMoved);
    connect(view, &CanvasView::cursorLeft, this, [this] {
        m_info->clearPixel();
        m_statusPos->clear();
        if (m_cursorLabel)
            m_cursorLabel->clear();
    });
    connect(view, &CanvasView::rotationChanged, this, &MainWindow::updateLook);
    connect(doc, &Document::sizeChanged, this, &MainWindow::updateLook);
    connect(doc, &Document::imageChanged, m_pictureTimer, qOverload<>(&QTimer::start));
    connect(view, &CanvasView::toolSettingsChanged, this, &MainWindow::updateLook);
    connect(view, &CanvasView::colorPicked, this, [this](const QColor& c, bool fg) {
        QColor opaque = c;
        opaque.setAlpha(255);
        fg ? m_toolBox->swatches()->setForeground(opaque) : m_toolBox->swatches()->setBackground(opaque);
    });
    connect(doc, &Document::modifiedChanged, this, [this, view] { updateTabTitle(view); updateWindowTitle(); });
    connect(doc, &Document::activeLayerChanged, this, [this, view] { updateTabTitle(view); updateLayerActions(); refreshTypeUi(); });
    connect(view, &CanvasView::typeStateChanged, this, &MainWindow::refreshTypeUi);
    connect(doc, &Document::layersChanged, this, [this, view] { updateTabTitle(view); updateLayerActions(); });

    ImageAssets::Watcher::of(doc); // File > Generate > Image Assets
    const int index = m_tabs->addTab(view, doc->displayName());
    const QString inCloud = CloudSync::instance()->label(doc->filePath());
    m_tabs->setTabToolTip(index, doc->isUntitled() ? doc->displayName() : inCloud.isEmpty() ? doc->filePath() : inCloud);
    m_tabs->setCurrentIndex(index);
    showHome(false);
    updateTabTitle(view);
    view->setFocus();
    return view;
}

// Before saving over a Photoshop file that holds something we can't put back.
// 0 = go ahead, 1 = save under another name, 2 = don't save. Asked once for the same losses.
int MainWindow::askAboutLosses(Document* doc)
{
    const QStringList lost = Psd::lostOnSave(*doc);
    if (lost.isEmpty() || ActionManager::get().playing() || doc->property("pepLossesAccepted").toStringList() == lost)
        return 0;
    QMessageBox box(QMessageBox::Warning, "Save",
                    QString("Saving over \"%1\" would lose something from the original file:\n\n• %2\n\n"
                            "Save under another name to keep the original as it is.")
                        .arg(doc->displayName(), QStringList(lost.mid(0, 12)).join("\n• ") + (lost.size() > 12 ? "\n• …" : "")),
                    QMessageBox::NoButton, this);
    QPushButton* as = box.addButton("Save As…", QMessageBox::AcceptRole);
    QPushButton* anyway = box.addButton("Save Anyway", QMessageBox::DestructiveRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(as);
    box.exec();
    if (box.clickedButton() == as)
        return 1;
    if (box.clickedButton() != anyway)
        return 2;
    doc->setProperty("pepLossesAccepted", lost);
    return 0;
}

// Formats whose quality is asked for when saving.
static bool askQuality(const QString& suffix)
{
    return suffix == "jpg" || suffix == "jpeg" || suffix == "webp" || suffix == "jp2" || BoxFormats::handles(suffix);
}

bool MainWindow::saveDocument(CanvasView* view)
{
    if (!view)
        return false;
    Document* doc = view->document();
    if (putViewBack(doc))
        return true;
    if (doc->isUntitled() && isAddonTexture(doc))
        return saveToAddon(view);
    if (doc->isUntitled())
        return saveDocumentAs(view, false);
    const QString suffix = QFileInfo(doc->filePath()).suffix().toLower();
    const bool writable = FileFormats::canWrite(suffix);
    const bool cloud = CloudSync::instance()->isLinked(doc->filePath());
    // Saving layers over a flat file would lose them: ask where to save instead.
    if (!writable || (!FileFormats::keepsLayers(suffix) && doc->layerCount() > 1) || (doc->hasPages() && !doc->isPsd()))
        return cloud ? saveToCloud(view) : saveDocumentAs(view, false);
    if (doc->isPsd()) {
        const int answer = askAboutLosses(doc);
        if (answer == 1)
            return cloud ? saveToCloud(view) : saveDocumentAs(view, false);
        if (answer == 2)
            return false;
    }
    int quality = 92;
    if (askQuality(suffix))
        quality = QSettings().value("jpegQuality", 92).toInt();
    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString error;
    const bool ok = saveFile(doc, doc->filePath(), quality, &error);
    QApplication::restoreOverrideCursor();
    if (!ok) {
        if (!error.isEmpty())
            QMessageBox::warning(this, "Save", "Could not save the file.\n\n" + error);
        return false;
    }
    statusBar()->showMessage(QString("Saved %1").arg(doc->displayName()), 3000);
    updateTabTitle(view);
    CloudSync::instance()->saved(doc->filePath());
    smartContentsSaved(doc);
    return true;
}

bool MainWindow::saveDocumentAs(CanvasView* view, bool asCopy, const QString& folder)
{
    if (!view)
        return false;
    Document* doc = view->document();
    QSettings s;
    QString base = doc->isUntitled()
        ? QDir(s.value("lastSaveDir", QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).toString())
              .filePath(doc->displayName())
        : doc->filePath();
    if (CloudSync::instance()->isLinked(base)) // its working copy lives out of sight
        base = ExportFiles::docDir(doc) + "/" + QFileInfo(base).fileName();
    if (!folder.isEmpty())
        base = folder + "/" + QFileInfo(base).fileName();
    base = QFileInfo(base).path() + "/" + QFileInfo(base).completeBaseName();

    QStringList filters;
    for (const FileFormats::Format& f : FileFormats::writable())
        filters << f.filter();
    const QString psdFilter = FileFormats::bySuffix("psd")->filter();
    const QString pngFilter = FileFormats::bySuffix("png")->filter();
    auto extFor = [](const QString& f) {
        const FileFormats::Format* fmt = FileFormats::byFilter(f);
        return "." + (fmt ? fmt->ext : QString("png"));
    };

    QString selected;
    if (asCopy)
        selected = s.value("lastExportFilter", pngFilter).toString();
    else if (doc->isPsd())
        selected = FileFormats::bySuffix(QFileInfo(doc->filePath()).suffix())->filter();
    else if (doc->layerCount() > 1 || doc->hasPages())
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
    return writeDocumentAs(view, path, asCopy);
}

bool MainWindow::writeDocumentAs(CanvasView* view, QString path, bool asCopy)
{
    Document* doc = view->document();
    QSettings s;
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (doc->hasPages() && suffix != "psd" && suffix != "psb" && !asCopy) {
        const int at = Pages::current(doc);
        const QString what = suffix == "pdf"
            ? QString("The PDF gets every page, each flattened into one image.")
            : QString("This format holds one page, so only %1 is saved.").arg(at < 0 ? Pages::label(doc, doc->livePage()) : QString("page %1").arg(at + 1));
        const auto answer = QMessageBox::question(this, "Save As",
            what + "\n\nTo keep all pages with their layers in a file, save as Photoshop (.psd).\n\nContinue?",
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
        if (answer != QMessageBox::Yes)
            return false;
    } else if (!FileFormats::keepsLayers(suffix) && doc->layerCount() > 1 && !asCopy) {
        const auto answer = QMessageBox::question(this, "Save As",
            "This format can't store layers, so the saved file will be flattened into one image.\n\n"
            "Your layers stay intact here, but to keep them in a file, save as Photoshop (.psd).\n\nContinue?",
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
        if (answer != QMessageBox::Yes)
            return false;
    }
    int quality = s.value("jpegQuality", 92).toInt();
    if (askQuality(suffix)) {
        bool ok = false;
        const bool jpeg = suffix.startsWith("jp") && suffix != "jp2";
        quality = QInputDialog::getInt(this, FileFormats::bySuffix(suffix)->name + " Options",
            jpeg && doc->hasAlpha() ? "Quality (0 to 100). Transparent areas will become white."
            : suffix == "jxl" || suffix == "jp2" ? "Quality (0 to 100; 100 keeps every pixel exactly):"
                                    : "Quality (0 to 100):",
            quality, 0, 100, 1, &ok);
        if (!ok)
            return false;
        s.setValue("jpegQuality", quality);
    }

    QApplication::setOverrideCursor(Qt::WaitCursor);
    QString error;
    const bool ok = asCopy ? doc->save(path, quality, &error, true) : saveFile(doc, path, quality, &error);
    QApplication::restoreOverrideCursor();
    if (!ok) {
        if (!error.isEmpty())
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
    if (!doc->saveNotes().isEmpty())
        QMessageBox::information(this, "Save", "The file was saved. A few things were changed to fit the format:\n\n• "
                                                   + doc->saveNotes().join("\n• "));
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
    if (!view)
        return false;
    // Another window on the same document (Window > Arrange > New Window) keeps it open.
    CanvasView* sibling = nullptr;
    for (int i = 0; i < m_tabs->count(); ++i) {
        auto* v = static_cast<CanvasView*>(m_tabs->widget(i));
        if (v != view && v->document() == view->document())
            sibling = v;
    }
    if (!sibling && !maybeSave(view))
        return false;
    m_tabs->removeTab(index);
    if (sibling) {
        if (view->document()->parent() == view)
            view->document()->setParent(sibling);
    } else {
        m_autoSave->forget(view->document());
    }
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
    QImage img = QApplication::clipboard()->image();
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
    if (Layer* f = d->activeLayer(); f && f->frameShape) {
        // A frame is selected: the picture goes inside it.
        FrameTool::fillFrame(f, img);
        d->commit("Paste into Frame");
        return;
    }
    // Paste where it was copied from if that fits, otherwise centred in view.
    QPoint at = m_pasteOrigin;
    if (!QRect(at, img.size()).intersects(QRect(QPoint(0, 0), d->size())) || img.size() != m_pasteSize)
        at = (v->visibleImageRect().center() - QPointF(img.width() / 2.0, img.height() / 2.0)).toPoint();
    if (!pasteColors(img, d))
        return;
    ImageOps::pasteAsLayer(d, img.convertToFormat(QImage::Format_ARGB32_Premultiplied), at);
}

bool MainWindow::pasteColors(QImage& img, Document* d)
{
    // Pictures from other programs are taken as sRGB.
    const QByteArray from = img.size() == m_pasteSize ? m_pasteProfile : QByteArray();
    const QByteArray to = Channels::setup(d).icc;
    if (ColorProfiles::sameColors(from, to))
        return true;
    if (ColorProfiles::settings().askMismatchPaste && m_quietOpen == 0 && !ActionManager::get().playing()) {
        QMessageBox box(QMessageBox::Question, "Paste Profile Mismatch",
                        QString("The pasted picture's color profile (%1) doesn't match this document's (%2).")
                            .arg(Channels::profileName(from), Channels::profileName(to)), QMessageBox::NoButton, this);
        QPushButton* conv = box.addButton("Convert (keep the look)", QMessageBox::AcceptRole);
        QPushButton* keep = box.addButton("Don't Convert (keep the numbers)", QMessageBox::ActionRole);
        box.addButton(QMessageBox::Cancel);
        box.setDefaultButton(conv);
        box.exec();
        if (box.clickedButton() == keep)
            return true;
        if (box.clickedButton() != conv)
            return false;
    }
    const ColorProfiles::Settings st = ColorProfiles::settings();
    if (const auto t = ColorProfiles::transform(from, to, st.intent, st.blackPoint)) {
        img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        ColorProfiles::convertImage(img, *t);
    }
    return true;
}

void MainWindow::editFill()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    Layer* layer = d->activeLayer();
    if (!layer || layer->isGroup) {
        statusBar()->showMessage("Select a pixel layer to fill.", 3000);
        return;
    }
    FillDialog dlg(m_settings.foreground, m_settings.background, this);
    QJsonObject rec;
    if (ActionManager::get().takePlayback(&rec))
        dlg.setValues(rec);
    else if (dlg.exec() != QDialog::Accepted)
        return;
    else
        ActionManager::get().setPendingParams(dlg.values());
    ToolUtil::ensureCoversCanvas(layer, d->size());
    const QImage before = layer->image;
    layer->image = before.copy();
    const double opacity = dlg.opacity() / 100.0;
    const auto kind = dlg.contents();
    if (kind == FillDialog::ContentAware) {
        layer->image = before;
        if (contentAwareFillLayer(d, layer, opacity, dlg.colorAdaptation()))
            d->commit("Content-Aware Fill");
        return;
    }
    if (kind == FillDialog::Pattern || kind == FillDialog::History) {
        QImage src(d->size(), QImage::Format_ARGB32_Premultiplied);
        src.fill(Qt::transparent);
        QPainter p(&src);
        if (kind == FillDialog::Pattern) {
            p.fillRect(src.rect(), QBrush(Patterns::at(dlg.pattern()).image));
        } else {
            const Layer* h = d->historySourceLayer(layer->id());
            if (h && !h->image.isNull())
                p.drawImage(h->offset, h->image);
        }
        p.end();
        ImageOps::drawOverLayerMode(layer, src, opacity, dlg.mode(), d);
    } else {
        QImage all(d->size(), QImage::Format_Grayscale8);
        all.fill(255);
        if (dlg.mode() == int(BlendMode::Normal)) {
            ImageOps::fillLayer(layer, all, dlg.color(), opacity, d);
        } else {
            const QRgb rgb = dlg.color().rgb();
            ImageOps::fillLayerWith(layer, all, [rgb](int, int) { return rgb; }, opacity, dlg.mode(), d);
        }
    }
    if (dlg.preserveTransparency()) {
        // Keep each pixel's original transparency.
        for (int y = 0; y < layer->image.height(); ++y) {
            QRgb* o = reinterpret_cast<QRgb*>(layer->image.scanLine(y));
            const QRgb* b = reinterpret_cast<const QRgb*>(before.constScanLine(y));
            for (int x = 0; x < layer->image.width(); ++x) {
                const int na = qAlpha(o[x]), oa = qAlpha(b[x]);
                if (na == oa)
                    continue;
                if (na == 0) {
                    o[x] = b[x];
                    continue;
                }
                o[x] = qRgba(qRed(o[x]) * oa / na, qGreen(o[x]) * oa / na, qBlue(o[x]) * oa / na, oa);
            }
        }
    }
    d->commit("Fill");
}

void MainWindow::editStroke()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    v->finishTool();
    Document* d = v->document();
    Layer* layer = d->activeLayer();
    if (!layer || layer->isGroup) {
        statusBar()->showMessage("Select a pixel layer to stroke.", 3000);
        return;
    }
    StrokeDialog dlg(m_settings.foreground, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    QImage sel = d->selection();
    if (sel.isNull()) {
        // No selection: stroke the layer's content edge.
        sel = QImage(d->size(), QImage::Format_Grayscale8);
        sel.fill(0);
        for (int y = 0; y < d->height(); ++y) {
            const int ly = y - layer->offset.y();
            if (ly < 0 || ly >= layer->image.height())
                continue;
            const QRgb* src = reinterpret_cast<const QRgb*>(layer->image.constScanLine(ly));
            uchar* m = sel.scanLine(y);
            for (int x = 0; x < d->width(); ++x) {
                const int lx = x - layer->offset.x();
                if (lx >= 0 && lx < layer->image.width())
                    m[x] = uchar(qAlpha(src[lx]));
            }
        }
    }
    const int w = dlg.width();
    QImage outer, inner;
    switch (dlg.location()) {
    case StrokeDialog::Inside: outer = SelectOps::threshold(sel); inner = SelectOps::contract(sel, w); break;
    case StrokeDialog::Outside: outer = SelectOps::expand(SelectOps::threshold(sel), w); inner = SelectOps::threshold(sel); break;
    default: outer = SelectOps::expand(SelectOps::threshold(sel), (w + 1) / 2); inner = SelectOps::contract(sel, w / 2); break;
    }
    QImage band(d->size(), QImage::Format_Grayscale8);
    for (int y = 0; y < d->height(); ++y) {
        const uchar* o = outer.constScanLine(y);
        const uchar* i = inner.constScanLine(y);
        uchar* b = band.scanLine(y);
        for (int x = 0; x < d->width(); ++x)
            b[x] = uchar(o[x] * (255 - i[x]) / 255);
    }
    ToolUtil::ensureCoversCanvas(layer, d->size());
    layer->image = layer->image.copy();
    const int locks = layer->locks;
    if (dlg.preserveTransparency())
        layer->locks |= Layer::LockTransparency;
    {
        const ImageOps::KeepTransparency keep(layer);
        if (dlg.mode() == int(BlendMode::Normal)) {
            ImageOps::fillLayerMasked(layer, band, dlg.color(), dlg.opacity() / 100.0, d->size());
        } else { // the line may lie outside the selection
            const QImage kept = d->selection();
            if (!kept.isNull())
                d->setSelection(QImage(), {}, false);
            const QRgb rgb = dlg.color().rgb();
            ImageOps::fillLayerWith(layer, band, [rgb](int, int) { return rgb; }, dlg.opacity() / 100.0, dlg.mode(), d);
            if (!kept.isNull())
                d->setSelection(kept, {}, false);
        }
    }
    layer->locks = locks;
    d->commit("Stroke");
}

void MainWindow::defineBrush()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    // The selected area of the image (or all of it), darker = more paint.
    QRect r = d->hasSelection() ? d->selectionBounds() : QRect(QPoint(0, 0), d->size());
    if (r.width() > 2500 || r.height() > 2500) {
        QMessageBox::information(this, "Define Brush Preset", "Brushes can be up to 2500 × 2500 pixels. Select a smaller area.");
        return;
    }
    const QImage img = d->image().copy(r);
    QImage tip(r.size(), QImage::Format_Grayscale8);
    for (int y = 0; y < r.height(); ++y) {
        const QRgb* s = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        uchar* o = tip.scanLine(y);
        for (int x = 0; x < r.width(); ++x) {
            const int a = qAlpha(s[x]);
            const int g = a ? qGray(qRgb(qRed(s[x]) * 255 / a, qGreen(s[x]) * 255 / a, qBlue(s[x]) * 255 / a)) : 255;
            int v2 = (255 - g) * a / 255;
            if (d->hasSelection())
                v2 = v2 * d->selectionAt(r.x() + x, r.y() + y) / 255;
            o[x] = uchar(v2);
        }
    }
    bool ok = false;
    const QString name = QInputDialog::getText(this, "Brush Name", "Name:", QLineEdit::Normal, "Sampled Brush", &ok);
    if (!ok)
        return;
    BrushPreset p;
    p.name = name;
    p.tip = tip;
    p.size = std::max(r.width(), r.height());
    p.spacing = 25;
    BrushLibrary::instance()->add(p);
    m_settings.tip.sampled = tip;
    m_settings.tip.name = name;
    m_optionsBar->refresh();
    statusBar()->showMessage("Brush added to the Brushes panel.", 3000);
    m_brushes->refresh();
    m_brushSettings->refresh();
}

void MainWindow::definePattern()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    const QRect r = d->hasSelection() ? d->selectionBounds() : QRect(QPoint(0, 0), d->size());
    if (r.width() > 1500 || r.height() > 1500) {
        QMessageBox::information(this, "Define Pattern", "Patterns can be up to 1500 × 1500 pixels. Select a smaller area.");
        return;
    }
    bool ok = ActionManager::get().playing(); // (an action doesn't stop to ask for the name)
    const QString name = ok ? QString("Pattern") : QInputDialog::getText(this, "Pattern Name", "Name:", QLineEdit::Normal, "Pattern", &ok);
    if (!ok)
        return;
    Patterns::add(name, d->image().copy(r));
    statusBar()->showMessage("Pattern added. It shows up in Fill, the Pattern Stamp and brush textures.", 4000);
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
    if (m_optionsBar)
        m_optionsBar->refresh();
    QTimer::singleShot(0, this, &MainWindow::annotationsUpdated);
    CanvasView* view = currentView();
    m_navigator->setView(view);
    m_layers->setDocument(view ? view->document() : nullptr);
    m_histogram->setDocument(view ? view->document() : nullptr);
    m_pagesPanel->setDocument(view ? view->document() : nullptr);
    m_pixelPanel->setDocument(view ? view->document() : nullptr);
    m_spritePanel->setDocument(view ? view->document() : nullptr);
    m_materialsPanel->setView(view);
    setLayerPanelsDocument(view ? view->document() : nullptr);
    if (view) {
        m_history->setDocument(view->document());
        m_info->setDocumentInfo(view->document()->size(), view->document()->dpi());
        m_statusZoom->setText(zoomText(view->screenZoom()));
        m_statusSize->setText(sizeText(view->document()));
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

QString MainWindow::sizeText(const Document* d) const
{
    const QString size = QString("%1 x %2 px").arg(d->width()).arg(d->height());
    if (!d->hasPages())
        return size;
    const int at = Pages::current(d);
    return size + (at < 0 ? ", " + Pages::label(d, d->livePage()) : QString(", page %1 of %2").arg(at + 1).arg(Pages::count(d)));
}

void MainWindow::updateTabTitle(CanvasView* view)
{
    const int i = m_tabs->indexOf(view);
    if (i < 0)
        return;
    updateLook();
    if (!Look::standard()) {
        m_tabs->setTabText(i, lookTabText(view));
        return;
    }
    Document* d = view->document();
    const QString layerName = d->activeLayer() ? d->activeLayer()->name + ", " : QString();
    const ColorMode m = Channels::setup(d).mode;
    const QString bits = "/" + QString::number(Channels::setup(d).depth);
    const QString mode = m == ColorMode::Grayscale ? "Gray" + bits : m == ColorMode::Indexed ? "Index"
                       : m == ColorMode::Bitmap ? "Bitmap" : m == ColorMode::Duotone ? "Duotone" + bits
                       : Channels::modeName(m) + bits;
    m_tabs->setTabText(i, QString("%1 @ %2 (%3%4)%5").arg(d->displayName(), zoomText(view->screenZoom()), layerName, mode,
                                                           d->isModified() ? "*" : ""));
}

void MainWindow::updateWindowTitle()
{
    CanvasView* v = currentView();
    updateLook();
    if (!Look::standard())
        setWindowTitle(lookTitle(v));
    else if (!v)
        setWindowTitle("PhotoEditorPlus");
    else
        setWindowTitle(QString("%1%2 @ %3 - PhotoEditorPlus")
                           .arg(v->document()->displayName(), v->document()->isModified() ? "*" : "",
                                zoomText(v->screenZoom())));
    m_topBar->setTitle(windowTitle());
}

void MainWindow::updateActions()
{
    const bool hasDoc = currentView() != nullptr;
    for (QAction* a : m_docActions)
        a->setEnabled(hasDoc);
    m_layerLocked = false;
    m_pixelsLocked = false; // (looked at again below)
    if (m_quickMaskAction)
        m_quickMaskAction->setChecked(hasDoc && currentView()->document()->quickMask());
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
    const auto selected = d->selectedLayers();
    const bool allLocked = hasLayer && l->isLocked(Layer::LockAll);
    const bool anyLocked = std::any_of(selected.begin(), selected.end(), [](const Layer* x) { return x->isLocked(Layer::LockAll); });
    m_layerActions.remove->setEnabled(hasLayer && d->layerCount() > 1 && !anyLocked);
    m_layerActions.group->setEnabled(hasLayer && (!l->isBackground || selected.size() > 1));
    m_layerActions.ungroup->setEnabled(std::any_of(selected.begin(), selected.end(), [](const Layer* x) { return x->isGroup; }));
    m_layerActions.clip->setEnabled(hasLayer && !allLocked && !l->isBackground && l->indexInParent() > 0);
    m_layerActions.mergeDown->setEnabled((hasBelow || selected.size() > 1) && !anyLocked);
    // Commands that change pixels rest while the layer's pixels are locked (its mask can still be edited).
    if (m_pixelActions.isEmpty()) {
        QStringList ids = {"Edit/Cut", "Edit/Fill", "Edit/Content-Aware Fill", "Edit/Clear", "Edit/Remove Selected Area",
                           "Edit/Fill with Foreground Color", "Edit/Fill with Background Color", "Edit/Stroke",
                           "Edit/Remove Wires and Power Lines", "Edit/Content-Aware Scale", "Edit/Puppet Warp", "Edit/Cage Warp",
                           "Edit/Perspective Warp", "Image/Apply Image", "Image/Auto Tone", "Image/Auto Contrast", "Image/Auto Color",
                           "Layer/New/Layer via Cut", "Layer/Matting/Color Decontaminate", "Layer/Matting/Defringe",
                           "Layer/Matting/Remove Black Matte", "Layer/Matting/Remove White Matte", "Layer/Layer Mask/Apply"};
        for (const QString& id : ids)
            if (QAction* a = Shortcuts::findCommand(id); a && !m_aiActions.contains(a))
                m_pixelActions << a;
        m_pixelActions << Shortcuts::commandsUnder("Image/Adjustments/") << Shortcuts::commandsUnder("Filter/");
    }
    const bool locked = hasLayer && (l->isLocked(Layer::LockAll) || (l->isLocked(Layer::LockPixels) && !d->maskEditing()));
    if (locked != m_pixelsLocked) {
        for (QAction* a : m_pixelActions)
            a->setEnabled(!locked && (a != m_lastFilterAction || !m_lastFilterId.isEmpty()));
        m_pixelsLocked = locked;
    }
    // "Lock all" also rests everything that changes the layer in other ways.
    if (m_lockedActions.isEmpty())
        for (const char* group : {"Layer/Layer Style/", "Layer/Layer Mask/", "Layer/Vector Mask/", "Layer/Rasterize/"})
            for (QAction* a : Shortcuts::commandsUnder(group))
                if (a != Shortcuts::findCommand("Layer/Layer Style/Copy Layer Style") && !m_pixelActions.contains(a))
                    m_lockedActions << a;
    if (allLocked != m_layerLocked) {
        for (QAction* a : m_lockedActions)
            a->setEnabled(!allLocked);
        m_layerLocked = allLocked;
    }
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

void MainWindow::clearRecent()
{
    if (QMessageBox::question(this, "Clear All Recent", "Empty the list of recent files?\n\nThe files themselves stay where they are.") != QMessageBox::Yes)
        return;
    QSettings().remove("recentFiles");
    rebuildRecentMenus();
}

void MainWindow::rebuildRecentMenus()
{
    const QStringList recent = QSettings().value("recentFiles").toStringList();
    m_recentMenu->clear();
    for (int i = 0; i < recent.size() && i < maxRecentMenu(); ++i) {
        const QString path = recent[i];
        const QString inCloud = CloudSync::instance()->label(path);
        m_recentMenu->addAction(QFileInfo(path).fileName() + (inCloud.isEmpty() ? QString() : " (" + inCloud.section(" / ", 0, 0) + ")"),
                                this, [this, path] { openFile(path); })->setToolTip(inCloud.isEmpty() ? path : inCloud);
    }
    QHash<QString, QDateTime> times;
    const QVariantMap stored = QSettings().value("recentTimes").toMap();
    for (auto it = stored.begin(); it != stored.end(); ++it)
        times.insert(it.key(), it.value().toDateTime());
    m_home->setRecentFiles(recent, times);
    if (m_documentHistory)
        m_documentHistory->setFiles(recent);
    if (recent.isEmpty()) {
        m_recentMenu->addAction("(none)")->setEnabled(false);
    } else {
        m_recentMenu->addSeparator();
        m_recentMenu->addAction("Clear All Recent…", this, &MainWindow::clearRecent);
    }
}

void MainWindow::onCursorMoved(const QPoint& pos, bool inside)
{
    CanvasView* v = currentView();
    if (!v || !inside) {
        m_info->clearPixel();
        m_statusPos->clear();
        if (m_cursorLabel)
            m_cursorLabel->clear();
        return;
    }
    m_info->setPixel(pos, v->document()->sampleColor(pos.x(), pos.y()));
    m_statusPos->setText(QString("X: %1  Y: %2").arg(pos.x()).arg(pos.y()));
    if (m_cursorLabel)
        m_cursorLabel->setText(QString("%1, %2").arg(pos.x()).arg(pos.y()));
}

// mode: 0 free, 1 scale, 2 rotate, 3 skew, 4 distort, 5 perspective, 6 warp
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
    m_optionsBar->setWarpState(t->warping(), t->warpPreset());
    return true;
}

// Edit > Puppet Warp: pins and bending right on the canvas. Layer masks (and alpha
// channels) still use the Puppet Warp window.
void MainWindow::startPuppetWarp()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    Layer* l = d->activeLayer();
    const bool onMask = l && d->maskEditing() && !l->mask.isNull();
    if (!l || onMask || d->editingAlpha() >= 0 || l->text || l->shape || l->isGroup || l->isSpecial()) {
        runFilter("puppetWarp", true);
        return;
    }
    PuppetTool* t = v->puppetTool();
    if (t->active())
        return;
    v->finishTool();
    if (!t->begin({}))
        return;
    v->setTool(ToolId::PuppetWarp);
    m_optionsBar->setTool(ToolId::PuppetWarp);
    m_optionsBar->refresh();
}

// Filter > Render > Relight: the light is dragged on the canvas. Masks and alpha channels use the window.
bool MainWindow::startRelight()
{
    CanvasView* v = currentView();
    if (!v)
        return false;
    Document* d = v->document();
    Layer* l = d->activeLayer();
    const bool onMask = l && d->maskEditing() && !l->mask.isNull();
    if (!l || onMask || d->editingAlpha() >= 0 || l->text || l->shape || l->isGroup || l->isSpecial())
        return false;
    RelightTool* t = v->relightTool();
    if (t->active())
        return true;
    v->finishTool();
    Filters::setDepthMap(QImage());
    if (m_settings.relight.value("depth").toBool() && !ensureDepthMap(d))
        m_settings.relight["depth"] = false;
    if (!t->begin())
        return true;
    v->setTool(ToolId::Relight);
    m_optionsBar->setTool(ToolId::Relight);
    m_optionsBar->refresh();
    return true;
}

// Edit > Cage Warp: a cage drawn on the canvas bends what is inside it.
void MainWindow::startCageWarp()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    Document* d = v->document();
    Layer* l = d->activeLayer();
    const bool onMask = l && d->maskEditing() && !l->mask.isNull();
    if (!l || onMask || d->editingAlpha() >= 0 || l->text || l->shape || l->isGroup || l->isSpecial()) {
        statusBar()->showMessage("Cage Warp works on a layer with pixels (or a smart object). Rasterize type and shapes first.", 6000);
        return;
    }
    CageTool* t = v->cageTool();
    if (t->active())
        return;
    v->finishTool();
    if (!t->begin())
        return;
    v->setTool(ToolId::CageWarp);
    m_optionsBar->setTool(ToolId::CageWarp);
    m_optionsBar->refresh();
}

// Filter > Blur Gallery: pins, rings and handles on the canvas. Masks and alpha channels still use
// the filter's own window.
bool MainWindow::startBlurGallery(int kind)
{
    CanvasView* v = currentView();
    if (!v)
        return false;
    Document* d = v->document();
    Layer* l = d->activeLayer();
    const bool onMask = l && d->maskEditing() && !l->mask.isNull();
    if (!l || onMask || d->editingAlpha() >= 0 || l->text || l->shape || l->isGroup || l->isSpecial())
        return false;
    BlurGalleryTool* t = v->blurGalleryTool();
    if (t->active())
        return true;
    v->finishTool();
    if (!t->begin(BlurGallery::Kind(kind), {}))
        return true;
    v->setTool(ToolId::BlurGallery);
    m_optionsBar->setTool(ToolId::BlurGallery);
    m_optionsBar->refresh();
    CrashLog::note("Blur Gallery on canvas");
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
    CrashLog::note("Tool: " + toolInfo(id).name);
    m_optionsBar->setTool(id);
    const ToolVariant& v = m_toolBox->currentEntry();
    if (v.id == id)
        m_optionsBar->setToolIcon(v.iconPath, v.name);
    if (m_toolOptions)
        m_toolOptions->setTool(v.id == id ? v.name : toolInfo(id).name);
    m_optionsBar->refresh();
    for (int i = 0; i < m_tabs->count(); ++i)
        static_cast<CanvasView*>(m_tabs->widget(i))->setTool(id);
    updateBrushTargets(id);
    if (ModelView* side = ModelView::of(currentView()))
        side->updateBar();
    if (id == ToolId::Type)
        refreshTypeUi();
}

void MainWindow::updateBrushTargets(ToolId id)
{
    static const ToolId brushTools[] = {ToolId::Brush, ToolId::Eraser, ToolId::Pencil, ToolId::ColorReplace,
                                        ToolId::MixerBrush, ToolId::BgEraser, ToolId::CloneStamp, ToolId::PatternStamp,
                                        ToolId::SpotHeal, ToolId::Heal, ToolId::HistoryBrush, ToolId::Blur,
                                        ToolId::Sharpen, ToolId::Smudge, ToolId::Dodge, ToolId::Burn, ToolId::Sponge};
    BrushParams* target = nullptr;
    for (ToolId t : brushTools)
        if (t == id)
            target = &PaintTool::paramsFor(&m_settings, id);
    m_brushes->setTarget(target);
    m_brushSettings->setTarget(target);
}

// ---------------------------------------------------------------- events

bool MainWindow::nativeEvent(const QByteArray& eventType, void* message, qintptr* result)
{
    if (WindowFrame::nativeEvent(this, m_topBar, eventType, message, result))
        return true;
    return QMainWindow::nativeEvent(eventType, message, result);
}

void MainWindow::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::WindowStateChange)
        WindowFrame::stateChanged(this);
    QMainWindow::changeEvent(event);
}

void MainWindow::closeEvent(QCloseEvent* event)
{
    QSet<Document*> asked;
    for (int i = 0; i < m_tabs->count(); ++i) {
        auto* v = static_cast<CanvasView*>(m_tabs->widget(i));
        if (asked.contains(v->document()))
            continue;
        asked.insert(v->document());
        if (!maybeSave(v)) {
            event->ignore();
            return;
        }
    }
    finishUploads();
    Versions::instance()->waitForCopies();
    // Don't remember the panels as hidden just because the Home screen is showing.
    for (QWidget* w : m_hiddenForHome)
        if (w)
            w->show();
    m_hiddenForHome.clear();
    QSettings s;
    s.setValue("window/geometry", saveGeometry());
    s.setValue("window/state", saveState(kStateVersion));
    s.setValue("panels/layout", QJsonDocument(m_panelArea->layoutJson()).toJson(QJsonDocument::Compact));
    m_panelArea->closeFlyout();
    m_autoSave->cleanupOnExit();
    if (m_coach)
        m_coach->stop();
    delete m_browser.data(); // (a window of its own: it would keep the program running)
    event->accept();
}

void MainWindow::recoverDocuments()
{
    AutoSave::offerRecovery(this, [this](Document* doc) {
        showHome(false);
        addDocument(doc, false);
    });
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
        const bool plugins = std::all_of(paths.begin(), paths.end(), [](const QString& p) { return p.endsWith(".py", Qt::CaseInsensitive); });
        if (!paths.isEmpty() && plugins) {
            event->acceptProposedAction();
            QTimer::singleShot(0, this, [this, paths] { addPlugins(paths); });
            return;
        }
        // A picture dropped on a picture frame goes inside it.
        CanvasView* v = currentView();
        if (v && paths.size() == 1 && !PsPresets::kindOf(paths.first()) && (!m_home || !m_home->isVisible())) {
            const QPoint at = v->viewport()->mapFrom(this, event->position().toPoint());
            Layer* f = v->viewport()->rect().contains(at) ? FrameTool::frameAt(v->document(), v->viewToImage(v->toFlat(at)), false) : nullptr;
            if (f) {
                event->acceptProposedAction();
                QTimer::singleShot(0, this, [this, id = f->id(), path = paths.first()] { fillFrameWith(id, path); });
                return;
            }
        }
        openFiles(paths);
    } else if (md->hasImage()) {
        auto* doc = new Document(qvariant_cast<QImage>(md->imageData()), this);
        doc->setUntitledName(QString("Untitled-%1").arg(++m_untitledCounter));
        addDocument(doc, true);
    }
    event->acceptProposedAction();
}

// ------------------------------------------------------------------ select menu

void MainWindow::colorRange()
{
    CanvasView* v = currentView();
    if (!v)
        return;
    ColorRangeDialog dlg(v->document(), m_settings.foreground, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    v->document()->setSelection(dlg.mask(), "Color Range");
}

void MainWindow::modifySelection(int kind)
{
    CanvasView* v = currentView();
    if (!v || !v->document()->hasSelection())
        return;
    Document* d = v->document();
    const char* titles[] = {"Border Selection", "Smooth Selection", "Expand Selection", "Contract Selection",
                            "Feather Selection"};
    const char* labels[] = {"Width:", "Sample Radius:", "Expand By:", "Contract By:", "Feather Radius:"};
    bool ok = false;
    QImage m;
    if (kind == 4) {
        const double r = QInputDialog::getDouble(this, titles[kind], labels[kind], m_lastFeather, 0.1, 1000, 1, &ok);
        if (!ok)
            return;
        m_lastFeather = r;
        m = SelectOps::feather(d->selection(), r);
        d->setSelection(m, "Feather");
        return;
    }
    const int defaults[] = {m_modifyValues[0], m_modifyValues[1], m_modifyValues[2], m_modifyValues[3]};
    const int val = QInputDialog::getInt(this, titles[kind], QString(labels[kind]) + " (pixels)", defaults[kind], 1,
                                         kind == 0 ? 200 : 500, 1, &ok);
    if (!ok)
        return;
    m_modifyValues[kind] = val;
    const char* names[] = {"Border", "Smooth", "Expand", "Contract"};
    switch (kind) {
    case 0: m = SelectOps::border(d->selection(), val); break;
    case 1: m = SelectOps::smooth(d->selection(), val); break;
    case 2: m = SelectOps::expand(d->selection(), val); break;
    default: m = SelectOps::contract(d->selection(), val); break;
    }
    d->setSelection(m, names[kind]);
}

void MainWindow::growSelection(bool contiguous)
{
    CanvasView* v = currentView();
    if (!v || !v->document()->hasSelection())
        return;
    Document* d = v->document();
    const QImage src = SelectOps::samplingImage(d, m_settings.wandSampleAll);
    d->setSelection(SelectOps::growSimilar(src, d->selection(), m_settings.wandTolerance, contiguous),
                    contiguous ? "Grow" : "Similar");
}

void MainWindow::showPreferences(int page)
{
    PreferencesDialog dlg(this, page);
    dlg.exec();
    updateAiActions(); // AI packs come and go there, also when the window is cancelled
}

void MainWindow::openReferenceImage()
{
    auto* w = new ReferenceImageWindow(this);
    ColorSwatches* sw = m_toolBox->swatches();
    connect(w, &ReferenceImageWindow::foregroundPicked, sw, &ColorSwatches::setForeground);
    connect(w, &ReferenceImageWindow::backgroundPicked, sw, &ColorSwatches::setBackground);
    const QString last = QSettings().value("reference/lastFile").toString();
    if (!last.isEmpty() && QFileInfo::exists(last))
        w->loadFile(last);
    w->move(mapToGlobal(QPoint(width() - w->width() - 320, 120)));
    w->show();
}
