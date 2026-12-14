#pragma once

#include "Tools.h"

#include <QHash>
#include <QToolBar>

class QActionGroup;
class QAction;
class ColorSwatches;

// The vertical tool strip on the left side of the window.
class ToolBox : public QToolBar
{
    Q_OBJECT
public:
    explicit ToolBox(QWidget* parent = nullptr);

    ToolId currentTool() const { return m_current; }
    void selectTool(ToolId id);
    ColorSwatches* swatches() const { return m_swatches; }

signals:
    void toolChanged(ToolId id);

private:
    QActionGroup* m_group = nullptr;
    QHash<int, QAction*> m_actions;
    ToolId m_current = ToolId::Hand;
    ColorSwatches* m_swatches = nullptr;
};
