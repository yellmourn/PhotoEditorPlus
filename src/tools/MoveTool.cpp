#include "tools/MoveTool.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "VectorPath.h"
#include "tools/AnnotateTools.h"

#include <QApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QTimer>

#include <functional>
#include <cmath>

namespace {
void shiftLayer(Layer* l, const QPoint& d)
{
    l->offset += d;
    l->mask.offset += d;
    if (l->vmask) {
        VectorPath vp = l->vmask->path;
        vp.translate(QPointF(d));
        l->vmask = VectorMask::withPath(*l->vmask, vp);
    }
    for (auto& c : l->children)
        shiftLayer(c.get(), d);
}

QImage shiftedMask(const QImage& mask, const QPoint& d)
{
    QImage out(mask.size(), QImage::Format_Grayscale8);
    out.fill(0);
    QPainter p(&out);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.drawImage(d, mask);
    p.end();
    return out;
}
} // namespace

bool MoveTool::begin()
{
    Document* d = doc();
    m_layer = d->activeLayer();
    if (!m_layer)
        return false;
    if (d->refusesEdit(m_layer))
        return false;
    if (m_layer->isBackground && !d->hasSelection()) {
        status("The Background layer always stays in place. Double-click it in the Layers panel to make it a normal layer first.");
        return false;
    }
    if (d->hasSelection() && !m_layer->isGroup && m_layer->isLocked(Layer::LockPixels | Layer::LockTransparency)) {
        status(QString("The pixels of \"%1\" are locked, so the selected part can't be moved. Unlock them in the Layers panel.")
                   .arg(m_layer->name));
        return false;
    }
    // A lock on any moving layer, or on one inside a moving group, holds everything in place.
    std::function<const Layer*(const Layer*)> held = [&](const Layer* l) -> const Layer* {
        if (l->isLocked(Layer::LockPosition))
            return l;
        for (const auto& c : l->children)
            if (const Layer* h = held(c.get()))
                return h;
        return nullptr;
    };
    auto refuse = [&](const Layer* l) {
        const Layer* h = held(l);
        if (h)
            status(QString("\"%1\" is locked in place. Unlock its position in the Layers panel to move it.").arg(h->name));
        return h != nullptr;
    };
    if (refuse(m_layer))
        return false;
    m_applied = QPoint();
    m_floating = false;
    m_lastDirty = m_layer->contentBounds();
    m_others.clear();
    if (!d->hasSelection()) {
        // Other selected layers move along (not ones inside a moving group, not the Background).
        std::vector<Layer*> sel = d->selectedLayers();
        // Linked layers move along with the ones being moved.
        {
            std::vector<quint64> links;
            for (Layer* o : sel)
                if (o->linkId)
                    links.push_back(o->linkId);
            if (m_layer->linkId)
                links.push_back(m_layer->linkId);
            if (!links.empty()) {
                std::function<void(Layer*)> scan = [&](Layer* g) {
                    for (const auto& c : g->children) {
                        if (c->linkId && std::find(links.begin(), links.end(), c->linkId) != links.end()
                            && std::find(sel.begin(), sel.end(), c.get()) == sel.end())
                            sel.push_back(c.get());
                        scan(c.get());
                    }
                };
                scan(d->root());
            }
        }
        for (Layer* o : sel) {
            if (o == m_layer || o->isBackground || o->isAncestorOf(m_layer) || m_layer->isAncestorOf(o))
                continue;
            bool inside = false;
            for (Layer* p : sel)
                if (p != o && p->isAncestorOf(o))
                    inside = true;
            if (!inside && refuse(o)) {
                m_others.clear();
                return false;
            }
            if (!inside) {
                m_others.push_back(o);
                m_lastDirty |= o->contentBounds();
            }
        }
    }

    if (d->hasSelection() && !m_layer->isGroup) {
        // Lift the selected pixels so they can be moved on their own.
        ToolUtil::ensureCoversCanvas(m_layer, d->size());
        const QImage& sel = d->selection();
        const QPoint off = m_layer->offset;
        m_float = QImage(m_layer->image.size(), QImage::Format_ARGB32_Premultiplied);
        m_float.fill(Qt::transparent);
        m_base = m_layer->image.copy();
        const QColor bg = m_settings->background;
        for (int y = 0; y < sel.height(); ++y) {
            const uchar* s = sel.constScanLine(y);
            const int ly = y - off.y();
            if (ly < 0 || ly >= m_base.height())
                continue;
            QRgb* b = reinterpret_cast<QRgb*>(m_base.scanLine(ly));
            QRgb* f = reinterpret_cast<QRgb*>(m_float.scanLine(ly));
            for (int x = 0; x < sel.width(); ++x) {
                const int a = s[x];
                if (!a)
                    continue;
                const int lx = x - off.x();
                if (lx < 0 || lx >= m_base.width())
                    continue;
                const QRgb p = b[lx];
                // Take `a` of the pixel into the floating piece, leave the rest behind.
                f[lx] = qRgba(qRed(p) * a / 255, qGreen(p) * a / 255, qBlue(p) * a / 255, qAlpha(p) * a / 255);
                if (m_layer->isBackground) {
                    // Background has no transparency: fill the hole with the background colour.
                    const int ia = 255 - a;
                    b[lx] = qRgba((qRed(p) * ia + bg.red() * a) / 255, (qGreen(p) * ia + bg.green() * a) / 255,
                                  (qBlue(p) * ia + bg.blue() * a) / 255, 255);
                } else {
                    const int ia = 255 - a;
                    b[lx] = qRgba(qRed(p) * ia / 255, qGreen(p) * ia / 255, qBlue(p) * ia / 255, qAlpha(p) * ia / 255);
                }
            }
        }
        m_floatOrigin = QPoint(0, 0);
        m_selectionStart = sel;
        m_floating = true;
    }
    return true;
}

void MoveTool::applyDelta(const QPoint& delta)
{
    if (!m_layer || delta == m_applied)
        return;
    QRect dirty = m_lastDirty;
    if (m_floating) {
        QImage img = m_base.copy();
        QPainter p(&img);
        p.drawImage(m_floatOrigin + delta, m_float);
        p.end();
        m_layer->image = img;
        dirty = QRect(QPoint(0, 0), doc()->size());
    } else {
        shiftLayer(m_layer, delta - m_applied);
        QRect now = m_layer->contentBounds();
        for (Layer* o : m_others) {
            shiftLayer(o, delta - m_applied);
            now |= o->contentBounds();
        }
        dirty = dirty.united(now);
        m_lastDirty = now;
    }
    m_applied = delta;
    if (m_floating)
        m_view->setSelectionDisplayOffset(delta); // ants follow the piece while dragging
    doc()->refresh(dirty);
}

void MoveTool::finish(const QString& name)
{
    if (!m_layer)
        return;
    m_view->setSelectionDisplayOffset(QPoint());
    if (m_floating && !m_applied.isNull()) {
        // The selection moves with the pixels.
        doc()->setSelection(shiftedMask(m_selectionStart, m_applied), name, false);
        doc()->commit(name);
    } else if (!m_applied.isNull()) {
        doc()->commit(name);
    }
    m_layer = nullptr;
    m_others.clear();
    m_floating = false;
    m_base = m_float = m_selectionStart = QImage();
}

QRect MoveTool::transformBox()
{
    Layer* l = doc()->activeLayer();
    if (!l || l->isGroup || l->image.isNull())
        return l && l->isGroup ? l->contentBounds() : QRect();
    if (l->id() == m_boxLayer && l->image.cacheKey() == m_boxKey)
        return m_boxCache;
    m_boxLayer = l->id();
    m_boxKey = l->image.cacheKey();
    int x0 = l->image.width(), y0 = l->image.height(), x1 = -1, y1 = -1;
    for (int y = 0; y < l->image.height(); ++y) {
        const QRgb* r = reinterpret_cast<const QRgb*>(l->image.constScanLine(y));
        for (int x = 0; x < l->image.width(); ++x)
            if (qAlpha(r[x])) {
                x0 = std::min(x0, x);
                x1 = std::max(x1, x);
                y0 = std::min(y0, y);
                y1 = std::max(y1, y);
            }
    }
    m_boxCache = x1 < 0 ? QRect() : QRect(QPoint(x0, y0), QPoint(x1, y1)).translated(l->offset);
    return m_boxCache;
}

void MoveTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    if (m_settings->moveShowTransform && !doc()->hasSelection()) {
        // A click on one of the box's handles starts Free Transform.
        const QRect b = transformBox();
        if (!b.isEmpty()) {
            const QRectF vb(m_view->imageToView(b.topLeft()), m_view->imageToView(b.bottomRight() + QPoint(1, 1)));
            const QPointF vp = m_view->imageToView(e.pos);
            for (double x : {vb.left(), vb.center().x(), vb.right()})
                for (double y : {vb.top(), vb.center().y(), vb.bottom()})
                    if (!(x == vb.center().x() && y == vb.center().y()) && std::fabs(vp.x() - x) <= 6 &&
                        std::fabs(vp.y() - y) <= 6) {
                        emit m_view->transformRequested();
                        return;
                    }
        }
    }
    const bool twice = m_lastPress.isValid() && m_lastPress.elapsed() < QApplication::doubleClickInterval() &&
                       QLineF(m_lastPressAt, e.pos).length() * m_view->zoom() < 6;
    m_lastPress.start();
    m_lastPressAt = e.pos;
    if (twice)
        if (Layer* frame = FrameTool::frameAt(doc(), e.pos, true)) {
            // After this event: the window that opens must not leave the mouse button held down here.
            QTimer::singleShot(0, m_view, [view = m_view, id = frame->id()] { emit view->framePictureRequested(id); });
            return;
        }
    const bool pick = m_settings->moveAutoSelect != bool(e.modifiers & Qt::ControlModifier);
    if (pick && !doc()->hasSelection()) {
        // Auto-select: the top-most visible layer with a pixel under the cursor.
        const QPoint at(int(std::floor(e.pos.x())), int(std::floor(e.pos.y())));
        Layer* hit = nullptr;
        std::function<void(Layer*, bool)> walk = [&](Layer* g, bool visible) {
            for (const auto& c : g->children) {
                const bool vis = visible && c->visible;
                if (c->isGroup) {
                    walk(c.get(), vis);
                    continue;
                }
                if (!vis || c->isSpecial() || !c->bounds().contains(at))
                    continue;
                const QPoint lp = at - c->offset;
                if (qAlpha(c->image.pixel(lp)) > 8 && c->mask.valueAt(at.x(), at.y()) > 8)
                    hit = c.get(); // later = higher in the stack
            }
        };
        walk(doc()->root(), true);
        if (hit && m_settings->moveAutoSelectGroup == 1) {
            // Auto-Select: Group picks the outermost group holding the layer.
            Layer* top = hit;
            for (Layer* p = hit->parent; p && p != doc()->root(); p = p->parent)
                top = p;
            hit = top;
        }
        if (hit && hit != doc()->activeLayer() && !doc()->isLayerSelected(hit))
            doc()->setActiveLayer(hit);
    }
    if (!begin())
        return;
    m_dragging = true;
    m_start = e.pos;
    // What moves: the selected pixels, or the layer's visible content.
    QRect r;
    if (m_floating)
        r = doc()->selectionBounds();
    else if (m_layer->isGroup) {
        std::function<void(const Layer*)> walk = [&](const Layer* g) {
            for (const auto& c : g->children)
                c->isGroup ? walk(c.get()) : void(r |= SmartGuides::contentRect(c.get()));
        };
        walk(m_layer);
    } else
        r = SmartGuides::contentRect(m_layer);
    for (Layer* o : m_others)
        r |= SmartGuides::contentRect(o);
    m_startRect = QRectF(r.left(), r.top(), r.width(), r.height());
    std::vector<const Layer*> moving(m_others.begin(), m_others.end());
    moving.push_back(m_layer);
    m_guides.collect(doc(), moving);
}

void MoveTool::move(const ToolEvent& e)
{
    if (!m_dragging)
        return;
    QPointF d = e.pos - m_start;
    if (e.modifiers & Qt::ShiftModifier) // constrain to horizontal / vertical
        std::abs(d.x()) > std::abs(d.y()) ? d.setY(0) : d.setX(0);
    if (!m_startRect.isEmpty()) {
        const QPointF dr(qRound(d.x()), qRound(d.y()));
        m_guides.setInvertSnap(e.modifiers & Qt::ControlModifier);
        QPointF adj = m_guides.snapRect(m_startRect.translated(dr), 6 / m_view->zoom());
        if (e.modifiers & Qt::ShiftModifier)
            std::abs(d.x()) > std::abs(d.y()) ? adj.setY(0) : adj.setX(0);
        d = dr + QPointF(qRound(adj.x()), qRound(adj.y()));
        if (!adj.isNull())
            m_guides.snapRect(m_startRect.translated(d), 0.6); // lines for the final position
    }
    applyDelta(QPoint(qRound(d.x()), qRound(d.y())));
    updateView();
}

void MoveTool::paintOverlay(QPainter& p)
{
    if (m_settings->moveShowTransform && !doc()->hasSelection()) {
        const QRect b = transformBox();
        if (!b.isEmpty()) {
            const QRectF vb(CanvasView::pixelAlign(m_view->imageToView(b.topLeft())),
                            CanvasView::pixelAlign(m_view->imageToView(b.bottomRight() + QPoint(1, 1))));
            p.save();
            p.setRenderHint(QPainter::Antialiasing, false);
            p.setPen(QPen(QColor(0x2d, 0x8c, 0xeb), 1));
            p.setBrush(Qt::NoBrush);
            p.drawRect(vb);
            p.setPen(QPen(QColor(0x2d, 0x8c, 0xeb), 1));
            p.setBrush(Qt::white);
            for (double x : {vb.left(), vb.center().x(), vb.right()})
                for (double y : {vb.top(), vb.center().y(), vb.bottom()})
                    if (!(x == vb.center().x() && y == vb.center().y()))
                        p.drawRect(QRectF(std::round(x) - 3.5, std::round(y) - 3.5, 7, 7));
            p.restore();
        }
    }
    if (!m_dragging)
        return;
    m_guides.draw(p, m_view);
    if (!m_applied.isNull() || !m_guides.lines().empty())
        ToolUtil::drawReadout(p, m_view->cursorViewPos(),
                              {QString("ΔX: %1 px").arg(m_applied.x()), QString("ΔY: %1 px").arg(m_applied.y())});
}

void MoveTool::release(const ToolEvent&)
{
    if (!m_dragging)
        return;
    m_dragging = false;
    m_guides.clear();
    updateView();
    finish("Move");
}

bool MoveTool::key(QKeyEvent* e)
{
    QPoint d;
    const int step = (e->modifiers() & Qt::ShiftModifier) ? 10 : 1;
    switch (e->key()) {
    case Qt::Key_Left: d = QPoint(-step, 0); break;
    case Qt::Key_Right: d = QPoint(step, 0); break;
    case Qt::Key_Up: d = QPoint(0, -step); break;
    case Qt::Key_Down: d = QPoint(0, step); break;
    default: return false;
    }
    if (m_dragging || !begin())
        return true;
    applyDelta(d);
    finish("Nudge");
    return true;
}
