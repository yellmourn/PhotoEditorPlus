#pragma once

#include "Model3d.h"

#include <QImage>
#include <QSize>
#include <QVector4D>

#include <functional>
#include <memory>
#include <mutex>

// What the shape of a model tells: which triangles are neighbors, what a ray hits, where its edges and hollows are.
// Worked out once for each model and then only read, from any thread.
class ModelGeometry {
public:
    // The one for this model (made on the first call; the last few models are remembered).
    static std::shared_ptr<const ModelGeometry> of(const ModelPtr& model);

    const Model3d& model() const { return *m_model; }
    const ModelPtr& modelPtr() const { return m_model; }

    // Points in the same place count as one, also when the file lists them several times.
    int welded(int point) const { return m_weld[point]; }
    // The triangle on the other side of an edge (0 = from the first to the second corner...); -1 = there is none.
    int neighbor(int triangle, int edge) const { return m_neighbors[qsizetype(triangle) * 3 + edge]; }
    const QVector3D& faceNormal(int triangle) const { return m_faces[triangle]; }

    // For normal maps, three for each triangle: which way the texture runs to the right on the surface (length 1), and in w on
    // which side its "up" lies: -1 = the texture is mirrored there. The same way as games and Blender do it (MikkTSpace).
    const QVector<QVector4D>& tangents() const;
    // For each point: the direction of the surface around it, also across hard edges.
    const QVector<QVector3D>& smoothNormals() const;

    struct Hit {
        int triangle = -1;
        float distance = 0, b = 0, c = 0;
        bool valid() const { return triangle >= 0; }
    };
    // `direction` has length 1. `any` = the first one found will do.
    Hit ray(const QVector3D& from, const QVector3D& direction, float reach, bool any = false, int except = -1) const;
    // The closest place of the surface. `accept` can leave out triangles.
    Hit nearest(const QVector3D& place, float reach = 1e30f, const std::function<bool(int)>& accept = {}) const;

    // Triangles that can be reached from this one without crossing an edge sharper than `degrees`.
    // `sameWay`: also not further than that many degrees away from the direction of the first (a flat side).
    QVector<int> smoothArea(int triangle, float degrees, bool sameWay = false) const;

    // The nature of the surface for every texel of a material, 0..255 each.
    struct Maps {
        QImage fine, coarse; // raised edges, narrow and wide
        QImage hollow; // the inside of corners
        QImage shade; // how much of the surroundings can be seen from there (white = all)
    };
    // Takes a moment the first time. `progress` gets 0..100; false = stop (gives nothing).
    Maps maps(int material, const QSize& texture, const std::function<bool(int)>& progress = {}) const;
    bool haveMaps(int material, const QSize& texture) const;

private:
    explicit ModelGeometry(const ModelPtr& model);
    static QSize mapSize(const QSize& texture);
    struct Node {
        QVector3D low, high;
        int first = 0, count = 0; // triangles (leaf), or count = 0 and first = the right child
    };
    ModelPtr m_model;
    QVector<int> m_weld, m_neighbors;
    QVector<QVector3D> m_faces;
    QVector<Node> m_nodes;
    QVector<int> m_order; // triangles in the order of the leaves
    struct Shapes; // samples along the edges, for the curvature
    mutable std::mutex m_lock;
    mutable QHash<QPair<int, QPair<int, int>>, Maps> m_maps;
    mutable std::once_flag m_tangentsOnce, m_smoothOnce;
    mutable QVector<QVector4D> m_tangents;
    mutable QVector<QVector3D> m_smooth;
    void build();
    Maps work(int material, const QSize& size, const std::function<bool(int)>& progress) const;
};
