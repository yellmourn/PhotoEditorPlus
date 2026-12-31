#pragma once

#include "model/Model3d.h"

#include <QImage>
#include <QJsonObject>
#include <QLineF>
#include <QPolygonF>
#include <QSizeF>
#include <QString>

#include <functional>
#include <memory>
#include <vector>

class QPainter;
class PaperChecks; // tests/PaperChecks.cpp

// 3D > Paper Model: a 3D model unfolded into flat parts to print, cut out and glue together.
//
// The model is reduced to as many faces as somebody wants to fold (edges are collapsed where that changes the shape least),
// faces are joined to parts as long as they stay flat next to each other and fit on the paper, the borders between parts get
// glue tabs and matching numbers, and the parts are laid out on pages. The paint comes from the original model: every spot of
// a part looks up the nearest place on its surface. Lengths are millimeters. Everything here works on any thread.
namespace PaperModel {

// The model with its paint. Remembers the reduced shapes, so that other settings are quick to try.
class Source {
public:
    // `colors`: the picture for each material (null = its plain color).
    Source(const ModelPtr& model, const std::vector<QImage>& colors);
    ~Source();
    struct Data;
    const Data& data() const { return *m; }

private:
    std::unique_ptr<Data> m;
};
using SourcePtr = std::shared_ptr<const Source>;

using Progress = std::function<bool(int)>; // 0..100; false = stop

// A finished paper model. Never changed once made, any thread may draw it.
class Plan {
public:
    enum Layer { Colors = 1, Lines = 2, Folds = 4, Marks = 8, All = 15 }; // Marks = numbers
    QSizeF paper;
    int pages = 0;       // with the page that shows how it goes together
    int parts = 0, faces = 0, glued = 0; // faces: flat ones, glued: edges to glue
    int modelFaces = 0;  // of the 3D model itself (triangles)
    bool reduced = false;
    double size[3] = {}; // of the finished model: across, up, deep
    int pieces = 0;      // loose pieces the model consists of
    int tooSmall = 0, inside = 0; // pieces of the model that were left out
    int refused = 0;     // joins asked for by hand that don't work

    bool isGuide(int page) const { return page >= sheets(); }
    int sheets() const;  // pages with parts
    void draw(QPainter& p, int page, int layers = All, double dpi = 300) const; // in mm, without the white of the paper
    QImage render(int page, double dpi, int layers = All) const; // on white when it is all of it, else see-through

    enum View { Finished, Parts }; // with its paint / every part in a color of its own, with numbers
    QImage picture(View view, double yaw, double pitch, const QSize& size, bool closeUp = false) const;

    // Changing the parts by hand: the edge at this place of a page (mm); -1 = none.
    int edgeAt(int page, const QPointF& at, double reach) const;
    bool isFold(int edge) const; // false = it is cut there
    bool isOpen(int edge) const; // nothing is on the other side
    std::vector<QLineF> edgeOn(int page, int edge) const; // where it is on this page (cut edges are there twice)
    // Settings ("joins", "cuts") that give the same parts, with this edge cut or joined.
    QJsonObject changed(int edge) const;
    // Says whether two plans have the same faces, so that changes by hand still fit.
    quint64 shape = 0;

    bool writePdf(const QString& path, QString* why, const Progress& progress = {}) const;
    // For cutting machines: cut lines and fold lines of one page, "svg" or "dxf".
    QByteArray cutFile(int page, const QString& ending) const;

    ~Plan();

private:
    friend class Maker;
    friend class ::PaperChecks;
    Plan();
    struct Data;
    std::unique_ptr<Data> m;
};
using PlanPtr = std::shared_ptr<const Plan>;

// Null = there is nothing to make, or it was stopped. Settings: size (mm, the longest side), faces (at most), small (mm: pieces
// of the model below that are left out), hidden (leave out what is inside), partFaces (most faces of a part, 0 = any),
// paper (index of Craft::papers()), lying, margin (mm), tabs, tab (mm), folds (draw fold lines), numbers (0 on the parts, 1
// beside them, 2 none), guide, title; joins, cuts and shape: from Plan::changed().
PlanPtr make(const SourcePtr& source, const QJsonObject& settings, const Progress& progress = {});

} // namespace PaperModel
