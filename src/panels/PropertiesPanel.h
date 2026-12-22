#pragma once

#include <QColor>
#include <QPointer>
#include <QWidget>

#include <functional>
#include <vector>

class Document;
class Layer;
class QLabel;
class QTimer;
class QVBoxLayout;
class AdjustmentEditor;
class QAction;

// Properties panel: settings of the selected adjustment or fill layer (live), and
// mask / position details for other layers.
class PropertiesPanel : public QWidget
{
    Q_OBJECT
public:
    explicit PropertiesPanel(QWidget* parent = nullptr);
    void setDocument(Document* doc);
    // Finds a menu command by path ("View|Show|Grid"); the Document page's buttons use them.
    void setActionFinder(std::function<QAction*(const QString&)> f) { m_findAction = std::move(f); }

signals:
    void layerStyleRequested();   // "fx" button
    void smartObjectEditRequested();
    void canvasSizeRequested(const QSize& size, const QColor& fill); // Document page W/H (from the centre)
    void cropToolRequested();

private:
    void rebuild();
    void clearBody();
    void buildAdjustment(Layer* l);
    void buildNested(Layer* l);
    void buildFill(Layer* l);
    void buildShape(Layer* l);
    void buildLayerInfo(Layer* l);
    void buildDocument();
    QWidget* section(const QString& name, QVBoxLayout*& content); // collapsible, like the reference app
    void buildMaskSection(Layer* l);
    void buildMaskSliders(Layer* l, bool vector); // Density and Feather
    void scheduleCommit(const QString& name);
    Layer* currentLayer() const;

    QPointer<Document> m_doc;
    QList<QMetaObject::Connection> m_conns;
    QLabel* m_title = nullptr;
    QWidget* m_body = nullptr;
    QVBoxLayout* m_bodyLayout = nullptr;
    quint64 m_layerId = 0;
    std::vector<std::function<void(const Layer*)>> m_maskLoaders; // put the mask sliders back in step (undo)
    int m_shownKind = -1;          // what the body shows (to avoid rebuilding while editing)
    AdjustmentEditor* m_editor = nullptr;
    QTimer* m_commitTimer = nullptr;
    QTimer* m_refreshTimer = nullptr; // coalesces redraws while a slider is dragged
    QString m_commitName;
    bool m_committing = false;
    std::function<QAction*(const QString&)> m_findAction;
    QString m_docKey;                // what the Document page shows (rebuilt only when it changes)
    QColor m_canvasFill = Qt::white; // colour for new canvas area (Document page)
};
