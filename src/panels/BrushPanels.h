#pragma once

#include <QImage>
#include <QWidget>

#include <functional>
#include <vector>

struct ToolSettings;
struct BrushParams;
class QListWidget;
class QMenu;
class QStackedWidget;
class QLabel;
class ScrubField;

// Brushes panel: brush presets in folders (built in, made here, or imported).
class BrushesPanel : public QWidget
{
    Q_OBJECT
public:
    BrushesPanel(ToolSettings* settings, QWidget* parent = nullptr);
    void setTarget(BrushParams* params); // the current tool's size/hardness
    void refresh();
    void apply(int index); // picks a preset from the library
    void reapply();        // the chosen one again, as it was saved

public slots:
    void fillPanelMenu(QMenu* menu);

signals:
    void brushChanged();
    void importRequested();
    void settingsRequested();

private:
    void newPreset();
    void removeCurrent();
    void applyLook();                      // Krita and GIMP styles: a wall of tiles
    int chosenPreset() const;
    QString chosenGroup() const;
    void showTiles();
    QWidget* m_standard = nullptr;
    QWidget* m_wall = nullptr;             // made when one of those styles is first used
    class BrushTiles* m_tiles = nullptr;
    class QComboBox* m_tag = nullptr;
    class QLineEdit* m_find = nullptr;
    class QCheckBox* m_inTag = nullptr;
    QLabel* m_tileName = nullptr;
    ScrubField* m_spacing = nullptr;
    QWidget* m_kritaTop = nullptr;
    QWidget* m_kritaFoot = nullptr;
    QWidget* m_gimpFoot = nullptr;
    ToolSettings* m_settings;
    BrushParams* m_params = nullptr;
    class BrushList* m_list;
    ScrubField* m_size;
};

// Brush Settings panel: tip shape and dynamics for the painting tools.
class BrushSettingsPanel : public QWidget
{
    Q_OBJECT
public:
    BrushSettingsPanel(ToolSettings* settings, QWidget* parent = nullptr);
    void setTarget(BrushParams* params);
    void refresh();

signals:
    void brushChanged();

private:
    QWidget* page(const QString& title);
    void addSlider(QWidget* page, const QString& label, int min, int max, const QString& suffix,
                   std::function<int&()> value);
    void addCheck(QWidget* page, const QString& label, std::function<bool&()> value);
    class QComboBox* addCombo(QWidget* page, const QString& label, const QStringList& items, std::function<int&()> value);
    void changed();
    void updatePreview();
    void resizeEvent(QResizeEvent* event) override;
    void refillPatterns();

    ToolSettings* m_settings;
    BrushParams* m_params = nullptr;
    QListWidget* m_sections;
    QStackedWidget* m_pages;
    QLabel* m_preview;
    class QComboBox* m_patterns = nullptr;
    QImage m_smallTip;
    qint64 m_smallTipKey = 0;
    std::vector<std::function<void()>> m_refreshers;
    bool m_refreshing = false;
};
