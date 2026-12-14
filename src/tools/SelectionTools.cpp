#include "tools/SelectionTools.h"

#include "CanvasView.h"
#include "Document.h"

#include <QPainter>
#include <QPainterPath>

#include <cmath>

namespace {
QImage shapeMask(const QSize& size, const QPainterPath& path, bool antiAlias)
{
    QImage m(size, QImage::Format_Grayscale8);
    m.fill(0);
    QPainter p(&m);
    p.setRenderHint(QPainter::Antialiasing, antiAlias);
    p.fillPath(path, Qt::white);
    p.end();
    return m;
}

void applySelection(Document* doc, const QImage& shape, SelectionMode mode, int feather, const QString& name)
{
    const QImage soft = ToolUtil::featherMask(shape, feather);
    doc->setSelection(ToolUtil::combineSelection(doc->selection(), soft, mode), name);
}

void drawAnts(QPainter& p, const QPainterPath& viewPath)
{
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(Qt::white, 1));
    p.drawPath(viewPath);
    QPen dash(Qt::black, 1, Qt::CustomDashLine);
    dash.setDashPattern({4, 4});
    p.setPen(dash);
    p.drawPath(viewPath);
}
} // namespace

// ------------------------------------------------------------------ marquee

void MarqueeTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    m_dragging = true;
    m_start = m_end = e.pos;
    m_mods = e.modifiers;
    m_startedWithShift = e.modifiers & Qt::ShiftModifier;
    m_mode = ToolUtil::modeFromModifiers(e.modifiers, m_settings->selectionMode);
}

QRectF MarqueeTool::currentRect() const
{
    // Single row / column: a 1-pixel line across the whole image.
    if (m_settings->marqueeShape == MarqueeShape::SingleRow)
        return QRectF(0, std::floor(m_end.y()), doc()->width(), 1);
    if (m_settings->marqueeShape == MarqueeShape::SingleColumn)
        return QRectF(std::floor(m_end.x()), 0, 1, doc()->height());
    QPointF a = m_start, b = m_end;
    QPointF d = b - a;
    // Shift (pressed after starting) makes a square / circle.
    if ((m_mods & Qt::ShiftModifier) && !m_startedWithShift) {
        const double s = std::max(std::fabs(d.x()), std::fabs(d.y()));
        d = QPointF(d.x() < 0 ? -s : s, d.y() < 0 ? -s : s);
    }
    // Alt (pressed after starting) draws from the centre.
    if ((m_mods & Qt::AltModifier) && m_mode != SelectionMode::Subtract)
        return QRectF(a - d, a + d).normalized();
    return QRectF(a, a + d).normalized();
}

void MarqueeTool::move(const ToolEvent& e)
{
    if (!m_dragging)
        return;
    m_end = e.pos;
    m_mods = e.modifiers;
    updateView();
}

void MarqueeTool::release(const ToolEvent& e)
{
    if (!m_dragging)
        return;
    m_dragging = false;
    m_end = e.pos;
    QRectF r = currentRect();
    // Snap to whole pixels like other editors.
    r = QRectF(QPointF(std::round(r.left()), std::round(r.top())), QPointF(std::round(r.right()), std::round(r.bottom())));
    if (r.width() < 1 || r.height() < 1) {
        // A click without dragging clears the selection.
        if (m_mode == SelectionMode::New)
            doc()->deselect();
        updateView();
        return;
    }
    QPainterPath path;
    const bool ellipse = m_settings->marqueeShape == MarqueeShape::Ellipse;
    ellipse ? path.addEllipse(r) : path.addRect(r);
    const char* names[] = {"Rectangular Marquee", "Elliptical Marquee", "Single Row Marquee", "Single Column Marquee"};
    applySelection(doc(), shapeMask(doc()->size(), path, ellipse && m_settings->antiAlias), m_mode,
                   m_settings->feather, names[int(m_settings->marqueeShape)]);
    updateView();
}

void MarqueeTool::paintOverlay(QPainter& p)
{
    if (!m_dragging)
        return;
    const QRectF r = currentRect();
    const QRectF vr(m_view->imageToView(r.topLeft()), m_view->imageToView(r.bottomRight()));
    QPainterPath path;
    m_settings->marqueeShape == MarqueeShape::Ellipse ? path.addEllipse(vr) : path.addRect(vr);
    drawAnts(p, path);
    emit m_view->statusMessage(QString("W: %1 px  H: %2 px").arg(qRound(r.width())).arg(qRound(r.height())));
}

// ------------------------------------------------------------------ lasso

void LassoTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    m_dragging = true;
    m_points.clear();
    m_points << e.pos;
    m_mode = ToolUtil::modeFromModifiers(e.modifiers, m_settings->selectionMode);
}

void LassoTool::move(const ToolEvent& e)
{
    if (!m_dragging)
        return;
    if (QLineF(m_points.back(), e.pos).length() * m_view->zoom() >= 1.5)
        m_points << e.pos;
    updateView();
}

void LassoTool::release(const ToolEvent& e)
{
    if (!m_dragging)
        return;
    m_dragging = false;
    m_points << e.pos;
    if (m_points.size() < 3 || m_points.boundingRect().width() * m_points.boundingRect().height() < 1) {
        if (m_mode == SelectionMode::New)
            doc()->deselect();
        updateView();
        return;
    }
    QPainterPath path;
    path.addPolygon(m_points);
    path.closeSubpath();
    path.setFillRule(Qt::WindingFill);
    applySelection(doc(), shapeMask(doc()->size(), path, m_settings->antiAlias), m_mode, m_settings->feather, "Lasso");
    m_points.clear();
    updateView();
}

void LassoTool::paintOverlay(QPainter& p)
{
    if (!m_dragging || m_points.size() < 2)
        return;
    QPainterPath path;
    path.moveTo(m_view->imageToView(m_points.front()));
    for (int i = 1; i < m_points.size(); ++i)
        path.lineTo(m_view->imageToView(m_points[i]));
    drawAnts(p, path);
}
