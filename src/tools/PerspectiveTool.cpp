#include "tools/PerspectiveTool.h"

#include "CanvasView.h"
#include "Document.h"
#include "Perspective.h"

#include <QLineF>
#include <QPainter>

#include <cmath>

int PerspectiveTool::hit(const QPointF& pos) const
{
    const Perspective::Guide g = Perspective::load(doc());
    const double z = m_view->zoom();
    for (int i = g.points - 1; i >= 0; --i)
        if (QLineF(pos, g.vp[i]).length() * z < 14)
            return i;
    if (g.points) {
        QPointF along(1, 0);
        if (g.points > 1 && g.vp[0] != g.vp[1])
            along = g.vp[1] - g.vp[0];
        along /= std::hypot(along.x(), along.y());
        const QPointF d = pos - g.vp[0];
        if (std::fabs(d.x() * along.y() - d.y() * along.x()) * z < 6)
            return 3;
    }
    return -1;
}

void PerspectiveTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    if (!Perspective::load(doc()).points) { // a click starts with a point right there
        Perspective::Guide g = Perspective::standard(doc(), 1);
        g.vp[0] = e.pos;
        CanvasView::viewOptions().perspective = true;
        Perspective::save(doc(), g);
        emit m_view->toolSettingsChanged();
    }
    m_drag = hit(e.pos);
    m_last = e.pos;
}

void PerspectiveTool::move(const ToolEvent& e)
{
    if (m_drag < 0) {
        const int h = hit(e.pos);
        if (h != m_hot) {
            m_hot = h;
            m_view->viewport()->setCursor(cursor());
            updateView();
        }
        return;
    }
    Perspective::Guide g = Perspective::load(doc());
    const QPointF d = e.pos - m_last;
    m_last = e.pos;
    if (m_drag == 3) { // the horizon goes up and down with everything on it
        for (int i = 0; i < std::min(g.points, 2); ++i)
            g.vp[i].ry() += d.y();
    } else {
        g.vp[m_drag] += d;
        if ((e.modifiers & Qt::ShiftModifier) && m_drag < 2 && g.points > 1)
            g.vp[m_drag].setY(g.vp[1 - m_drag].y()); // Shift: a level horizon
    }
    Perspective::save(doc(), g);
}

void PerspectiveTool::release(const ToolEvent&)
{
    m_drag = -1;
}

QCursor PerspectiveTool::cursor() const
{
    return m_hot == 3 ? Qt::SizeVerCursor : m_hot >= 0 ? Qt::SizeAllCursor : Qt::CrossCursor;
}

void PerspectiveTool::paintOverlay(QPainter& p)
{
    Perspective::draw(p, m_view, Perspective::load(doc()), true, m_drag >= 0 ? m_drag : m_hot);
}
