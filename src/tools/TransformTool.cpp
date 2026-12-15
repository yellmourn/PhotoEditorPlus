#include "tools/TransformTool.h"
#include "tools/TextTool.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "SmartObject.h"
#include "VectorPath.h"

#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace {
constexpr double kHandle = 4.5;   // half size of a handle square, view pixels

QRect opaqueBounds(const QImage& img)
{
    int top = -1, bottom = -1, left = img.width(), right = -1;
    for (int y = 0; y < img.height(); ++y) {
        const QRgb* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        int l = -1, r = -1;
        for (int x = 0; x < img.width(); ++x)
            if (qAlpha(line[x])) {
                l = x;
                break;
            }
        if (l < 0)
            continue;
        for (int x = img.width() - 1; x >= l; --x)
            if (qAlpha(line[x])) {
                r = x;
                break;
            }
        if (top < 0)
            top = y;
        bottom = y;
        left = std::min(left, l);
        right = std::max(right, r);
    }
    if (top < 0)
        return {};
    return QRect(QPoint(left, top), QPoint(right, bottom));
}

QPointF unit(const QPointF& v)
{
    const double len = std::hypot(v.x(), v.y());
    return len > 1e-9 ? v / len : QPointF(1, 0);
}

double dot(const QPointF& a, const QPointF& b) { return a.x() * b.x() + a.y() * b.y(); }

QPointF rotateAround(const QPointF& p, const QPointF& c, double rad)
{
    const double cs = std::cos(rad), sn = std::sin(rad);
    const QPointF d = p - c;
    return c + QPointF(d.x() * cs - d.y() * sn, d.x() * sn + d.y() * cs);
}

QCursor rotateCursor()
{
    static QCursor cur = [] {
        QPixmap pm(24, 24);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        for (int pass = 0; pass < 2; ++pass) {
            p.setPen(QPen(pass ? Qt::black : Qt::white, pass ? 1.4 : 3.4, Qt::SolidLine, Qt::RoundCap));
            p.drawArc(QRectF(5, 5, 14, 14), 30 * 16, 210 * 16);
            p.drawLine(QPointF(16.5, 6), QPointF(19.5, 4));
            p.drawLine(QPointF(16.5, 6), QPointF(18.5, 9.5));
        }
        return QCursor(pm, 12, 12);
    }();
    return cur;
}
} // namespace

bool TransformTool::begin(Mode mode, bool selectionOnly)
{
    if (m_active)
        return true;
    Document* d = doc();
    m_mode = mode;
    m_selectionOnly = selectionOnly;
    m_layer = nullptr;
    m_base = QImage();
    m_selectionBefore = d->hasSelection() ? d->selection() : QImage();

    if (selectionOnly) {
        if (!d->hasSelection()) {
            status("Make a selection first, then use Transform Selection.");
            return false;
        }
        const QRect b = d->selectionBounds();
        if (b.isEmpty())
            return false;
        // The selection as a white image whose alpha is the selection amount.
        QImage src(b.size(), QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < b.height(); ++y) {
            const uchar* s = m_selectionBefore.constScanLine(y + b.top()) + b.left();
            QRgb* o = reinterpret_cast<QRgb*>(src.scanLine(y));
            for (int x = 0; x < b.width(); ++x)
                o[x] = qRgba(s[x], s[x], s[x], s[x]);
        }
        m_src = src;
        m_srcRect = b;
    } else {
        Layer* l = d->activeLayer();
        if (!l) {
            status("Select a layer to transform.");
            return false;
        }
        if (l->isGroup) {
            status("Free Transform works on one layer at a time for now. Select a layer inside the group.");
            return false;
        }
        m_layer = l;
        m_layerBefore = l->image;
        m_layerOffsetBefore = l->offset;
        m_wasBackground = l->isBackground;
        m_nameBefore = l->name;
        const QRect layerRect(l->offset, l->image.size());

        if (l->smart && !l->smart->source.isNull()) {
            // Smart objects transform their original contents, so nothing is lost.
            m_selectionBefore = QImage();
            m_src = l->smart->source;
            m_srcRect = QRectF(QPointF(0, 0), QSizeF(m_src.size()));
            m_quad = l->smart->currentQuad(*l);
            m_quadInitial = m_quad;
            m_ref = (m_quad[0] + m_quad[1] + m_quad[2] + m_quad[3]) / 4.0;
            m_lastDirty = QRect(l->offset, l->image.size());
            m_active = true;
            m_drag = None;
            updateView();
            emit m_view->transformChanged();
            status("Transforming a smart object: its original pixels are kept, so you can scale it back up later. "
                   "Enter applies, Esc cancels.");
            return true;
        }

        if (d->hasSelection()) {
            // Lift the selected pixels, leaving the rest of the layer behind.
            const QRect b = d->selectionBounds().intersected(layerRect);
            if (b.isEmpty()) {
                status("The selection doesn't cover any pixels on this layer.");
                m_layer = nullptr;
                return false;
            }
            m_base = l->image.copy();
            QImage src(b.size(), QImage::Format_ARGB32_Premultiplied);
            src.fill(Qt::transparent);
            const QColor bg = m_settings->background;
            for (int y = b.top(); y <= b.bottom(); ++y) {
                const uchar* s = m_selectionBefore.constScanLine(y);
                QRgb* base = reinterpret_cast<QRgb*>(m_base.scanLine(y - l->offset.y()));
                QRgb* o = reinterpret_cast<QRgb*>(src.scanLine(y - b.top()));
                for (int x = b.left(); x <= b.right(); ++x) {
                    const int a = s[x];
                    if (!a)
                        continue;
                    QRgb& p = base[x - l->offset.x()];
                    o[x - b.left()] = qRgba(qRed(p) * a / 255, qGreen(p) * a / 255, qBlue(p) * a / 255, qAlpha(p) * a / 255);
                    const int ia = 255 - a;
                    if (l->isBackground)
                        p = qRgba((qRed(p) * ia + bg.red() * a) / 255, (qGreen(p) * ia + bg.green() * a) / 255,
                                  (qBlue(p) * ia + bg.blue() * a) / 255, 255);
                    else
                        p = qRgba(qRed(p) * ia / 255, qGreen(p) * ia / 255, qBlue(p) * ia / 255, qAlpha(p) * ia / 255);
                }
            }
            m_src = src;
            m_srcRect = b;
        } else {
            const QRect ob = opaqueBounds(l->image);
            if (ob.isEmpty()) {
                status("This layer is empty, so there is nothing to transform.");
                m_layer = nullptr;
                return false;
            }
            m_src = l->image.copy(ob);
            m_srcRect = ob.translated(l->offset);
            m_base = QImage();
            if (l->isBackground) {
                // Like the familiar editor, a transformed Background becomes a normal layer.
                l->isBackground = false;
                l->name = "Layer 0";
            }
        }
    }

    m_quad = QPolygonF({m_srcRect.topLeft(), m_srcRect.topRight(), m_srcRect.bottomRight(), m_srcRect.bottomLeft()});
    m_quadInitial = m_quad;
    m_ref = m_srcRect.center();
    m_lastDirty = m_layer ? QRect(m_layer->offset, m_layer->image.size()) : QRect();
    m_active = true;
    m_drag = None;
    updateView();
    emit m_view->transformChanged();
    status("Drag the handles to transform. Enter applies, Esc cancels. Ctrl+drag a corner to distort, Ctrl+Shift+drag a corner to skew just that point.");
    return true;
}

QPointF TransformTool::center() const
{
    return (m_quad[0] + m_quad[1] + m_quad[2] + m_quad[3]) / 4.0;
}

QTransform TransformTool::localFrame(const QPolygonF& q) const
{
    const QPointF u = unit(q[1] - q[0]);
    const QPointF v = unit(q[3] - q[0]);
    return QTransform(u.x(), u.y(), v.x(), v.y(), q[0].x(), q[0].y());
}

void TransformTool::render(bool smooth)
{
    if (!m_layer)
        return;
    Document* d = doc();
    const QRect baseRect = m_base.isNull() ? QRect() : QRect(m_layerOffsetBefore, m_base.size());
    QRect out = m_quad.boundingRect().toAlignedRect().adjusted(-1, -1, 1, 1);
    // Keep memory sane if a corner is dragged far away.
    const QRect limit = QRect(QPoint(0, 0), d->size()).adjusted(-d->width() * 2, -d->height() * 2, d->width() * 2, d->height() * 2);
    out = out.intersected(limit);
    if (!baseRect.isEmpty())
        out |= baseRect;
    if (out.isEmpty())
        return;
    QImage img(out.size(), QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    QPainter p(&img);
    if (!m_base.isNull())
        p.drawImage(baseRect.topLeft() - out.topLeft(), m_base);
    QTransform t;
    const QPolygonF srcPoly({QPointF(0, 0), QPointF(m_src.width(), 0), QPointF(m_src.width(), m_src.height()),
                             QPointF(0, m_src.height())});
    QPolygonF dst = m_quad.translated(-out.topLeft());
    if (QTransform::quadToQuad(srcPoly, dst, t)) {
        p.setRenderHint(QPainter::SmoothPixmapTransform, smooth);
        p.setRenderHint(QPainter::Antialiasing, smooth);
        p.setTransform(t);
        p.drawImage(QPointF(0, 0), m_src);
    }
    p.end();
    m_layer->image = img;
    m_layer->offset = out.topLeft();
    d->refresh(m_lastDirty.united(out).intersected(QRect(QPoint(0, 0), d->size())));
    m_lastDirty = out;
}

void TransformTool::commit()
{
    if (!m_active)
        return;
    Document* d = doc();
    const bool changed = m_quad != m_quadInitial;
    if (!changed) {
        cancel();
        return;
    }
    QImage newSelection;
    if (!m_selectionBefore.isNull()) {
        // The selection follows the transformed pixels.
        QImage alpha(d->size(), QImage::Format_ARGB32_Premultiplied);
        alpha.fill(Qt::transparent);
        QPainter p(&alpha);
        QImage maskSrc(m_srcRect.size().toSize(), QImage::Format_ARGB32_Premultiplied);
        const QRect sr = m_srcRect.toRect();
        for (int y = 0; y < sr.height(); ++y) {
            const uchar* s = m_selectionBefore.constScanLine(y + sr.top()) + sr.left();
            QRgb* o = reinterpret_cast<QRgb*>(maskSrc.scanLine(y));
            for (int x = 0; x < sr.width(); ++x)
                o[x] = qRgba(s[x], s[x], s[x], s[x]);
        }
        QTransform t;
        const QPolygonF srcPoly({QPointF(0, 0), QPointF(sr.width(), 0), QPointF(sr.width(), sr.height()), QPointF(0, sr.height())});
        if (QTransform::quadToQuad(srcPoly, m_quad, t)) {
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.setRenderHint(QPainter::Antialiasing);
            p.setTransform(t);
            p.drawImage(QPointF(0, 0), maskSrc);
        }
        p.end();
        newSelection = QImage(d->size(), QImage::Format_Grayscale8);
        for (int y = 0; y < d->height(); ++y) {
            const QRgb* a = reinterpret_cast<const QRgb*>(alpha.constScanLine(y));
            uchar* o = newSelection.scanLine(y);
            for (int x = 0; x < d->width(); ++x)
                o[x] = uchar(qAlpha(a[x]));
        }
    }
    if (m_selectionOnly) {
        m_active = false;
        d->setSelection(newSelection, "Transform Selection");
    } else if (m_layer && m_layer->smart) {
        m_active = false;
        auto data = std::make_shared<SmartObjectData>(*m_layer->smart);
        data->quad = m_quad;
        SmartObjects::apply(m_layer, data, d->size());
        d->refresh(m_lastDirty.united(m_layer->bounds()).intersected(QRect(QPoint(0, 0), d->size())));
        d->commit("Free Transform");
    } else {
        render(true);
        if (!newSelection.isNull())
            d->setSelection(newSelection, "Free Transform", false);
        m_active = false;
        if (m_layer && m_layer->text) {
            // Type stays editable when it is scaled, rotated or skewed; distortions rasterize it.
            QTransform t;
            const QRectF sr = m_srcRect;
            const QPolygonF srcPoly({QPointF(0, 0), QPointF(sr.width(), 0), QPointF(sr.width(), sr.height()), QPointF(0, sr.height())});
            const bool ok = QTransform::quadToQuad(srcPoly, m_quad, t) && t.isAffine() && m_selectionBefore.isNull();
            if (ok) {
                const QTransform docT = QTransform::fromTranslate(-sr.left(), -sr.top()) * t;
                TextData data = *m_layer->text;
                if (m_layerOffsetBefore != data.rasterOffset) {
                    const QPoint delta = m_layerOffsetBefore - data.rasterOffset;
                    data.transform = data.transform * QTransform::fromTranslate(delta.x(), delta.y());
                }
                data.transform = data.transform * docT;
                TextTool::renderInto(d, m_layer, data);
                m_layer->text = std::make_shared<TextData>(data);
            } else {
                m_layer->text.reset();
            }
        }
        if (m_layer && m_layer->shape) {
            // Shapes stay vectors: transform the path and draw it again.
            QTransform t;
            const QRectF sr = m_srcRect;
            const QPolygonF srcPoly({QPointF(0, 0), QPointF(sr.width(), 0), QPointF(sr.width(), sr.height()), QPointF(0, sr.height())});
            if (m_selectionBefore.isNull() && QTransform::quadToQuad(srcPoly, m_quad, t)) {
                ShapeData sd = *m_layer->shape;
                // The path as it was when the transform started (the Move tool may have shifted it).
                const QPoint delta = m_layerOffsetBefore - sd.rasterOffset;
                sd.path.translate(delta);
                sd.path.transform(QTransform::fromTranslate(-sr.left(), -sr.top()) * t);
                sd.kind = 0;
                Shapes::render(m_layer, sd, d->size());
                d->refresh();
            } else {
                m_layer->shape.reset();
            }
        }
        if (m_layer && m_layer->vmask && !m_layer->vmask->path.isEmpty() && m_selectionBefore.isNull()) {
            // The vector mask follows the layer.
            QTransform t;
            const QRectF sr = m_srcRect;
            const QPolygonF srcPoly({QPointF(0, 0), QPointF(sr.width(), 0), QPointF(sr.width(), sr.height()), QPointF(0, sr.height())});
            if (QTransform::quadToQuad(srcPoly, m_quad, t)) {
                VectorPath vp = m_layer->vmask->path;
                vp.transform(QTransform::fromTranslate(-sr.left(), -sr.top()) * t);
                m_layer->vmask = VectorMask::make(vp, m_layer->vmask->invert, m_layer->vmask->enabled);
                d->refresh();
            }
        }
        d->commit("Free Transform");
    }
    finish();
}

void TransformTool::cancel()
{
    if (!m_active)
        return;
    m_active = false;
    if (m_layer) {
        m_layer->image = m_layerBefore;
        m_layer->offset = m_layerOffsetBefore;
        m_layer->isBackground = m_wasBackground;
        m_layer->name = m_nameBefore;
        doc()->refresh(m_lastDirty.united(QRect(m_layerOffsetBefore, m_layerBefore.size())));
    }
    finish();
}

void TransformTool::finish()
{
    m_layer = nullptr;
    m_base = m_src = m_layerBefore = m_selectionBefore = QImage();
    m_drag = None;
    updateView();
    emit m_view->transformFinished();
}

void TransformTool::deactivate()
{
    commit();
}

void TransformTool::rotateBy(double degrees)
{
    if (!m_active)
        return;
    const QPointF c = center();
    for (QPointF& p : m_quad)
        p = rotateAround(p, c, qDegreesToRadians(degrees));
    m_ref = rotateAround(m_ref, c, qDegreesToRadians(degrees));
    render(false);
    updateView();
    emit m_view->transformChanged();
}

void TransformTool::flip(bool horizontal)
{
    if (!m_active)
        return;
    // Mirror across the quad's own axis through its centre.
    if (horizontal)
        m_quad = QPolygonF({m_quad[1], m_quad[0], m_quad[3], m_quad[2]});
    else
        m_quad = QPolygonF({m_quad[3], m_quad[2], m_quad[1], m_quad[0]});
    render(false);
    updateView();
    emit m_view->transformChanged();
}

TransformTool::Values TransformTool::values() const
{
    Values v{};
    if (!m_active || m_srcRect.isEmpty())
        return v;
    v.x = m_ref.x();
    v.y = m_ref.y();
    v.w = std::hypot(m_quad[1].x() - m_quad[0].x(), m_quad[1].y() - m_quad[0].y()) / m_srcRect.width() * 100.0;
    v.h = std::hypot(m_quad[3].x() - m_quad[0].x(), m_quad[3].y() - m_quad[0].y()) / m_srcRect.height() * 100.0;
    v.angle = qRadiansToDegrees(std::atan2(m_quad[1].y() - m_quad[0].y(), m_quad[1].x() - m_quad[0].x()));
    return v;
}

void TransformTool::setValues(const Values& v)
{
    if (!m_active)
        return;
    // Rebuild a plain (undistorted) quad from the numbers, around the reference point.
    const double w = m_srcRect.width() * v.w / 100.0, h = m_srcRect.height() * v.h / 100.0;
    const QPointF c(v.x, v.y);
    const double a = qDegreesToRadians(v.angle);
    QPolygonF q({QPointF(-w / 2, -h / 2), QPointF(w / 2, -h / 2), QPointF(w / 2, h / 2), QPointF(-w / 2, h / 2)});
    for (QPointF& p : q)
        p = rotateAround(p, QPointF(0, 0), a) + c;
    m_quad = q;
    m_ref = c;
    render(false);
    updateView();
}

int TransformTool::hitHandle(const QPointF& vp) const
{
    const QPointF pts[8] = {m_quad[0], (m_quad[0] + m_quad[1]) / 2, m_quad[1], (m_quad[1] + m_quad[2]) / 2,
                            m_quad[2], (m_quad[2] + m_quad[3]) / 2, m_quad[3], (m_quad[3] + m_quad[0]) / 2};
    for (int i = 0; i < 8; ++i) {
        const QPointF v = m_view->imageToView(pts[i]);
        if (std::abs(v.x() - vp.x()) <= kHandle + 3 && std::abs(v.y() - vp.y()) <= kHandle + 3)
            return i;
    }
    return -1;
}

void TransformTool::press(const ToolEvent& e)
{
    if (!m_active || e.button != Qt::LeftButton)
        return;
    const QPointF vp = m_view->imageToView(e.pos);
    m_pressPos = e.pos;
    m_quadStart = m_quad;
    m_refStart = m_ref;
    m_handle = hitHandle(vp);
    const QPointF refView = m_view->imageToView(m_ref);
    if (std::hypot(vp.x() - refView.x(), vp.y() - refView.y()) <= 7 && (e.modifiers & Qt::AltModifier) == 0 && m_handle < 0)
        m_drag = Reference;
    else if (m_handle >= 0)
        m_drag = Handle;
    else if (m_quad.containsPoint(e.pos, Qt::OddEvenFill)) {
        m_drag = Inside;
        m_guides.collect(doc(), m_selectionOnly ? nullptr : m_layer);
    } else
        m_drag = (m_mode == Mode::Free || m_mode == Mode::Rotate) ? Rotate : None;
}

void TransformTool::move(const ToolEvent& e)
{
    if (!m_active)
        return;
    if (m_drag == None) {
        // Hover feedback.
        const QPointF vp = m_view->imageToView(e.pos);
        const int h = hitHandle(vp);
        QCursor c = Qt::ArrowCursor;
        if (h >= 0) {
            const QPointF pts[8] = {m_quad[0], (m_quad[0] + m_quad[1]) / 2, m_quad[1], (m_quad[1] + m_quad[2]) / 2,
                                    m_quad[2], (m_quad[2] + m_quad[3]) / 2, m_quad[3], (m_quad[3] + m_quad[0]) / 2};
            const QPointF dir = pts[h] - center();
            double ang = std::fmod(qRadiansToDegrees(std::atan2(dir.y(), dir.x())) + 360.0, 180.0);
            if (e.modifiers & Qt::ControlModifier)
                c = Qt::PointingHandCursor;
            else if (ang < 22.5 || ang >= 157.5)
                c = Qt::SizeHorCursor;
            else if (ang < 67.5)
                c = Qt::SizeFDiagCursor;
            else if (ang < 112.5)
                c = Qt::SizeVerCursor;
            else
                c = Qt::SizeBDiagCursor;
        } else if (m_quad.containsPoint(e.pos, Qt::OddEvenFill)) {
            c = Qt::SizeAllCursor;
        } else if (m_mode == Mode::Free || m_mode == Mode::Rotate) {
            c = rotateCursor();
        }
        m_view->viewport()->setCursor(c);
        return;
    }

    const QPointF delta = e.pos - m_pressPos;
    const bool ctrl = e.modifiers & Qt::ControlModifier;
    const bool shift = e.modifiers & Qt::ShiftModifier;
    const bool alt = e.modifiers & Qt::AltModifier;
    switch (m_drag) {
    case Inside: {
        QPointF d = delta;
        if (shift)
            std::abs(d.x()) > std::abs(d.y()) ? d.setY(0) : d.setX(0);
        m_guides.setInvertSnap(ctrl);
        d += m_guides.snapRect(m_quadStart.boundingRect().translated(d), 6 / m_view->zoom());
        if (shift && std::abs(delta.x()) > std::abs(delta.y()))
            d.setY(0);
        else if (shift)
            d.setX(0);
        m_quad = m_quadStart.translated(d);
        m_ref = m_refStart + d;
        break;
    }
    case Reference:
        m_ref = e.pos;
        break;
    case Rotate: {
        double a = std::atan2(e.pos.y() - m_refStart.y(), e.pos.x() - m_refStart.x()) -
                   std::atan2(m_pressPos.y() - m_refStart.y(), m_pressPos.x() - m_refStart.x());
        if (shift)
            a = qDegreesToRadians(std::round(qRadiansToDegrees(a) / 15.0) * 15.0);
        m_quad = m_quadStart;
        for (QPointF& p : m_quad)
            p = rotateAround(p, m_refStart, a);
        m_ref = m_refStart;
        break;
    }
    case Handle: {
        const bool corner = m_handle % 2 == 0;
        const int ci = m_handle / 2; // corner index for corners; for edges, the first corner of the edge
        const bool distort = corner && (m_mode == Mode::Distort || (ctrl && !shift && !alt));
        const bool perspective = corner && (m_mode == Mode::Perspective || (ctrl && alt && shift));
        const bool cornerSkew = corner && !perspective && !distort &&
                                (m_mode == Mode::Skew || (ctrl && shift && !alt));
        const bool skew = !corner && (m_mode == Mode::Skew || m_mode == Mode::Distort || m_mode == Mode::Perspective ||
                                      (ctrl && !alt));
        m_quad = m_quadStart;
        if (perspective) {
            // Move this corner along one edge and its partner the opposite way.
            const QPointF u = unit(m_quadStart[1] - m_quadStart[0]);
            const QPointF v = unit(m_quadStart[3] - m_quadStart[0]);
            const double du = dot(delta, u), dv = dot(delta, v);
            static const int partnerH[4] = {1, 0, 3, 2}; // same row
            static const int partnerV[4] = {3, 2, 1, 0}; // same column
            if (std::abs(du) >= std::abs(dv)) {
                m_quad[ci] = m_quadStart[ci] + u * du;
                m_quad[partnerH[ci]] = m_quadStart[partnerH[ci]] - u * du;
            } else {
                m_quad[ci] = m_quadStart[ci] + v * dv;
                m_quad[partnerV[ci]] = m_quadStart[partnerV[ci]] - v * dv;
            }
        } else if (distort) {
            QPointF d = delta;
            if (shift) // Distort mode + Shift: keep the point on its row / column
                std::abs(d.x()) > std::abs(d.y()) ? d.setY(0) : d.setX(0);
            m_quad[ci] = m_quadStart[ci] + d;
        } else if (cornerSkew) {
            // Only this corner moves, sliding along one of its two edges.
            const QPointF u = unit(m_quadStart[1] - m_quadStart[0]);
            const QPointF v = unit(m_quadStart[3] - m_quadStart[0]);
            const double du = dot(delta, u), dv = dot(delta, v);
            m_quad[ci] = m_quadStart[ci] + (std::abs(du) >= std::abs(dv) ? u * du : v * dv);
        } else if (skew) {
            // Slide the edge along its own direction.
            const int a = ci, b = (ci + 1) % 4;
            const QPointF dir = unit(m_quadStart[b] - m_quadStart[a]);
            const QPointF d = (m_mode == Mode::Distort || (ctrl && !shift)) ? delta : dir * dot(delta, dir);
            m_quad[a] = m_quadStart[a] + d;
            m_quad[b] = m_quadStart[b] + d;
        } else {
            // Scale in the quad's own axes.
            const QTransform F = localFrame(m_quadStart);
            bool ok = false;
            const QTransform inv = F.inverted(&ok);
            if (!ok)
                break;
            const QPointF pts[8] = {m_quadStart[0], (m_quadStart[0] + m_quadStart[1]) / 2, m_quadStart[1],
                                    (m_quadStart[1] + m_quadStart[2]) / 2, m_quadStart[2],
                                    (m_quadStart[2] + m_quadStart[3]) / 2, m_quadStart[3],
                                    (m_quadStart[3] + m_quadStart[0]) / 2};
            const QPointF h = inv.map(pts[m_handle]);
            const QPointF a = alt ? inv.map(m_refStart) : inv.map(pts[(m_handle + 4) % 8]);
            const QPointF m = inv.map(e.pos);
            const bool affectsX = m_handle != 1 && m_handle != 5;
            const bool affectsY = m_handle != 3 && m_handle != 7;
            double sx = 1, sy = 1;
            if (affectsX && std::abs(h.x() - a.x()) > 1e-6)
                sx = (m.x() - a.x()) / (h.x() - a.x());
            if (affectsY && std::abs(h.y() - a.y()) > 1e-6)
                sy = (m.y() - a.y()) / (h.y() - a.y());
            // Corners keep proportions unless Shift is held; edges keep them only with Shift.
            const bool proportional = (corner && m_mode != Mode::Scale) ? !shift : shift;
            if (proportional) {
                if (corner) {
                    const double s = std::abs(sx - 1) > std::abs(sy - 1) ? sx : sy;
                    sx = sy = s;
                } else if (affectsX) {
                    sy = std::abs(sx);
                } else {
                    sx = std::abs(sy);
                }
            }
            for (int i = 0; i < 4; ++i) {
                const QPointF p = inv.map(m_quadStart[i]);
                m_quad[i] = F.map(QPointF(a.x() + (p.x() - a.x()) * sx, a.y() + (p.y() - a.y()) * sy));
            }
            const QPointF r = inv.map(m_refStart);
            m_ref = F.map(QPointF(a.x() + (r.x() - a.x()) * sx, a.y() + (r.y() - a.y()) * sy));
        }
        if (distort || perspective || skew)
            m_ref = center();
        break;
    }
    default:
        break;
    }
    render(false);
    updateView();
    emit m_view->transformChanged();
}

void TransformTool::release(const ToolEvent&)
{
    if (m_drag != None) {
        m_drag = None;
        m_guides.clear();
        render(false);
    }
}

bool TransformTool::key(QKeyEvent* e)
{
    if (!m_active)
        return false;
    switch (e->key()) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
        commit();
        return true;
    case Qt::Key_Escape:
        cancel();
        return true;
    case Qt::Key_Left:
    case Qt::Key_Right:
    case Qt::Key_Up:
    case Qt::Key_Down: {
        const double s = (e->modifiers() & Qt::ShiftModifier) ? 10 : 1;
        QPointF d(e->key() == Qt::Key_Left ? -s : e->key() == Qt::Key_Right ? s : 0,
                  e->key() == Qt::Key_Up ? -s : e->key() == Qt::Key_Down ? s : 0);
        m_quad.translate(d);
        m_ref += d;
        render(false);
        updateView();
        emit m_view->transformChanged();
        return true;
    }
    default:
        return false;
    }
}

void TransformTool::paintOverlay(QPainter& p)
{
    if (!m_active)
        return;
    m_guides.draw(p, m_view);
    p.setRenderHint(QPainter::Antialiasing, true);
    QPolygonF v;
    for (const QPointF& q : m_quad)
        v << m_view->imageToView(q);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(0, 0, 0, 160), 3));
    p.drawPolygon(v);
    p.setPen(QPen(QColor(255, 255, 255), 1));
    p.drawPolygon(v);
    const QPointF pts[8] = {v[0], (v[0] + v[1]) / 2, v[1], (v[1] + v[2]) / 2, v[2], (v[2] + v[3]) / 2, v[3], (v[3] + v[0]) / 2};
    p.setPen(QPen(QColor(30, 30, 30), 1));
    p.setBrush(Qt::white);
    for (const QPointF& h : pts)
        p.drawRect(QRectF(h.x() - kHandle, h.y() - kHandle, kHandle * 2, kHandle * 2));
    // Reference point
    const QPointF r = m_view->imageToView(m_ref);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(Qt::black, 3));
    p.drawEllipse(r, 4.5, 4.5);
    p.setPen(QPen(Qt::white, 1.2));
    p.drawEllipse(r, 4.5, 4.5);
    p.drawLine(r + QPointF(-7, 0), r + QPointF(7, 0));
    p.drawLine(r + QPointF(0, -7), r + QPointF(0, 7));
}
