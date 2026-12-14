#pragma once

#include <QPointer>
#include <QWidget>

class Document;
class QListWidget;

// Lists the document's history steps. Click a step to go back to it.
class HistoryPanel : public QWidget
{
    Q_OBJECT
public:
    explicit HistoryPanel(QWidget* parent = nullptr);
    void setDocument(Document* doc);

private:
    void rebuild();

    QPointer<Document> m_doc;
    QListWidget* m_list = nullptr;
    QMetaObject::Connection m_conn;
    bool m_updating = false;
};
