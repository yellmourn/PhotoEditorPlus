#include "tools/CropTool.h"
#include "ToolSettings.h"
#include "Layer.h"
#include "ContentAware.h"

#include "CanvasView.h"
#include "Document.h"
#include "ImageOps.h"

#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>

#include <cmath>

int CropTool::hitTest(const QPointF& ip) const
{
    if (!m_active)
        return None;
    const QPointF v = m_view->imageToView(ip);
    const QRectF r(m_view->imageToView(m_rect.topLeft()), m_view->imageToView(m_rect.bottomRight()));
    const double tol = 7;
    int h = None;
    const bool inY = v.y() > r.top() - tol && v.y() < r.bottom() + tol;
    const bool inX = v.x() > r.left() - tol && v.x() < r.right() + tol;
    if (inY && std::fabs(v.x() - r.left()) < tol) h |= Left;
    if (inY && std::fabs(v.x() - r.right()) < tol) h |= Right;
    if (inX && std::fabs(v.y() - r.top()) < tol) h |= Top;
    if (inX && std::fabs(v.y() - r.bottom()) < tol) h |= Bottom;
    if (h == None && r.contains(v))
        h = Inside;
    return h;
}

QCursor CropTool::cursor() const
{
    switch (m_hover) {
    case Left: case Right: return Qt::SizeHorCursor;
    case Top: case Bottom: return Qt::SizeVerCursor;
    case Left | Top: case Right | Bottom: return Qt::SizeFDiagCursor;
    case Right | Top: case Left | Bottom: return Qt::SizeBDiagCursor;
    case Inside: return Qt::SizeAllCursor;
    default: return Qt::CrossCursor;
    }
}

void CropTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    m_dragging = true;
    m_start = e.pos;
    m_handle = hitTest(e.pos);
    if (m_handle == None) {
        m_active = true;
        m_rect = QRectF(e.pos, e.pos);
        m_handle = Right | Bottom;
    }
    m_startRect = m_rect;
}

void CropTool::move(const ToolEvent& e)
{
    if (!m_dragging) {
        const int h = hitTest(e.pos);
        if (h != m_hover) {
            m_hover = h;
            m_view->viewport()->setCursor(cursor());
        }
        return;
    }
    const QPointF d = e.pos - m_start;
    QRectF r = m_startRect;
    if (m_handle == Inside) {
        r.translate(d);
    } else {
        if (m_handle & Left) r.setLeft(r.left() + d.x());
        if (m_handle & Right) r.setRight(r.right() + d.x());
        if (m_handle & Top) r.setTop(r.top() + d.y());
        if (m_handle & Bottom) r.setBottom(r.bottom() + d.y());
        // Fixed ratio (or exact size's ratio) from the options bar; Shift keeps the current ratio.
        double ratio = 0;
        if (m_settings->cropRatioMode == 2)
            ratio = double(doc()->width()) / doc()->height();
        else if (m_settings->cropW > 0 && m_settings->cropH > 0)
            ratio = m_settings->cropW / m_settings->cropH;
        else if ((e.modifiers & Qt::ShiftModifier) && m_startRect.height() != 0 && m_startRect.width() != 0)
            ratio = std::fabs(m_startRect.width() / m_startRect.height());
        if (ratio > 0) {
            const bool horiz = (m_handle & (Left | Right)) != 0, vert = (m_handle & (Top | Bottom)) != 0;
            const double sw = r.width() < 0 ? -1 : 1, sh = r.height() < 0 ? -1 : 1;
            double w = std::fabs(r.width()), h = std::fabs(r.height());
            if (horiz && vert) {
                if (w / ratio > h) h = w / ratio; else w = h * ratio;
            } else if (horiz) {
                h = w / ratio;
            } else {
                w = h * ratio;
            }
            if (m_handle & Left) r.setLeft(r.right() - sw * w); else r.setRight(r.left() + sw * w);
            if (m_handle & Top) r.setTop(r.bottom() - sh * h); else r.setBottom(r.top() + sh * h);
        }
    }
    m_rect = r;
    updateView();
}

void CropTool::release(const ToolEvent&)
{
    if (!m_dragging)
        return;
    m_dragging = false;
    m_rect = m_rect.normalized();
    if (m_rect.width() < 1 || m_rect.height() < 1) {
        cancel();
        return;
    }
    status("Press Enter to crop, Esc to cancel. Drag the edges to adjust.");
    updateView();
}

bool CropTool::key(QKeyEvent* e)
{
    if (!m_active)
        return false;
    if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
        commit();
        return true;
    }
    if (e->key() == Qt::Key_Escape) {
        cancel();
        return true;
    }
    return false;
}

void CropTool::commit()
{
    if (!m_active)
        return;
    const QRectF n = m_rect.normalized();
    const QRect r(QPoint(int(std::round(n.left())), int(std::round(n.top()))),
                  QPoint(int(std::round(n.right())) - 1, int(std::round(n.bottom())) - 1));
    m_active = false;
    m_dragging = false;
    if (r.width() < 1 || r.height() < 1) {
        updateView();
        return;
    }
    Document* d = doc();
    const QRect oldCanvas = QRect(QPoint(0, 0), d->size()).translated(-r.topLeft());
    const bool grows = !oldCanvas.contains(QRect(QPoint(0, 0), r.size()));
    ImageOps::crop(d, r, m_settings->cropDeletePixels, m_settings->background);
    if (grows && m_settings->cropContentAware) {
        // Content-Aware crop: fill the new edges of the bottom (or current) layer to match the picture.
        Layer* target = nullptr;
        if (!d->root()->children.empty() && d->root()->children.front()->isBackground)
            target = d->root()->children.front().get();
        else
            target = d->activeLayer();
        if (target && !target->isGroup && !target->image.isNull()) {
            ToolUtil::ensureCoversCanvas(target, d->size());
            QImage hole(target->image.size(), QImage::Format_Grayscale8);
            const QRect keep = oldCanvas.translated(-target->offset);
            for (int y = 0; y < hole.height(); ++y) {
                uchar* h = hole.scanLine(y);
                const QRgb* px = reinterpret_cast<const QRgb*>(target->image.constScanLine(y));
                for (int x = 0; x < hole.width(); ++x)
                    h[x] = (!keep.contains(x, y) || (!target->isBackground && qAlpha(px[x]) == 0)) ? 255 : 0;
            }
            ContentAware::FillOptions o;
            o.wholeLayer = true;
            const QImage filled = ContentAware::fill(target->image, hole, QImage(), o);
            if (!filled.isNull()) {
                target->image = filled;
                d->commit("Content-Aware Crop");
            }
        }
    }
    if (m_settings->cropRatioMode == 1 && m_settings->cropW >= 1 && m_settings->cropH >= 1)
        ImageOps::resizeImage(d, QSize(int(m_settings->cropW), int(m_settings->cropH)), true);
    updateView();
}

void CropTool::cancel()
{
    m_active = false;
    m_dragging = false;
    updateView();
}

void CropTool::paintOverlay(QPainter& p)
{
    if (!m_active)
        return;
    const QRectF n = m_rect.normalized();
    const QRectF r(m_view->imageToView(n.topLeft()), m_view->imageToView(n.bottomRight()));
    // Darken everything outside the crop box.
    QPainterPath outside;
    outside.addRect(QRectF(p.viewport()));
    QPainterPath inside;
    inside.addRect(r);
    p.fillPath(outside.subtracted(inside), QColor(0, 0, 0, 140));
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(QPen(QColor(255, 255, 255, 220), 1));
    p.setBrush(Qt::NoBrush);
    p.drawRect(r);
    // Rule of thirds guides
    p.setPen(QPen(QColor(255, 255, 255, 90), 1));
    for (int i = 1; i < 3; ++i) {
        p.drawLine(QPointF(r.left() + r.width() * i / 3, r.top()), QPointF(r.left() + r.width() * i / 3, r.bottom()));
        p.drawLine(QPointF(r.left(), r.top() + r.height() * i / 3), QPointF(r.right(), r.top() + r.height() * i / 3));
    }
    // Handles
    p.setPen(QPen(Qt::black, 1));
    p.setBrush(Qt::white);
    const double hs = 6;
    for (double x : {r.left(), r.center().x(), r.right()})
        for (double y : {r.top(), r.center().y(), r.bottom()})
            if (!(x == r.center().x() && y == r.center().y()))
                p.drawRect(QRectF(x - hs / 2, y - hs / 2, hs, hs));
    emit m_view->statusMessage(QString("Crop: %1 x %2 px. Press Enter to crop, Esc to cancel.")
                                   .arg(qRound(n.width())).arg(qRound(n.height())));
}

void CropTool::applyRatio()
{
    if (!m_active)
        return;
    double ratio = 0;
    if (m_settings->cropRatioMode == 2)
        ratio = double(doc()->width()) / doc()->height();
    else if (m_settings->cropRatioMode == 0 && m_settings->cropW > 0 && m_settings->cropH > 0)
        ratio = m_settings->cropW / m_settings->cropH;
    if (ratio <= 0)
        return;
    QRectF r = m_rect.normalized();
    const QPointF c = r.center();
    double w = r.width(), h = r.height();
    if (w / ratio > h)
        w = h * ratio;
    else
        h = w / ratio;
    m_rect = QRectF(c.x() - w / 2, c.y() - h / 2, w, h);
    updateView();
}
