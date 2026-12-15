#include "tools/SelectionTools.h"

#include "CanvasView.h"
#include "Document.h"
#include "SelectOps.h"

#include <QDateTime>
#include <QGuiApplication>
#include <QKeyEvent>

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

// The outline being dragged: 1-pixel ants that march, with dashes twice the normal length.
void drawAnts(QPainter& p, const QPainterPath& viewPath, const CanvasView* view)
{
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(Qt::white, 1));
    p.drawPath(viewPath);
    QPen dash(Qt::black, 1, Qt::CustomDashLine);
    dash.setDashPattern({8, 8});
    dash.setDashOffset(view->antsOffset() * 2);
    p.setPen(dash);
    p.drawPath(viewPath);
}
} // namespace

// ------------------------------------------------------------------ marquee

void MarqueeTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    m_guides.collect(doc(), nullptr);
    m_guides.setInvertSnap(e.modifiers & Qt::ControlModifier);
    const Qt::KeyboardModifiers mods = e.modifiers & (Qt::ShiftModifier | Qt::AltModifier);
    if (!mods && m_settings->selectionMode == SelectionMode::New && doc()->hasSelection()
        && doc()->selectionAt(int(std::floor(e.pos.x())), int(std::floor(e.pos.y()))) >= 128) {
        // Drag inside the selection: move its outline (not the pixels).
        m_movingSel = true;
        m_moveStart = e.pos;
        m_moveDelta = QPoint();
        return;
    }
    m_dragging = true;
    m_start = m_end = m_guides.snapPoint(e.pos, 6 / m_view->zoom());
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
    if (m_settings->marqueeStyle == 2) {
        // Fixed size: the box hangs from the pointer.
        const QRectF canvas(0, 0, doc()->width(), doc()->height());
        return QRectF(m_end, QSizeF(std::max(1.0, m_settings->marqueeW), std::max(1.0, m_settings->marqueeH))).intersected(canvas);
    }
    if (m_settings->marqueeStyle == 1) {
        // Fixed ratio: width : height as set in the options bar.
        const double rw = std::max(0.001, m_settings->marqueeW), rh = std::max(0.001, m_settings->marqueeH);
        const double s = std::max(std::fabs(d.x()) / rw, std::fabs(d.y()) / rh);
        d = QPointF(d.x() < 0 ? -s * rw : s * rw, d.y() < 0 ? -s * rh : s * rh);
    }
    // Shift (pressed after starting) makes a square / circle.
    if ((m_mods & Qt::ShiftModifier) && !m_startedWithShift) {
        const double s = std::max(std::fabs(d.x()), std::fabs(d.y()));
        d = QPointF(d.x() < 0 ? -s : s, d.y() < 0 ? -s : s);
    }
    // Alt (pressed after starting) draws from the centre.
    // The selection never goes past the canvas edges, even when dragging outside it.
    const QRectF canvas(0, 0, doc()->width(), doc()->height());
    if ((m_mods & Qt::AltModifier) && m_mode != SelectionMode::Subtract)
        return QRectF(a - d, a + d).normalized().intersected(canvas);
    return QRectF(a, a + d).normalized().intersected(canvas);
}

void MarqueeTool::trackEnd(const ToolEvent& e)
{
    const double tol = 6 / m_view->zoom();
    m_guides.setInvertSnap(e.modifiers & Qt::ControlModifier);
    m_end = m_guides.snapPoint(e.pos, tol, m_start);
    if (!m_guides.enabled() || m_settings->marqueeShape == MarqueeShape::SingleRow ||
        m_settings->marqueeShape == MarqueeShape::SingleColumn)
        return;
    // The selection's middle lines up with the canvas middle: show centre lines and snap lightly.
    const double cw = doc()->width(), ch = doc()->height();
    const bool fromCenter = (m_mods & Qt::AltModifier) && m_mode != SelectionMode::Subtract;
    for (int axis = 0; axis < 2; ++axis) {
        const QRectF r = currentRect();
        const double c = axis == 0 ? r.center().x() : r.center().y();
        const double target = (axis == 0 ? cw : ch) / 2.0;
        double diff = target - c;
        if (std::fabs(diff) >= tol)
            continue;
        if (m_guides.snapping() && std::fabs(diff) > 1e-6 && !fromCenter) {
            // Moving the free end shifts the middle by half as much when the far side is
            // inside the canvas, and fully when the far side is clamped at the canvas edge.
            const QPointF old = m_end;
            (axis == 0 ? m_end.rx() : m_end.ry()) += 2 * diff;
            const QRectF r2 = currentRect();
            const double c2 = axis == 0 ? r2.center().x() : r2.center().y();
            if (std::fabs(target - c2) > std::fabs(diff))
                m_end = old; // made it worse (e.g. clamped): leave it
            diff = target - c2;
        }
        if (std::fabs(diff) < 0.5) {
            const QRectF r3 = currentRect();
            if (axis == 0)
                m_guides.addLine({true, target, std::min(0.0, r3.top()), std::max(ch, r3.bottom())});
            else
                m_guides.addLine({false, target, std::min(0.0, r3.left()), std::max(cw, r3.right())});
        }
    }
}

void MarqueeTool::move(const ToolEvent& e)
{
    if (m_movingSel) {
        QPointF d = e.pos - m_moveStart;
        if (e.modifiers & Qt::ShiftModifier)
            (std::fabs(d.x()) > std::fabs(d.y()) ? d.ry() : d.rx()) = 0; // straight lines
        const QRect b = doc()->selectionBounds();
        m_guides.setInvertSnap(e.modifiers & Qt::ControlModifier);
        d += m_guides.snapRect(QRectF(b).translated(d), 6 / m_view->zoom());
        m_moveDelta = QPoint(qRound(d.x()), qRound(d.y()));
        m_view->setSelectionDisplayOffset(m_moveDelta);
        updateView();
        return;
    }
    if (!m_dragging)
        return;
    m_mods = e.modifiers;
    trackEnd(e);
    updateView();
}

void MarqueeTool::release(const ToolEvent& e)
{
    if (m_movingSel) {
        m_movingSel = false;
        m_guides.clear();
        m_view->setSelectionDisplayOffset(QPoint());
        if (!m_moveDelta.isNull()) {
            const QImage& sel = doc()->selection();
            QImage moved(sel.size(), QImage::Format_Grayscale8);
            moved.fill(0);
            QPainter mp(&moved);
            mp.drawImage(m_moveDelta, sel);
            mp.end();
            doc()->setSelection(moved, "Move Selection");
        }
        updateView();
        return;
    }
    if (!m_dragging)
        return;
    m_dragging = false;
    trackEnd(e);
    m_guides.clear();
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
    if (m_movingSel) {
        m_guides.draw(p, m_view);
        return;
    }
    if (!m_dragging)
        return;
    const QRectF r = currentRect();
    const QRectF vr(CanvasView::pixelAlign(m_view->imageToView(r.topLeft())), CanvasView::pixelAlign(m_view->imageToView(r.bottomRight())));
    QPainterPath path;
    if (m_settings->marqueeShape == MarqueeShape::Ellipse) {
        path.addEllipse(vr);
    } else {
        path.moveTo(vr.topLeft());
        path.lineTo(vr.topRight());
        path.lineTo(vr.bottomRight());
        path.lineTo(vr.bottomLeft());
        path.closeSubpath();
    }
    m_guides.draw(p, m_view);
    drawAnts(p, path, m_view);
    const QString w = QString("W: %1 px").arg(qRound(r.width())), h = QString("H: %1 px").arg(qRound(r.height()));
    ToolUtil::drawReadout(p, m_view->cursorViewPos(), {w, h});
    emit m_view->statusMessage(w + "  " + h);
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
    drawAnts(p, path, m_view);
}

// ------------------------------------------------------------------ polygonal / magnetic lasso

QPointF PolygonLassoTool::snap(const QPointF& p) const
{
    if (!m_magnetic || m_edges.isNull())
        return p;
    // Look for the strongest edge within the detection width.
    const int r = std::max(1, m_settings->magneticWidth);
    const int cx = int(std::floor(p.x())), cy = int(std::floor(p.y()));
    const int need = std::max(4, m_settings->magneticContrast * 255 / 100);
    int best = -1;
    QPointF bestPt = p;
    for (int y = std::max(0, cy - r); y <= std::min(m_edges.height() - 1, cy + r); ++y) {
        const uchar* row = m_edges.constScanLine(y);
        for (int x = std::max(0, cx - r); x <= std::min(m_edges.width() - 1, cx + r); ++x) {
            const int dx = x - cx, dy = y - cy;
            if (dx * dx + dy * dy > r * r)
                continue;
            // Prefer strong edges, then the ones nearest the cursor.
            const int score = row[x] * 4 - (dx * dx + dy * dy) * 8 / r;
            if (row[x] >= need && score > best) {
                best = score;
                bestPt = QPointF(x + 0.5, y + 0.5);
            }
        }
    }
    return bestPt;
}

void PolygonLassoTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const bool doubleClick = now - m_lastClick < 400 && QLineF(m_lastClickPos, e.pos).length() * m_view->zoom() < 5;
    m_lastClick = now;
    m_lastClickPos = e.pos;
    if (m_points.isEmpty()) {
        m_mode = ToolUtil::modeFromModifiers(e.modifiers, m_settings->selectionMode);
        if (m_magnetic)
            m_edges = SelectOps::edgeMap(SelectOps::samplingImage(doc(), false));
        m_points << snap(e.pos);
        m_cursor = e.pos;
        m_dragging = true;
        updateView();
        return;
    }
    if (doubleClick) {
        finish();
        return;
    }
    // Clicking the first point closes the shape.
    if (m_points.size() > 2 && QLineF(m_points.front(), e.pos).length() * m_view->zoom() < 7) {
        finish();
        return;
    }
    if (m_magnetic) {
        m_points << m_live;
        m_live.clear();
    }
    QPointF pt = e.pos;
    if (!m_magnetic && (e.modifiers & Qt::ShiftModifier)) {
        // Shift: lines at 45 degree steps.
        QLineF l(m_points.back(), pt);
        l.setAngle(std::round(l.angle() / 45.0) * 45.0);
        pt = l.p2();
    }
    m_points << (m_magnetic ? snap(pt) : pt);
    m_dragging = true;
    updateView();
}

void PolygonLassoTool::move(const ToolEvent& e)
{
    m_cursor = e.pos;
    if (m_points.isEmpty())
        return;
    if (m_dragging && !m_magnetic && (e.buttons & Qt::LeftButton)) {
        // Dragging with the button down draws freehand, like the plain lasso.
        if (QLineF(m_points.back(), e.pos).length() * m_view->zoom() >= 2)
            m_points << e.pos;
    } else if (m_magnetic) {
        const QPointF s = snap(e.pos);
        const QPointF last = m_live.isEmpty() ? m_points.back() : m_live.back();
        if (QLineF(last, s).length() >= 1.5)
            m_live << s;
        // Drop an anchor every so often (higher frequency = closer anchors).
        const double every = 10 + (100 - m_settings->magneticFrequency) * 1.2;
        double len = 0;
        QPointF prev = m_points.back();
        for (const QPointF& q : m_live) {
            len += QLineF(prev, q).length();
            prev = q;
        }
        if (len * m_view->zoom() > every) {
            m_points << m_live;
            m_live.clear();
        }
    }
    updateView();
}

void PolygonLassoTool::release(const ToolEvent&)
{
    m_dragging = false;
}

bool PolygonLassoTool::key(QKeyEvent* e)
{
    if (m_points.isEmpty())
        return false;
    switch (e->key()) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
        finish();
        return true;
    case Qt::Key_Escape:
        cancel();
        return true;
    case Qt::Key_Backspace:
    case Qt::Key_Delete:
        m_live.clear();
        m_points.removeLast();
        updateView();
        return true;
    default:
        return false;
    }
}

void PolygonLassoTool::finish()
{
    QPolygonF pts = m_points;
    pts << m_live;
    m_points.clear();
    m_live.clear();
    m_edges = QImage();
    m_dragging = false;
    if (pts.size() < 3) {
        updateView();
        return;
    }
    QPainterPath path;
    path.addPolygon(pts);
    path.closeSubpath();
    path.setFillRule(Qt::WindingFill);
    applySelection(doc(), shapeMask(doc()->size(), path, m_settings->antiAlias), m_mode, m_settings->feather,
                   m_magnetic ? "Magnetic Lasso" : "Polygonal Lasso");
    updateView();
}

void PolygonLassoTool::cancel()
{
    m_points.clear();
    m_live.clear();
    m_edges = QImage();
    m_dragging = false;
    updateView();
}

void PolygonLassoTool::deactivate()
{
    if (m_points.size() + m_live.size() >= 3)
        finish();
    else
        cancel();
}

void PolygonLassoTool::paintOverlay(QPainter& p)
{
    if (m_points.isEmpty())
        return;
    QPainterPath path;
    path.moveTo(m_view->imageToView(m_points.front()));
    for (int i = 1; i < m_points.size(); ++i)
        path.lineTo(m_view->imageToView(m_points[i]));
    for (const QPointF& q : m_live)
        path.lineTo(m_view->imageToView(q));
    path.lineTo(m_view->imageToView(m_cursor));
    drawAnts(p, path, m_view);
    if (m_magnetic) {
        // Anchor points as small squares.
        p.setPen(QPen(Qt::black, 1));
        p.setBrush(Qt::white);
        for (const QPointF& q : m_points) {
            const QPointF v = m_view->imageToView(q);
            p.drawRect(QRectF(v.x() - 2.5, v.y() - 2.5, 5, 5));
        }
    }
    // A small circle shows when a click would close the shape.
    if (m_points.size() > 2 && QLineF(m_points.front(), m_cursor).length() * m_view->zoom() < 7) {
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(Qt::white, 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(m_view->imageToView(m_points.front()), 5, 5);
    }
}

// ------------------------------------------------------------------ magic wand

void MagicWandTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    const QPoint pt(int(std::floor(e.pos.x())), int(std::floor(e.pos.y())));
    if (!QRect(QPoint(0, 0), d->size()).contains(pt))
        return;
    const SelectionMode mode = ToolUtil::modeFromModifiers(e.modifiers, m_settings->selectionMode);
    const QImage src = SelectOps::samplingImage(d, m_settings->wandSampleAll);
    const QImage mask = SelectOps::floodMask(src, pt, m_settings->wandTolerance, m_settings->wandContiguous,
                                             m_settings->antiAlias);
    applySelection(d, mask, mode, 0, "Magic Wand");
    updateView();
}

// ------------------------------------------------------------------ quick selection

void QuickSelectTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    m_dragging = true;
    m_subtract = e.modifiers & Qt::AltModifier;
    m_source = SelectOps::samplingImage(d, m_settings->wandSampleAll);
    m_edges = SelectOps::edgeMap(m_source);
    m_before = d->selection();
    if (m_settings->selectionMode == SelectionMode::Subtract)
        m_subtract = true;
    m_stroke = QImage(d->size(), QImage::Format_Grayscale8);
    m_stroke.fill(0);
    m_last = e.pos;
    grow(e.pos);
}

void QuickSelectTool::grow(const QPointF& center)
{
    const int w = m_source.width(), h = m_source.height();
    const double r = std::max(1, m_settings->quickSelectSize) / 2.0;
    const QPoint c(int(std::floor(center.x())), int(std::floor(center.y())));
    // Learn the colours under the brush.
    double sum[3] = {0, 0, 0}, sq[3] = {0, 0, 0};
    int n = 0;
    std::vector<QPoint> seeds;
    for (int y = int(c.y() - r); y <= int(c.y() + r); ++y) {
        if (y < 0 || y >= h)
            continue;
        const QRgb* line = reinterpret_cast<const QRgb*>(m_source.constScanLine(y));
        for (int x = int(c.x() - r); x <= int(c.x() + r); ++x) {
            if (x < 0 || x >= w || (x - c.x()) * (x - c.x()) + (y - c.y()) * (y - c.y()) > r * r)
                continue;
            const int v[3] = {qRed(line[x]), qGreen(line[x]), qBlue(line[x])};
            for (int k = 0; k < 3; ++k) {
                sum[k] += v[k];
                sq[k] += double(v[k]) * v[k];
            }
            ++n;
            seeds.push_back(QPoint(x, y));
        }
    }
    if (!n)
        return;
    double mean[3], spread = 0;
    for (int k = 0; k < 3; ++k) {
        mean[k] = sum[k] / n;
        spread += std::sqrt(std::max(0.0, sq[k] / n - mean[k] * mean[k]));
    }
    const double tol = std::clamp(spread * 1.5 + 18.0, 18.0, 90.0);
    // Grow from the brush across similar colours, stopping at strong edges and
    // staying within a window around the brush so it doesn't flood the image.
    const int reach = int(r * 4 + 20);
    const QRect window = QRect(c.x() - reach, c.y() - reach, 2 * reach + 1, 2 * reach + 1) & QRect(0, 0, w, h);
    std::vector<uchar> visited(size_t(window.width()) * window.height(), 0);
    auto vis = [&](int x, int y) -> uchar& {
        return visited[size_t(y - window.top()) * window.width() + (x - window.left())];
    };
    std::vector<QPoint> stack;
    for (const QPoint& s : seeds) {
        vis(s.x(), s.y()) = 1;
        m_stroke.scanLine(s.y())[s.x()] = 255;
        stack.push_back(s);
    }
    while (!stack.empty()) {
        const QPoint q = stack.back();
        stack.pop_back();
        const QPoint nb[4] = {{q.x() - 1, q.y()}, {q.x() + 1, q.y()}, {q.x(), q.y() - 1}, {q.x(), q.y() + 1}};
        for (const QPoint& p : nb) {
            if (!window.contains(p) || vis(p.x(), p.y()))
                continue;
            vis(p.x(), p.y()) = 1;
            const QRgb px = reinterpret_cast<const QRgb*>(m_source.constScanLine(p.y()))[p.x()];
            const double d = std::sqrt((qRed(px) - mean[0]) * (qRed(px) - mean[0])
                                       + (qGreen(px) - mean[1]) * (qGreen(px) - mean[1])
                                       + (qBlue(px) - mean[2]) * (qBlue(px) - mean[2]));
            if (d > tol || m_edges.constScanLine(p.y())[p.x()] > 90)
                continue;
            m_stroke.scanLine(p.y())[p.x()] = 255;
            stack.push_back(p);
        }
    }
    // Show the result live; the history step is recorded when the stroke ends.
    QImage combined = ToolUtil::combineSelection(m_before, m_stroke,
                                                 m_subtract ? SelectionMode::Subtract : SelectionMode::Add);
    doc()->setSelection(combined, "Quick Selection", false);
}

void QuickSelectTool::move(const ToolEvent& e)
{
    const QPointF old = m_hover;
    m_hover = e.pos;
    if (!m_dragging) {
        const double r = m_settings->quickSelectSize / 2.0 * m_view->zoom() + 4;
        for (const QPointF& q : {old, m_hover}) {
            const QPointF v = m_view->imageToView(q);
            m_view->viewport()->update(QRectF(v.x() - r, v.y() - r, 2 * r, 2 * r).toAlignedRect());
        }
        return;
    }
    const double step = std::max(2.0, m_settings->quickSelectSize / 3.0);
    if (QLineF(m_last, e.pos).length() >= step) {
        grow(e.pos);
        m_last = e.pos;
        updateView();
    }
}

void QuickSelectTool::release(const ToolEvent&)
{
    if (!m_dragging)
        return;
    m_dragging = false;
    QImage result = ToolUtil::combineSelection(m_before, SelectOps::smooth(m_stroke, 1),
                                               m_subtract ? SelectionMode::Subtract : SelectionMode::Add);
    m_source = m_edges = m_stroke = m_before = QImage();
    doc()->setSelection(result, "Quick Selection");
    updateView();
}

bool QuickSelectTool::key(QKeyEvent* e)
{
    int& size = m_settings->quickSelectSize;
    if (e->key() == Qt::Key_BracketRight)
        size = std::min(2500, size + (size < 10 ? 1 : size < 50 ? 5 : 10));
    else if (e->key() == Qt::Key_BracketLeft)
        size = std::max(1, size - (size <= 10 ? 1 : size <= 50 ? 5 : 10));
    else
        return false;
    emit m_view->toolSettingsChanged();
    updateView();
    return true;
}

void QuickSelectTool::deactivate()
{
    if (m_dragging)
        release(ToolEvent{});
}

void QuickSelectTool::paintOverlay(QPainter& p)
{
    if (m_hover.x() < -1e8)
        return;
    const QPointF c = m_view->imageToView(m_hover);
    const double r = std::max(2.0, m_settings->quickSelectSize / 2.0 * m_view->zoom());
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(0, 0, 0, 200), 1));
    p.drawEllipse(c, r + 0.5, r + 0.5);
    p.setPen(QPen(QColor(255, 255, 255, 200), 1));
    p.drawEllipse(c, r - 0.5, r - 0.5);
    // + or - in the middle shows add or subtract.
    p.drawLine(c + QPointF(-3, 0), c + QPointF(3, 0));
    if (!m_subtract && !(QGuiApplication::keyboardModifiers() & Qt::AltModifier))
        p.drawLine(c + QPointF(0, -3), c + QPointF(0, 3));
}
