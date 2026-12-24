#pragma once

#include "GradientMesh.h"
#include "tools/Tool.h"

#include <QElapsedTimer>

#include <set>

// Gradient Mesh: a drag makes a net of points over an area; points are dragged and colored, a double-click adds a line
// of points through that spot, Delete takes the chosen points' lines out again.
class MeshTool : public Tool
{
public:
    using Tool::Tool;

    void press(const ToolEvent& e) override;
    void move(const ToolEvent& e) override;
    void release(const ToolEvent& e) override;
    bool key(QKeyEvent* e) override;
    void paintOverlay(QPainter& p) override;
    QCursor cursor() const override;
    void deactivate() override;
    bool isBusy() const override { return m_mode != None; }

    // "new" (over the selection or the whole picture), "color", "opacity", "sample", "all"
    void command(const QString& what);
    Layer* current() const;
    void choose(const std::set<int>& points) { m_chosen = points; }

private:
    enum Mode { None, Draw, Points, Choose };
    int pointAt(const GradientMesh::Data& d, const QPointF& pos) const;
    void make(const QRectF& area, bool maskSelection);
    void sync();
    QImage below(Layer* mesh) const; // the picture without the mesh

    Mode m_mode = None;
    quint64 m_layer = 0;
    std::set<int> m_chosen;
    int m_hover = -1;
    QPointF m_start, m_end;
    GradientMesh::Data m_old, m_now;
    bool m_changed = false;
    QElapsedTimer m_clicked;
    QPointF m_clickPos;
};
