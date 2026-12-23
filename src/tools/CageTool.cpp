#include "tools/CageTool.h"

#include "Cage.h"
#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"

#include <QKeyEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace {
const double kPreviewSide = 1200.0;
}

bool CageTool::begin()
{
    if (m_active)
        return true;
    Document* d = doc();
    Layer* l = d ? d->activeLayer() : nullptr;
    if (l && d->refusesEdit(l))
        return false;
    if (l && l->isLocked(Layer::LockPixels)) {
        status(QString("The pixels of \"%1\" are locked. Unlock them with the lock buttons in the Layers panel.").arg(l->name));
        return false;
    }
    if (!l || l->isGroup || l->isSpecial() || l->image.isNull()) {
        status("Select a layer with pixels to use Cage Warp.");
        return false;
    }
    m_layer = l;
    m_before = l->image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    m_offset = l->offset;
    m_k = std::min(1.0, kPreviewSide / std::max(m_before.width(), m_before.height()));
    m_small = m_k < 1 ? m_before.scaled(m_before.size() * m_k, Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : m_before;
    m_cage.clear();
    m_moved.clear();
    m_closed = false;
    m_selected = -1;
    m_dragMode = 0;
    m_active = true;
    m_lastDirty = QRect(m_offset, m_before.size());
    status("Click around the area to bend; click the first point (or press Enter) to close the cage.");
    updateView();
    return true;
}

void CageTool::redraw(bool full)
{
    if (!m_active || !m_layer || !m_closed)
        return;
    const bool clear = m_settings->cageClearOriginal;
    QImage out;
    if (m_k >= 1 || full) {
        out = Cage::render(m_before, m_offset, m_cage, m_moved, clear, full ? 4 : 8);
    } else {
        QPolygonF c, mv;
        for (const QPointF& p : m_cage)
            c << p * m_k;
        for (const QPointF& p : m_moved)
            mv << p * m_k;
        const QPoint po(int(std::round(m_offset.x() * m_k)), int(std::round(m_offset.y() * m_k)));
        out = Cage::render(m_small, po, c, mv, clear, 6)
                  .scaled(m_before.size(), Qt::IgnoreAspectRatio, Qt::FastTransformation);
    }
    m_layer->image = out;
    m_layer->offset = m_offset;
    doc()->refresh(m_lastDirty);
    updateView();
}

QJsonObject CageTool::params() const
{
    return Cage::toJson(m_cage, m_moved, m_settings->cageClearOriginal);
}

void CageTool::optionsChanged()
{
    redraw(true);
}

void CageTool::reset()
{
    if (!m_active)
        return;
    if (m_layer) {
        m_layer->image = m_before;
        doc()->refresh(m_lastDirty);
    }
    m_cage.clear();
    m_moved.clear();
    m_closed = false;
    m_selected = -1;
    updateView();
}

int CageTool::cornerAt(const QPointF& docPos) const
{
    const QPointF v = m_view->imageToView(docPos);
    const QPolygonF& pts = m_closed ? m_moved : m_cage;
    for (int i = int(pts.size()) - 1; i >= 0; --i) {
        const QPointF d = m_view->imageToView(pts[i]) - v;
        if (std::hypot(d.x(), d.y()) <= 8)
            return i;
    }
    return -1;
}

void CageTool::addPoint(const QPointF& docPos)
{
    if (m_closed)
        return;
    m_cage << docPos;
    updateView();
}

void CageTool::closeCage()
{
    if (m_closed || m_cage.size() < 3)
        return;
    m_closed = true;
    m_moved = m_cage;
    status("Drag the cage's points to bend the picture; drag inside the cage to move it. Enter applies, Esc cancels.");
    redraw(true);
}

void CageTool::moveCorner(int index, const QPointF& to, bool final)
{
    if (!m_closed || index < 0 || index >= m_moved.size())
        return;
    m_moved[index] = to;
    redraw(final);
}

void CageTool::press(const ToolEvent& e)
{
    if (!m_active || e.button != Qt::LeftButton)
        return;
    const int hit = cornerAt(e.pos);
    if (!m_closed) {
        // Clicking the first point, or the last one again (a double-click), closes the cage.
        if ((hit == 0 || hit == int(m_cage.size()) - 1) && m_cage.size() >= 3)
            closeCage();
        else if (hit >= 0)
            return;
        else
            addPoint(e.pos);
        return;
    }
    if (hit >= 0) {
        m_selected = hit;
        m_dragMode = 1;
        m_grab = e.pos - m_moved[hit];
        updateView();
        return;
    }
    if (m_moved.containsPoint(e.pos, Qt::WindingFill)) {
        m_dragMode = 2;
        m_grab = e.pos;
        m_selected = -1;
    }
}

void CageTool::move(const ToolEvent& e)
{
    m_hover = e.pos;
    if (m_dragMode == 1 && m_selected >= 0) {
        moveCorner(m_selected, e.pos - m_grab, false);
    } else if (m_dragMode == 2) {
        m_moved.translate(e.pos - m_grab);
        m_grab = e.pos;
        redraw(false);
    } else if (!m_closed) {
        updateView(); // rubber band to the pointer
    }
}

void CageTool::release(const ToolEvent&)
{
    if (m_dragMode) {
        m_dragMode = 0;
        redraw(true);
    }
}

QCursor CageTool::cursor() const
{
    if (!m_active)
        return Qt::CrossCursor;
    if (cornerAt(m_hover) >= 0)
        return m_closed ? Qt::SizeAllCursor : Qt::PointingHandCursor;
    if (m_closed && m_moved.containsPoint(m_hover, Qt::WindingFill))
        return Qt::OpenHandCursor;
    return Qt::CrossCursor;
}

bool CageTool::key(QKeyEvent* e)
{
    if (!m_active)
        return false;
    switch (e->key()) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (!m_closed)
            closeCage();
        else
            apply();
        return true;
    case Qt::Key_Escape:
        cancel();
        return true;
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
        if (!m_closed && !m_cage.isEmpty()) {
            m_cage.removeLast();
            updateView();
        }
        return true;
    default:
        return false;
    }
}

void CageTool::paintOverlay(QPainter& p)
{
    if (!m_active)
        return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    const QPolygonF& pts = m_closed ? m_moved : m_cage;
    QPolygonF v;
    for (const QPointF& q : pts)
        v << m_view->imageToView(q);
    if (m_closed) {
        // Original outline, faint.
        QPolygonF o;
        for (const QPointF& q : m_cage)
            o << m_view->imageToView(q);
        p.setPen(QPen(QColor(255, 255, 255, 90), 1, Qt::DashLine));
        p.drawPolygon(o);
    }
    p.setPen(QPen(Qt::black, 3));
    if (m_closed)
        p.drawPolygon(v);
    else
        p.drawPolyline(v);
    p.setPen(QPen(QColor(0, 200, 255), 1.4));
    if (m_closed) {
        p.drawPolygon(v);
    } else {
        p.drawPolyline(v);
        if (!v.isEmpty()) {
            p.setPen(QPen(QColor(0, 200, 255), 1, Qt::DashLine));
            p.drawLine(v.last(), m_view->imageToView(m_hover));
        }
    }
    for (int i = 0; i < v.size(); ++i) {
        p.setPen(QPen(Qt::black, 1.2));
        p.setBrush(i == m_selected ? QColor(0, 200, 255) : (i == 0 && !m_closed ? QColor(255, 220, 0) : Qt::white));
        p.drawRect(QRectF(v[i] - QPointF(4, 4), QSizeF(8, 8)));
    }
    p.restore();
}

void CageTool::finish(bool applied)
{
    if (m_layer) {
        m_layer->image = m_before;
        m_layer->offset = m_offset;
        doc()->refresh(m_lastDirty);
    }
    m_active = false;
    m_closed = false;
    m_dragMode = 0;
    m_layer = nullptr;
    m_before = m_small = QImage();
    const QJsonObject result = applied ? m_result : QJsonObject();
    m_cage.clear();
    m_moved.clear();
    m_selected = -1;
    updateView();
    emit m_view->cageFinished(applied, result);
}

void CageTool::apply()
{
    if (!m_active)
        return;
    m_result = params();
    finish(m_closed && m_moved != m_cage);
}

void CageTool::cancel()
{
    if (!m_active)
        return;
    finish(false);
}
