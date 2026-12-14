#include "tools/BrushTool.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"

#include <QKeyEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>

QCursor BrushTool::cursor() const
{
    return Qt::CrossCursor;
}

void BrushTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    Layer* layer = ToolUtil::paintableLayer(m_view, d);
    if (!layer)
        return;
    ToolUtil::ensureCoversCanvas(layer, d->size());
    m_layer = layer;
    m_base = layer->image;              // shares pixels; the layer copy below is the one we paint
    layer->image = m_base.copy();
    m_mask.assign(size_t(m_base.width()) * m_base.height(), 0.f);
    m_painting = true;
    m_carry = 0;
    m_dirty = QRect();
    m_strokeBounds = QRect();
    m_color = (m_eraser && layer->isBackground) ? m_settings->background : m_settings->foreground;

    // Shift+click draws a straight line from the end of the previous stroke.
    if ((e.modifiers & Qt::ShiftModifier) && m_lastStrokeEnd.x() > -1e8) {
        m_last = m_lastStrokeEnd;
        m_lastPressure = e.pressure;
        dab(m_last, e.pressure);
        dabsTo(e.pos, e.pressure);
    } else {
        m_last = e.pos;
        m_lastPressure = e.pressure;
        dab(e.pos, e.pressure);
    }
    composite(m_dirty);
}

void BrushTool::move(const ToolEvent& e)
{
    const QPointF oldHover = m_hover;
    m_hover = e.pos;
    if (!m_painting) {
        // Only the cursor outline moves. Small brushes draw a crosshair that
        // reaches 5 px out, so always repaint at least that far.
        const double r = std::max(params().size / 2.0 * m_view->zoom(), 6.0) + 4;
        const QPointF a = m_view->imageToView(oldHover), b = m_view->imageToView(m_hover);
        m_view->viewport()->update(QRectF(a.x() - r, a.y() - r, 2 * r, 2 * r).toAlignedRect());
        m_view->viewport()->update(QRectF(b.x() - r, b.y() - r, 2 * r, 2 * r).toAlignedRect());
        return;
    }
    dabsTo(e.pos, e.pressure);
    composite(m_dirty);
}

void BrushTool::release(const ToolEvent& e)
{
    if (!m_painting)
        return;
    dabsTo(e.pos, e.pressure);
    composite(m_dirty);
    m_lastStrokeEnd = e.pos;
    endStroke();
}

void BrushTool::endStroke()
{
    if (!m_painting)
        return;
    m_painting = false;
    m_mask.clear();
    m_mask.shrink_to_fit();
    m_base = QImage();
    m_layer = nullptr;
    if (!m_strokeBounds.isEmpty())
        doc()->commit(m_eraser ? "Eraser" : "Brush Tool");
}

void BrushTool::deactivate()
{
    endStroke();
}

void BrushTool::dabsTo(const QPointF& p, qreal pressure)
{
    const QLineF line(m_last, p);
    const double len = line.length();
    const double spacing = std::max(1.0, params().size * 0.15 * std::max<qreal>(0.2, pressure));
    double t = spacing - m_carry;
    while (t <= len) {
        const double f = t / len;
        dab(line.pointAt(f), m_lastPressure + (pressure - m_lastPressure) * f);
        t += spacing;
    }
    m_carry = len - (t - spacing);
    m_last = p;
    m_lastPressure = pressure;
}

void BrushTool::dab(const QPointF& center, qreal pressure)
{
    const BrushParams& bp = params();
    const double sizeScale = m_settings->pressureSize ? std::max<qreal>(0.05, pressure) : 1.0;
    const double radius = std::max(0.5, bp.size / 2.0 * sizeScale);
    const double hard = bp.hardness / 100.0;
    const double inner = radius * hard;
    const double flow = bp.flow / 100.0 * (m_settings->pressureOpacity ? pressure : 1.0);

    // Brush centre in layer coordinates.
    const QPointF c = center - QPointF(m_layer->offset);
    const int x0 = std::max(0, int(std::floor(c.x() - radius - 1)));
    const int y0 = std::max(0, int(std::floor(c.y() - radius - 1)));
    const int x1 = std::min(m_base.width() - 1, int(std::ceil(c.x() + radius + 1)));
    const int y1 = std::min(m_base.height() - 1, int(std::ceil(c.y() + radius + 1)));
    if (x0 > x1 || y0 > y1)
        return;
    const int w = m_base.width();
    for (int y = y0; y <= y1; ++y) {
        float* m = &m_mask[size_t(y) * w];
        const double dy = y + 0.5 - c.y();
        for (int x = x0; x <= x1; ++x) {
            const double dx = x + 0.5 - c.x();
            const double dist = std::sqrt(dx * dx + dy * dy);
            double a;
            if (dist <= inner) {
                a = 1.0;
            } else if (dist >= radius + 0.5) {
                continue;
            } else if (hard >= 0.999) {
                a = std::clamp(radius + 0.5 - dist, 0.0, 1.0); // anti-aliased hard edge
            } else {
                const double t = (dist - inner) / (radius - inner + 1e-6);
                a = 1.0 - t * t * (3 - 2 * t); // smooth falloff
                if (dist > radius)
                    a *= std::clamp(radius + 0.5 - dist, 0.0, 1.0);
            }
            const float add = float(a * flow);
            m[x] = m[x] + add * (1.f - m[x]);
        }
    }
    m_dirty |= QRect(QPoint(x0, y0), QPoint(x1, y1));
}

void BrushTool::composite(const QRect& layerRect)
{
    if (layerRect.isEmpty())
        return;
    Document* d = doc();
    const float opacity = params().opacity / 100.f;
    const int w = m_base.width();
    const QPoint off = m_layer->offset;
    const bool hasSel = d->hasSelection();
    const QImage& sel = d->selection();
    const int cr = m_color.red(), cg = m_color.green(), cb = m_color.blue();
    const bool erase = m_eraser && !m_layer->isBackground;

    for (int y = layerRect.top(); y <= layerRect.bottom(); ++y) {
        const QRgb* b = reinterpret_cast<const QRgb*>(m_base.constScanLine(y));
        QRgb* o = reinterpret_cast<QRgb*>(m_layer->image.scanLine(y));
        const float* m = &m_mask[size_t(y) * w];
        const int dy = y + off.y();
        const uchar* s = (hasSel && dy >= 0 && dy < sel.height()) ? sel.constScanLine(dy) : nullptr;
        for (int x = layerRect.left(); x <= layerRect.right(); ++x) {
            float a = m[x] * opacity;
            if (hasSel) {
                const int dx = x + off.x();
                a *= (s && dx >= 0 && dx < sel.width()) ? s[dx] / 255.f : 0.f;
            }
            const QRgb p = b[x];
            if (a <= 0.f) {
                o[x] = p;
                continue;
            }
            if (erase) {
                const float k = 1.f - a;
                o[x] = qRgba(int(qRed(p) * k + 0.5f), int(qGreen(p) * k + 0.5f), int(qBlue(p) * k + 0.5f),
                             int(qAlpha(p) * k + 0.5f));
            } else {
                // Premultiplied source-over.
                const float k = 1.f - a;
                o[x] = qRgba(int(cr * a + qRed(p) * k + 0.5f), int(cg * a + qGreen(p) * k + 0.5f),
                             int(cb * a + qBlue(p) * k + 0.5f), int(255 * a + qAlpha(p) * k + 0.5f));
            }
        }
    }
    const QRect docRect = layerRect.translated(off);
    m_strokeBounds |= docRect;
    m_dirty = QRect();
    d->refresh(docRect);
}

bool BrushTool::key(QKeyEvent* e)
{
    BrushParams& bp = params();
    auto step = [](int size) { return size < 10 ? 1 : size < 50 ? 5 : size < 100 ? 10 : size < 300 ? 25 : 50; };
    if (e->key() == Qt::Key_BracketRight) {
        if (e->modifiers() & Qt::ShiftModifier)
            bp.hardness = std::min(100, bp.hardness + 25);
        else
            bp.size = std::min(5000, bp.size + step(bp.size));
    } else if (e->key() == Qt::Key_BracketLeft) {
        if (e->modifiers() & Qt::ShiftModifier)
            bp.hardness = std::max(0, bp.hardness - 25);
        else
            bp.size = std::max(1, bp.size - step(bp.size - 1));
    } else {
        return false;
    }
    emit m_view->toolSettingsChanged();
    updateView();
    return true;
}

void BrushTool::paintOverlay(QPainter& p)
{
    if (m_hover.x() < -1e8)
        return;
    const QPointF c = m_view->imageToView(m_hover);
    const double r = params().size / 2.0 * m_view->zoom();
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setBrush(Qt::NoBrush);
    if (r < 3) {
        // Tiny brushes: show a small crosshair instead.
        p.setPen(QPen(Qt::black, 1));
        p.drawLine(c + QPointF(-5, 0), c + QPointF(5, 0));
        p.drawLine(c + QPointF(0, -5), c + QPointF(0, 5));
        return;
    }
    p.setPen(QPen(QColor(0, 0, 0, 200), 1));
    p.drawEllipse(c, r + 0.5, r + 0.5);
    p.setPen(QPen(QColor(255, 255, 255, 200), 1));
    p.drawEllipse(c, r - 0.5, r - 0.5);
}
