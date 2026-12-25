#pragma once

#include "ModelDoc.h"
#include "ModelPaint.h"
#include "ModelRender.h"

#include <QHash>
#include <QPointer>
#include <QWidget>

class CanvasView;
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
    bool decal() const { return !m_decal.isNull(); }
    void endDecal(bool apply);

signals:
    void placeChanged(); // another material was clicked
    void decalChanged(); // started or ended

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

private:
    enum class Drag { None, Paint, Turn, Pan, Zoom, Pick, Light, DecalMove, DecalSize, DecalTurn };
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

    QImage m_decal;
    QString m_decalName;
    QPointF m_decalAt; // its middle
    double m_decalScale = 1, m_decalAngle = 0;
    QTransform decalPlace() const;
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
    QWidget* m_bar;
    QWidget* m_grip;
    QComboBox *m_material, *m_map, *m_fill;
    QToolButton *m_mirror, *m_light, *m_look, *m_layout, *m_open, *m_more;
    QWidget* m_decalBar;
    QAction* m_empty;
    Mode m_mode = Both;
    double m_share = 0.55;
    bool m_filling = false;
    void place();
    void showPlace();
    void placeDecalBar();
};
