#pragma once

#include "ModelDoc.h"
#include "ModelPaint.h"
#include "ModelRender.h"
#include "SurfaceLines.h"

#include <QHash>
#include <QPointer>
#include <QWidget>

class CanvasView;
class Layer;
class QAction;
class QComboBox;
class QMenu;
class QTimer;
class QToolButton;

// The picture of the model inside the 3D view: draws it, turns it, and hands the pointer on to the painting.
class ModelStage : public QWidget {
    Q_OBJECT
public:
    ModelStage(CanvasView* canvas, ToolSettings* settings, QWidget* parent);
    ~ModelStage() override;

    ModelCamera camera() const { return m_camera; }
    void setCamera(const ModelCamera& camera);
    void look(double yaw, double pitch); // from the front, a side...
    void reset(); // the whole model, from the front and a little above
    ModelRender::Look& looks() { return m_look; } // call refresh() after a change
    void refresh();
    ModelPaint& paint() { return m_paint; }
    void setFill(ModelPaint::Fill how) { m_fill = how; }
    void modelChanged();
    // The model as it is seen now (for pictures of it), without the brush; drawn anew at that size.
    QImage picture(const QSize& size);
    // Pixelated models: see-through texels are shown (and painted) as well.
    void setShowEmpty(bool on);
    void finish(); // draws what is still waiting right away
    // A picture that lies over the view until it is put on the model: moved, sized and turned with the mouse.
    void startDecal(const QImage& picture, const QString& name);
    bool decal() const { return m_decal.on(); }
    void endDecal(bool apply);
    // Whether the picture bends around the model, and what it becomes (raised, engraved, a material in its shape).
    void setDecalBent(bool on);
    bool decalBent() const { return m_bent; }
    void setDecalAs(ModelPaint::As as) { m_decalAs = as; }
    ModelPaint::As decalAs() const { return m_decalAs; }
    void moveDecal(const QPointF& at, double scale, double angle = 0); // (for checks)

    // Everything below is in ModelStageTools.cpp.
    // A stencil: a grey picture over the view, white lets the paint through. It stays where it is while the model turns.
    // `tiled` = it repeats and covers everything.
    void startStencil(const QImage& grey, bool tiled);
    bool stencil() const { return m_stencil.on(); }
    bool adjustingStencil() const { return m_adjust; }
    void adjustStencil(bool on);
    void invertStencil();
    void endStencil();

    // A line on the surface: clicks set its places. `edit` = the material layer of a line that is changed.
    void startLine(const SurfaceLines::Line& line, const Layer* edit = nullptr);
    bool line() const { return m_lineOn; }
    const SurfaceLines::Line& lineNow() const { return m_line; }
    void setLine(const SurfaceLines::Line& line); // another style, width...
    void removeLastPoint();
    void endLine(bool apply);

    // Pieces of the model that are out of the way for now.
    enum class Hide { Piece, OtherPieces, OtherMaterials, Swap, Nothing };
    void hide(Hide what, int triangle = -1);
    bool anythingHidden() const { return !m_hidden.isEmpty(); }
    void setHideMode(bool on); // clicks hide what they hit
    bool hideMode() const { return m_hideMode; }

    // Puts a material on what lies under this place (dropped from the panel).
    void dropMaterial(const QJsonObject& material, const QPointF& at, ModelPaint::Fill how);
    ModelPaint::Fill fill() const { return m_fill; }

signals:
    void placeChanged(); // another material was clicked
    void decalChanged(); // started or ended; the same for stencils, lines and hidden pieces
    void materialTaken(const QJsonObject& material); // dropped here: it is the one in hand now

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void showEvent(QShowEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override { mousePressEvent(e); }
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void leaveEvent(QEvent*) override;
    void contextMenuEvent(QContextMenuEvent*) override;
    bool event(QEvent*) override;
    bool eventFilter(QObject* o, QEvent* e) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dropEvent(QDropEvent*) override;

private:
    enum class Drag { None, Paint, Turn, Pan, Zoom, Pick, Light, LinePoint, DecalMove, DecalSize, DecalTurn };
    CanvasView* m_canvas;
    ToolSettings* m_settings;
    ModelPtr m_model;
    ModelCamera m_camera;
    ModelRender m_render;
    ModelRender::Look m_look;
    ModelPaint m_paint;
    ModelPaint::Fill m_fill = ModelPaint::Fill::Similar;

    QImage m_image;
    bool m_quick = false; // drawn coarsely while something moves
    bool m_traceStale = true, m_shadeStale = true, m_viewStale = true;
    QTimer* m_fine = nullptr;
    void draw(bool fine);
    void moving(); // something changes all the time: coarse now, fine when it rests

    QVector<ModelRender::Surface> m_surfaces;
    QHash<int, qint64> m_keys; // of the textures in m_surfaces, by material * MapCount + map
    qint64 m_liveKey = 0;
    void loadSurfaces();
    QVector<QImage> holes() const;
    bool m_showEmpty = false;
    void imageChanged();

    // A picture that floats over the view and is moved, sized and turned with its handles
    struct Floating {
        QImage picture;
        QPointF at; // its middle
        double scale = 1, angle = 0;
        bool on() const { return !picture.isNull(); }
        QTransform place() const;
    };
    Floating m_decal, m_stencil;
    Floating* floating(); // the one with handles now; null = none
    const Floating* floating() const { return const_cast<ModelStage*>(this)->floating(); }
    void drawHandles(QPainter& p, const Floating& f) const;
    QString m_decalName;
    bool m_bent = false;
    ModelPaint::As m_decalAs = ModelPaint::As::Color;
    QImage m_bentView; // the picture as it lies on the model
    bool m_bentStale = true;
    void drawBent(QPainter& p);
    bool m_adjust = false, m_tiled = false, m_inverted = false;
    QImage m_stencilShade;
    void updateStencil();

    bool m_lineOn = false;
    SurfaceLines::Line m_line;
    SurfaceLines::Path m_linePath;
    QString m_lineLayer; // the one that is changed
    int m_linePoint = -1;
    bool m_lineMoved = false, m_lineNew = false;
    int linePointAt(const QPointF& at) const;
    void lineChanged();
    void drawLine(QPainter& p);
    bool seen(const QVector3D& place) const; // not behind something

    QVector<uchar> m_hidden;
    bool m_hideMode = false;
    QVector<int> piece(int triangle) const;
    void connectPaint();
    QPointF decalKnob() const;
    Drag decalHit(const QPointF& at) const;

    Drag m_drag = Drag::None;
    QPointF m_last, m_pointer{-1, -1};
    bool m_pen = false; // a pen is down
    qint64 m_penTime = 0;
    bool m_penEraser = false;
    bool m_twoFingers = false;
    QPointF m_touchCenter;
    double m_touchDistance = 0;
    void press(const ToolEvent& e);
    void move(const ToolEvent& e);
    void release(const ToolEvent& e);
    Drag navigation(const ToolEvent& e) const;
    void navigate(Drag how, const QPointF& by);
    void zoom(double factor, const QPointF& at);
    void pick(const QPointF& at, bool foreground);
    void updateCursor();
};

// The 3D view beside the canvas: the model, and a bar with the material, the map, light and view. Belongs to a CanvasView.
class ModelView : public QWidget {
    Q_OBJECT
public:
    ModelView(CanvasView* canvas, ToolSettings* settings);

    enum Mode { Both, ModelOnly, TextureOnly };
    Mode mode() const { return m_mode; }
    void setMode(Mode mode);
    ModelStage* stage() const { return m_stage; }
    void updateBar();
    void setMoreMenu(QMenu* menu); // everything else for models
    void setAddMenu(QMenu* menu); // pictures, text, lines and stencils
    void setFill(ModelPaint::Fill how);
    static ModelView* of(CanvasView* canvas); // null = the document has no model
    // Who pans with the middle button: false = it turns the model (Blender and others), true = it moves it (3ds Max).
    static bool middlePans();

protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    CanvasView* m_canvas;
    ModelStage* m_stage;
    QWidget *m_bar, *m_lists, *m_buttons; // the bar: what is painted, and the buttons (under it when there is little room)
    void placeBar();
    QWidget* m_grip;
    QComboBox *m_material, *m_map, *m_fill;
    QToolButton *m_mirror, *m_light, *m_look, *m_layout, *m_open, *m_more, *m_hide, *m_add;
    QAction* m_across; // strokes over several materials
    QWidget *m_decalBar, *m_stencilBar, *m_lineBar;
    QToolButton *m_bend, *m_stencilAdjust;
    QComboBox *m_as, *m_lineStyle;
    class QSlider* m_lineWidth;
    QToolButton *m_lineClosed, *m_lineCorners;
    QWidget* floatingBar(const QString& name);
    void makeFloatingBars();
    void updateFloatingBars();
    QAction* m_empty;
    Mode m_mode = Both;
    double m_share = 0.55;
    bool m_filling = false;
    void place();
    void showPlace();
};
