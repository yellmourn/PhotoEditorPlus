#pragma once

#include <QColor>
#include <QPointer>
#include <QWidget>

#include "LayerGeometry.h"
#include "LayerTransform.h"

#include <functional>
#include <vector>

class Document;
class Layer;
class QLabel;
class QTimer;
class QVBoxLayout;
class AdjustmentEditor;
class QAction;
class QToolButton;
class QCheckBox;
class CharacterPanel;
class ParagraphPanel;
struct CharStyle;
struct ParaStyle;

// Properties panel, like the reference app's: the document's settings when no layer is chosen (or with the
// Document button), otherwise everything about the selected layer: size, position and angle, type settings,
// shape appearance, smart object contents, adjustment and fill settings, masks, aligning and quick actions.
// The layer pages (Transform, Character, Align...) are in PropertiesLayer.cpp.
class PropertiesPanel : public QWidget
{
    Q_OBJECT
public:
    explicit PropertiesPanel(QWidget* parent = nullptr);
    void setDocument(Document* doc);
    // Finds a menu command by path ("View|Show|Grid"); the Document page's buttons use them.
    void setActionFinder(std::function<QAction*(const QString&)> f) { m_findAction = std::move(f); }
    // What the type controls show (the selected letters while typing).
    void setTypeState(const CharStyle& s, const ParaStyle& p, int antiAlias, bool vertical, bool box);
    // Shows the Document page although a layer is active, until another layer is chosen.
    void showDocumentPage(bool on = true);

signals:
    void charEdited(int field, const QVariant& value); // CharField
    void paraEdited(int field, const QVariant& value); // ParaField
    void antiAliasEdited(int antiAlias);
    void softenEdited(double px);
    void typeOrientationRequested(bool vertical);
    void typeKindToggleRequested();   // point text <-> paragraph text
    void aboutToEdit();               // finish what the current tool is doing first
    void layerStyleRequested();   // "fx" button
    void smartObjectEditRequested();
    void canvasSizeRequested(const QSize& size, const QColor& fill); // Document page W/H (from the centre)
    void cropToolRequested();

protected:
    void showEvent(QShowEvent* e) override;
    bool eventFilter(QObject* obj, QEvent* e) override;

private:
    void rebuild();
    void clearBody();
    void buildAdjustment(Layer* l);
    void buildNested(Layer* l);
    void buildFill(Layer* l);
    void buildShape(Layer* l);
    void buildLayerInfo(Layer* l);
    void buildSeveral();                   // more than one layer selected
    void buildTransform(Layer* l);
    void buildType(Layer* l);
    void buildSmart(Layer* l);
    void buildArtboard(Layer* l);
    void buildAlign();
    void buildQuickActions(const std::vector<std::pair<QString, QString>>& actions); // button text, menu command
    void editGeometry(const LayerGeometry::Change& change, bool finished);
    void loadGeometry();
    void runLoaders();
    void guardWheel(); // the wheel scrolls the panel instead of changing boxes (see eventFilter)
    QString pageKey() const;               // changes when the page needs other controls
    QToolButton* iconButton(const QString& icon, const QString& tip, bool checkable = true);
    void runCommand(const QString& path);
    void buildDocument();
    QCheckBox* proportionBox(const QString& key, bool standard);
    QWidget* section(const QString& name, QVBoxLayout*& content, const QString& title = {}); // collapsible, like the reference app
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
    std::vector<std::function<void(const Layer*)>> m_loaders; // put the controls back in step (undo, tools)
    QVBoxLayout* m_into = nullptr; // where the mask controls go (a section of the page)
    QLabel* m_icon = nullptr;
    QToolButton* m_docButton = nullptr;
    QToolButton* m_layerButton = nullptr;
    bool m_showDoc = false;
    QString m_pageKey;
    QTimer* m_loadTimer = nullptr; // measuring a layer waits until a stroke or drag is over
    bool m_stale = false;          // changed while hidden
    CharacterPanel* m_char = nullptr;
    ParagraphPanel* m_para = nullptr;
    std::function<void(int antiAlias, bool vertical, bool box)> m_typeOptions;
    // Transform fields: what they show, and the layers as they were when a field started changing.
    LayerGeometry::Info m_geo;
    std::function<void()> m_showGeometry;
    std::vector<LayerTransform::Saved> m_before;
    std::vector<quint64> m_geoLayers;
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
