#pragma once

#include <QImage>
#include <QObject>
#include <QString>

#include <vector>

// Brush presets shown in the Brushes panel and the options-bar brush picker.
// Round brushes have no tip image; sampled brushes (from .abr files or Define
// Brush Preset) keep a greyscale tip where white means paint.
struct BrushPreset {
    QString name;
    QImage tip;          // Grayscale8, null for round brushes
    int size = 30;
    int hardness = 100;
    int angle = 0;
    int roundness = 100;
    int spacing = 25;
    bool builtIn = true;
};

class BrushLibrary : public QObject
{
    Q_OBJECT
public:
    static BrushLibrary* instance();
    const std::vector<BrushPreset>& presets() const { return m_presets; }
    int add(const BrushPreset& p);          // saved to the user's brush folder
    void remove(int index);                 // user brushes only
    void rename(int index, const QString& name);
    // Imports sampled brushes from a .abr file. Returns how many were added.
    int importAbr(const QString& path, QString* error);
    static QImage thumbnail(const BrushPreset& p, int size);

signals:
    void changed();

private:
    BrushLibrary();
    void saveUser();
    std::vector<BrushPreset> m_presets;
};
