#pragma once

#include "ModelRender.h"

#include "../ToolSettings.h"
#include "../tools/Tool.h"

#include <QObject>
#include <QPointer>

#include <QHash>

#include <functional>
#include <memory>
#include <vector>

class CanvasView;
class Document;
class Layer;
class QPainter;
struct PageSet;
namespace MaterialLayers { struct Work; }

// Where the spots of one material's texture lie on the model.
class TextureSpots {
public:
    // Works out the seams: texels just outside a piece of the layout repeat the nearest one inside, so no line shows there.
    void set(const ModelPtr& model, int material, const QSize& size);
    bool fits(const ModelPtr& model, int material, const QSize& size) const { return m_model == model && m_material == material && m_size == size; }
    struct Seam {
        int to, from; // y * width + x
    };
    const QVector<Seam>& seams() const { return m_seams; }
    int firstSeam(int row) const { return m_rows[row]; } // the seams are sorted by the row of `to`
    static int reach(const QSize& size) { return std::clamp(std::max(size.width(), size.height()) / 256, 3, 16); }

    // Calls spot(x, y, b, c) for every texel between `top` and `bottom` whose middle is inside the triangle. Texels are
    // within the texture also when the triangle lies beside it (repeating textures). (The body is in TextureWalk.h.)
    static int wrap(int v, int n)
    {
        const int m = v % n;
        return m < 0 ? m + n : m;
    }
    template <class F>
    static void walk(const Model3d& model, int triangle, const QSize& size, int top, int bottom, F&& spot);

private:
    ModelPtr m_model;
    int m_material = -1;
    QSize m_size;
    QVector<Seam> m_seams;
    QVector<int> m_rows;
};

// Carries brush strokes from the 3D view over to the texture. The ordinary tools paint on a hidden sheet as big as the view;
// whatever they put there is projected onto the parts of the model that can be seen.
class ModelPaint : public QObject {
    Q_OBJECT
public:
    ModelPaint(CanvasView* canvas, ToolSettings* settings, QObject* parent = nullptr);
    ~ModelPaint() override;

    struct Options {
        bool mirror[3] = {false, false, false}; // paints on the other side as well (X, Y, Z)
        QVector3D middle; // where the mirrors stand
        bool through = false; // also what is hidden behind or turned away
    };
    Options options;
    bool acrossMaterials = false; // strokes go on over neighboring materials (textures of several tiles)
    // Carries out work on a material that takes a while (the main window shows how far it is). False = stopped.
    std::function<bool(const std::shared_ptr<MaterialLayers::Work>&)> runWork;

    static bool canPaint(ToolId tool); // on the model
    // The view as it is drawn now: `render` must hold it. `view` = its size in the units of the mouse.
    void setView(const ModelRender* render, const ModelProjection& projection, const QSize& view);

    bool press(const ToolEvent& e, ToolId tool); // places are pixels of the view; false = nothing was started
    void move(const ToolEvent& e);
    void release(const ToolEvent& e);
    void cancel();
    bool busy() const { return m_busy; }
    // Alt + click: where the clone stamp and the healing brush copy from.
    void setSource(const QPointF& at);
    void hover(const ToolEvent& e, ToolId tool);
    void leave();
    void paintOverlay(QPainter& p, ToolId tool); // the brush circle

    // What lies under this place: the triangle and the spot in its texture (0..1). -1 = nothing.
    int under(const QPointF& at, QPointF* uv = nullptr, QVector3D* place = nullptr) const;

    enum class Fill { Similar, Smooth, Side, Triangle, Part, Island, Material, Model, Count };
    // Fills a piece of the texture with the foreground color, or puts the chosen material (ToolSettings::paintMaterial) on it.
    void fill(const QPointF& at, Fill how);
    // Projects a picture that lies over the view (a decal) onto a new layer.
    void project(const QImage& sheet, const QString& layerName);
    bool fillMaterial(const QPointF& at, Fill how);
    bool work(const std::shared_ptr<MaterialLayers::Work>& w); // runWork and then into the document

    // A picture that follows the curve of the surface instead of being shone at it from the front.
    struct Bend {
        int hit = -1; // the triangle in its middle
        QVector3D place, normal, across, down;
        float pixel = 0; // how big one pixel of the picture is on the model
        // The place in the picture, from its middle; false = around the corner.
        bool spot(const QVector3D& p, const QVector3D& n, QPointF* at) const;
    };
    bool bendAt(const QPointF& at, double scale, double angle, Bend* out) const;
    QImage bentPreview(const QImage& picture, const Bend& bend, const QSize& size) const; // over the view
    void projectBent(const QImage& picture, const Bend& bend, const QString& layerName);
    // What the layer that was just put on the model becomes: raised or engraved in the shape of the picture as well, or the
    // chosen material in that shape.
    enum class As { Color, Raised, Engraved, Material };
    void turnInto(As as);
    QVector<uchar> bendArea(const Bend& bend) const;
    // A picture that lies over the view while it is painted: white lets the paint through. As big as the view; null = none.
    void setStencil(const QImage& grey) { m_stencil = grey; }

signals:
    void mapPainted(int material, int map, const QImage& now, const QRect& part); // of another page than the one that is open
    void mapsCommitted(int material); // and now they are pages of the document

public:

    // Pixelated models: the Pencil and the Eraser paint whole texels, straight onto the texture.
    bool wholeTexels(ToolId tool) const;

private:
    QRect texelsAt(int triangle, const QPointF& uv, ToolId tool) const;
    int nearest(const QVector3D& place, int material, QPointF* uv) const; // the triangle at this place of the model
    QVector<QPair<int, QRect>> texelsUnder(const QPointF& at, ToolId tool) const; // with the mirrors
    void paintTexels(const QPointF& to);
    void outlineTexels(QPainter& p, ToolId tool) const;
    bool m_texels = false; // the stroke is one of these
    QPointF m_lastTexel, m_hover{-1, -1};

    enum class Kind { Over, Erase, Change };
    struct Target; // the layer or mask that is painted
    CanvasView* m_canvas;
    ToolSettings* m_settings;
    const ModelRender* m_render = nullptr;
    ModelProjection m_projection; // in the units of the mouse
    QSize m_view;
    double m_scale = 1; // pixels of the sheet for one of the view

    // The hidden sheet
    std::unique_ptr<ToolSettings> m_own;
    std::unique_ptr<Document> m_sheet;
    std::unique_ptr<CanvasView> m_sheetView;
    ToolId m_sheetTool = ToolId::Brush;
    bool m_sheetStale = true; // the camera moved
    QRect m_changed; // of the sheet, since the last projection
    bool m_changedAll = false;
    bool m_redrawn = false; // the stroke became a clean shape
    void prepareSheet(ToolId tool);
    void copySettings(ToolId tool);
    ToolEvent scaled(const ToolEvent& e) const;
    bool startSheet(ToolId tool);

    // The stroke
    bool m_busy = false;
    Kind m_kind = Kind::Over;
    QImage m_before; // Change: the sheet as it was
    struct Face {
        int triangle;
        QVector3D normal;
    };
    struct Box {
        float l = 0, t = 0, r = -1, b = -1; // empty
        bool meets(const Box& o) const { return l < o.r && o.l < r && t < o.b && o.t < b; }
    };
    // One texture a stroke goes to: that of the open page, and with acrossMaterials the ones next to it.
    struct Companion;
    struct Goal;
    std::unique_ptr<Goal> m_main;
    std::vector<std::unique_ptr<Goal>> m_others;
    QHash<int, std::shared_ptr<TextureSpots>> m_spotCache;
    QHash<int, QString> m_uids; // the material's layer, for each material of the model
    int m_map = 0;
    int m_joinFrom = -1;
    bool m_across = false;
    QVector<QMatrix4x4> m_mirrors;
    void aimAt(Target& target, Layer* layer, Document* d);
    bool paintsMaterial(ToolId tool) const;
    bool startMaterial(bool erase);
    void prepareCompanions(Goal& g);
    QVector<int> visibleMaterials() const;
    bool goesWith(int material) const;
    bool canReachOthers(ToolId tool) const;
    void reachOthers(const QRect& changed);
    std::shared_ptr<PageSet> othersDone();
    void findFaces(Goal& g);
    void projectChanges();
    void projectOn(Goal& g, const QRect& changed, bool all);
    void apply(Goal& g, const QRect& texture);
    QVector<int> trianglesFor(int hit, Fill how) const;
    QImage cover(int material, const QVector<int>& triangles, const QSize& size);
    void fillTriangles(int material, const QVector<int>& chosen);
    QImage m_stencil;
    float stencilAt(const QPointF& at) const;
    bool m_warnedEmpty = false;

    bool m_haveSource = false;
    QVector3D m_source; // on the model
};
