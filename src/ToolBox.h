#pragma once

#include "Tools.h"

#include <QToolBar>
#include <QToolButton>
#include <vector>

class QActionGroup;
class QAction;
class QTimer;
class ColorSwatches;

// One slot in the tool strip. Shows the tool last picked from its group, with a
// small corner triangle when the group has more than one tool.
class ToolSlotButton : public QToolButton
{
    Q_OBJECT
public:
    ToolSlotButton(int group, QWidget* parent);
    int group() const { return m_group; }

signals:
    void flyoutRequested(int group);

protected:
    void mousePressEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void paintEvent(QPaintEvent* e) override;

private:
    int m_group;
    QTimer* m_hold = nullptr;
    bool m_flyoutShown = false;
};

// The vertical tool strip on the left side of the window.
class QShortcut;

class ToolBox : public QToolBar
{
    Q_OBJECT
public:
    explicit ToolBox(QWidget* parent = nullptr);

    ToolId currentTool() const { return m_current; }
    void selectTool(ToolId id);              // picks the group's entry for this tool
    void selectEntry(int group, int index);  // picks a specific tool of a group
    const ToolVariant& currentEntry() const;
    void rebuildShortcuts();                 // after the tool letters change
    void setPersona(int persona);            // Affinity style: the tools of a persona (0-3)
    void reloadGroups();                     // after Edit > Customize Toolbar
    ColorSwatches* swatches() const { return m_swatches; }
    bool selectTool(const QString& name);    // a single tool of a group, by its name
    QWidget* slotOf(const QString& name) const; // the button it sits under (null = none)

signals:
    void toolChanged(ToolId id);
    void variantChosen(ToolId id, int variant); // e.g. elliptical marquee
    void quickMaskRequested();
    void screenModeRequested();
    void customizeRequested();

public:
    void setQuickMaskChecked(bool on) { if (m_quickMask) m_quickMask->setChecked(on); }

private:
    void showFlyout(int group);
    void cycle(const QString& key);
    void updateSlot(int group);
    void buildSlots();
    void layoutCells();
    int m_persona = 0;
    QList<QWidget*> m_cellExtras; // command buttons between the tools

    std::vector<ToolSlotButton*> m_slots;
    std::vector<int> m_chosen; // chosen index per group
    int m_currentGroup = 0;
    ToolId m_current = ToolId::Move;
    ColorSwatches* m_swatches = nullptr;
    std::vector<QShortcut*> m_shortcuts;
    QToolButton* m_quickMask = nullptr;
    QToolButton* m_screenButton = nullptr;
    QToolButton* m_moreButton = nullptr;
    QToolButton* m_header = nullptr;
    QWidget* m_gridHolder = nullptr;
    QWidget* m_extras = nullptr;
    class QGridLayout* m_grid = nullptr;
    class QGridLayout* m_extrasGrid = nullptr;
    bool m_twoColumns = false;

public:
    void setTwoColumns(bool two, bool remember = true);
    bool twoColumns() const { return m_twoColumns; }
};
