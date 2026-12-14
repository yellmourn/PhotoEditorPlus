#pragma once

#include "Layer.h"

#include <QPointer>
#include <QTreeWidget>
#include <QWidget>

class Document;
class QComboBox;
class QSpinBox;
class ScrubField;
class QToolButton;
class QAction;

// Tree that turns drag-and-drop into layer moves on the document.
class LayerTree : public QTreeWidget
{
    Q_OBJECT
public:
    explicit LayerTree(QWidget* parent = nullptr);
    std::function<void(Layer* layer, Layer* newParent, int index)> onMove;

protected:
    void dropEvent(QDropEvent* event) override;
};

class LayersPanel : public QWidget
{
    Q_OBJECT
public:
    explicit LayersPanel(QWidget* parent = nullptr);
    void setDocument(Document* doc);
    void setContextActions(const QList<QAction*>& actions) { m_contextActions = actions; }

signals:
    void editTextRequested(Layer* layer); // double-click on a type layer's thumbnail

private:
    void rebuild();
    void syncControls();
    void addItems(Layer* group, QTreeWidgetItem* parentItem);
    QIcon thumbnail(const Layer& layer) const;
    Layer* layerFor(QTreeWidgetItem* item) const;

    QPointer<Document> m_doc;
    QComboBox* m_blend = nullptr;
    ScrubField* m_opacity = nullptr;
    ScrubField* m_fill = nullptr;
    bool m_pendingOpacity = false;
    LayerTree* m_tree = nullptr;
    QToolButton* m_newLayer = nullptr;
    QToolButton* m_newGroup = nullptr;
    QToolButton* m_duplicate = nullptr;
    QToolButton* m_delete = nullptr;
    QList<QMetaObject::Connection> m_conns;
    QList<QAction*> m_contextActions;
    bool m_updating = false;
    const Document* m_lastDoc = nullptr;
    const Layer* m_lastActive = nullptr;
};
