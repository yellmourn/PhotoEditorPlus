#include "Preferences.h"

#include <QImageReader>
#include <QSettings>

#include <algorithm>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

Preferences* Preferences::instance()
{
    static Preferences* p = new Preferences;
    return p;
}

Preferences::Preferences()
{
    load();
    apply();
}

qint64 Preferences::installedMemoryMB()
{
#ifdef Q_OS_WIN
    MEMORYSTATUSEX st;
    st.dwLength = sizeof(st);
    if (GlobalMemoryStatusEx(&st))
        return qint64(st.ullTotalPhys / (1024 * 1024));
#endif
    return 16 * 1024;
}

#define PEP_PREFS(X)                                                                                                   \
    X(interpolation) X(showHomeOnLaunch) X(zoomWithWheel) X(zoomToClicked) X(beepWhenDone) X(resizeOnPaste) X(theme)   \
    X(uiScale) X(uiStyle) X(showToolTips) X(showTransformValues) X(useShiftForToolSwitch) X(overscroll) X(historyStates) X(historyFirstSnapshot) X(historySnapshotOnSave) X(historyNonLinear) X(historyNewSnapshotDialog)         \
    X(memoryPercent) X(cacheLevels) X(cacheTileKB) X(useGpu) X(gpuApi) X(aiEngine) X(aiDevice) X(aiIdleMinutes) X(aiMaxTier) X(gpuDrawingMode) X(gpuAntialiasGuides) X(multithreadedCompositing) X(scratchDisks) X(lowerCaseExtension)                     \
    X(maximizeCompatibility) X(recentFiles) X(saveInBackground) X(autoSaveMinutes) X(keepVersions) X(checkUpdates) X(askCrashReports) X(versionsMaxGB) X(paintCursor) X(crosshairInBrush)  \
    X(otherCursor) X(checkerSize) X(checkerColors) X(rulerUnits) X(typeUnits) X(guideColor) X(guideStyle) X(gridColor) \
    X(gridStyle) X(gridEvery) X(gridUnits) X(gridSubdivisions) X(pluginFolder) X(smartQuotes) X(fontNamesInEnglish)    \
    X(fontPreviewSize) X(smartGuideColor) X(tabletDriver) X(penPressureCurve) X(penEraserSwitch) X(penBarrelRightClick) X(touchGestures) X(touchRotate) X(touchUndo) X(fingerMoves) X(touchUi)

void Preferences::load()
{
    QSettings s;
    s.beginGroup("prefs");
#define LOAD(name)                                                                                                     \
    if (s.contains(#name))                                                                                             \
        m_prefs.name = s.value(#name).value<decltype(m_prefs.name)>();
    PEP_PREFS(LOAD)
#undef LOAD
    if (!s.contains("uiStyle")) {
        // First start after installing: the style picked in the installer.
        QSettings all;
        m_prefs.uiStyle = std::clamp(all.value("setup/uiStyle", 0).toInt(), 0, 4);
    }
}

void Preferences::save() const
{
    QSettings s;
    s.beginGroup("prefs");
#define SAVE(name) s.setValue(#name, QVariant::fromValue(m_prefs.name));
    PEP_PREFS(SAVE)
#undef SAVE
}

void Preferences::apply()
{
    // Images bigger than the memory budget are refused instead of crashing.
    const qint64 budget = installedMemoryMB() * m_prefs.memoryPercent / 100;
    QImageReader::setAllocationLimit(int(std::min<qint64>(budget, 1 << 30)));
}

void Preferences::set(const Prefs& p)
{
    m_prefs = p;
    save();
    apply();
    emit changed();
}
