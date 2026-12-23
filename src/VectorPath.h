#pragma once

#include "Layer.h"

#include <QColor>
#include <QJsonObject>
#include <QPainterPath>
#include <QPointF>
#include <QString>
#include <QVector>

#include <memory>
#include <vector>

// Bezier paths made with the Pen and Shape tools.
struct PathPoint {
    QPointF p;        // anchor
    QPointF in, out;  // control points (absolute); equal to p for a sharp corner
    bool smooth = false; // handles stay in line when dragged
};

struct SubPath {
    std::vector<PathPoint> pts;
    bool closed = false;
    int op = 0;       // how it combines with the ones before: 0 add, 1 subtract, 2 intersect, 3 exclude
};

struct VectorPath {
    std::vector<SubPath> subs;

    bool isEmpty() const;
    QPainterPath toPainterPath() const;    // all sub-paths combined with their operations
    QPainterPath outline(int index) const; // one sub-path, for drawing
    QRectF bounds() const;
    void transform(const QTransform& t);
    void translate(const QPointF& d);
    QJsonObject toJson() const;
    static VectorPath fromJson(const QJsonObject& o);
    // From any QPainterPath (curves kept; closed sub-paths stay closed).
    static VectorPath fromPainterPath(const QPainterPath& path);
    // From letter outlines: each letter part becomes a sub-path; overlapping letters are joined first.
    static VectorPath fromGlyphs(const QPainterPath& path);
    // From a selection outline (polygons): simplified to corner points.
    static VectorPath fromOutline(const QPainterPath& outline, double tolerance);
    // Photoshop path records (vmsk/vsms blocks and path resources), coordinates relative to `docSize`.
    static VectorPath fromPsdRecords(const QByteArray& data, int offset, const QSize& docSize);
};

// A vector mask on any layer: inside the path shows the layer, outside hides it (or the other way
// round when inverted). An empty path hides everything ("Hide All"), or shows everything when inverted
// ("Reveal All"). The anti-aliased coverage is rendered once when made (the data never changes).
struct VectorMask {
    VectorPath path;
    bool invert = false;
    bool enabled = true;
    uchar density = 255; // Properties panel: 255 = full effect, 0 = none
    double feather = 0;  // blur in pixels
    QImage raster;      // Format_Grayscale8 coverage of the path over `rect` (document coordinates)
    QRect rect;
    Serial serial;
    static std::shared_ptr<const VectorMask> make(const VectorPath& path, bool invert, bool enabled = true,
                                                 uchar density = 255, double feather = 0);
    // The same mask settings around another path.
    static std::shared_ptr<const VectorMask> withPath(const VectorMask& old, const VectorPath& path)
    {
        return make(path, old.invert, old.enabled, old.density, old.feather);
    }
    float at(int x, int y) const
    {
        float v = 0.f;
        if (rect.contains(x, y))
            v = raster.constScanLine(y - rect.top())[x - rect.left()] / 255.f;
        v = invert ? 1.f - v : v;
        return density == 255 ? v : 1.f - (1.f - v) * density / 255.f;
    }
};

struct StrokeStyle {
    bool enabled = false;
    QColor color = Qt::black;
    double width = 3;
    int align = 1;           // 0 inside, 1 center, 2 outside
    int cap = 0;             // 0 butt, 1 round, 2 square
    int join = 0;            // 0 miter, 1 round, 2 bevel
    QVector<qreal> dash;     // in stroke widths; empty = solid
    QJsonObject toJson() const;
    static StrokeStyle fromJson(const QJsonObject& o);
};

// A shape layer: a vector path filled and/or stroked. Layer pixels are the rendered shape.
struct ShapeData {
    VectorPath path;
    bool fillEnabled = true;
    FillData fill;            // solid colour, gradient or pattern
    StrokeStyle stroke;
    // Live shape properties (Properties panel); kind 0 = plain path.
    int kind = 0;             // 1 rectangle, 2 ellipse, 3 triangle, 4 polygon, 5 line
    QRectF box;               // live shape box (document coords)
    double radius = 0;        // rectangle corner radius
    int sides = 5;            // polygon
    double starRatio = 100;   // polygon star indent (100 = no star)
    double lineWeight = 3;    // line tool
    QPoint rasterOffset;      // layer offset when the pixels were drawn (the Move tool shifts them)

    QJsonObject toJson() const;
    static ShapeData fromJson(const QJsonObject& o);
};

// Named paths of the document (Paths panel). Kept on the root layer so undo covers them.
struct NamedPath {
    QString name;
    VectorPath path;
};
struct PathList {
    std::vector<NamedPath> paths;
    int work = -1;            // index of the Work Path, -1 none
    int selected = -1;        // path shown and edited by the pen tools; -1 none
    QJsonObject toJson() const;
    static PathList fromJson(const QJsonObject& o);
};

namespace Shapes {

// Live shape outlines.
VectorPath rectangle(const QRectF& r, double radius);
VectorPath ellipse(const QRectF& r);
VectorPath polygon(const QRectF& r, int sides, double starRatio); // starRatio 100 = plain polygon
VectorPath triangle(const QRectF& r);
VectorPath line(const QPointF& a, const QPointF& b, double weight);
VectorPath custom(int index, const QRectF& r);
QStringList customNames();            // the app's shapes, then the user's own
double customAspect(int index);       // width / height as drawn (1 for the app's shapes)
bool isUserCustom(int index);
int addCustom(const QString& name, const VectorPath& path); // Edit > Define Custom Shape; returns its index
void removeCustom(int index);         // the user's own only
void renameCustom(int index, const QString& name);
int importCsh(const QString& path, QString* why); // Photoshop custom shapes (.csh); returns how many were added

// Shape data with its path moved by the Move tool since the last render.
ShapeData current(const Layer& layer);
// Draws the shape into the layer's pixels (and remembers the offset).
void render(Layer* layer, ShapeData data, const QSize& docSize);
// Fills / strokes a path onto pixels (Paths panel, Pixels mode).
void fillPath(QImage& img, const QPoint& imgOffset, const QPainterPath& path, const QColor& color, bool antialias = true);
void strokePath(QImage& img, const QPoint& imgOffset, const QPainterPath& path, const StrokeStyle& stroke);
// Rasterises a path into a document-sized selection mask.
QImage toSelection(const QPainterPath& path, const QSize& docSize, bool antialias = true);

} // namespace Shapes
