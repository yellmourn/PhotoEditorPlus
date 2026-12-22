#pragma once

#include <QWidget>

#include <functional>
#include <vector>

struct ToolSettings;
struct BrushParams;
class QListWidget;
class QStackedWidget;
class QLabel;
class ScrubField;

// Brushes panel: brush presets (round, sampled and imported .abr tips).
class BrushesPanel : public QWidget
{
    Q_OBJECT
public:
    BrushesPanel(ToolSettings* settings, QWidget* parent = nullptr);
    void setTarget(BrushParams* params); // the current tool's size/hardness
    void refresh();
    void apply(int index); // picks a preset from the library

signals:
    void brushChanged();

private:
    void rebuild();
    ToolSettings* m_settings;
    BrushParams* m_params = nullptr;
    QListWidget* m_list;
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
    void addCombo(QWidget* page, const QString& label, const QStringList& items, std::function<int&()> value);
    void changed();
    void updatePreview();

    ToolSettings* m_settings;
    BrushParams* m_params = nullptr;
    QListWidget* m_sections;
    QStackedWidget* m_pages;
    QLabel* m_preview;
    std::vector<std::function<void()>> m_refreshers;
    bool m_refreshing = false;
};
