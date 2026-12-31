#pragma once

#include "Layer.h"

#include <QElapsedTimer>
#include <QPointer>
#include <QTreeWidget>
#include <QWidget>

class Document;
class QComboBox;
class QSpinBox;
class ScrubField;
class QToolButton;
class QAction;
class QLineEdit;
class QLabel;
class QHBoxLayout;

// Tree that turns drag-and-drop into layer moves on the document.
class LayerTree : public QTreeWidget
{
    Q_OBJECT
public:
    explicit LayerTree(QWidget* parent = nullptr);
    std::function<void(Layer* layer, Layer* newParent, int index)> onMove;
    std::function<void()> onEmptyClick; // a click below the last layer
    QRect cellRect(QTreeWidgetItem* item, int column) const { return visualRect(indexFromItem(item, column)); }
    QPoint clickedAt() const { return m_clickedAt; } // where the mouse button was last used

protected:
    void dropEvent(QDropEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    QPoint m_clickedAt;
    quintptr m_pressed = 0; // the layer that was clicked (only to compare)
};

class LayersPanel : public QWidget
{
    Q_OBJECT
public:
    explicit LayersPanel(QWidget* parent = nullptr);
    void setDocument(Document* doc);
    void setAdjustmentMenus(QMenu* fill, QMenu* adjustment);
    void setStyleMenu(QMenu* style);
    // Shows only the selected layers in the list (Select > Isolate Layers); again shows all.
    void toggleIsolate();
    bool isolating() const;
    void findLayers(); // Select > Find Layers: puts the cursor in the name search

signals:
    void editRecipeRequested(Layer* layer);
    void editTextRequested(Layer* layer); // double-click on a type layer's thumbnail
    void layerStyleRequested();           // double-click the fx badge
    void propertiesRequested();           // double-click an adjustment or fill layer
    void addMaskRequested();
    void emptyAreaClicked();              // clicked below the last layer: nothing is selected
    void contextMenuRequested(const QPoint& globalPos, bool labelsOnly);

protected:
    bool eventFilter(QObject* obj, QEvent* event) override;

private:
    enum FilterKind { Kind, Name, Effect, Mode, Attribute, Label, Selected };
    void rebuild();
    void syncControls();
    void buildFilterRow(QHBoxLayout* row);
    void buildLockRow(QHBoxLayout* row);
    void filterKindChanged();
    void applyLook();                     // the workspace style: what stands where
    QWidget* m_filterRow = nullptr;
    QWidget* m_lockRow = nullptr;
    QList<QWidget*> m_lookParts;          // made for the style in use
    void applyFilter();
    bool matchesFilter(const Layer& l) const;
    void addItems(Layer* group, QTreeWidgetItem* parentItem);
    QPixmap thumbnail(const Layer& layer) const;
    QPixmap maskThumbnail(const Layer& layer) const;
    QPixmap vectorMaskThumbnail(const Layer& layer) const;
    int hitPart(QTreeWidgetItem* item, const QPoint& viewportPos) const; // 0 layer thumb, 1 mask thumb, 2 fx, -1 other
    void selectionFromMask(Layer* l, bool fromMask);
    Layer* layerFor(QTreeWidgetItem* item) const;

    QPointer<Document> m_doc;
    QComboBox* m_blend = nullptr;
    QComboBox* m_filterKind = nullptr;
    QComboBox* m_filterValue = nullptr;   // effect, blend mode, attribute or colour label
    QLineEdit* m_filterName = nullptr;
    QList<QToolButton*> m_filterTypes;    // pixel, adjustment, type, shape, smart object
    QLabel* m_filterNote = nullptr;
    QToolButton* m_filterSwitch = nullptr;
    bool m_filterOn = false;
    std::vector<quint64> m_isolated;
    QList<QToolButton*> m_locks;          // transparency, pixels, position, all
    ScrubField* m_opacity = nullptr;
    ScrubField* m_fill = nullptr;
    bool m_pendingOpacity = false;
    LayerTree* m_tree = nullptr;
    QToolButton* m_newLayer = nullptr;
    QToolButton* m_newGroup = nullptr;
    QToolButton* m_duplicate = nullptr;
    QToolButton* m_delete = nullptr;
    QToolButton* m_fx = nullptr;
    QToolButton* m_maskButton = nullptr;
    QToolButton* m_adjButton = nullptr;
    QMenu* m_adjMenu = nullptr;
    QList<QMetaObject::Connection> m_conns;
    QList<QAction*> m_contextActions;
    bool m_updating = false;
    QElapsedTimer m_padlockClick; // since the last click on a padlock
    const Document* m_lastDoc = nullptr;
    const Layer* m_lastActive = nullptr;
};
