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

    QTreeWidget* m_tree;
    QToolButton *m_stop, *m_record, *m_play, *m_newSet, *m_newAction, *m_delete, *m_menu;
    bool m_rebuilding = false;
};
