#pragma once

#include <cmath>

#include <QJsonArray>
#include <QJsonObject>

#include "Tools.h"

#include <QAbstractScrollArea>
#include <QTransform>
#include <QElapsedTimer>
#include <QEvent>
#include <QPainterPath>
#include <QPointer>

#include <map>
#include <memory>

class QTouchEvent;
class Document;
class Tool;
struct ToolEvent;
struct ToolSettings;
class QTimer;

// View menu switches shared by every open document.
struct ViewOptions {
    bool rulers = false;
    bool extras = true;      // master switch for guides and grid (Ctrl+H)
    bool guides = true;
    bool grid = false;
    bool snap = true;
    bool snapGuides = true;
    bool snapGrid = true;
    bool snapBounds = true;
    bool lockGuides = false;
    bool smartGuides = true;
    bool slices = true;      // View > Show > Slices
    bool autoSlices = true;  // ... the automatic ones too
    bool lockSlices = false;
    bool perspective = true; // View > Show > Perspective Guides
    bool drawGuides = true;  // View > Show > Drawing Guides
    bool patternPreview = false; // View > Pattern Preview: tiles shown around the canvas, painting wraps around
};

// Shows one document on a grey pasteboard with zoom, scroll and pan.
class CanvasView : public QAbstractScrollArea
{
    Q_OBJECT
public:
    // Draws the marching ants shifted while pixels are being dragged (Move tool).
    void setSelectionDisplayOffset(const QPoint& o) { m_selectionShift = o; viewport()->update(); }
    int antsOffset() const { return m_antsOffset; }
    // View position snapped to the middle of a screen pixel, so 1-pixel outlines (ants, guides)
    // land on the same pixels whoever draws them.
    static QPointF pixelAlign(const QPointF& v) { return QPointF(std::round(v.x()) + 0.5, std::round(v.y()) + 0.5); }
    // `hidden`: never shown, only a place for tools to work on (model/ModelPaint).
    CanvasView(Document* doc, ToolSettings* settings, QWidget* parent = nullptr, bool hidden = false);
    ~CanvasView() override;

    Document* document() const { return m_doc; }

    double zoom() const { return m_zoom; }
    bool usesGpu() const { return m_gpu; }
    bool hasOwnWindow() const { return m_gpuBox; } // what lies over the canvas needs a window of its own too then
    // True when the canvas is drawn by the graphics card (Preferences > Performance > Graphics Processor).
    static bool gpuAvailable();
    // Processor time of the last GPU frame (ms), for timings.
    double lastGpuFrameMs() const;
    void setZoom(double zoom, const QPointF& anchorViewPos);
    void setZoomCentered(double zoom);
    void zoomIn();
    void zoomOut();
    void fitOnScreen();
    void fillScreen();
    void actualPixels();

    void setTool(ToolId tool);
    ToolId tool() const { return m_tool; }
    void toolRested(); // the pointer rested during a stroke and that changed it (recorded actions)
    ToolId toolId() const { return m_tool; }
    // Slice Select: ids of the chosen slices (an automatic slice counts as minus its number).
    const QVector<int>& selectedSlices() const { return m_selectedSlices; }
    void setSelectedSlices(const QVector<int>& ids) { m_selectedSlices = ids; viewport()->update(); }
    Tool* currentTool();
    void finishTool(); // commit/cancel anything pending in the current tool
    // Actions: plays back a recorded tool step (pointer events with the tool's settings).
    bool replayToolStep(ToolId tool, const QJsonObject& params);
    class TransformTool* transformTool(); // created on first use
    class BlurGalleryTool* blurGalleryTool();
    class PuppetTool* puppetTool();
    class CageTool* cageTool();
    class RelightTool* relightTool();
    class TextTool* textTool();           // created on first use
    void setPixelGridVisible(bool visible);

    // Rotate View / Flip Horizontal: only how the canvas is shown, the document stays as it is. Everything that
    // paints or handles input works in "flat" view coordinates (as if nothing was turned); the painter and the
    // incoming events are turned around the middle of the canvas area.
    double rotation() const { return m_rotation; }       // degrees clockwise, -180..180
    void setRotation(double degrees);
    bool flipped() const { return m_flipped; }
    void setFlipped(bool on);
    void resetRotation();
    bool turned() const { return m_rotation != 0 || m_flipped; }
    QTransform viewTransform() const;                    // flat -> screen (viewport) coordinates
    QPointF toFlat(const QPointF& screen) const { return turned() ? viewTransform().inverted().map(screen) : screen; }
    QPointF toScreen(const QPointF& flat) const { return turned() ? viewTransform().map(flat) : flat; }
    QRectF flatRect() const;                             // flat area that covers the canvas area
    void updateFlat(const QRectF& r);                    // repaint a flat area
    // 1.0 = one image pixel on one screen pixel, also on screens with Windows scaling.
    double screenZoom() const { return m_zoom * viewport()->devicePixelRatioF(); }
    void setScreenZoom(double z) { setZoomCentered(z / viewport()->devicePixelRatioF()); }

    // Area of the image (in image pixels) currently visible.
    QRectF visibleImageRect() const;
    void centerOn(const QPointF& imagePos);

    QPointF viewToImage(const QPointF& viewPos) const;
    QPointF imageToView(const QPointF& imagePos) const;

    static ViewOptions& viewOptions();
    void viewOptionsChanged();             // rulers shown/hidden, guides, grid...
    QPointF snapPoint(const QPointF& imagePos) const; // snaps to guides/grid/edges when Snap is on
    double unitsPerPixel(int unit) const;  // ruler units for one image pixel
    QPointF imageOrigin() const { return origin(); }
    QPointF cursorViewPos() const { return m_cursorView; }
    // Ruler drags create guides.
    void rulerDrag(bool vertical, const QPoint& globalPos, bool finished);

    static double minZoom() { return 0.01; }
    static double maxZoom() { return 64.0; }

signals:
    void zoomChanged(double zoom);
    void rotationChanged();
    void strokeRedrawn(); // a stroke became a clean shape
    void undoRequested(bool redo); // a tap with two or three fingers
    void viewChanged();
    void cursorMoved(const QPoint& imagePos, bool insideImage);
    void cursorLeft();
    void colorPicked(const QColor& color, bool foreground);
    void statusMessage(const QString& message);
    void toolSettingsChanged();
    void transformChanged();  // the Free Transform box moved
    void transformFinished(); // applied or cancelled
    void transformRequested(); // Move tool: a transform-control handle was clicked
    void framePictureRequested(quint64 layerId); // Move tool: double-click on a picture frame
    void panelRequested(const QString& name); // a tool wants a panel shown (Note tool: Notes)
    void puppetFinished(bool applied, const QJsonObject& params); // on-canvas Puppet Warp ended
    void cageFinished(bool applied, const QJsonObject& params);   // on-canvas Cage Warp ended
    void toolCommand(const QString& what);                       // a tool asks for one of the options bar's commands ("balloon:text")
    void relightFinished(bool applied, const QJsonObject& params); // on-canvas Relight ended
    void blurGalleryFinished(bool applied, const QJsonObject& params); // on-canvas Blur Gallery ended
    void typeStateChanged();  // type tool: editing started/ended, cursor or style changed
    void penEraserChanged(bool eraserEnd); // the pen was turned over (eraser end) or back
    void canvasMenuRequested(const QPoint& globalPos, const QPointF& imagePos); // right-click / pen button

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void scrollContentsBy(int dx, int dy) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override { mousePressEvent(event); } // two quick strokes are two strokes
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    bool viewportEvent(QEvent* event) override;
    bool event(QEvent* event) override;
    bool focusNextPrevChild(bool next) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

public:
    // View > Proof Colors / Gamut Warning (CMYK printing preview).
    bool proofColors() const { return m_proofColors; }
    void setProofColors(bool on) { m_proofColors = on; viewport()->update(); }
    // View > Proof Setup: CMYK profile to simulate (empty = working CMYK).
    QByteArray proofProfile() const { return m_proofIcc; }
    void setProofProfile(const QByteArray& icc) { m_proofIcc = icc; viewport()->update(); }
    bool gamutWarning() const { return m_gamutWarning; }
    void setGamutWarning(bool on) { m_gamutWarning = on; viewport()->update(); }

    // Split view: the left part of the canvas shows the "before" state (the History Brush source
    // state: the open state unless another is chosen in History). Drag the divider to move it.
    void setSplitView(bool on);
    bool splitView() const { return m_split; }
    double splitPosition() const { return m_splitPos; }
    const QImage& beforeImage(); // rendered state used on the left (cached)
    // Draws the document image (src in image pixels) into target.
    void drawDocImage(QPainter& p, const QRectF& target, const QRectF& src);
    void applyGpuSetting(bool rebuild = false);
    // A widget (child of this one) that takes a share of the room on the left: the 3D view. 0 = only as much as it needs
    // at least, 1 = everything.
    void setSide(QWidget* side, double share);
    bool handHeld() const { return effectiveTool() == ToolId::Hand; } // the Hand tool, or the space bar is down

private:
    QPointF origin() const;
    void overflow(bool* wide, bool* high) const;
    QPointF scrollBase() const;
    QSizeF scaledSize() const;
    // Documents with facing pages show the other page of the spread too (Pages.h).
    QRectF sheet() const;
    void updateFacing();
    void paintFacing(QPainter& p, const QRectF& rect);
    void paintFold(QPainter& p, const QRectF& page);
    bool facingPress(const QPointF& at, Qt::KeyboardModifiers mods, Qt::MouseButton button, Qt::MouseButtons buttons);
    bool facingMove(const QPointF& at);
    bool facingRelease();
    QRectF m_facing;               // where it lies, in pixels of this page
    bool m_facingHeld = false;     // the button went down on it and nothing has moved yet
    QPointF m_facingAt;
    std::unique_ptr<ToolEvent> m_facingEvent;
    void updateScrollBars();
    bool lockedForTool();
    bool m_lockedCursor = false;
    void updateCursor();
    void updateQuickMaskOverlay(const QRect& rect);
    void layoutRulers();
    int guideAt(const QPointF& viewPos) const;
    void paintGridAndGuides(QPainter& p, const QRectF& target);
    ToolId effectiveTool() const;
    double fitZoom() const;
    bool initialFit();
    void pickColor(const QPointF& viewPos, bool foreground);
    void rebuildSelectionPath();
    // Tool events go through these so Actions can record them.
    void toolPress(Tool* t, const ToolEvent& e);
    void toolMove(Tool* t, const ToolEvent& e);
    void toolRelease(Tool* t, const ToolEvent& e);
    void recordToolEvent(int phase, const ToolEvent& e);
    bool m_recActive = false;
    QJsonArray m_recEvents;
    QJsonObject m_recSettings;
    ToolEvent makeEvent(const QPointF& viewPos, Qt::KeyboardModifiers mods, Qt::MouseButton button,
                        Qt::MouseButtons buttons, qreal pressure) const;
    bool isViewTool(ToolId id) const;

    QPointer<Document> m_doc;
    double m_zoom = 1.0;
    QVector<int> m_selectedSlices;
    ToolId m_tool = ToolId::Move;
    int m_sampleRadius = 0;
    // GPU canvas: a window drawn by the graphics card covers the viewport (gpu/GpuCanvas.h).
    // Everything except the image itself is painted into m_overlay, which it lays on top.
    bool m_gpu = false;
    class GpuCanvasWindow* m_gpuWin = nullptr;
    QWidget* m_gpuBox = nullptr;       // container widget holding m_gpuWin
    QImage m_overlay;                  // viewport size, device pixels
    QRect m_gpuDirty;                  // image area changed since the last GPU frame
    bool m_gpuDirtyAll = true;
    qint64 m_gpuKnownKey = 0;          // image version the dirty area describes
    qint64 m_gpuSentKey = 0;           // image version last given to the window
    QPointer<QWidget> m_side;
    double m_sideShare = 0;
    bool m_hidden = false;
    bool m_gpuFailed = false;          // the card stopped working for this view: processor drawing
    void paintGpu(const QRect& rect);
    void paintScene(QPainter& p, const QRect& rect, bool imageOnGpu);
    std::map<int, QImage> m_onion; // onion-skin frames for the current image
    qint64 m_onionFor = 0;
    bool m_split = false;
    double m_splitPos = 0.5;      // divider across the viewport (0..1)
    bool m_splitDrag = false;
    QImage m_before;
    const void* m_beforeKey = nullptr;
    bool m_pixelGrid = true;
    bool m_proofColors = false;
    QByteArray m_proofIcc;
    bool m_gamutWarning = false;

    bool m_spaceHeld = false;
    bool m_panning = false;
    bool m_picking = false;
    QPoint m_lastPanPos;
    bool m_hasBeenShown = false;
    bool m_tabletDown = false;
    bool m_penEraser = false;
    // Rotate View.
    double m_rotation = 0;
    bool m_flipped = false;
    bool m_rotating = false;      // dragging with the Rotate View tool
    double m_rotateFrom = 0, m_rotateAngle = 0;
    void paintCompass(QPainter& p);
    // Fingers: one works the tool (or moves the canvas), two move, zoom and turn the canvas, quick taps undo and redo.
    enum class Finger { None, Waiting, Working, Panning, Gesture, Ignored };
    bool touch(QTouchEvent* te);
    void fingerMouse(QEvent::Type type, const QPointF& pos);
    Finger m_finger = Finger::None;
    QPointF m_fingerStart, m_fingerLast;
    QElapsedTimer m_fingerTime, m_lastPen;
    QTimer* m_fingerHold = nullptr;   // a finger held still opens the canvas menu
    int m_fingerCount = 0, m_fingerMost = 0;
    double m_fingerTravel = 0;
    int m_fingerHistory = 0;
    QPointF m_touchCenter;
    double m_touchDist = 0, m_touchAngle = 0, m_touchTurn = 0;
    bool m_touchTurning = false;

    ToolSettings* m_settings = nullptr;
    std::map<int, std::unique_ptr<Tool>> m_tools;
    QPainterPath m_selectionPath;
    QPoint m_selectionShift;
    QImage m_quickMaskOverlay;  // image coordinates
    QTimer* m_antsTimer = nullptr;
    int m_antsOffset = 0;
    class Ruler* m_hRuler = nullptr;
    class Ruler* m_vRuler = nullptr;
    QWidget* m_rulerCorner = nullptr;
    QPointF m_cursorView{-1, -1};
    int m_dragGuide = -1;          // index of the guide being moved
    bool m_newGuide = false;       // dragging a new guide out of a ruler
    bool m_newGuideVertical = false;
    double m_newGuidePos = 0;
};
