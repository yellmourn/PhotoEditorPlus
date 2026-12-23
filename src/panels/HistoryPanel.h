#pragma once

#include <QTimer>

#include <map>
#include <memory>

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
    void applyLook();                  // the workspace style: slider or undo and redo buttons
    QWidget* m_foot = nullptr;
    QWidget* m_position = nullptr;     // Affinity style: a slider through the steps
    class QSlider* m_slider = nullptr;
    QWidget* m_undoRow = nullptr;      // Paint.NET style
    QToolButton* m_undoBtn = nullptr;
    QToolButton* m_redoBtn = nullptr;
    void contextMenu(const QPoint& pos);
    void activate(QListWidgetItem* item);
    void renameSnapshot(int index);

    QPointer<Document> m_doc;
    QListWidget* m_list = nullptr;
    QToolButton* m_newDocBtn = nullptr;
    QToolButton* m_snapBtn = nullptr;
    QToolButton* m_deleteBtn = nullptr;
    QMetaObject::Connection m_conn;
    // Step thumbnails (≡ menu): made a few at a time after the list is shown, cached by state.
    std::map<const void*, QIcon> m_thumbs;
    std::map<const void*, std::pair<std::weak_ptr<class Layer>, QIcon>> m_snapThumbs; // snapshot previews, made once
    QTimer* m_thumbTimer = nullptr;
    void fillThumbs();
    bool m_updating = false;
};
