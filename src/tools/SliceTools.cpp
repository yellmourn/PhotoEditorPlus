#include "tools/SliceTools.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "dialogs/SliceDialogs.h"

#include <QApplication>
#include <QDateTime>
#include <QKeyEvent>
#include <QPainter>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace {
QPointF handlePoint(const QRectF& r, int h)
{
    const double x[] = {0, .5, 1, 1, 1, .5, 0, 0}, y[] = {0, 0, 0, .5, 1, 1, 1, .5};
    return {r.left() + r.width() * x[h], r.top() + r.height() * y[h]};
}

QRectF onScreen(const CanvasView* view, const QRect& r)
{
    return QRectF(CanvasView::pixelAlign(view->imageToView(r.topLeft())),
                  CanvasView::pixelAlign(view->imageToView(QPointF(r.left() + r.width(), r.top() + r.height()))));
}
} // namespace

void SliceSelectTool::draw(QPainter& p, const CanvasView* view)
{
    const Document* doc = view->document();
    const SliceList l = Slices::list(doc);
    const bool tool = view->toolId() == ToolId::Slice || view->toolId() == ToolId::SliceSelect;
    if (l.items.empty() && !tool)
        return;
    const std::vector<Slices::Cell> cells = Slices::cells(doc);
    p.save();
    p.setRenderHint(QPainter::Antialiasing, false);
    QFont f = p.font();
    f.setPixelSize(10);
    p.setFont(f);
    const QFontMetrics fm(f);
    const QColor user(0x3a, 0x9b, 0xff), autoColor(0x9a, 0x9a, 0x9a), chosen(0xff, 0xb0, 0x30);
    auto badge = [&](const QRectF& r, int number, const QColor& c, bool noImage, bool layer) {
        const QString text = QString("%1").arg(number, 2, 10, QChar('0')) + (noImage ? " T" : "") + (layer ? " L" : "");
        const QRectF b(r.left() + 1, r.top() + 1, fm.horizontalAdvance(text) + 6, 13);
        if (b.width() + 2 > r.width() || b.height() + 2 > r.height())
            return;
        p.fillRect(b, c);
        p.setPen(Qt::white);
        p.drawText(b, Qt::AlignCenter, text);
    };
    p.setBrush(Qt::NoBrush);
    if (CanvasView::viewOptions().autoSlices)
        for (const Slices::Cell& c : cells)
            if (c.slice < 0) {
                const QRectF r = onScreen(view, c.rect);
                const bool sel = view->selectedSlices().contains(-c.number);
                p.setPen(QPen(sel ? chosen : autoColor, 1, sel ? Qt::SolidLine : Qt::DotLine));
                p.drawRect(r);
                badge(r, c.number, sel ? chosen : autoColor, false, false);
            }
    for (const Slice& s : l.items) {
        const QRect ir = Slices::rect(doc, s);
        if (ir.isEmpty())
            continue;
        const QRectF r = onScreen(view, ir);
        const bool sel = view->selectedSlices().contains(s.id);
        p.setPen(QPen(sel ? chosen : user, 1));
        p.drawRect(r);
        int number = 0;
        for (const Slices::Cell& c : cells)
            if (c.slice == s.id) {
                number = c.number;
                break;
            }
        if (number)
            badge(r, number, sel ? chosen : user, !s.image, s.layer != 0);
        if (sel && !s.layer && view->selectedSlices().size() == 1 && tool)
            for (int h = 0; h < 8; ++h) {
                const QPointF at = handlePoint(r, h);
                p.setPen(QPen(chosen, 1));
                p.setBrush(Qt::white);
                p.drawRect(QRectF(at.x() - 3, at.y() - 3, 6, 6));
                p.setBrush(Qt::NoBrush);
            }
    }
    p.restore();
}

int SliceSelectTool::handleAt(const QPointF& pos) const
{
    if (m_view->selectedSlices().size() != 1)
        return -1;
    const SliceList l = Slices::list(doc());
    const int at = l.indexOf(m_view->selectedSlices().first());
    if (at < 0 || l.items[size_t(at)].layer)
        return -1;
    const QRectF r = Slices::rect(doc(), l.items[size_t(at)]);
    const double reach = 7 / m_view->zoom();
    for (int h : {0, 2, 4, 6, 1, 3, 5, 7}) {
        const QPointF d = handlePoint(r, h) - pos;
        if (std::max(std::fabs(d.x()), std::fabs(d.y())) <= reach)
            return h;
    }
    return -1;
}

void SliceSelectTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton || !doc())
        return;
    const SliceList l = Slices::list(doc());
    const QPoint at(int(std::floor(e.pos.x())), int(std::floor(e.pos.y())));
    m_before = l;
    m_start = e.pos;
    m_changed = false;
    const bool locked = CanvasView::viewOptions().lockSlices;
    if (const int h = handleAt(e.pos); h >= 0 && !locked) {
        m_drag = h;
        return;
    }
    int hit = 0;
    for (auto it = l.items.rbegin(); it != l.items.rend() && !hit; ++it)
        if (Slices::rect(doc(), *it).contains(at))
            hit = it->id;
    if (!hit)
        for (const Slices::Cell& c : Slices::cells(doc()))
            if (c.rect.contains(at))
                hit = -c.number;
    QVector<int> sel = m_view->selectedSlices();
    if (e.modifiers & Qt::ShiftModifier) {
        if (sel.contains(hit))
            sel.removeAll(hit);
        else if (hit)
            sel << hit;
    } else if (!sel.contains(hit)) {
        sel = hit ? QVector<int>{hit} : QVector<int>{};
    }
    m_view->setSelectedSlices(sel);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const bool twice = hit && hit == m_lastHit && now - m_lastClick < QApplication::doubleClickInterval();
    m_lastClick = twice ? 0 : now;
    m_lastHit = hit;
    if (twice) {
        // The window opens after the click is over.
        CanvasView* view = m_view;
        QTimer::singleShot(0, view, [view, hit] { SliceDialogs::options(view, hit); });
        return;
    }
    if (hit > 0 && !locked)
        m_drag = -1;
    if (locked)
        status("Slices are locked (View › Slices › Lock Slices).");
}

void SliceSelectTool::move(const ToolEvent& e)
{
    if (m_drag == -2) {
        static const Qt::CursorShape shapes[] = {Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor, Qt::SizeHorCursor,
                                                 Qt::SizeFDiagCursor, Qt::SizeVerCursor, Qt::SizeBDiagCursor, Qt::SizeHorCursor};
        const int h = doc() ? handleAt(e.pos) : -1;
        m_cursor = h >= 0 ? QCursor(shapes[h]) : QCursor(Qt::ArrowCursor);
        return;
    }
    SliceList l = m_before;
    const QRect canvas(QPoint(0, 0), doc()->size());
    if (m_drag == -1) {
        QPoint d(int(std::lround(e.pos.x() - m_start.x())), int(std::lround(e.pos.y() - m_start.y())));
        if (e.modifiers & Qt::ShiftModifier) {
            if (std::abs(d.x()) > std::abs(d.y()))
                d.setY(0);
            else
                d.setX(0);
        }
        if (d.isNull() && !m_changed)
            return;
        for (Slice& s : l.items)
            if (m_view->selectedSlices().contains(s.id) && !s.layer) {
                QPoint to = s.rect.topLeft() + d;
                if (!(e.modifiers & Qt::ControlModifier)) {
                    const QPointF tl = m_view->snapPoint(to), br = m_view->snapPoint(QPointF(to) + QPointF(s.rect.width(), s.rect.height()));
                    if (tl.toPoint() != to)
                        to = tl.toPoint();
                    else
                        to = (br - QPointF(s.rect.width(), s.rect.height())).toPoint();
                }
                s.rect.moveTopLeft({std::clamp(to.x(), 0, std::max(0, canvas.width() - s.rect.width())),
                                    std::clamp(to.y(), 0, std::max(0, canvas.height() - s.rect.height()))});
            }
    } else {
        Slice& s = l.items[size_t(l.indexOf(m_view->selectedSlices().first()))];
        const QPoint p = m_view->snapPoint(e.pos).toPoint();
        int x0 = s.rect.left(), y0 = s.rect.top(), x1 = x0 + s.rect.width(), y1 = y0 + s.rect.height();
        if (m_drag == 0 || m_drag == 6 || m_drag == 7)
            x0 = std::clamp(p.x(), 0, x1 - 1);
        if (m_drag >= 2 && m_drag <= 4)
            x1 = std::clamp(p.x(), x0 + 1, canvas.width());
        if (m_drag <= 2)
            y0 = std::clamp(p.y(), 0, y1 - 1);
        if (m_drag >= 4 && m_drag <= 6)
            y1 = std::clamp(p.y(), y0 + 1, canvas.height());
        s.rect = QRect(x0, y0, x1 - x0, y1 - y0);
        status(QString("%1 x %2 px").arg(s.rect.width()).arg(s.rect.height()));
    }
    m_changed = true;
    Slices::set(doc(), l, {});
    updateView();
}

void SliceSelectTool::release(const ToolEvent&)
{
    const int drag = m_drag;
    m_drag = -2;
    if (m_changed)
        doc()->commit(drag == -1 ? "Move Slice" : "Resize Slice");
    m_changed = false;
}

bool SliceSelectTool::key(QKeyEvent* e)
{
    if (!doc() || CanvasView::viewOptions().lockSlices)
        return false;
    const QVector<int> sel = m_view->selectedSlices();
    if (std::none_of(sel.begin(), sel.end(), [](int id) { return id > 0; }))
        return false;
    SliceList l = Slices::list(doc());
    if (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) {
        l.items.erase(std::remove_if(l.items.begin(), l.items.end(), [&](const Slice& s) { return sel.contains(s.id); }), l.items.end());
        m_view->setSelectedSlices({});
        Slices::set(doc(), l, "Delete Slice");
        return true;
    }
    const int step = e->modifiers() & Qt::ShiftModifier ? 10 : 1;
    const QPoint d = e->key() == Qt::Key_Left ? QPoint(-step, 0) : e->key() == Qt::Key_Right ? QPoint(step, 0)
                   : e->key() == Qt::Key_Up ? QPoint(0, -step) : e->key() == Qt::Key_Down ? QPoint(0, step) : QPoint();
    if (d.isNull())
        return false;
    for (Slice& s : l.items)
        if (sel.contains(s.id) && !s.layer)
            s.rect.moveTopLeft({std::clamp(s.rect.x() + d.x(), 0, std::max(0, doc()->width() - s.rect.width())),
                                std::clamp(s.rect.y() + d.y(), 0, std::max(0, doc()->height() - s.rect.height()))});
    Slices::set(doc(), l, "Move Slice");
    return true;
}

// ------------------------------------------------------------------ Slice tool

QRect SliceTool::rect(const ToolEvent& e) const
{
    QPointF to = e.modifiers & Qt::ControlModifier ? e.pos : m_view->snapPoint(e.pos);
    const double w = std::max(1, m_settings->sliceW), h = std::max(1, m_settings->sliceH);
    if (m_settings->sliceStyle == 2)
        return QRectF(to, QSizeF(w, h)).toRect().intersected(QRect(QPoint(0, 0), doc()->size()));
    QPointF d = to - m_start;
    if (m_settings->sliceStyle == 1 || (e.modifiers & Qt::ShiftModifier)) {
        const double ratio = m_settings->sliceStyle == 1 ? w / h : 1.0;
        const double height = std::max(std::fabs(d.y()), std::fabs(d.x()) / ratio);
        d = QPointF(std::copysign(height * ratio, d.x()), std::copysign(height, d.y()));
    }
    const QRectF r = e.modifiers & Qt::AltModifier ? QRectF(m_start - d, m_start + d) : QRectF(m_start, m_start + d);
    return r.normalized().toRect().intersected(QRect(QPoint(0, 0), doc()->size()));
}

void SliceTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton || !doc())
        return;
    if (e.modifiers & Qt::ControlModifier) {
        m_selecting = true;
        m_select.press(e);
        return;
    }
    if (CanvasView::viewOptions().lockSlices) {
        status("Slices are locked (View › Slices › Lock Slices).");
        return;
    }
    m_dragging = true;
    m_start = m_view->snapPoint(e.pos);
    m_rect = m_settings->sliceStyle == 2 ? rect(e) : QRect();
}

void SliceTool::move(const ToolEvent& e)
{
    if (m_selecting) {
        m_select.move(e);
        return;
    }
    if (!m_dragging)
        return;
    m_rect = rect(e);
    status(QString("%1 x %2 px").arg(m_rect.width()).arg(m_rect.height()));
    updateView();
}

void SliceTool::release(const ToolEvent& e)
{
    if (m_selecting) {
        m_selecting = false;
        m_select.release(e);
        return;
    }
    if (!m_dragging)
        return;
    m_dragging = false;
    updateView();
    if (m_rect.width() < 2 || m_rect.height() < 2)
        return;
    SliceList l = Slices::list(doc());
    Slice s;
    s.id = l.nextId();
    s.rect = m_rect;
    l.items.push_back(s);
    m_view->setSelectedSlices({s.id});
    Slices::set(doc(), l, "Slice Tool");
}

void SliceTool::paintOverlay(QPainter& p)
{
    if (!m_dragging || m_rect.isEmpty())
        return;
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(QColor(0xff, 0xb0, 0x30), 1));
    p.drawRect(onScreen(m_view, m_rect));
}
