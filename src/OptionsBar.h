#pragma once

#include "Tools.h"

#include <QToolBar>
#include <functional>
#include <vector>

class QLabel;
class QStackedWidget;
struct ToolSettings;

// The bar across the top that shows settings for the selected tool.
class OptionsBar : public QToolBar
{
    Q_OBJECT
public:
    OptionsBar(ToolSettings* settings, QWidget* parent = nullptr);
    void setTool(ToolId id);
    void refresh(); // re-read the settings (e.g. after [ or ] changed the brush size)

signals:
    void actualPixelsRequested();
    void fitScreenRequested();
    void fillScreenRequested();
    void cropCommitRequested();
    void cropCancelRequested();

private:
    QWidget* page(ToolId id);
    QWidget* buildZoomPage(bool zoomTool);
    QWidget* buildEyedropperPage();
    QWidget* buildBrushPage(bool eraser);
    QWidget* buildSelectionPage(bool marquee);
    QWidget* buildMovePage();
    QWidget* buildCropPage();
    QWidget* buildBucketPage();
    QWidget* buildGradientPage();
    QWidget* buildPlaceholderPage(const QString& text);

    ToolSettings* m_settings;
    QLabel* m_toolIcon = nullptr;
    QLabel* m_toolName = nullptr;
    QStackedWidget* m_stack = nullptr;
    std::vector<std::pair<int, QWidget*>> m_pages;
    std::vector<std::function<void()>> m_refreshers;
};
