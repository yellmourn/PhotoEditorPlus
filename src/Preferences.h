#pragma once

#include <QColor>
#include <QObject>
#include <QString>
#include <QStringList>

// App-wide preferences (Edit > Preferences), saved in the settings store.
struct Prefs {
    // General
    int interpolation = 2;          // 0 nearest, 1 bilinear, 2 bicubic
    bool showHomeOnLaunch = true;
    bool zoomWithWheel = false;     // wheel zooms (true) or scrolls (false; Ctrl/Alt+wheel zooms)
    bool zoomToClicked = true;
    bool beepWhenDone = false;
    bool resizeOnPaste = true;
    // Interface
    int theme = 1;                  // 0 darkest, 1 dark, 2 medium gray, 3 light
    int uiScale = 1;
    int uiStyle = 0;                // workspace style: 0 Standard, 1 GIMP, 2 Krita, 3 Affinity, 4 Paint.NET (UiStyle.h)                // 0 small, 1 medium, 2 large text
    bool showToolTips = true;
    bool showTransformValues = true;
    // Tools
    bool useShiftForToolSwitch = true;
    bool overscroll = false;
    int penPressureCurve = 1;       // 0 soft, 1 normal, 2 firm
    bool penEraserSwitch = true;    // the pen's eraser end picks the Eraser tool
    bool penBarrelRightClick = true; // pen side button = right-click menu on the canvas
    bool touchGestures = true;      // fingers: two move and zoom the canvas
    bool touchRotate = true;        // ... and turn it
    bool touchUndo = true;          // two-finger tap = undo, three = redo
    bool fingerMoves = false;       // one finger moves the canvas instead of using the tool (drawing with a pen)
    bool touchUi = false;           // larger buttons, menus and sliders
    int tabletDriver = 0;           // 0 Windows Ink, 1 Wintab (older tablet drivers); needs a restart
    // History & cache / performance
    int historyStates = 50;
    bool historyFirstSnapshot = true;   // History Options: snapshot of the opened document
    bool historySnapshotOnSave = false;
    bool historyNonLinear = false;
    bool historyNewSnapshotDialog = false; // ask for a name when the camera button is clicked
    int memoryPercent = 70;         // of installed RAM the app may use
    int cacheLevels = 4;
    int cacheTileKB = 1024;         // 128 .. 1024
    bool useGpu = false;            // old on/off switch (before the GPU batch); no longer used
    int gpuApi = 0;                 // Gpu::Api: 0 Automatic, 1 DirectX 11, 2 DirectX 12, 3 Vulkan, 4 OpenGL, 5 Off
    int gpuDrawingMode = 1;         // 0 basic, 1 normal, 2 advanced
    int aiEngine = 0;               // Offline AI engine: 0 Automatic, 1 DirectML (any card), 2 CUDA (NVIDIA), 3 Processor only
    int aiDevice = 0;               // graphics adapter index for the AI engine
    int aiIdleMinutes = 3;          // the AI helper gives its memory back after this long unused
    int aiMaxTier = 3;              // highest tier of models to use (a lower one is faster)
    bool gpuAntialiasGuides = true;
    bool multithreadedCompositing = true;
    QStringList scratchDisks;       // folders; empty = system temp folder
    // File handling
    bool lowerCaseExtension = true;
    int maximizeCompatibility = 0;  // 0 always, 1 ask, 2 never
    int recentFiles = 20;
    bool saveInBackground = true;
    int autoSaveMinutes = 10;       // 0 = off
    bool askCrashReports = true;    // after a crash, ask whether to send the report
    bool checkUpdates = true;       // asks GitHub once a day for a new version
    bool keepVersions = true;       // File > Version History
    int versionsMaxGB = 10;
    // Cursors
    int paintCursor = 3;            // 0 standard, 1 precise, 2 normal brush tip, 3 full size brush tip
    bool crosshairInBrush = false;
    int otherCursor = 0;            // 0 standard, 1 precise
    // Transparency
    int checkerSize = 2;            // 0 none, 1 small, 2 medium, 3 large
    int checkerColors = 0;          // 0 light, 1 medium, 2 dark
    // Units & rulers
    int rulerUnits = 0;             // 0 px, 1 in, 2 cm, 3 mm, 4 pt, 5 picas, 6 percent
    int typeUnits = 0;              // 0 pt, 1 px, 2 mm
    // Guides & grid
    QColor guideColor = QColor(74, 255, 255);
    int guideStyle = 0;             // 0 lines, 1 dashed
    QColor gridColor = QColor(128, 128, 128);
    int gridStyle = 0;              // 0 lines, 1 dashed, 2 dots
    int gridEvery = 100;            // in grid units
    int gridUnits = 0;              // 0 px, 1 in, 2 cm, 3 mm, 4 percent
    int gridSubdivisions = 4;
    QColor smartGuideColor = QColor(255, 0, 255);
    // Plug-ins
    QString pluginFolder;
    // Type
    bool smartQuotes = true;
    bool fontNamesInEnglish = true;
    int fontPreviewSize = 1;        // 0 small .. 3 huge
};

class Preferences : public QObject
{
    Q_OBJECT
public:
    static Preferences* instance();
    static const Prefs& get() { return instance()->m_prefs; }
    void set(const Prefs& p);       // saves and tells everyone
    static qint64 installedMemoryMB();

signals:
    void changed();

private:
    Preferences();
    void load();
    void save() const;
    void apply();
    Prefs m_prefs;
};
