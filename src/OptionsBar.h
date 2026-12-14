#pragma once

#include "Tools.h"

#include <QToolBar>

class QLabel;
class QStackedWidget;

// The bar across the top that shows settings for the selected tool.
class OptionsBar : public QToolBar
{
    Q_OBJECT
public:
    explicit OptionsBar(QWidget* parent = nullptr);
    void setTool(ToolId id);

signals:
    void actualPixelsRequested();
    void fitScreenRequested();
    void fillScreenRequested();
    void eyedropperRadiusChanged(int radius);

private:
    QWidget* buildZoomPage();
    QWidget* buildEyedropperPage();
    QWidget* buildPlaceholderPage();

    QLabel* m_toolIcon = nullptr;
    QLabel* m_toolName = nullptr;
    QStackedWidget* m_stack = nullptr;
    QWidget* m_zoomPage = nullptr;
    QWidget* m_eyedropperPage = nullptr;
    QWidget* m_placeholderPage = nullptr;
    QLabel* m_placeholderLabel = nullptr;
};
