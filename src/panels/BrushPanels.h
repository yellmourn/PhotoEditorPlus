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

public slots:
    void fillPanelMenu(QMenu* menu);

signals:
    void brushChanged();
    void importRequested();

private:
    void newPreset();
    void removeCurrent();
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
