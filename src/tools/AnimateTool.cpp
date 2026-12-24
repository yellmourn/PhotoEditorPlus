#include "tools/AnimateTool.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"

#include <QKeyEvent>
#include <QLineF>
#include <QPainter>
#include <QTimer>

#include <cmath>

using Video::Motion;

namespace {
int whole(double v) { return int(std::lround(v)); }
}

Layer* AnimateTool::target() const
{
    Document* d = doc();
    if (!d || !Video::has(d))
        return nullptr;
    Layer* l = d->activeLayer();
    while (l && l->parent && l->parent != d->root())
        l = l->parent;
    return l && l->parent ? l : nullptr;
}

QPolygonF AnimateTool::box(const Layer* l, const Motion& m) const
{
    const Video::Clip c = Video::clip(doc(), l);
    const QRectF r = Video::restRect(doc(), l);
    const QTransform t = Video::transformOf(m, c.keys.empty() ? r.center() : c.pivot);
    QPolygonF out{t.map(r.topLeft()), t.map(r.topRight()), t.map(r.bottomRight()), t.map(r.bottomLeft())};
    // The handle for turning sits above the middle of the top edge.
    const QPointF top = (out[0] + out[1]) / 2;
    const double a = m.angle * std::acos(-1.0) / 180;
    out << top + QPointF(std::sin(a), -std::cos(a)) * (28 / m_view->zoom());
    return out;
}

AnimateTool::Mode AnimateTool::hit(const QPointF& pos) const
{
    const Layer* l = target();
    if (!l || l->adjustment)
        return None;
    const QPolygonF b = box(l, Video::motion(doc(), l, Video::time(doc())));
    const double near = 9 / m_view->zoom();
    if (QLineF(pos, b[4]).length() < near)
        return Turn;
    for (int i = 0; i < 4; ++i)
        if (QLineF(pos, b[i]).length() < near)
            return Scale;
    return QPolygonF(b.mid(0, 4)).containsPoint(pos, Qt::OddEvenFill) ? Drag : None;
}

void AnimateTool::show(const Motion& m)
{
    m_now = m;
    Video::setPreview(doc(), m_layer, &m_now);
    m_settings->moveX = whole(m.x);
    m_settings->moveY = whole(m.y);
    m_settings->moveSize = whole(m.scale);
    m_settings->moveTurn = whole(m.angle);
    m_settings->moveOpacity = whole(m.opacity);
    updateView();
}

void AnimateTool::finish(const QString& name)
{
    Document* d = doc();
    Video::setPreview(d, 0, nullptr);
    if (Layer* l = d->findLayer(m_layer))
        Video::setKey(d, l, Video::time(d), m_now, name);
    sync();
}

void AnimateTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    if (!Video::has(d)) {
        status("Make a video timeline first: open the Timeline panel and choose Create Video Timeline.");
        return;
    }
    Mode m = hit(e.pos);
    if (m == None) {
        // Another layer? The topmost one with something at this spot.
        for (int i = int(d->root()->children.size()) - 1; i >= 0; --i) {
            Layer* l = d->root()->children[size_t(i)].get();
            if (!l->visible || l->adjustment || l->fill || l == target() || l->timeOpacity <= 0.f)
                continue;
            if (QPolygonF(box(l, Video::motion(d, l, Video::time(d))).mid(0, 4)).containsPoint(e.pos, Qt::OddEvenFill)
                && Video::restRect(d, l).size() != QSizeF(d->size())) {
                d->setActiveLayer(l);
                m = Drag;
                break;
            }
        }
    }
    Layer* l = target();
    if (m == None || !l)
        return;
    if (d->refusesEdit(l))
        return;
    const double t = Video::time(d);
    if (t < Video::clip(d, l).start - 1e-6 || t > Video::clipEnd(d, l) + 1e-6) {
        status("The layer isn't shown at this moment. Move the playhead onto its bar in the Timeline.");
        return;
    }
    m_mode = m;
    m_layer = l->id();
    m_start = e.pos;
    m_from = m_now = Video::motion(d, l, t);
    m_moved = false;
}

void AnimateTool::move(const ToolEvent& e)
{
    if (m_mode == None) {
        m_hover = hit(e.pos);
        m_view->viewport()->setCursor(cursor());
        return;
    }
    Document* d = doc();
    Layer* l = d->findLayer(m_layer);
    if (!l)
        return;
    if (!m_moved && QLineF(m_start, e.pos).length() * m_view->zoom() < 3)
        return;
    m_moved = true;
    Motion m = m_from;
    const Video::Clip c = Video::clip(d, l);
    const QPointF pivot = (c.keys.empty() ? Video::restRect(d, l).center() : c.pivot) + QPointF(m.x, m.y);
    if (m_mode == Drag) {
        QPointF by = e.pos - m_start;
        if (e.modifiers & Qt::ShiftModifier) // straight across or straight up
            (std::fabs(by.x()) > std::fabs(by.y()) ? by.ry() : by.rx()) = 0;
        m.x = std::round(m_from.x + by.x());
        m.y = std::round(m_from.y + by.y());
        // Its own place in the picture is easy to find again.
        if (!(e.modifiers & Qt::ControlModifier) && std::hypot(m.x, m.y) * m_view->zoom() < 7)
            m.x = m.y = 0;
    } else if (m_mode == Scale) {
        const double from = QLineF(pivot, m_start).length();
        if (from > 1)
            m.scale = std::clamp(m_from.scale * QLineF(pivot, e.pos).length() / from, 0.0, 5000.0);
        if (!(e.modifiers & Qt::ControlModifier) && std::fabs(m.scale - 100) < 2)
            m.scale = 100;
        m.scale = std::round(m.scale);
    } else {
        const double pi = std::acos(-1.0);
        const QPointF a = m_start - pivot, b = e.pos - pivot;
        double by = (std::atan2(b.y(), b.x()) - std::atan2(a.y(), a.x())) * 180 / pi;
        // More than one turn: go on from the last angle.
        const double last = m_now.angle - m_from.angle;
        by += 360 * std::round((last - by) / 360);
        m.angle = m_from.angle + by;
        const double step = e.modifiers & Qt::ShiftModifier ? 15 : 1;
        m.angle = std::round(m.angle / step) * step;
    }
    show(m);
    emit m_view->toolSettingsChanged();
}

void AnimateTool::release(const ToolEvent&)
{
    const Mode mode = m_mode;
    m_mode = None;
    if (mode == None || !m_moved)
        return;
    finish(mode == Drag ? "Move Keyframe" : mode == Scale ? "Size Keyframe" : "Turn Keyframe");
}

void AnimateTool::numbersChanged(bool final)
{
    Layer* l = target();
    Document* d = doc();
    if (!l || d->refusesEdit(l)) {
        sync();
        return;
    }
    if (!m_numbers) {
        m_numbers = true;
        m_layer = l->id();
        m_from = m_now = Video::motion(d, l, Video::time(d));
    }
    // Only what was changed: the others keep their exact values.
    Motion m = m_now;
    auto take = [](double& v, int set) {
        if (whole(v) != set)
            v = set;
    };
    take(m.x, m_settings->moveX);
    take(m.y, m_settings->moveY);
    take(m.scale, m_settings->moveSize);
    take(m.angle, m_settings->moveTurn);
    take(m.opacity, m_settings->moveOpacity);
    show(m);
    if (!final)
        return;
    m_numbers = false;
    const bool same = m.x == m_from.x && m.y == m_from.y && m.scale == m_from.scale && m.angle == m_from.angle && m.opacity == m_from.opacity;
    if (same)
        Video::setPreview(d, 0, nullptr);
    else
        finish("Change Keyframe");
}

void AnimateTool::command(const QString& what)
{
    Layer* l = target();
    Document* d = doc();
    if (!l) {
        status("Choose a layer with a bar in the video timeline.");
        return;
    }
    const Video::Clip c = Video::clip(d, l);
    const double t = Video::time(d), near = 0.5 / Video::fps(d);
    if (what == "prev" || what == "next") {
        const bool on = what == "next";
        double to = -1;
        for (const Video::Key& k : c.keys) {
            const double at = c.start + k.t;
            if (on ? at > t + near && (to < 0 || at < to) : at < t - near && at > to)
                to = at;
        }
        if (to >= 0)
            Video::setTime(d, to);
        else
            status(c.keys.empty() ? "This layer has no keyframes yet." : on ? "This is the last keyframe." : "This is the first keyframe.");
        sync();
        return;
    }
    if (d->refusesEdit(l))
        return;
    if (what == "toggle") {
        const int at = Video::keyAt(d, l, t);
        if (at >= 0)
            Video::removeKey(d, l, at);
        else
            Video::setKey(d, l, t, Video::motion(d, l, t), "Add Keyframe");
    } else if (what == "ease") {
        // The stretch the playhead is in.
        std::vector<Video::Key> keys = c.keys;
        int at = -1;
        for (size_t i = 0; i < keys.size(); ++i)
            if (c.start + keys[i].t <= t + near)
                at = int(i);
        if (at < 0 && !keys.empty())
            at = 0;
        if (at >= 0 && int(keys[size_t(at)].ease) != m_settings->moveEase) {
            keys[size_t(at)].ease = Video::Ease(m_settings->moveEase);
            Video::setKeys(d, l, keys, "Keyframe Movement");
        }
    } else if (what == "clear") {
        if (!c.keys.empty())
            Video::setKeys(d, l, {}, "Clear Keyframes");
    } else if (what.startsWith("preset:")) {
        Video::applyPreset(d, l, what.mid(7).toInt());
        status("Press the space bar in the Timeline, or its play button, to see it.");
    }
    sync();
}

void AnimateTool::sync()
{
    const Layer* l = target();
    if (!l || m_mode != None || m_numbers)
        return;
    Document* d = doc();
    const double t = Video::time(d);
    const Motion m = Video::motion(d, l, t);
    const Video::Clip c = Video::clip(d, l);
    int ease = 0;
    for (const Video::Key& k : c.keys)
        if (c.start + k.t <= t + 0.5 / Video::fps(d))
            ease = int(k.ease);
    ToolSettings& s = *m_settings;
    const bool same = s.moveX == whole(m.x) && s.moveY == whole(m.y) && s.moveSize == whole(m.scale) && s.moveTurn == whole(m.angle)
                      && s.moveOpacity == whole(m.opacity) && s.moveEase == ease;
    s.moveX = whole(m.x);
    s.moveY = whole(m.y);
    s.moveSize = whole(m.scale);
    s.moveTurn = whole(m.angle);
    s.moveOpacity = whole(m.opacity);
    s.moveEase = ease;
    if (same)
        return;
    emit m_view->toolSettingsChanged();
    updateView();
}

bool AnimateTool::key(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape && m_mode != None) {
        m_mode = None;
        Video::setPreview(doc(), 0, nullptr);
        sync();
        return true;
    }
    int dx = 0, dy = 0;
    switch (e->key()) {
    case Qt::Key_Left: dx = -1; break;
    case Qt::Key_Right: dx = 1; break;
    case Qt::Key_Up: dy = -1; break;
    case Qt::Key_Down: dy = 1; break;
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
        if (Layer* l = target(); l && Video::keyAt(doc(), l, Video::time(doc())) >= 0)
            command("toggle");
        return true;
    default: return false;
    }
    Layer* l = target();
    if (!l || doc()->refusesEdit(l))
        return true;
    const int by = e->modifiers() & Qt::ShiftModifier ? 10 : 1;
    Motion m = Video::motion(doc(), l, Video::time(doc()));
    m.x += dx * by;
    m.y += dy * by;
    Video::setKey(doc(), l, Video::time(doc()), m, "Move Keyframe");
    sync();
    return true;
}

void AnimateTool::deactivate()
{
    if (m_mode != None || m_numbers)
        Video::setPreview(doc(), 0, nullptr);
    m_mode = None;
    m_numbers = false;
    m_hover = None;
}

QCursor AnimateTool::cursor() const
{
    switch (m_mode != None ? m_mode : m_hover) {
    case Drag: return Qt::SizeAllCursor;
    case Scale: return Qt::SizeFDiagCursor;
    case Turn: return Qt::PointingHandCursor;
    default: return Qt::ArrowCursor;
    }
}

void AnimateTool::paintOverlay(QPainter& p)
{
    const Layer* l = target();
    if (!l || l->adjustment)
        return;
    Document* d = doc();
    if (m_mode == None && !m_numbers) // the playhead or the layer may have changed
        QTimer::singleShot(0, m_view, [this, view = m_view] {
            if (view->tool() == ToolId::Animate)
                sync();
        });
    const double t = Video::time(d);
    const Video::Clip c = Video::clip(d, l);
    const bool live = m_mode != None || m_numbers;
    const Motion m = live ? m_now : Video::motion(d, l, t);
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const QColor blue(0x3d, 0xa5, 0xff), yellow(0xff, 0xc8, 0x3d);
    // The way it goes, with a dot per frame and a diamond per keyframe.
    if (c.keys.size() > 1) {
        const double from = c.keys.front().t, to = c.keys.back().t;
        const int steps = std::clamp(int((to - from) * Video::fps(d)), 2, 600);
        QPolygonF way;
        for (int i = 0; i <= steps; ++i) {
            const Motion at = Video::motionAt(c.keys, from + (to - from) * i / steps);
            way << m_view->imageToView(c.pivot + QPointF(at.x, at.y));
        }
        p.setPen(QPen(QColor(0, 0, 0, 120), 3));
        p.drawPolyline(way);
        p.setPen(QPen(yellow, 1.2));
        p.drawPolyline(way);
        p.setPen(Qt::NoPen);
        p.setBrush(yellow);
        for (int i = 0; i < way.size(); ++i)
            if (i == 0 || QLineF(way[i], way[i - 1]).length() > 3)
                p.drawEllipse(way[i], 1.6, 1.6);
        for (const Video::Key& k : c.keys) {
            const QPointF at = m_view->imageToView(c.pivot + QPointF(k.m.x, k.m.y));
            const bool here = std::fabs(c.start + k.t - t) < 0.5 / Video::fps(d);
            p.setPen(QPen(Qt::black, 1));
            p.setBrush(here ? QColor(0xff, 0x4d, 0x4d) : yellow);
            p.drawPolygon(QPolygonF{at + QPointF(0, -5), at + QPointF(5, 0), at + QPointF(0, 5), at + QPointF(-5, 0)});
        }
    }
    QPolygonF b;
    for (const QPointF& q : box(l, m))
        b << m_view->imageToView(q);
    p.setBrush(Qt::NoBrush);
    for (const QPen& pen : {QPen(QColor(0, 0, 0, 130), 3), QPen(blue, 1.4)}) {
        p.setPen(pen);
        p.drawPolygon(QPolygonF(b.mid(0, 4)));
        p.drawLine((b[0] + b[1]) / 2, b[4]);
    }
    p.setPen(QPen(blue, 1.4));
    p.setBrush(Qt::white);
    for (int i = 0; i < 4; ++i)
        p.drawRect(QRectF(b[i].x() - 4, b[i].y() - 4, 8, 8));
    p.drawEllipse(b[4], 5, 5);
    p.restore();
}
