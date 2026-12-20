#pragma once

#include <QPointer>
#include <QWidget>

class Document;
class QListWidget;
class QListWidgetItem;
class QMenu;
class QToolButton;

// History panel: snapshots at the top, then the document's steps. Click a step or a snapshot to go
// back to it; the buttons make a new document from the current state, a new snapshot, or delete.
class HistoryPanel : public QWidget
{
    Q_OBJECT
public:
    explicit HistoryPanel(QWidget* parent = nullptr);
    void setDocument(Document* doc);

public slots:
    // Items for the panel's ≡ menu (called by PanelArea).
    void fillPanelMenu(QMenu* menu);
    void newSnapshot(bool askName);
    void deleteCurrent();
    void newDocumentFromState();
    void historyOptions();

signals:
    void newDocumentRequested(Document* doc);

private:
    void rebuild();
    void contextMenu(const QPoint& pos);
    void activate(QListWidgetItem* item);
    void renameSnapshot(int index);

    QPointer<Document> m_doc;
    QListWidget* m_list = nullptr;
    QToolButton* m_newDocBtn = nullptr;
    QToolButton* m_snapBtn = nullptr;
    QToolButton* m_deleteBtn = nullptr;
    QMetaObject::Connection m_conn;
    bool m_updating = false;
};
