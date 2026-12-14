#pragma once

#include <QDialog>
#include <QHash>
#include <QKeySequence>
#include <QList>

class QComboBox;
class QKeySequenceEdit;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

// Edit > Keyboard Shortcuts (Alt+Shift+Ctrl+K): change the keys of menu commands and tools.
class ShortcutsDialog : public QDialog
{
    Q_OBJECT
public:
    explicit ShortcutsDialog(QWidget* parent = nullptr);
    bool toolsChanged() const { return m_toolsChanged; }

private:
    void fill();
    void onSelected();
    void accept() override;
    void acceptKey();
    void summarize();
    QString conflictFor(const QString& id, const QKeySequence& key) const;

    QComboBox* m_mode;
    QLineEdit* m_filter;
    QTreeWidget* m_tree;
    QKeySequenceEdit* m_edit;
    QLabel* m_info;
    QPushButton* m_accept;
    QPushButton* m_default;
    QPushButton* m_remove;
    // Pending edits (applied with OK). Key: "menu:<id>" or "tool:<name>".
    QHash<QString, QList<QKeySequence>> m_pending;
    bool m_toolsChanged = false;
};
