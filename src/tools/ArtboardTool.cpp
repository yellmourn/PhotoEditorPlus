#include "tools/ArtboardTool.h"

#include "CanvasView.h"
#include "Document.h"
#include "ImageOps.h"
#include "Layer.h"
#include "LayerTransform.h"

#include <QPainter>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kGap = 100; // between artboards

QPointF handlePoint(const QRectF& r, int h)
{
    const double x[] = {0, .5, 1, 1, 1, .5, 0, 0}, y[] = {0, 0, 0, .5, 1, 1, 1, .5};
    return {r.left() + r.width() * x[h], r.top() + r.height() * y[h]};
}

std::vector<Layer*> boards(const Document* doc)
{
    std::vector<Layer*> out;
    ImageOps::forEachLayer(doc->root(), [&](Layer* l) {
        if (l->isArtboard() && l->visible)
            out.push_back(l);
    });
    return out;
}

// Records the step; the canvas grows when the frame reaches past it.
void finish(Document* doc, const QRect& frame, const QColor& canvasColor, const QString& name)
{
    const QRect canvas(QPoint(0, 0), doc->size());
    if (canvas.contains(frame))
        doc->commit(name);
    else
        ImageOps::crop(doc, canvas.united(frame), false, canvasColor, name);
}
} // namespace

Layer* ArtboardTool::active(Document* doc)
{
    for (Layer* l = doc ? doc->activeLayer() : nullptr; l; l = l->parent)
        if (l->isArtboard())
            return l;
    return nullptr;
}

Layer* ArtboardTool::add(Document* doc, QRect frame, const QColor& color, const QColor& canvasColor)
{
    LayerPtr ab = Layer::createGroup(doc->nextLayerName("Artboard"));
    ab->artboard = frame;
    ab->artboardColor = color;
    ab->blend = BlendMode::PassThrough;
    doc->root()->addChild(ab);
    doc->setActiveLayer(ab.get());
    finish(doc, frame, canvasColor, "New Artboard");
    return active(doc);
}

void ArtboardTool::resize(Document* doc, Layer* artboard, const QRect& frame, const QColor& canvasColor)
{
    if (!artboard || frame.isEmpty() || frame == artboard->artboard)
        return;
    artboard->artboard = frame;
    finish(doc, frame, canvasColor, "Resize Artboard");
}

QRect ArtboardTool::beside(const Document* doc, const QRect& from, const QPoint& direction, const QSize& size)
{
    QRect r(from.topLeft(), size);
    auto place = [&](const QRect& next) {
        if (direction.x() > 0)
            r.moveLeft(next.left() + next.width() + kGap);
        else if (direction.x() < 0)
            r.moveLeft(next.left() - kGap - size.width());
        else if (direction.y() > 0)
            r.moveTop(next.top() + next.height() + kGap);
        else
            r.moveTop(next.top() - kGap - size.height());
    };
    place(from);
    // Past any artboard that is already there.
    const std::vector<Layer*> all = boards(doc);
    for (size_t tries = 0; tries <= all.size(); ++tries) {
        const auto it = std::find_if(all.begin(), all.end(), [&](const Layer* l) { return l->artboard.intersects(r); });
        if (it == all.end())
            break;
        place((*it)->artboard);
    }
    return r;
}

int ArtboardTool::handleAt(const QPointF& pos) const
{
    const Layer* l = active(doc());
    if (!l)
        return -1;
    const double reach = 7 / m_view->zoom();
    for (int h : {0, 2, 4, 6, 1, 3, 5, 7}) {
        const QPointF d = handlePoint(QRectF(l->artboard), h) - pos;
        if (std::max(std::fabs(d.x()), std::fabs(d.y())) <= reach)
            return h;
    }
    return -1;
}

QRect ArtboardTool::plusRect(int side) const
{
    const Layer* l = active(doc());
    if (!l)
        return {};
    const QRectF r(m_view->imageToView(l->artboard.topLeft()), m_view->imageToView(l->artboard.bottomRight() + QPoint(1, 1)));
    const QPointF c = side == 0 ? QPointF(r.left() - 26, r.center().y()) : side == 1 ? QPointF(r.right() + 26, r.center().y())
                    : side == 2 ? QPointF(r.center().x(), r.top() - 26) : QPointF(r.center().x(), r.bottom() + 26);
    return QRect(c.toPoint() - QPoint(9, 9), QSize(19, 19));
}

int ArtboardTool::plusAt(const QPointF& pos) const
{
    const QPoint v = m_view->imageToView(pos).toPoint();
    for (int i = 0; i < 4; ++i)
        if (plusRect(i).adjusted(-3, -3, 3, 3).contains(v))
            return i;
    return -1;
}

QRect ArtboardTool::snapped(const QRectF& r) const
{
    const QPointF a = m_view->snapPoint(r.topLeft()), b = m_view->snapPoint(r.bottomRight());
    return QRectF(a, b).normalized().toRect();
}

void ArtboardTool::press(const ToolEvent& e)
{
    Document* d = doc();
    if (!d || e.button != Qt::LeftButton)
        return;
    m_start = e.pos;
    m_moved = false;
    m_rect = QRect();
    if (Layer* l = active(d)) {
        if (const int side = plusAt(e.pos); side >= 0) {
            const QPoint dirs[] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
            const QRect r = beside(d, l->artboard, dirs[side], l->artboard.size());
            add(d, r, l->artboardColor, Qt::white);
            emit m_view->toolSettingsChanged();
            return;
        }
        if (const int h = handleAt(e.pos); h >= 0) {
            m_mode = Resize;
            m_handle = h;
            m_id = l->id();
            m_from = l->artboard;
            return;
        }
    }
    const std::vector<Layer*> all = boards(d);
    for (auto it = all.rbegin(); it != all.rend(); ++it)
        if (QRectF((*it)->artboard).contains(e.pos)) {
            if (active(d) != *it)
                d->setActiveLayer(*it);
            m_mode = MoveBoard;
            m_id = (*it)->id();
            m_from = (*it)->artboard;
            m_settings->artboardW = m_from.width();
            m_settings->artboardH = m_from.height();
            emit m_view->toolSettingsChanged();
            updateView();
            return;
        }
    m_mode = Draw;
}

void ArtboardTool::move(const ToolEvent& e)
{
    Document* d = doc();
    if (!d)
        return;
    if (m_mode == None) {
        static const Qt::CursorShape shapes[] = {Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor, Qt::SizeHorCursor};
        const int h = handleAt(e.pos);
        const std::vector<Layer*> all = boards(d);
        const bool over = std::any_of(all.begin(), all.end(), [&](const Layer* l) { return QRectF(l->artboard).contains(e.pos); });
        m_cursor = plusAt(e.pos) >= 0 ? QCursor(Qt::PointingHandCursor) : h >= 0 ? QCursor(shapes[h % 4]) : over ? QCursor(Qt::SizeAllCursor)
                                                                                                                 : QCursor(Qt::CrossCursor);
        return;
    }
    if (!m_moved && QLineF(m_start, e.pos).length() * m_view->zoom() < 3)
        return;
    m_moved = true;
    if (m_mode == Draw) {
        QPointF to = e.pos;
        if (e.modifiers & Qt::ShiftModifier) {
            const double s = std::max(std::fabs(to.x() - m_start.x()), std::fabs(to.y() - m_start.y()));
            to = m_start + QPointF(std::copysign(s, to.x() - m_start.x()), std::copysign(s, to.y() - m_start.y()));
        }
        m_rect = snapped(QRectF(m_start, to));
    } else if (m_mode == Resize) {
        QRectF r(m_from);
        const QPointF p = m_view->snapPoint(e.pos);
        if (m_handle == 0 || m_handle == 6 || m_handle == 7)
            r.setLeft(std::min(p.x(), r.right() - 1));
        if (m_handle >= 2 && m_handle <= 4)
            r.setRight(std::max(p.x(), r.left() + 1));
        if (m_handle <= 2)
            r.setTop(std::min(p.y(), r.bottom() - 1));
        if (m_handle >= 4 && m_handle <= 6)
            r.setBottom(std::max(p.y(), r.top() + 1));
        if ((e.modifiers & Qt::ShiftModifier) && m_handle % 2 == 0) { // corners keep the shape
            const double k = std::max(r.width() / m_from.width(), r.height() / m_from.height());
            const QSizeF s(m_from.width() * k, m_from.height() * k);
            if (m_handle == 0 || m_handle == 6)
                r.setLeft(r.right() - s.width());
            else
                r.setRight(r.left() + s.width());
            if (m_handle == 0 || m_handle == 2)
                r.setTop(r.bottom() - s.height());
            else
                r.setBottom(r.top() + s.height());
        }
        m_rect = r.toRect();
    } else {
        QPointF by = e.pos - m_start;
        if (e.modifiers & Qt::ShiftModifier) {
            if (std::fabs(by.x()) > std::fabs(by.y()))
                by.setY(0);
            else
                by.setX(0);
        }
        const QPointF tl = QPointF(m_from.topLeft()) + by, s = m_view->snapPoint(tl);
        const QPointF end = tl + QPointF(m_from.width(), m_from.height()), se = m_view->snapPoint(end);
        m_rect = QRect(QPoint(int(std::lround(s.x() != tl.x() ? s.x() : tl.x() + se.x() - end.x())),
                              int(std::lround(s.y() != tl.y() ? s.y() : tl.y() + se.y() - end.y()))), m_from.size());
    }
    status(QString("%1 x %2 px").arg(m_rect.width()).arg(m_rect.height()));
    updateView();
}

void ArtboardTool::release(const ToolEvent&)
{
    const Mode mode = m_mode;
    m_mode = None;
    Document* d = doc();
    if (!d || mode == None || !m_moved)
        return;
    m_moved = false;
    if (mode == Draw) {
        if (m_rect.width() >= 8 && m_rect.height() >= 8)
            add(d, m_rect, color(m_settings->artboardColor), Qt::white);
    } else if (Layer* l = d->findLayer(m_id); l && l->isArtboard() && m_rect != m_from) {
        if (mode == Resize) {
            resize(d, l, m_rect, Qt::white);
        } else {
            const QPoint by = m_rect.topLeft() - m_from.topLeft();
            LayerTransform::applyAll(d, LayerTransform::collect({l}), QTransform::fromTranslate(by.x(), by.y()), false);
            finish(d, m_rect, Qt::white, "Move Artboard");
        }
    }
    if (Layer* l = active(d)) {
        m_settings->artboardW = l->artboard.width();
        m_settings->artboardH = l->artboard.height();
    }
    emit m_view->toolSettingsChanged();
    updateView();
}

void ArtboardTool::paintOverlay(QPainter& p)
{
    Document* d = doc();
    if (!d)
        return;
    auto screen = [this](const QRect& r) {
        return QRectF(CanvasView::pixelAlign(m_view->imageToView(r.topLeft())), CanvasView::pixelAlign(m_view->imageToView(r.bottomRight() + QPoint(1, 1))));
    };
    const QColor blue(0x3a, 0x9b, 0xff);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setBrush(Qt::NoBrush);
    if (m_mode != None && m_moved) {
        p.setPen(QPen(blue, 1));
        p.drawRect(screen(m_rect));
        return;
    }
    const Layer* l = active(d);
    if (!l)
        return;
    const QRectF r = screen(l->artboard);
    p.setPen(QPen(blue, 1));
    p.drawRect(r);
    p.setBrush(Qt::white);
    for (int h = 0; h < 8; ++h) {
        const QPointF at = handlePoint(r, h);
        p.drawRect(QRectF(at.x() - 3, at.y() - 3, 6, 6));
    }
    p.setRenderHint(QPainter::Antialiasing, true);
    for (int i = 0; i < 4; ++i) {
        const QRectF b = plusRect(i);
        p.setPen(Qt::NoPen);
        p.setBrush(blue);
        p.drawEllipse(b);
        p.setPen(QPen(Qt::white, 1.6));
        p.drawLine(QPointF(b.center().x() - 4, b.center().y()), QPointF(b.center().x() + 4, b.center().y()));
        p.drawLine(QPointF(b.center().x(), b.center().y() - 4), QPointF(b.center().x(), b.center().y() + 4));
    }
}
