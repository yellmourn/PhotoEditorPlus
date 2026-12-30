#pragma once

#include "Tools.h"
#include "TextEngine.h"

#include <QHash>
#include <QIcon>
#include <QToolBar>
#include <functional>
#include <vector>

class QLabel;
class QStackedWidget;
struct ToolSettings;

// Icon of an align (0-5) or distribute (6-13) button, in LayerAlign's order.
QIcon alignIcon(int what);
// Blending modes for a tool; `painting` adds Behind and Clear. `refreshers` gets a call that shows *value again.
class QComboBox* paintModeCombo(QWidget* parent, int* value, bool painting, std::vector<std::function<void()>>& refreshers);

// The bar across the top that shows settings for the selected tool.
class OptionsBar : public QToolBar
{
    Q_OBJECT
public:
    OptionsBar(ToolSettings* settings, QWidget* parent = nullptr);
    void setTool(ToolId id);
    void setToolIcon(const QString& iconPath, const QString& name);
    void refresh(); // re-read the settings (e.g. after [ or ] changed the brush size)
    void setTransformValues(double x, double y, double w, double h, double angle);
    void setWarpState(bool warping, const TextWarp& preset);
    void setTypeState(const CharStyle& s, const ParaStyle& p, int antiAlias, bool editing);

public:
    std::function<std::pair<double, bool>()> viewTurn;   // how the current view is turned (degrees, flipped)
    std::function<class Document*()> docProvider; // the current document, for readouts (ruler, count)

    // The other workspace styles: which parts the bar shows. Their Tool Options panel takes the pages out of the bar
    // (it puts pages() inside itself) and asks how tall the current one is.
    void applyLook();
    QStackedWidget* pages() const { return m_stack; }
    int pageHeight(int width) const;
    void presetCommand(const QString& what, QWidget* under); // "save", "restore", "delete" or "reset"
    void newPreset();
    void resetTool();

    void editToolGradient(); // opens the Gradient Editor on the Gradient tool's gradient

signals:
    void pageChanged();                       // another tool's options are in front
    void commandRequested(const QString& id); // a button that stands for a menu command
    void homeRequested();
    void searchRequested();
    void alignRequested(int what);
    void shapeStyleEdited();      // fill/stroke options changed: apply to the selected shape layer
    void pathOperationRequested(int what); // 0 combine shapes, 1 align left .. (path selection) // 0-5 align, 6-13 distribute (see LayerAlign)
    void actualPixelsRequested();
    void rotationRequested(double degrees);
    void flipViewRequested(bool on);
    void perspectiveToolRequested();
    void fitScreenRequested();
    void fillScreenRequested();
    void cropCommitRequested();
    void cropCancelRequested();
    void transformValuesEdited(double x, double y, double w, double h, double angle);
    void transformCommitRequested();
    void transformCancelRequested();
    void puppetRequested(int what); // 0 options changed, 1 remove all pins, 2 cancel, 3 apply
    void cageRequested(int what);   // 0 options changed, 1 start again, 2 cancel, 3 apply
    void relightRequested(int what); // 0 options changed, 2 cancel, 3 apply
    void blurGalleryRequested(int what); // same numbers, for the on-canvas Blur Gallery
    void warpToggled(bool on);
    void warpPresetEdited(const TextWarp& w);
    void brushPicked();           // a preset, size or hardness from the brush popup
    void gradientEdited();        // the Gradient Editor changed the tool's gradient
    void selectAndMaskRequested();
    void brushSettingsRequested();
    void typeCharEdited(int field, const QVariant& value);
    void typeParaEdited(int field, const QVariant& value);
    void typeAntiAliasEdited(int antiAlias);
    void typeOrientationToggled();
    void warpTextRequested();
    void typePanelsRequested();
    void typeCommitRequested();
    void typeCancelRequested();
    void annotationRequested(const QString& what); // ruler/count/notes/samplers buttons (MainWindow acts on the document)
    void toolPresetsChanged();      // saved / deleted: the Tool Presets panel lists them again
    void toolSettingsReplaced();    // a preset was applied: panels that show tool options refresh

public:
    void setWorkspaceMenu(class QMenu* menu);

private:
    void turnPage(QWidget* page); // side by side, or below each other
    QWidget* buildGimpBrushPage(ToolId id);
    QWidget* buildPaintNetBrushPage(ToolId id);
    QWidget* buildAffinityMovePage();
    QList<QAction*> m_barParts;    // only in the Standard bar
    QAction* m_toolLabel = nullptr;
    QWidget* m_holder = nullptr;   // where the pages are in the bar
    int m_zoomOutIndex = 0;
    class QToolButton* m_workspaceButton = nullptr;
    QWidget* page(ToolId id);
    QWidget* buildZoomPage(bool zoomTool);
    QWidget* buildRotatePage();
    QWidget* buildPerspectivePage();
    class QToolButton* perspectiveButton(QWidget* parent);
    QWidget* buildEyedropperPage();
    QWidget* buildBrushPage(ToolId id);
    QWidget* buildRetouchClickPage(ToolId id);
    QWidget* buildSelectionPage(int kind); // 0 marquee, 1 lasso, 2 polygonal, 3 magnetic, 4 wand, 5 quick
    QWidget* buildMovePage();
    QWidget* buildCropPage();
    QWidget* buildBucketPage();
    QWidget* buildGradientPage();
    QWidget* buildPlaceholderPage(const QString& text);
    QWidget* buildTransformPage();
    QWidget* buildPuppetPage();
    QWidget* buildCagePage();
    QWidget* buildRelightPage();
    QWidget* buildBlurGalleryPage();
    QWidget* buildTypePage();
    QWidget* buildPenPage(bool shapeTool);
    QWidget* buildPathSelectPage();
    QWidget* buildSamplerPage();
    QWidget* buildRulerPage();
    QWidget* buildNotePage();
    QWidget* buildCountPage();
    QWidget* buildPerspectiveCropPage();
    QWidget* buildFramePage();
    QWidget* buildSlicePage(bool select);
    QWidget* buildArtboardPage();
    class QPushButton* commandButton(const QString& text, const QString& what, const QString& tip, QWidget* parent);
    QWidget* buildArtHistoryPage();
    QWidget* buildMaskBrushPage(ToolId id);
    QWidget* buildAutoColorPage();
    QWidget* buildTilePage();
    QWidget* buildPhotoTextPage();
    QWidget* buildBalloonPage();
    QWidget* buildMeshPage();
    QWidget* buildAnimatePage();
    QWidget* buildMyPaintPage();
    QWidget* buildComicPage();
    QWidget* buildGuidePage();
    QWidget* pluginPage();
    QHash<QByteArray, QWidget*> m_pluginPages;
    struct TypeControls {
        class QFontComboBox* family = nullptr;
        class QComboBox* style = nullptr;
        class QComboBox* size = nullptr;
        class QComboBox* aa = nullptr;
        class QToolButton* align[3] = {};
        class QToolButton* color = nullptr;
        class QPushButton* commit = nullptr;
        class QPushButton* cancel = nullptr;
        CharStyle state;
    } m_type;
    class ScrubField* m_tf[5] = {};
    QWidget* m_tfBox = nullptr;
    QWidget* m_warpBox = nullptr;
    class QToolButton* m_warpButton = nullptr;
    class QComboBox* m_warpStyle = nullptr;
    class QToolButton* m_warpVertical = nullptr;
    class ScrubField* m_warpField[3] = {};
    QLabel* m_tfHint = nullptr;
    bool m_warpUpdating = false;
    void emitWarpPreset();

    ToolSettings* m_settings;
    class QToolButton* m_toolIcon = nullptr;
    ToolId m_tool = ToolId::Move;
    void fillPresetMenu(class QMenu* menu);
    class QToolButton* symmetryButton(QWidget* parent);
public:
    void applyToolPreset(const QString& name, ToolId tool);
private:
    QStackedWidget* m_stack = nullptr;
    std::vector<std::pair<int, QWidget*>> m_pages;
    std::vector<std::function<void()>> m_refreshers;
};
