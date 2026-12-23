#pragma once

#include "ToolSettings.h"

#include <QHash>
#include <QImage>
#include <QObject>
#include <QString>

#include <memory>
#include <vector>

// Brush presets shown in the Brushes panel, the options-bar brush picker and the right-click menus.
// Round brushes have no tip image; sampled brushes (from .abr files or Define Brush Preset) keep a
// greyscale tip where white means paint. Tips stay on disk until a brush is used: imported brush sets
// easily hold hundreds of very large ones.
struct BrushPreset {
    QString name;
    QImage tip;          // Grayscale8, null for round brushes and for tips that are still on disk (see BrushLibrary::tip)
    int size = 30;
    int hardness = 100;
    int angle = 0;
    int roundness = 100;
    int spacing = 25;
    bool builtIn = true;
    QString group{};     // folder in the Brushes panel
    bool flipX = false, flipY = false;
    QString tipFile{};   // in the user's brush folder
    QString dualFile{};  // the second tip of a dual brush
    std::shared_ptr<const BrushDynamics> dyn{}; // Brush Settings; null = plain brush
    QString patternId{}, patternName{};       // the texture's pattern (dyn->pattern is only good for this session)
    int opacity = -1, flow = -1;              // -1 = leave the tool's own
    bool pressureSize = false, pressureOpacity = false; // turned on with the brush (never off)

    bool sampled() const { return !tip.isNull() || !tipFile.isEmpty(); }
};

class BrushLibrary : public QObject
{
    Q_OBJECT
public:
    static BrushLibrary* instance();
    const std::vector<BrushPreset>& presets() const { return m_presets; }
    QStringList groups() const;             // in the order they are shown
    int add(const BrushPreset& p);          // saved to the user's brush folder
    void add(const std::vector<BrushPreset>& list);
    void remove(int index);                 // user brushes only
    void removeGroup(const QString& group);
    void rename(int index, const QString& name);
    void renameGroup(const QString& group, const QString& name);
    void setGroup(int index, const QString& group);
    // Imports the brushes of a .abr file. Returns how many were added.
    int importAbr(const QString& path, QString* error);

    // The full tip picture of a preset (loaded when needed; null for round brushes).
    static QImage tip(const BrushPreset& p);
    // Makes `p` the current brush: tip, size and every Brush Settings option.
    static void apply(const BrushPreset& p, ToolSettings& settings, BrushParams* params);
    // The current brush as a preset.
    static BrushPreset capture(const QString& name, const ToolSettings& settings, const BrushParams* params);

    static QImage thumbnail(const BrushPreset& p, int size);
    // A sample stroke of a brush, light on transparent.
    static QImage strokePreview(const BrushPreset& p, const QSize& size);
    static QImage strokePreview(const QImage& tip, const BrushPreset& p, const QSize& size);

    // Puts a tip into the user's brush folder and returns its file name; the same tip is only kept once.
    // May be called from any thread.
    static QString storeTip(const QImage& tip);

signals:
    void changed();

private:
    BrushLibrary();
    void saveUser();
    std::vector<BrushPreset> m_presets;
};
