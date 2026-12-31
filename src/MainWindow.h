#pragma once

#include "LessonCoach.h"
#include "Panorama360.h"
#include "PyPlugins.h"
#include "ToolSettings.h"
#include "Tools.h"

#include <QHash>
#include <QVariant>
#include <QMainWindow>
#include <QJsonObject>
#include <QPointer>

#include <functional>

namespace Craft { class Pattern; }
namespace ImageTrace { struct Result; }
struct Model3d;
class TextSearch;
namespace Pages { enum class Layout; }
class QAction;
class QDockWidget;
class QLabel;
class QListWidget;
class HomePage;
class QMenu;
class QStackedWidget;
class QTabWidget;
class CanvasView;
class ColorPanel;
class Document;
class HistoryPanel;
class InfoPanel;
class LayersPanel;
class NavigatorPanel;
class OptionsBar;
class ToolBox;
class TextTool;
class Layer;
using LayerPtr = std::shared_ptr<Layer>;
class CharacterPanel;
class ParagraphPanel;

class DocArea;
class AutoSave;
class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    void runFilterForTest(const QString& id, const QJsonObject& p) { runFilter(id, false, p); }
    void recoverDocuments();
    CanvasView* createView(Document* doc); // offer auto-saved copies left by a crash
    explicit MainWindow(QWidget* parent = nullptr);
    // The menus stand in the top bar (looks/TopBar.h). QMainWindow's own menuBar() would replace that bar: never call it.
    class QMenuBar* menuBar() const;
    class QStatusBar* statusBar() const; // (the GIMP style has it under the picture only)

    void openFiles(const QStringList& paths);
    // A droplet: runs its job on the files dropped on it. False when windows were left open to look at.
    bool runDroplet(const QString& jobFile, const QStringList& paths);

protected:
    void closeEvent(QCloseEvent* event) override;
    bool nativeEvent(const QByteArray& eventType, void* message, qintptr* result) override;
    void changeEvent(QEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    friend class MainWindowChecks; // tests/PolishChecks.cpp
    friend class StudioChecks;     // tests/StudioChecks.cpp
    friend class MakerChecks;      // tests/MakerChecks.cpp
    friend class PaperChecks;      // tests/PaperChecks.cpp
    friend class LooksChecks;      // tests/LooksChecks.cpp
    friend class PagesUiChecks;
    friend class AddonUiChecks;    // tests/AddonChecks.cpp
    friend class ModelUiChecks;    // tests/PagesChecks.cpp
    friend class ModelMaterialUiChecks; // tests/ModelMaterialChecks.cpp
    friend class FormatUiChecks;   // tests/FormatChecks.cpp
    // setup
    void createMenus();
    void createDocks();
    void createStatusBar();
    QStatusBar* m_statusBar = nullptr;
    QWidget* m_center = nullptr;              // the pictures (m_central), and in the GIMP style the status bar
    QWidget* m_emptyPage = nullptr;           // GIMP style: what stands there without a picture
    // Status bar info readout (MainWindowStatus.cpp)
    void createStatusInfo();
    void updateStatusInfo();
    QString statusInfoText(int which) const;
    static qint64 processMemoryBytes();
    static int efficiencyPercent();
    class QToolButton* m_statusInfo = nullptr;
    class QWidget* m_exposureBox = nullptr;   // 32-bit preview exposure (status bar)
    class QSlider* m_exposureSlider = nullptr;
    class QToolButton* m_exposureValue = nullptr;
    QWidget* createWelcomePage();
    void showHome(bool on, bool asked = false); // asked: not just because no picture is open
    void leaveHome();
    bool startTransform(int mode, bool selectionOnly);
    void startPuppetWarp();
    void startCageWarp();
    void balloonCommand(const QString& what);
    void photoTextCommand(const QString& what); // MainWindowTypeExtras.cpp
    void applyTypeSoften(double px);
    void meshCommand(const QString& what);
    void poseFigure(Layer* old = nullptr);           // Layer > New > Pose Figure (3D)
    void startAnimate();                     // keyframes on the canvas (MainWindowVideo.cpp)
    void motionCommand(const QString& what); // ... its options bar
    bool startRelight();
    void colorRange();
    void modifySelection(int kind); // 0 border, 1 smooth, 2 expand, 3 contract, 4 feather
    void growSelection(bool contiguous);
    void selectAndMask();
    void selectSky();
    void selectByTyping();
    void focusArea();
    void skyReplacement();
    void findDistractions();
    void editStroke();
    void defineBrush();
    void definePattern();
    void showPreferences(int page);
    QAction* m_quickMaskAction = nullptr;
    double m_lastFeather = 5.0;
    int m_modifyValues[4] = {5, 2, 5, 5};
    void quickTransform(int degrees, int flip);
    QList<QWidget*> workspaceWidgets() const;
    void resetWorkspace();
    void updateDockTitles();
    void restoreSettings();

    // documents
    void newDocument();
    static QString openFilter(); // the file kinds for "Open" windows
    void newFromTemplate();
    void saveAsTemplate();
    void chooseFramePicture(quint64 layerId);
    QImage readPicture(const QString& path, QString* why); // any format the app opens, as a flat picture
    bool fillFrameWith(quint64 layerId, const QString& path);
    void openDialog();
    // develop: Camera Raw settings to open the photo with (no window); null = show the window for RAW files.
    bool openFile(const QString& path, const QJsonObject* develop = nullptr);
    void addDocument(Document* doc, bool isNew);
    bool saveDocument(CanvasView* view);
    int askAboutLosses(Document* doc);
    bool saveDocumentAs(CanvasView* view, bool asCopy, const QString& folder = {});
    // Asks what the format needs, then writes the file (Save As, Save to Cloud).
    bool writeDocumentAs(CanvasView* view, QString path, bool asCopy);
    // Google Drive, Dropbox, OneDrive (MainWindowCloud.cpp)
    void setupCloud();
    void openFromCloud();
    bool saveToCloud(CanvasView* view);
    void freshenCloudCopy(const QString& path);
    void finishUploads(); // when closing
    void cloudConflict(const QString& path, bool deletedThere);
    QLabel* m_cloudStatus = nullptr;
    bool m_cloudFresh = false; // the files being opened were downloaded a moment ago
    QStringList m_cloudTold;   // failed uploads the person knows about
    bool closeTab(int index);
    bool closeAll();
    bool maybeSave(CanvasView* view);
    QPoint m_pasteOrigin;
    QSize m_pasteSize;
    void pasteAsNewDocument();
    void pasteSpecial(int kind);
    void perspectiveWarp();
    // Photo workflow (MainWindowPhoto.cpp)
    void autoAlignLayers();
    void autoBlendLayers();
    void photomerge();
    void mergeToHdr();
    void loadFilesIntoStack(bool focusStack = false);
    void stackMode(int mode);
    // Automation (MainWindowAutomate.cpp)
    void contactSheet();
    void imageProcessor();
    void runScriptFile(const QString& path);
    void variablesDialog();
    QMenu* m_scriptsMenu = nullptr;
    void annotationAction(const QString& what); // options-bar buttons of the ruler/count/note/sampler tools
    void annotationsUpdated();                  // refresh Info samplers, Notes and Measurement Log
    void showPanelByName(const QString& name);
    void createLibraryDocks(const std::function<QDockWidget*(const QString&, const QString&, QWidget*)>& makeDock);
    void reloadLibraryPanels();
    QDockWidget* libraryDock(const QString& title) const;
    QList<QDockWidget*> m_libraryDocks;
    class PresetGridPanel* m_gradientsPanel = nullptr;
    class PresetGridPanel* m_patternsPanel = nullptr;
    class PresetGridPanel* m_shapesPanel = nullptr;
    class PresetGridPanel* m_stylesPanel = nullptr;
    class PresetGridPanel* m_charStylesPanel = nullptr;
    class PresetGridPanel* m_paraStylesPanel = nullptr;
    class HistogramPanel* m_histogram = nullptr;
    class PagesPanel* m_pagesPanel = nullptr;
    class PixelArtPanel* m_pixelPanel = nullptr;
    class SpritePanel* m_spritePanel = nullptr;
    class MaterialsPanel* m_materialsPanel = nullptr;
    void connectMaterialsPanel();
    bool editMaterialLayer(Layer* l);
    QMenu* m_modelAddMenu = nullptr;
    // Documents with several pages (MainWindowPages.cpp).
    void createPagesMenu(QMenu* image);
    void connectPagesPanel();
    void pageCommand(const QString& what);
    void insertPageFiles(Document* d, const QStringList& files);
    void exportPages(Document* d);
    int writePages(Document* d, const QString& path, const std::vector<int>& pages, Pages::Layout layout, int quality, QString* why);
    QString sizeText(const Document* d) const; // for the status bar
    class ColorWheelPanel* m_colorWheel = nullptr;
    class NotesPanel* m_notesPanel = nullptr;
    class MeasurementLogPanel* m_measurePanel = nullptr;
    class CloneSourcePanel* m_cloneSourcePanel = nullptr;   // 0 in place, 1 into selection, 2 outside selection
    // MainWindowBasics.cpp
    void revertDocument();
    // With version history. False without an error text: the person decided not to save.
    bool saveFile(Document* doc, const QString& path, int quality, QString* error);
    bool keepEarlierVersion(const QString& path); // before a file is saved over; asks when it can't be kept
    void versionHistory(const QString& path = QString());
    void duplicateImage();
    void fadeLastStep();
    void scaleEffects();
    void toggleLayerLocks();
    void toggleLayerVisibility();
    void selectAllLayers();
    void findLayers(bool isolate);
    void layerMatting(int kind);   // 0 defringe, 1 remove black matte, 2 remove white matte, 3 colour decontaminate

    // state
    CanvasView* currentView() const;
    void currentTabChanged();
    void updateTabTitle(CanvasView* view);
    void updateWindowTitle();
    void updateActions();
    void updateLayerActions();
    void updateUndoActions();
    void addRecentFile(const QString& path);
    void rebuildRecentMenus();
    void onCursorMoved(const QPoint& pos, bool inside);
    void onToolChanged(ToolId id);

    // type (MainWindowType.cpp)
    TextTool* editingTextTool() const;   // the type tool while it is typing in the current document
    Layer* activeTypeLayer() const;      // the active layer if it is a type layer
    void applyTypeChar(int field, const QVariant& value);
    void applyTypePara(int field, const QVariant& value);
    void applyTypeAntiAlias(int antiAlias);
    void toggleTypeOrientation();
    void setTypeOrientation(bool vertical);
    void convertTypeKind();
    // MainWindowWeb.cpp
    void createGenerateMenu(QMenu* file);
    void createSliceActions(QMenu* view);
    void webCommand(const QString& what);
    void makerCommand(const QString& what); // MainWindowMaker.cpp
    void textureSet();                      // MainWindowGames.cpp
    void spriteSheet();
    void splitSpriteSheet();
    void spriteCommand(const QString& what);   // Sprite Animation panel and Layer > Sprite Animation (MainWindowSprites.cpp)
    void createSpriteMenu(QMenu* layer);
    void pixelCommand(const QString& what); // the Pixel Art panel
    void setTileSize(const QSize& size);
    void makeQr(Layer* old);
    void collage();
    void craftPattern();
    void paperModel();
    void placePages(const QSizeF& paper, int pages, const QString& name, const std::function<std::vector<LayerPtr>(int page, double dpi)>& layers);
    void placePattern(const Craft::Pattern& p, const QString& name);
    void stickers();
    void printLayout();
    void grabPicture(const QString& from); // "screenshot", "webcam", "scanner"
    Layer* placeRecipe(Layer* old, const QImage& img, QPoint at, const QJsonObject& recipe, const QString& name, const QString& step);
    bool watermarkDialog();
    void repairPhoto();
    QImage repaired(const QImage& pic, const QImage& damage, int unfade, QString* why);
    void sortShoot(const QStringList& files = {});
    void groupPhoto(QStringList files = {});
    bool editRecipe(Layer* l);              // opens the window a layer was made with
    void drawCommand(const QString& what); // MainWindowDraw.cpp // slices and artboards: options bar buttons and menus
    void exportSlices();
    void cropAndStraighten();
    void fitImage();
    void guidesFromShape();
    // MainWindowScript.cpp
    void createDroplet();
    QString runJsx(const QString& path); // "" = fine
    // Python plug-ins (MainWindowPlugins.cpp)
    QString runPlugin(const QString& id, bool showDialog, const QJsonObject& settings = {}); // a command; "" = fine
    void addPlugins(const QStringList& paths);
    void managePlugins();
    friend struct PluginProbe;       // tests/PluginChecks.cpp
    void makePlugin();
    void customizeToolbar();
    // MainWindowTypeExtras.cpp
    void typeToOutlines(int kind);       // 0 Work Path, 1 shape layer, 2 frame
    TextSearch textSearch();
    void findReplaceText();
    void checkSpelling();
    void matchFont();
    void setTextLanguage(const QString& code);
    void fillLanguageMenu(QMenu* menu);
    void defineCustomShape();
    void refreshShapeLists();
    void importPresets(const QStringList& files = {}, int only = 0); // PsPresets::Kind
    QPointer<class FindReplaceDialog> m_findText;
    QPointer<class SpellDialog> m_spelling;
    void warpText();
    void updateDynamicText(); // Type > Insert Dynamic Text > Update All
    void rasterizeType();
    void refreshTypeUi();
    void createTypeMenu(class QMenuBar* mb);
    void showTypePanels();
    CharacterPanel* m_character = nullptr;
    ParagraphPanel* m_paragraph = nullptr;
    QDockWidget* m_characterDock = nullptr;
    QDockWidget* m_paragraphDock = nullptr;
    QAction* m_typeConvertAction = nullptr;

    QStackedWidget* m_central = nullptr;
    DocArea* m_tabs = nullptr; // open documents: tabs, tiled panes or floating windows
    HomePage* m_home = nullptr;
    QList<QPointer<QWidget>> m_hiddenForHome;
    bool m_homeHiding = false;
    int m_unattended = 0;     // > 0 while a batch or script works: problems are collected instead of shown
    QString m_openProblem;    // why the last file couldn't be opened
    int m_quietOpen = 0; // > 0 while batch tools open files (no Camera Raw window for RAW files)
    ToolBox* m_toolBox = nullptr;
    OptionsBar* m_optionsBar = nullptr;

    QDockWidget* m_colorDock = nullptr;
    QDockWidget* m_navigatorDock = nullptr;
    QDockWidget* m_infoDock = nullptr;
    QDockWidget* m_historyDock = nullptr;
    QDockWidget* m_layersDock = nullptr;
    QDockWidget* m_swatchesDock = nullptr;
    QDockWidget* m_brushesDock = nullptr;
    QDockWidget* m_brushSettingsDock = nullptr;
    class SwatchesPanel* m_swatches = nullptr;
    class BrushesPanel* m_brushes = nullptr;
    class BrushSettingsPanel* m_brushSettings = nullptr;
    QList<QDockWidget*> allDocks() const;
    void updateBrushTargets(ToolId id);
    ColorPanel* m_colorPanel = nullptr;
    NavigatorPanel* m_navigator = nullptr;
    InfoPanel* m_info = nullptr;
    HistoryPanel* m_history = nullptr;
    LayersPanel* m_layers = nullptr;

    QLabel* m_statusZoom = nullptr;
    QLabel* m_statusSize = nullptr;
    QLabel* m_statusPos = nullptr;

    QMenu* m_recentMenu = nullptr;
    void clearRecent();
    QList<QAction*> m_docActions; // enabled only when a document is open
    QAction* m_pixelGridAction = nullptr;
    struct {
        QAction* newLayer = nullptr;
        QAction* newGroup = nullptr;
        QAction* duplicate = nullptr;
        QAction* remove = nullptr;
        QAction* group = nullptr;
        QAction* ungroup = nullptr;
        QAction* clip = nullptr;
        QAction* mergeDown = nullptr;
        QAction* flatten = nullptr;
    } m_layerActions;

    QList<QMetaObject::Connection> m_viewConnections;
    int m_untitledCounter = 0;
    ToolSettings m_settings;
    QList<QAction*> m_undoActions; // undo, redo
    void editPaste();
    void editFill();

    // layers (MainWindowLayers.cpp)
    void createAdjustmentsMenu(QMenu* adj);
    void createLayerExtrasMenus(QMenu* layer, QMenu* newMenu, QMenu* rasterize);
    void createLayerDocks(const std::function<QDockWidget*(const QString&, const QString&, QWidget*)>& makeDock);
    void setLayerPanelsDocument(Document* doc);
    void runAdjustmentDialog(int kind);
    void newAdjustmentLayer(int kind);
    void newFillLayer(int type);
    // Live filter layers, live masks, Frequency Separation (MainWindowLive.cpp)
    void createLiveMenus(QMenu* layer, QAction* before);
    void newLiveFilter(const QString& id);
    void editLiveMask(const struct LiveMask* start); // null = the layer's own, or highlights
    void liveMaskQuick(int what); // 0 on/off, 1 to an ordinary mask, 2 remove
    void frequencySeparation();
    // Image Trace and SVG files (MainWindowTrace.cpp)
    void imageTrace();
    void placeTrace(Document* d, Layer* l, const ImageTrace::Result& r, const QPoint& at, int output, bool hide);
    void saveAsSvg();
    // Night sky stacking, 360-degree photos (MainWindowStudio.cpp)
    void stackNightSky(const QStringList& files = {});
    void panorama360();
    void browsePhotos(const QString& folder = {});
    QPointer<QWidget> m_browser;
    void createUpdateUi(QMenu* help);
    void createTimeLapseUi(QMenu* file); // MainWindowDraw.cpp
    void createLessonUi(QMenu* help);    // MainWindowLessons.cpp
    void showLessons();
    void showHelp(const QString& page = {}); // empty = the start page
    LessonCoach::Host lessonHost();
    class HelpWindow* m_help = nullptr;
    void lessonFiles(const QString& set); // practice files: windows that open files start there; empty = as before
    void startLesson(const struct Lesson& lesson, bool practice);
    class LessonCoach* m_coach = nullptr;
    QHash<QString, QVariant> m_lessonDirs; // where file windows opened before a lesson with practice files
    QString m_lessonFolder;
    void saveTimeLapse();
    bool openPdf(const QString& path);
    // MainWindowModel.cpp: painting on 3D models
    bool openModel(const QString& path);
    void createModelMenu(QMenu* file);
    void attachModel(CanvasView* view);
    void modelCommand(const QString& what);
    // Another version of the model with the same paint, in a tab of its own (MainWindowModelWork.cpp). False = nothing came of it.
    bool replaceModel(const QString& path);
    bool newModelLayout(const QSet<int>& materials);
    bool carryPaint(const std::shared_ptr<Model3d>& to, const QString& step);
    bool addModelDetail(const QString& path);
    QMenu* m_modelMenu = nullptr;
    // Minecraft addons (MainWindowMinecraft.cpp)
    void createAddonMenu(QMenu* file);
    bool openAddon(const QString& path);
    bool openSkin(const QString& path);
    bool openAddonTexture(const std::shared_ptr<class Addon>& addon, const QString& entry, int shape);
    bool isAddonTexture(const Document* d) const;
    bool saveToAddon(CanvasView* view);
    void addonCommand(const QString& what, const QStringList& entries = {});
    std::shared_ptr<class Addon> m_addon; // the one in the panel
    class AddonPanel* m_addonPanel = nullptr;
    void checkForUpdates();
    bool putViewBack(Document* flat); // false = not a view of a 360-degree photo
    struct PanoLink {
        QPointer<Document> parent;
        Panorama360::View view;
        QImage before;
    };
    QHash<QObject*, PanoLink> m_panoViews;
    void openLayerStyle(int page);
    // Layers panel right-click menu and its own commands (MainWindowLayerMenu.cpp)
    QAction* findMenuAction(const QString& path) const; // "Layer|Rasterize|Type"
    void showLayerContextMenu(const QPoint& globalPos, bool labelsOnly);
    void setLayerColorLabel(int label);
    void linkLayers();
    void selectLinkedLayers();
    void copyLayerCss();
    void copyLayerSvg();
    void shapeAttributes(bool copy);
    std::shared_ptr<struct ShapeData> m_copiedShape;
    void maskCommand(CanvasView* view, const QString& cmd); // Contextual Task Bar mask steps
    void addLayerMask(int how); // 0 reveal all, 1 hide all, 2 reveal selection, 3 hide selection
    void rasterizeLayer(int what); // 0 fill content, 1 layer style, 2 smart object, 3 layer
    class PropertiesPanel* m_properties = nullptr;
    QDockWidget* m_propertiesDock = nullptr;
    QJsonObject m_styleClipboard;
    class LayerCompsPanel* m_comps = nullptr;
    class PathsPanel* m_paths = nullptr;
    QDockWidget* m_pathsDock = nullptr;
    QDockWidget* m_compsDock = nullptr;
    // Colour modes, profiles, proofing, channels (MainWindowColor.cpp)
    void createModeMenu(QMenu* mode);
    void createColorEditActions(QMenu* edit);
    void createProofActions(QMenu* view);
    void colorSettingsChanged();
    void askAboutProfile(Document* d); // embedded profile mismatch / missing profile after opening
    bool pasteColors(QImage& img, Document* d); // converts pasted pixels to the document's profile (false = cancelled)
    QByteArray m_pasteProfile;              // profile of the document the clipboard picture came from
    void createChannelSelectActions(QMenu* select);
    void createChannelsDock(const std::function<QDockWidget*(const QString&, const QString&, QWidget*)>& makeDock);
    void updateColorActions();
    void changeMode(int mode);
    void profileCommand(bool convert);
    void createAutoActions(QMenu* image);
    void autoAdjust(int which); // 0 tone, 1 contrast, 2 color
    std::vector<Document*> openDocuments() const;
    void createCalcActions(QMenu* image);
    void applyImageDialog();
    void calculationsDialog();
    void matchColorDialog();
    void contentAwareFillDialog();
    void contentAwareScaleDialog();
    bool contentAwareFillLayer(Document* d, Layer* layer, double opacity, bool adapt);
    QList<QAction*> m_modeActions;
    QList<QAction*> m_bitsActions;
    QAction* m_colorTableAction = nullptr;
    QAction* m_proofAction = nullptr;
    QAction* m_gamutAction = nullptr;
    class ChannelsPanel* m_channels = nullptr;
    QDockWidget* m_channelsDock = nullptr;
    // Smart object contents opened with Edit Contents: temp file path -> where to put it back.
    struct SmartLink {
        QPointer<Document> parent;
        QString uid;
    };
    QHash<QString, SmartLink> m_smartLinks;
    void placeEmbedded(bool linked = false);
    void checkLinkedFiles();
    void linkedAction(int what); // 0 update modified, 1 update all, 2 relink, 3 embed, 4 convert to linked
    void applyShapeOptions();  // options bar fill/stroke -> selected shape layer
    void combineShapes();
    void newArtboard(bool fromLayers);
    void alignLayers(int what); // 0-5 align edges, 6-13 distribute
    void editSmartContents();
    void smartContentsSaved(Document* doc);
    void smartObjectAction(int what); // 0 convert, 1 via copy, 2 replace, 3 export, 4 reset transform
    // Filters (MainWindowFilters.cpp)
    void createFilterMenu(QMenu* filter);
    void createPluginMenu(QMenu* menu);
    void setUpPlugins();
    void pluginsChanged();
    void askAboutPlugins();
    void selectPluginTool(const QString& id);
    QStringList m_pluginToolNames;
    void pluginProblem(const PyPlugins::Item& item, const QVariantMap& answer);
    Script::App scriptApp();
    QMenu* m_pluginMenus[3] = {};    // Filters, Commands, Tools
    QHash<QString, QAction*> m_pluginActions; // stay for good: shortcuts and recorded actions know them by name
    bool m_askingAboutPlugins = false;
    int m_pluginQuiet = 0;
    bool m_pluginWasPlaying = false;
    void runFilter(const QString& id, bool showDialog, const QJsonObject& params = {});
    bool m_filterAccepted = false;      // set when runFilter finished (not cancelled)
    QString m_rawInfo;                  // camera name for the Camera Raw window of a RAW file being opened
    QPointer<class Document> m_rawInfoDoc;
    void openInCameraRaw(const QStringList& paths); // several photos in one Camera Raw window (MainWindowPhoto.cpp)
    QJsonObject m_rawCrop;              // Crop & Rotate chosen in the Camera Raw window of that file
    void manageSmartFilters();
    void smartFilterQuick(int what); // 0 toggle all, 1 clear
    void vanishingPoint();
    // Actions (MainWindowActions.cpp)
    void createActionsDock(const std::function<QDockWidget*(const QString&, const QString&, QWidget*)>& makeDock);
    void installActionRecorder();
    void playAction(int set, int action, int fromStep);
    // Plays without asking; returns what went wrong ("" = fine, kStopped = stopped by the person).
    static constexpr const char* kStopped = "stopped";
    QString playSteps(const struct ActionSet& set, int action, int fromStep, int depth = 0);
    QString playStep(const struct ActionStep& step, const struct ActionSet* set, int depth = 0);
    // Runs a job on files; returns the problems.
    QStringList runBatch(const struct BatchJob& job, const QStringList& files);
    void applyAdjustmentStep(int kind, const QJsonObject& params, bool dialog);
    void batchDialog();
    void createExportMenu(QMenu* file);
    void createPrintMenu(QMenu* file);
    void fileInfo();
    void quickExport();
    void openReferenceImage();
    void exportAs();
    void importVideo();
    void renderVideo();
    void addAudio();
    void saveForWeb();
    void exportToFiles(int what); // 0 artboards, 1 layer comps, 2 layers
    void printDocument(bool oneCopy);
    class ActionsPanel* m_actions = nullptr;
    QDockWidget* m_actionsDock = nullptr;
    class TimelinePanel* m_timeline = nullptr;
    QDockWidget* m_timelineDock = nullptr;
    // Workspace styles (MainWindowStyle.cpp, UiStyle.h)
    void applyUiStyle(int style, bool relayout);
    // Offline AI (MainWindowAi.cpp)
    void aiRemoveSelection();
    void aiUpscale();
    void aiGenerate(bool expand);
    void updateAiActions();
    // MainWindowNeural.cpp
    bool wantsAiPack(const QString& task, const QString& title, const QString& pack);
    void aiDescribeChange(bool reflections);
    void aiDrawChange();
    void aiHarmonize();
    void aiRotateObject();
    void neuralFilters();
    void cleanUpLayers();
    void splitIntoLayers();
    // Lens Blur's depth map from one of its sources (document-sized, near = bright; null + *why).
    QImage lensDepth(Document* d, const Layer* l, const QString& source, QWidget* parent, QString* why);
    bool ensureDepthMap(Document* d); // Relight's AI depth map for the document (false when there's none) // AI-only commands show only when their models are installed
    void arrangeMenus(int style);
    void buildStyleBar(int style);
    // Workspace style looks (MainWindowLooks.cpp)
    void createLooks();                 // the parts that only some styles show
    void prepareLook(int style);        // tools, panels and colors, before the layout
    void applyLook(int style);          // top bar, tool rows and status bar
    void buildKritaBar();
    void buildPaintNetParts();
    void buildAffinityBar();
    void buildStatusStrip(int style);
    void updateLook();                  // the parts follow the tool, brush, colors and picture (soon after the change)
    void setPersona(int persona);
    QString lookTitle(CanvasView* v) const;
    QString lookTabText(CanvasView* v) const;
    bool toolsInPanel() const;
    class TopBar* m_topBar = nullptr;
    QDockWidget* m_leftDock = nullptr;  // panel columns on the left (GIMP style)
    QWidget* m_toolHost = nullptr;      // the tool box as a panel
    class ToolOptionsPanel* m_toolOptions = nullptr;
    class ImagesPanel* m_images = nullptr;
    class RecentFilesPanel* m_documentHistory = nullptr;
    QWidget* m_statusLeft = nullptr;
    QWidget* m_statusStrip = nullptr;
    QPointer<QLabel> m_cursorLabel;     // where the pointer is
    QTimer* m_pictureTimer = nullptr;
    QWidget* m_pdnCommands = nullptr;
    class PictureStrip* m_pdnPictures = nullptr;
    QWidget* m_pdnSwitches = nullptr;
    QAction* m_homeAction = nullptr;
    QAction* m_toolsAction = nullptr;
    QTimer* m_lookTimer = nullptr;
    std::vector<std::function<void()>> m_lookRefresh;    // tool bar parts of the style in use
    std::vector<std::function<void()>> m_stripRefresh;   // status bar parts
    int m_persona = 1;
    void fillStyleMenu(QMenu* m);
    void showPopupPalette(const QPoint& global);
    void createStyleActions(class ColorSwatches* sw);
    QList<QAction*> m_aiActions;
    void tidyMenus();           // the order of the menus (MainWindowMenus.cpp)
    QStringList m_menuProblems; // what its list got wrong, for the checks
    QMenu* m_aiMenu = nullptr;  // only there when offline AI is installed
    bool m_touchUi = false;
    int m_appliedStyle = -1;
    class QToolBar* m_styleBar = nullptr;
    QList<QPair<QMenu*, QString>> m_stdMenus;       // the top menus in their Standard order, with titles
    QMenu* m_imageMenu = nullptr;                   // Image menu and its Adjustments submenu (moved by some styles)
    QAction* m_adjMenuAction = nullptr;
    QList<QMenu*> m_styleMenus;                     // menus made for a style (deleted when it changes)
    QList<QPair<QMenu*, QAction*>> m_styleInserted; // submenus a style put inside another menu
    // 2023-style workspace (MainWindowWorkspace.cpp)
    void createWorkspaceDocks(const std::function<QDockWidget*(const QString&, const QString&, QWidget*)>& makeDock);
    void registerPanels();
    void showPanel(QDockWidget* d);
    void hidePanel(QDockWidget* d);
    bool isPanelShown(QDockWidget* d) const;
    bool m_applyingLayout = false;
    void applyWorkspace(int which);
    void buildArrangeMenu(QMenu* menu);
    void fillWorkspaceMenu(QMenu* menu);
    void newWorkspace();
    void deleteWorkspace();
    void applySavedWorkspace(const QString& name);
    void matchViews(bool zoom, bool location);
    void newWindowFor(CanvasView* view);
    void showCanvasMenu(CanvasView* view, const QPoint& global, const QPointF& imagePos);
    void penEraserSwitched(bool eraserEnd);
    bool startBlurGallery(int kind); // false: use the filter window
    void trimDocument(class Document* d); // Image > Trim
    // A Blur Gallery smart filter being edited on the canvas: its layer, its place in the list and the
    // smart object as it was (restored on Cancel).
    struct BlurReedit {
        quint64 layerId = 0;
        const void* view = nullptr; // the canvas it runs in
        int index = -1;
        std::shared_ptr<const struct SmartObjectData> original, edited;
    } m_blurReedit;
    void reeditBlurGallery(class Layer* l, std::shared_ptr<struct SmartObjectData> work, int index);
    int m_penToolBeforeEraser = -1;
    bool layerViaSelection(Document* d, bool cut);
    void applyAdjustmentPreset(int index);
    void showCommandSearch();
    void setScreenMode(int mode);
    void attachTaskBar(class CanvasView* view);
    class AdjustmentsPanel* m_adjustments = nullptr;
    QDockWidget* m_adjustmentsDock = nullptr;
    class PanelArea* m_panelArea = nullptr;
    QDockWidget* m_panelAreaDock = nullptr;
    int m_screenMode = 0;
    QAction* m_lastFilterAction = nullptr;
    QAction* m_isolateAction = nullptr;
    bool m_pixelsLocked = false;
    bool m_layerLocked = false;
    QList<QAction*> m_lockedActions; // greyed out too while the layer is locked completely
    QList<QAction*> m_pixelActions; // greyed out while the layer's pixels are locked
    QString m_lastFilterId;
    QJsonObject m_lastFilterParams;
    AutoSave* m_autoSave = nullptr;
};
