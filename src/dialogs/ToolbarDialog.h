#pragma once

#include "Tools.h"

#include <QDialog>

class QListWidget;

// Edit > Customize Toolbar. Left: the tool bar from top to bottom, tools between two divider lines share a slot.
// Right: the tools put away. Tools are dragged up, down and across.
class ToolbarDialog : public QDialog
{
    Q_OBJECT
public:
    explicit ToolbarDialog(QWidget* parent = nullptr);
    std::vector<ToolGroup> groups() const;

private:
    void fill(const std::vector<ToolGroup>& groups);
    void move(QListWidget* from, QListWidget* to);
    void tidy(); // no dividers among the put-away tools

    QListWidget *m_bar, *m_extra;
};
