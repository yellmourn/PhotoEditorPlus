#pragma once

#include <QWidget>

class QListWidget;
class QLabel;

// History panel. Shows the document's starting state; undo steps are added in Step 3.
class HistoryPanel : public QWidget
{
    Q_OBJECT
public:
    explicit HistoryPanel(QWidget* parent = nullptr);
    void setDocumentName(const QString& name, bool isNew);
    void clear();

private:
    QListWidget* m_list = nullptr;
};
