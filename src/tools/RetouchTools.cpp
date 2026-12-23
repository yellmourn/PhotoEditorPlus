#include "tools/RetouchTools.h"
#include "ContentAware.h"
#include "WireRemoval.h"
#include <QKeyEvent>
#include <QApplication>

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "RetouchOps.h"
#include "SelectOps.h"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

// ------------------------------------------------------------------ magic eraser

void MagicEraserTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    Layer* layer = ToolUtil::paintableLayer(m_view, d);
    if (!layer)
        return;
    const QPoint pt(int(std::floor(e.pos.x())), int(std::floor(e.pos.y())));
    if (!QRect(QPoint(0, 0), d->size()).contains(pt))
        return;
    ToolUtil::ensureCoversCanvas(layer, d->size());
    if (layer->isBackground) {
        layer->isBackground = false;
        layer->name = "Layer 0";
    }
    const QImage src = SelectOps::samplingImage(d, m_settings->sampleAllLayers);
    QImage mask = SelectOps::floodMask(src, pt, m_settings->tolerance, m_settings->contiguous, m_settings->antiAlias);
    const float opacity = m_settings->fillOpacity / 100.f;
    QImage img = layer->image.copy();
    for (int y = 0; y < img.height(); ++y) {
        QRgb* px = reinterpret_cast<QRgb*>(img.scanLine(y));
        const int dy = y + layer->offset.y();
        if (dy < 0 || dy >= mask.height())
            continue;
        const uchar* m = mask.constScanLine(dy);
        for (int x = 0; x < img.width(); ++x) {
            const int dx = x + layer->offset.x();
            if (dx < 0 || dx >= mask.width() || !m[dx])
                continue;
            const float k = 1.f - m[dx] / 255.f * opacity * d->selectionAt(dx, dy) / 255.f;
            const QRgb p = px[x];
            px[x] = qRgba(int(qRed(p) * k + 0.5f), int(qGreen(p) * k + 0.5f), int(qBlue(p) * k + 0.5f),
                          int(qAlpha(p) * k + 0.5f));
        }
    }
    layer->image = img;
    d->commit("Magic Eraser");
}

// ------------------------------------------------------------------ red eye

void RedEyeTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    Layer* layer = ToolUtil::paintableLayer(m_view, d);
    if (!layer)
        return;
    ToolUtil::ensureCoversCanvas(layer, d->size());
    QImage img = layer->image.copy();
    const QPoint c = QPoint(int(std::floor(e.pos.x())), int(std::floor(e.pos.y()))) - layer->offset;
    // Look in an area that scales with the image, find the red blob around the click.
    const int r = std::max(12, std::min(d->width(), d->height()) / 25);
    const QRect area = QRect(c.x() - r, c.y() - r, 2 * r + 1, 2 * r + 1) & img.rect();
    auto redness = [](QRgb p) {
        const int a = qAlpha(p);
        if (!a)
            return 0.f;
        const float rr = qRed(p), g = qGreen(p), b = qBlue(p);
        return std::max(0.f, rr - std::max(g, b)) / std::max(1.f, rr);
    };
    const float pupil = 0.15f + (100 - m_settings->redEyePupil) / 100.f * 0.35f;
    const float darken = m_settings->redEyeDarken / 100.f;
    int changed = 0;
    for (int y = area.top(); y <= area.bottom(); ++y) {
        QRgb* px = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = area.left(); x <= area.right(); ++x) {
            const float red = redness(px[x]);
            const double dist = std::hypot(x - c.x(), y - c.y()) / r;
            if (red < pupil || dist > 1.0)
                continue;
            const float w = std::clamp((red - pupil) / 0.15f, 0.f, 1.f) * float(std::clamp((1.0 - dist) * 4, 0.0, 1.0))
                * d->selectionAt(x + layer->offset.x(), y + layer->offset.y()) / 255.f;
            const QRgb p = px[x];
            // Replace red with the average of green and blue, then darken.
            const int gb = (qGreen(p) + qBlue(p)) / 2;
            const int nr = int(gb * (1 - darken * 0.6f)), ng = int(qGreen(p) * (1 - darken * 0.6f)),
                      nb = int(qBlue(p) * (1 - darken * 0.6f));
            px[x] = qRgba(int(qRed(p) + (nr - qRed(p)) * w), int(qGreen(p) + (ng - qGreen(p)) * w),
                          int(qBlue(p) + (nb - qBlue(p)) * w), qAlpha(p));
            ++changed;
        }
    }
    if (!changed) {
        status("No red eye found here. Click on the center of the eye.");
        return;
    }
    layer->image = img;
    d->commit("Red Eye");
}

// ------------------------------------------------------------------ remove wire brush

void WireBrushTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    if (!ToolUtil::paintableLayer(m_view, doc()))
        return;
    m_drawing = true;
    m_points = QPolygonF{e.pos};
    updateView();
}

void WireBrushTool::move(const ToolEvent& e)
{
    m_hover = e.pos;
    if (m_drawing && (m_points.isEmpty() || QLineF(m_points.back(), e.pos).length() >= 1.0))
        m_points << e.pos;
    updateView();
}

void WireBrushTool::release(const ToolEvent& e)
{
    if (!m_drawing)
        return;
    m_drawing = false;
    m_points << e.pos;
    Document* d = doc();
    Layer* layer = ToolUtil::paintableLayer(m_view, d);
    const QPolygonF pts = m_points;
    m_points.clear();
    updateView();
    if (!layer)
        return;
    ToolUtil::ensureCoversCanvas(layer, d->size());
    const double size = std::max(4, m_settings->wireSize);
    // The painted strip, in layer pixels, with room around it for the fill to copy from.
    QPainterPath path;
    path.moveTo(pts.front() - QPointF(layer->offset));
    for (int i = 1; i < pts.size(); ++i)
        path.lineTo(pts[i] - QPointF(layer->offset));
    const int margin = int(size) * 2 + 40;
    const QRect area = path.boundingRect().toAlignedRect().adjusted(-margin, -margin, margin, margin) & layer->image.rect();
    if (area.isEmpty())
        return;
    QImage strip(area.size(), QImage::Format_Grayscale8);
    strip.fill(0);
    {
        QPainter sp(&strip);
        sp.setRenderHint(QPainter::Antialiasing, false);
        sp.setPen(QPen(Qt::white, size, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        sp.translate(-area.topLeft());
        if (pts.size() == 1 || path.length() < 1)
            sp.drawPoint(pts.front() - QPointF(layer->offset));
        else
            sp.drawPath(path);
    }
    std::vector<uchar> region(size_t(area.width()) * size_t(area.height()), 0);
    for (int y = 0; y < area.height(); ++y) {
        const uchar* sl = strip.constScanLine(y);
        for (int x = 0; x < area.width(); ++x) {
            const QPoint dp = QPoint(x, y) + area.topLeft() + layer->offset;
            region[size_t(y) * size_t(area.width()) + size_t(x)] = sl[x] && d->selectionAt(dp.x(), dp.y()) >= 128 ? 1 : 0;
        }
    }
    QImage part = layer->image.copy(area).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    WireRemoval::Options o;
    o.thickness = std::clamp(int(size / 6), 1, 20);
    o.minLength = std::max(6, int(size / 2));
    o.sensitivity = m_settings->wireSensitivity;
    o.color = m_settings->wireColor;
    o.smoothOnly = false;
    o.follow = false;
    o.fill = m_settings->wireFill;
    if (!WireRemoval::remove(part, o, &region)) {
        status("No thin line found under the stroke. Paint along the wire, or raise Sensitivity.");
        return;
    }
    QImage img = layer->image;
    QPainter ip(&img);
    ip.setCompositionMode(QPainter::CompositionMode_Source);
    ip.drawImage(area.topLeft(), part.convertToFormat(img.format()));
    ip.end();
    layer->image = img;
    d->commitRegion("Remove Wire", area.translated(layer->offset));
}

bool WireBrushTool::key(QKeyEvent* e)
{
    if (e->key() != Qt::Key_BracketLeft && e->key() != Qt::Key_BracketRight)
        return false;
    const int step = std::max(1, m_settings->wireSize / 10);
    m_settings->wireSize = std::clamp(m_settings->wireSize + (e->key() == Qt::Key_BracketRight ? step : -step), 4, 500);
    emit m_view->toolSettingsChanged();
    updateView();
    return true;
}

void WireBrushTool::paintOverlay(QPainter& p)
{
    const double r = std::max(4, m_settings->wireSize) / 2.0 * m_view->zoom();
    p.setRenderHint(QPainter::Antialiasing, true);
    if (m_drawing && !m_points.isEmpty()) {
        QPainterPath path;
        path.moveTo(m_view->imageToView(m_points.front()));
        for (int i = 1; i < m_points.size(); ++i)
            path.lineTo(m_view->imageToView(m_points[i]));
        p.setPen(QPen(QColor(255, 60, 60, 110), std::max(1.0, 2 * r), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);
    }
    if (m_hover.x() > -1e8) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(0, 0, 0, 160), 1));
        p.drawEllipse(m_view->imageToView(m_hover), r + 1, r + 1);
        p.setPen(QPen(QColor(255, 255, 255, 200), 1));
        p.drawEllipse(m_view->imageToView(m_hover), r, r);
    }
}

// ------------------------------------------------------------------ patch

void PatchTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    const QPoint pt(int(std::floor(e.pos.x())), int(std::floor(e.pos.y())));
    const bool inside = d->hasSelection() && QRect(QPoint(0, 0), d->size()).contains(pt) && d->selectionAt(pt.x(), pt.y()) >= 128
        && e.modifiers == Qt::NoModifier;
    if (inside) {
        m_mode = Dragging;
        m_start = m_current = e.pos;
        return;
    }
    m_mode = Drawing;
    m_points.clear();
    m_points << e.pos;
    m_selMode = ToolUtil::modeFromModifiers(e.modifiers, SelectionMode::New);
}

void PatchTool::move(const ToolEvent& e)
{
    if (m_mode == Drawing) {
        if (QLineF(m_points.back(), e.pos).length() * m_view->zoom() >= 1.5)
            m_points << e.pos;
        updateView();
    } else if (m_mode == Dragging) {
        m_current = e.pos;
        updateView();
    }
}

void PatchTool::release(const ToolEvent& e)
{
    Document* d = doc();
    if (m_mode == Drawing) {
        m_mode = Idle;
        m_points << e.pos;
        if (m_points.size() < 3) {
            d->deselect();
            updateView();
            return;
        }
        QPainterPath path;
        path.addPolygon(m_points);
        path.closeSubpath();
        QImage m(d->size(), QImage::Format_Grayscale8);
        m.fill(0);
        QPainter p(&m);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillPath(path, Qt::white);
        p.end();
        d->setSelection(ToolUtil::combineSelection(d->selection(), m, m_selMode), "Patch Selection");
        m_points.clear();
        updateView();
        return;
    }
    if (m_mode != Dragging)
        return;
    m_mode = Idle;
    m_current = e.pos;
    const QPoint delta = (m_current - m_start).toPoint();
    if (delta.manhattanLength() < 1) {
        updateView();
        return;
    }
    applyDrag(delta);
}

void PatchTool::applyDrag(const QPoint& delta)
{
    Document* d = doc();
    Layer* layer = ToolUtil::paintableLayer(m_view, d);
    if (!layer)
        return;
    ToolUtil::ensureCoversCanvas(layer, d->size());
    const QImage base = layer->image;
    const QPoint off = layer->offset;
    const QImage& sel = d->selection();
    // Source mode: the selected area gets pixels from where it was dragged to.
    // Destination mode: the dragged-to area gets the selected pixels.
    const bool source = m_settings->patchMode == 0;
    QImage moved(d->size(), QImage::Format_Grayscale8);
    moved.fill(0);
    {
        QPainter p(&moved);
        p.drawImage(delta, sel);
    }
    const QImage& target = source ? sel : moved;
    const QPoint srcOff = source ? delta : -delta; // target pixel + srcOff = where to copy from
    std::vector<float> mask(size_t(base.width()) * base.height(), 0.f);
    QRect bounds;
    for (int y = 0; y < base.height(); ++y)
        for (int x = 0; x < base.width(); ++x) {
            const QPoint dp = QPoint(x, y) + off;
            if (!target.rect().contains(dp))
                continue;
            const uchar v = target.constScanLine(dp.y())[dp.x()];
            if (v) {
                mask[size_t(y) * base.width() + x] = v / 255.f;
                bounds |= QRect(x, y, 1, 1);
            }
        }
    if (bounds.isEmpty())
        return;
    QImage src = base.copy();
    for (int y = bounds.top(); y <= bounds.bottom(); ++y) {
        QRgb* o = reinterpret_cast<QRgb*>(src.scanLine(y));
        for (int x = bounds.left(); x <= bounds.right(); ++x) {
            const QPoint s(x + srcOff.x(), y + srcOff.y());
            if (base.rect().contains(s))
                o[x] = base.pixel(s);
        }
    }
    QImage out = base.copy();
    RetouchOps::heal(out, base, src, mask, bounds);
    layer->image = out;
    d->commit("Patch Tool");
    if (!source)
        d->setSelection(moved, "Patch Selection", false);
    updateView();
}

void PatchTool::paintOverlay(QPainter& p)
{
    if (m_mode == Drawing && m_points.size() > 1) {
        QPainterPath path;
        path.moveTo(m_view->imageToView(m_points.front()));
        for (int i = 1; i < m_points.size(); ++i)
            path.lineTo(m_view->imageToView(m_points[i]));
        p.setPen(QPen(Qt::white, 1));
        p.drawPath(path);
        QPen dash(Qt::black, 1, Qt::CustomDashLine);
        dash.setDashPattern({4, 4});
        p.setPen(dash);
        p.drawPath(path);
    } else if (m_mode == Dragging) {
        // Show the selection's outline box where it would land.
        const QRect b = doc()->selectionBounds();
        const QPointF delta = m_current - m_start;
        const QRectF r(m_view->imageToView(QPointF(b.topLeft()) + delta), m_view->imageToView(QPointF(b.bottomRight() + QPoint(1, 1)) + delta));
        p.setPen(QPen(Qt::white, 1, Qt::DashLine));
        p.setBrush(QColor(255, 255, 255, 30));
        p.drawRect(r);
    }
}

// ------------------------------------------------------------------ content-aware move

void ContentAwareMoveTool::applyDrag(const QPoint& delta)
{
    Document* d = doc();
    Layer* layer = ToolUtil::paintableLayer(m_view, d);
    if (!layer)
        return;
    ToolUtil::ensureCoversCanvas(layer, d->size());
    const QImage base = layer->image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const QPoint off = layer->offset;
    const QImage sel = d->selection();
    const QRect lr(off, base.size());
    const QImage hole = ContentAware::maskForLayer(sel, lr);
    QApplication::setOverrideCursor(Qt::WaitCursor);
    // 1. Where it came from: filled from the surroundings (Move), or left alone (Extend).
    QImage out = base;
    if (m_settings->caMoveMode == 0) {
        ContentAware::FillOptions o;
        o.patch = m_settings->caMoveStructure <= 2 ? 5 : m_settings->caMoveStructure >= 6 ? 11 : 7;
        const QImage filled = ContentAware::fill(base, hole, QImage(), o);
        if (!filled.isNull())
            out = filled;
    }
    // 2. The piece, at its new place, blended in.
    QImage moved(d->size(), QImage::Format_Grayscale8);
    moved.fill(0);
    {
        QPainter p(&moved);
        p.drawImage(delta, sel);
    }
    const QImage target = ContentAware::maskForLayer(moved, lr);
    std::vector<float> mask(size_t(base.width()) * base.height(), 0.f);
    QRect bounds;
    for (int y = 0; y < base.height(); ++y) {
        const uchar* m = target.constScanLine(y);
        for (int x = 0; x < base.width(); ++x)
            if (m[x]) {
                mask[size_t(y) * base.width() + x] = m[x] / 255.f;
                bounds |= QRect(x, y, 1, 1);
            }
    }
    if (!bounds.isEmpty()) {
        QImage src = out.copy();
        for (int y = bounds.top(); y <= bounds.bottom(); ++y) {
            QRgb* o = reinterpret_cast<QRgb*>(src.scanLine(y));
            for (int x = bounds.left(); x <= bounds.right(); ++x) {
                const QPoint s(x - delta.x(), y - delta.y());
                if (base.rect().contains(s))
                    o[x] = reinterpret_cast<const QRgb*>(base.constScanLine(s.y()))[s.x()];
            }
        }
        const QImage under = out.copy();
        if (m_settings->caMoveColor > 0) {
            // Color adaptation: heal (matches brightness/colour to the new surroundings).
            RetouchOps::heal(out, under, src, mask, bounds);
        } else {
            for (int y = bounds.top(); y <= bounds.bottom(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(out.scanLine(y));
                const QRgb* s = reinterpret_cast<const QRgb*>(src.constScanLine(y));
                for (int x = bounds.left(); x <= bounds.right(); ++x) {
                    const float m = mask[size_t(y) * base.width() + x];
                    if (m <= 0)
                        continue;
                    auto mix = [m](int a, int b) { return int(std::lround(a * (1 - m) + b * m)); };
                    o[x] = qRgba(mix(qRed(o[x]), qRed(s[x])), mix(qGreen(o[x]), qGreen(s[x])), mix(qBlue(o[x]), qBlue(s[x])),
                                 mix(qAlpha(o[x]), qAlpha(s[x])));
                }
            }
        }
    }
    QApplication::restoreOverrideCursor();
    layer->image = out;
    d->setSelection(moved, "Content-Aware Move", false);
    d->refresh();
    d->commit("Content-Aware Move");
    updateView();
}

