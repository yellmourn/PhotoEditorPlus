#pragma once

#include <QWidget>

class QTreeWidget;
class QTreeWidgetItem;
class QToolButton;

// Window > Actions: record a series of commands and play them back.
class ActionsPanel : public QWidget
{
    Q_OBJECT
public:
    explicit ActionsPanel(QWidget* parent = nullptr);

signals:
    void playRequested(int set, int action, int fromStep);
    void batchRequested();

private:
    void rebuild();
    // set, action, step of the selected row (-1 where not applicable)
    void selection(int& set, int& action, int& step) const;
    void newAction();
    void applyFilter();
    // Adds a step after the selected one (or at the end of the selected action).
    void insertStep(const struct ActionStep& step);
    void editConditional(int set, int action, int step); // step -1 = new
    void editStop(int set, int action, int step);

    QTreeWidget* m_tree;
    class QLineEdit* m_search;
    QToolButton *m_stop, *m_record, *m_play, *m_newSet, *m_newAction, *m_delete, *m_menu;
    bool m_rebuilding = false;
};
