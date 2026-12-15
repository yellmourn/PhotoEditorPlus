#pragma once

#include "Filters.h"

#include <QDialog>
#include <QImage>
#include <QJsonArray>
#include <QPointer>

class QComboBox;
class QListWidget;
class QTimer;
class QTreeWidget;
class QVBoxLayout;
class FilterParamPanel;
class GalleryPreview;

// Filter > Filter Gallery: a large preview, the effects with thumbnails by group, the chosen
// effect's settings, and a stack of effect layers that are applied from the bottom up.
class FilterGalleryDialog : public QDialog
{
    Q_OBJECT
public:
    // `source` is the layer's pixels; `sourceOffset` where they sit in the document.
    FilterGalleryDialog(const QImage& source, const QPoint& sourceOffset, const Filters::Context& ctx,
                        const QJsonArray& stack, const QString& selectId, QWidget* parent);
    QJsonArray stack() const { return m_stack; }
    static bool isGalleryEffect(const QString& id);

private:
    void selectEffect(const QString& id);   // changes the current effect layer's effect
    void showLayer(int index);              // shows the settings of an effect layer
    void rebuildLayerList();
    void schedulePreview();
    void updatePreview();

    QImage m_source;
    QPoint m_sourceOffset;
    Filters::Context m_ctx;
    QJsonArray m_stack;   // [{id, params, hidden}], first = applied first (bottom of the list)
    int m_current = 0;    // index into m_stack
    GalleryPreview* m_preview;
    QComboBox* m_zoom;
    QTreeWidget* m_tree;
    QComboBox* m_effectCombo;
    QVBoxLayout* m_paramBox;
    QPointer<FilterParamPanel> m_panel;
    QListWidget* m_layers;
    QTimer* m_timer;
};
