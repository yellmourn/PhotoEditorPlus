#include "tools/PathTools.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "SmartGuides.h"

#include <QApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <functional>

namespace {
const QColor kPathColor(0x22, 0xa0, 0xff);
constexpr double kQuarterPi = 0.78539816339744830962;

QPointF lerp(const QPointF& a, const QPointF& b, double t) { return a + (b - a) * t; }

QPointF bezier(const PathPoint& a, const PathPoint& b, double t)
{
    const QPointF q0 = lerp(a.p, a.out, t), q1 = lerp(a.out, b.in, t), q2 = lerp(b.in, b.p, t);
    return lerp(lerp(q0, q1, t), lerp(q1, q2, t), t);
}

double dist(const QPointF& a, const QPointF& b) { return std::hypot(a.x() - b.x(), a.y() - b.y()); }

QTransform viewTransform(const CanvasView* v)
{
    const QPointF o = v->imageToView(QPointF(0, 0));
    QTransform t;
    t.translate(o.x(), o.y());
    t.scale(v->zoom(), v->zoom());
    return t;
}

// Shift: keep the line at 0/45/90 degrees.
QPointF constrain45(const QPointF& from, const QPointF& to)
{
    const QPointF d = to - from;
    const double len = std::hypot(d.x(), d.y());
    if (len < 1e-9)
        return to;
    const double a = std::round(std::atan2(d.y(), d.x()) / kQuarterPi) * kQuarterPi;
    return from + QPointF(std::cos(a), std::sin(a)) * len;
}
} // namespace

namespace PathEdit {

const PathList& paths(const Document* doc)
{
    static const PathList empty;
    return doc->root()->paths ? *doc->root()->paths : empty;
}

void setPaths(Document* doc, const PathList& list)
{
    doc->root()->paths = std::make_shared<PathList>(list);
    doc->notifyPathsChanged();
}

Target current(Document* doc)
{
    Target t;
    Layer* l = doc->activeLayer();
    if (l && l->shape) {
        t.kind = 1;
        t.layer = l;
        t.path = Shapes::current(*l).path;
        return t;
    }
    if (l && l->vmask) {
        t.kind = 3;
        t.layer = l;
        t.path = l->vmask->path;
        return t;
    }
    return selectedPath(doc);
}

Target selectedPath(Document* doc)
{
    Target t;
    const PathList& pl = paths(doc);
    if (pl.selected >= 0 && pl.selected < int(pl.paths.size())) {
        t.kind = 2;
        t.index = pl.selected;
        t.path = pl.paths[size_t(pl.selected)].path;
    }
    return t;
}

void store(Document* doc, const Target& t, const VectorPath& path, const QString& historyName)
{
    if ((t.kind == 1 || t.kind == 3) && t.layer && t.layer->isLocked(Layer::LockAll)) {
        if (!historyName.isEmpty())
            doc->refusesEdit(t.layer);
        return;
    }
    if (t.kind == 1 && t.layer) {
        ShapeData d = Shapes::current(*t.layer);
        const QRect before = t.layer->bounds();
        d.path = path;
        d.kind = 0; // edited by hand: no longer a live rectangle/ellipse
        Shapes::render(t.layer, d, doc->size());
        doc->refresh(before.united(t.layer->bounds()).intersected(QRect(QPoint(0, 0), doc->size())));
    } else if (t.kind == 3 && t.layer && t.layer->vmask) {
        // An edited path that isn't empty shows what's inside it (Reveal/Hide All only matter while empty).
        const bool invert = path.isEmpty() ? t.layer->vmask->invert : (t.layer->vmask->path.isEmpty() ? false : t.layer->vmask->invert);
        t.layer->vmask = VectorMask::make(path, invert, t.layer->vmask->enabled, t.layer->vmask->density,
                                             t.layer->vmask->feather);
        doc->refresh();
    } else if (t.kind == 2) {
        PathList pl = paths(doc);
        if (t.index >= 0 && t.index < int(pl.paths.size()))
            pl.paths[size_t(t.index)].path = path;
        setPaths(doc, pl);
    }
    if (!historyName.isEmpty())
        doc->commit(historyName);
}

Target workPath(Document* doc)
{
    PathList pl = paths(doc);
    if (pl.work < 0 || pl.work >= int(pl.paths.size())) {
        pl.paths.push_back({"Work Path", VectorPath()});
        pl.work = int(pl.paths.size()) - 1;
    }
    pl.selected = pl.work;
    setPaths(doc, pl);
    Target t;
    t.kind = 2;
    t.index = pl.work;
    t.path = pl.paths[size_t(pl.work)].path;
    return t;
}

Target newShapeLayer(Document* doc, const ToolSettings& s, const QString& name)
{
    auto layer = Layer::createPixelLayer(doc->nextLayerName(name), QImage());
    ShapeData d;
    d.fillEnabled = s.shapeFillEnabled;
    d.fill.type = FillData::Solid;
    d.fill.color = s.shapeFill.isValid() ? s.shapeFill : s.foreground;
    d.stroke.enabled = s.shapeStrokeEnabled;
    d.stroke.color = s.shapeStroke;
    d.stroke.width = s.shapeStrokeWidth;
    d.stroke.align = s.shapeStrokeAlign;
    Shapes::render(layer.get(), d, doc->size());
    Layer* l = doc->insertLayer(layer);
    Target t;
    t.kind = 1;
    t.layer = l;
    return t;
}

Hit hitTest(const CanvasView* view, const VectorPath& path, const QPointF& pos, const PointSet& handlesShown, bool anchorsOnly)
{
    const double tol = 6.0 / view->zoom();
    Hit best;
    double bestD = tol;
    for (int s = 0; s < int(path.subs.size()); ++s) {
        const SubPath& sp = path.subs[size_t(s)];
        for (int i = 0; i < int(sp.pts.size()); ++i) {
            const PathPoint& p = sp.pts[size_t(i)];
            if (handlesShown.count({s, i})) {
                if (p.in != p.p && dist(p.in, pos) < bestD) {
                    bestD = dist(p.in, pos);
                    best = {s, i, 1, 0};
                }
                if (p.out != p.p && dist(p.out, pos) < bestD) {
                    bestD = dist(p.out, pos);
                    best = {s, i, 2, 0};
                }
            }
            if (dist(p.p, pos) < bestD + 0.5 / view->zoom()) {
                bestD = dist(p.p, pos);
                best = {s, i, 0, 0};
            }
        }
    }
    if (best.part >= 0 || anchorsOnly)
        return best;
    // Segments.
    bestD = tol * 0.8;
    for (int s = 0; s < int(path.subs.size()); ++s) {
        const SubPath& sp = path.subs[size_t(s)];
        const int n = int(sp.pts.size());
        const int segs = sp.closed ? n : n - 1;
        for (int i = 0; i < segs; ++i) {
            const PathPoint& a = sp.pts[size_t(i)];
            const PathPoint& b = sp.pts[size_t((i + 1) % n)];
            for (int k = 1; k < 48; ++k) {
                const double t = k / 48.0;
                const double d = dist(bezier(a, b, t), pos);
                if (d < bestD) {
                    bestD = d;
                    best = {s, i, 3, t};
                }
            }
        }
    }
    if (best.part >= 0)
        return best;
    for (int s = int(path.subs.size()) - 1; s >= 0; --s)
        if (path.subs[size_t(s)].closed && path.outline(s).contains(pos))
            return {s, -1, 4, 0};
    return best;
}

int insertPoint(VectorPath& path, int sub, int seg, double t)
{
    SubPath& sp = path.subs[size_t(sub)];
    const int n = int(sp.pts.size());
    PathPoint& a = sp.pts[size_t(seg)];
    PathPoint& b = sp.pts[size_t((seg + 1) % n)];
    PathPoint np;
    if (a.out == a.p && b.in == b.p) {
        np.p = lerp(a.p, b.p, t);
        np.in = np.out = np.p;
    } else {
        const QPointF q0 = lerp(a.p, a.out, t), q1 = lerp(a.out, b.in, t), q2 = lerp(b.in, b.p, t);
        const QPointF r0 = lerp(q0, q1, t), r1 = lerp(q1, q2, t);
        a.out = q0;
        b.in = q2;
        np.in = r0;
        np.out = r1;
        np.p = lerp(r0, r1, t);
        np.smooth = true;
    }
    sp.pts.insert(sp.pts.begin() + seg + 1, np);
    return seg + 1;
}

void autoCurve(SubPath& s, int around)
{
    const int n = int(s.pts.size());
    for (int i = 0; i < n; ++i) {
        if (around >= 0) {
            int d = std::abs(i - around);
            if (s.closed)
                d = std::min(d, n - d);
            if (d > 1)
                continue;
        }
        PathPoint& p = s.pts[size_t(i)];
        const bool hasPrev = i > 0 || (s.closed && n > 2), hasNext = i + 1 < n || (s.closed && n > 2);
        p.in = p.out = p.p;
        if (!p.smooth || !hasPrev || !hasNext)
            continue;
        const QPointF a = p.p - s.pts[size_t((i + n - 1) % n)].p, b = s.pts[size_t((i + 1) % n)].p - p.p;
        const double la = std::hypot(a.x(), a.y()), lb = std::hypot(b.x(), b.y());
        if (la < 1e-6 || lb < 1e-6)
            continue;
        // The tangent of the arc through the three points; handle lengths as for a circle.
        QPointF t = a / la * lb + b / lb * la;
        const double lt = std::hypot(t.x(), t.y());
        if (lt < 1e-6)
            continue;
        t /= lt;
        auto length = [&](const QPointF& chord, double l) {
            const double c = (chord.x() * t.x() + chord.y() * t.y()) / l;
            return l / 3 * std::min(2.0, 2 / (1 + std::max(-0.5, c)));
        };
        p.in = p.p - t * length(a, la);
        p.out = p.p + t * length(b, lb);
    }
}

void draw(QPainter& p, const CanvasView* view, const VectorPath& path, const PointSet& selected, bool anchors)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const QTransform t = viewTransform(view);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(kPathColor, 1));
    for (int s = 0; s < int(path.subs.size()); ++s)
        p.drawPath(t.map(path.outline(s)));
    if (anchors) {
        for (int s = 0; s < int(path.subs.size()); ++s) {
            const SubPath& sp = path.subs[size_t(s)];
            for (int i = 0; i < int(sp.pts.size()); ++i) {
                const PathPoint& pt = sp.pts[size_t(i)];
                const QPointF v = t.map(pt.p);
                const bool sel = selected.count({s, i});
                if (sel) {
                    p.setPen(QPen(kPathColor, 1));
                    for (const QPointF& h : {pt.in, pt.out}) {
                        if (h == pt.p)
                            continue;
                        const QPointF hv = t.map(h);
                        p.drawLine(v, hv);
                        p.setBrush(kPathColor);
                        p.drawEllipse(hv, 2.5, 2.5);
                        p.setBrush(Qt::NoBrush);
                    }
                }
                p.setPen(QPen(kPathColor, 1));
                p.setBrush(sel ? QBrush(kPathColor) : QBrush(Qt::white));
                p.drawRect(QRectF(v.x() - 3, v.y() - 3, 6, 6));
            }
        }
    }
    p.restore();
}

} // namespace PathEdit

using namespace PathEdit;

// ------------------------------------------------------------------ Pen tool

void PenTool::commitEdit(const QString& name)
{
    store(doc(), m_target, m_target.path, name);
    updateView();
}

void PenTool::pressCurvature(const ToolEvent& e)
{
    Document* d = doc();
    const bool twice = m_clickTimer.isValid() && m_clickTimer.elapsed() < QApplication::doubleClickInterval()
                       && dist(m_lastClick, e.pos) * m_view->zoom() < 6;
    m_clickTimer.start();
    m_lastClick = e.pos;
    m_curveNew = false;
    const Hit h = m_target.valid() ? hitTest(m_view, m_target.path, e.pos, {}) : Hit();
    if (h.part == 0) {
        SubPath& sp = m_target.path.subs[size_t(h.sub)];
        PathPoint& p = sp.pts[size_t(h.pt)];
        m_selected = {{h.sub, h.pt}};
        if (twice || (e.modifiers & Qt::AltModifier)) { // corner <-> curve
            p.smooth = !p.smooth;
            autoCurve(sp, h.pt);
            m_clickTimer.invalidate();
            commitEdit("Convert Point");
            return;
        }
        const int last = int(sp.pts.size()) - 1;
        if (m_drawing == h.sub && h.pt == 0 && last >= 2 && !sp.closed) {
            sp.closed = true;
            autoCurve(sp);
            m_drawing = -1;
            commitEdit("Close Path");
            return;
        }
        if (m_drawing != h.sub && !sp.closed && (h.pt == 0 || h.pt == last)) {
            // Pick up an open end and go on drawing from it.
            if (h.pt == 0 && last > 0) {
                std::reverse(sp.pts.begin(), sp.pts.end());
                for (PathPoint& q : sp.pts)
                    std::swap(q.in, q.out);
            }
            m_drawing = h.sub;
            m_selected = {{h.sub, last}};
            m_sub = h.sub;
            m_pt = last;
        } else {
            m_sub = h.sub;
            m_pt = h.pt;
        }
        m_drag = CurveMove;
        updateView();
        return;
    }
    if (h.part == 3) {
        m_pt = insertPoint(m_target.path, h.sub, h.pt, h.t);
        m_sub = h.sub;
        m_target.path.subs[size_t(m_sub)].pts[size_t(m_pt)].smooth = true;
        m_selected = {{m_sub, m_pt}};
        m_curveNew = true;
        m_drag = CurveMove;
        updateView();
        return;
    }
    if (m_drawing < 0) {
        if (m_target.valid() && m_target.kind == 1 && (m_settings->shapeMode != 0 || m_settings->pathOp == 0))
            m_target = Target();
        if (!m_target.valid())
            m_target = m_settings->shapeMode == 0 ? newShapeLayer(d, *m_settings, "Shape") : workPath(d);
        SubPath sp;
        sp.op = m_target.path.subs.empty() ? 0 : m_settings->pathOp;
        m_target.path.subs.push_back(sp);
        m_drawing = int(m_target.path.subs.size()) - 1;
        status("Click to add points and the line curves through them. Double-click for a corner. Drag points to move "
               "them, click the first point to close, Enter or Esc to finish.");
    }
    SubPath& sp = m_target.path.subs[size_t(m_drawing)];
    sp.pts.push_back(PathPoint{e.pos, e.pos, e.pos, !(e.modifiers & Qt::AltModifier)});
    m_sub = m_drawing;
    m_pt = int(sp.pts.size()) - 1;
    autoCurve(sp, m_pt);
    m_selected = {{m_sub, m_pt}};
    m_curveNew = true;
    m_drag = CurveMove;
    updateView();
}

void PenTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    // Pick up the current target again (undo may have changed it). Path mode works on paths, not shape layers.
    const Target t = liveTarget();
    if (!t.valid() || t.kind != m_target.kind || t.layer != m_target.layer || t.index != m_target.index) {
        m_target = t;
        m_drawing = -1;
        m_selected.clear();
    } else {
        m_target.path = t.path;
    }
    if (m_drawing >= int(m_target.path.subs.size()))
        m_drawing = -1;
    m_press = e.pos;
    m_moved = false;
    const int variant = m_settings->penVariant;
    if (variant == 5 && !(e.modifiers & Qt::ControlModifier)) {
        pressCurvature(e);
        return;
    }
    const bool directSelect = e.modifiers & Qt::ControlModifier;
    const bool convert = variant == 4 || (e.modifiers & Qt::AltModifier);
    const Hit h = m_target.valid() ? hitTest(m_view, m_target.path, e.pos, m_selected) : Hit();

    if (directSelect) {
        if (h.part == 0 || h.part == 1 || h.part == 2) {
            m_sub = h.sub;
            m_pt = h.pt;
            m_handle = h.part;
            m_drag = h.part == 0 ? MoveAnchor : MoveHandle;
            if (!(e.modifiers & Qt::ShiftModifier) && !m_selected.count({h.sub, h.pt}))
                m_selected.clear();
            m_selected.insert({h.sub, h.pt});
        } else {
            m_selected.clear();
        }
        updateView();
        return;
    }
    if (convert && m_target.valid() && (h.part == 0 || h.part == 1 || h.part == 2)) {
        m_sub = h.sub;
        m_pt = h.pt;
        m_handle = h.part;
        m_selected = {{h.sub, h.pt}};
        m_drag = h.part == 0 ? Convert : MoveHandle;
        if (h.part != 0) {
            // Dragging one handle with Alt/Convert breaks the pair.
            m_target.path.subs[size_t(h.sub)].pts[size_t(h.pt)].smooth = false;
        }
        updateView();
        return;
    }
    if (variant == 2) { // add anchor
        if (h.part == 3) {
            const int np = insertPoint(m_target.path, h.sub, h.pt, h.t);
            m_selected = {{h.sub, np}};
            commitEdit("Add Anchor Point");
        } else {
            status("Click on a path segment to add an anchor point.");
        }
        return;
    }
    if (variant == 3) { // delete anchor
        if (h.part == 0) {
            auto& pts = m_target.path.subs[size_t(h.sub)].pts;
            pts.erase(pts.begin() + h.pt);
            if (pts.empty())
                m_target.path.subs.erase(m_target.path.subs.begin() + h.sub);
            m_selected.clear();
            commitEdit("Delete Anchor Point");
        } else {
            status("Click on an anchor point to delete it.");
        }
        return;
    }
    if (variant == 4)
        return;

    // Starting a new path: shape layer or work path, as set in the options bar.
    auto ensureTarget = [this, d] {
        // Shape mode with "New Layer" starts a fresh shape layer; Path mode never draws into a shape layer.
        if (m_target.valid() && m_target.kind == 1
            && (m_settings->shapeMode != 0 || m_settings->pathOp == 0))
            m_target = Target();
        if (m_target.valid())
            return;
        if (m_settings->shapeMode == 0)
            m_target = newShapeLayer(d, *m_settings, "Shape");
        else
            m_target = workPath(d);
    };

    if (variant == 1) { // freeform pen
        ensureTarget();
        m_free = QPolygonF({e.pos});
        m_drag = Freeform;
        return;
    }

    // Pen tool.
    if (m_drawing >= 0) {
        SubPath& sp = m_target.path.subs[size_t(m_drawing)];
        if (sp.pts.size() >= 2 && h.part == 0 && h.sub == m_drawing && h.pt == 0) {
            sp.closed = true;
            m_sub = m_drawing;
            m_pt = 0;
            m_drag = CloseHandles;
            m_drawing = -1;
            updateView();
            return;
        }
        QPointF p = e.pos;
        if ((e.modifiers & Qt::ShiftModifier) && !sp.pts.empty())
            p = constrain45(sp.pts.back().p, p);
        sp.pts.push_back(PathPoint{p, p, p, false});
        m_sub = m_drawing;
        m_pt = int(sp.pts.size()) - 1;
        m_selected = {{m_sub, m_pt}};
        m_drag = NewHandles;
        updateView();
        return;
    }
    // Not drawing: continue an open end, auto add / delete, or start a new sub-path.
    if (h.part == 0) {
        SubPath& sp = m_target.path.subs[size_t(h.sub)];
        const bool end = !sp.closed && (h.pt == 0 || h.pt == int(sp.pts.size()) - 1);
        if (end) {
            if (h.pt == 0 && sp.pts.size() > 1) {
                std::reverse(sp.pts.begin(), sp.pts.end());
                for (PathPoint& q : sp.pts)
                    std::swap(q.in, q.out);
            }
            m_drawing = h.sub;
            m_selected = {{h.sub, int(sp.pts.size()) - 1}};
            status("Continuing the path. Click to add points; Enter or Esc ends it.");
            updateView();
            return;
        }
        sp.pts.erase(sp.pts.begin() + h.pt);
        if (sp.pts.empty())
            m_target.path.subs.erase(m_target.path.subs.begin() + h.sub);
        m_selected.clear();
        commitEdit("Delete Anchor Point");
        return;
    }
    if (h.part == 3) {
        const int np = insertPoint(m_target.path, h.sub, h.pt, h.t);
        m_selected = {{h.sub, np}};
        commitEdit("Add Anchor Point");
        return;
    }
    ensureTarget();
    SubPath sp;
    sp.op = m_target.path.subs.empty() ? 0 : m_settings->pathOp;
    sp.pts.push_back(PathPoint{e.pos, e.pos, e.pos, false});
    m_target.path.subs.push_back(sp);
    m_drawing = int(m_target.path.subs.size()) - 1;
    m_sub = m_drawing;
    m_pt = 0;
    m_selected = {{m_sub, 0}};
    m_drag = NewHandles;
    status("Click to add corner points, drag to make curves. Click the first point to close; Enter or Esc to finish.");
    updateView();
}

void PenTool::move(const ToolEvent& e)
{
    m_hover = e.pos;
    m_hoverValid = true;
    if (m_drag == None) {
        updateView();
        return;
    }
    if (dist(e.pos, m_press) * m_view->zoom() > 2)
        m_moved = true;
    if (m_drag == Freeform) {
        if (dist(m_free.last(), e.pos) * m_view->zoom() >= 2)
            m_free << e.pos;
        updateView();
        return;
    }
    if (m_sub < 0 || m_sub >= int(m_target.path.subs.size()))
        return;
    auto& pts = m_target.path.subs[size_t(m_sub)].pts;
    if (m_pt < 0 || m_pt >= int(pts.size()))
        return;
    PathPoint& p = pts[size_t(m_pt)];
    QPointF pos = e.pos;
    switch (m_drag) {
    case NewHandles:
    case Convert:
        if (!m_moved)
            break;
        if (e.modifiers & Qt::ShiftModifier)
            pos = constrain45(p.p, pos);
        p.out = pos;
        p.in = 2 * p.p - pos;
        p.smooth = true;
        break;
    case CloseHandles:
        // Dragging on the first point when closing shapes the curve coming into it.
        if (!m_moved)
            break;
        p.in = 2 * p.p - pos;
        p.out = pos;
        p.smooth = true;
        break;
    case MoveAnchor: {
        const QPointF delta = pos - m_press;
        m_press = pos;
        for (const auto& sel : m_selected) {
            if (sel.first >= int(m_target.path.subs.size()) || sel.second >= int(m_target.path.subs[size_t(sel.first)].pts.size()))
                continue;
            PathPoint& q = m_target.path.subs[size_t(sel.first)].pts[size_t(sel.second)];
            q.p += delta;
            q.in += delta;
            q.out += delta;
        }
        break;
    }
    case CurveMove:
        if (!m_moved)
            break;
        p.p = pos;
        autoCurve(m_target.path.subs[size_t(m_sub)], m_pt);
        break;
    case MoveHandle: {
        QPointF& h = m_handle == 1 ? p.in : p.out;
        QPointF& other = m_handle == 1 ? p.out : p.in;
        h = pos;
        if (p.smooth && !(e.modifiers & Qt::AltModifier)) {
            // Keep the opposite handle in line (same length it had).
            const double len = dist(other, p.p);
            const QPointF dir = p.p - h;
            const double dl = std::hypot(dir.x(), dir.y());
            if (dl > 1e-9)
                other = p.p + dir / dl * len;
        } else {
            p.smooth = false;
        }
        break;
    }
    default:
        break;
    }
    store(doc(), m_target, m_target.path, QString());
    updateView();
}

void PenTool::release(const ToolEvent& e)
{
    Q_UNUSED(e);
    const Drag was = m_drag;
    m_drag = None;
    if (was == None)
        return;
    if (was == Freeform) {
        if (m_free.size() >= 2) {
            VectorPath fp = VectorPath::fromOutline([this] {
                QPainterPath pp;
                pp.addPolygon(m_free);
                return pp;
            }(), 1.5 / std::min(1.0, m_view->zoom()));
            SubPath sp;
            // fromOutline closes loops; a freeform stroke stays open unless it ends at its start.
            const bool closeIt = dist(m_free.first(), m_free.last()) * m_view->zoom() < 8;
            if (!fp.subs.empty())
                sp = fp.subs.front();
            if (sp.pts.size() < 2) {
                sp.pts.clear();
                for (const QPointF& q : m_free)
                    sp.pts.push_back(PathPoint{q, q, q, false});
            }
            sp.closed = closeIt;
            sp.op = m_target.path.subs.empty() ? 0 : m_settings->pathOp;
            m_target.path.subs.push_back(sp);
            commitEdit("Freeform Pen");
        }
        m_free.clear();
        return;
    }
    if (was == Convert && !m_moved) {
        // Click on a smooth point: make it a sharp corner.
        PathPoint& p = m_target.path.subs[size_t(m_sub)].pts[size_t(m_pt)];
        p.in = p.out = p.p;
        p.smooth = false;
    }
    if (was == CurveMove && !m_curveNew && !m_moved)
        return; // only picked a point
    const char* names[] = {"", "Add Anchor Point", "Drag Anchor Point", "Drag Direction Point", "Convert Point", "", "Close Path",
                           m_curveNew ? "Add Anchor Point" : "Drag Anchor Point"};
    commitEdit(names[was]);
}

bool PenTool::key(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter || e->key() == Qt::Key_Escape) {
        if (m_drawing >= 0) {
            m_drawing = -1;
            m_selected.clear();
            updateView();
            return true;
        }
        return false;
    }
    if ((e->key() == Qt::Key_Backspace || e->key() == Qt::Key_Delete) && m_settings->penVariant == 5 && m_target.valid()
        && m_selected.size() == 1) {
        const auto [s, i] = *m_selected.begin();
        if (s < int(m_target.path.subs.size()) && i < int(m_target.path.subs[size_t(s)].pts.size())) {
            SubPath& sp = m_target.path.subs[size_t(s)];
            sp.pts.erase(sp.pts.begin() + i);
            m_selected.clear();
            if (sp.pts.empty()) {
                m_target.path.subs.erase(m_target.path.subs.begin() + s);
                m_drawing = -1;
            } else {
                autoCurve(sp, std::min(i, int(sp.pts.size()) - 1));
                if (i > 0)
                    autoCurve(sp, i - 1);
                if (m_drawing == s)
                    m_selected = {{s, int(sp.pts.size()) - 1}};
            }
            commitEdit("Delete Anchor Point");
            return true;
        }
    }
    if ((e->key() == Qt::Key_Backspace || e->key() == Qt::Key_Delete) && m_drawing >= 0 && m_target.valid()) {
        auto& pts = m_target.path.subs[size_t(m_drawing)].pts;
        if (!pts.empty())
            pts.pop_back();
        if (pts.empty()) {
            m_target.path.subs.erase(m_target.path.subs.begin() + m_drawing);
            m_drawing = -1;
        }
        commitEdit("Delete Anchor Point");
        return true;
    }
    return false;
}

Target PenTool::liveTarget() const
{
    Document* d = const_cast<PenTool*>(this)->doc();
    Target t = current(d);
    // Path mode works on paths: while drawing a path, a selected shape layer doesn't take over.
    if (m_settings->shapeMode != 0 && t.kind == 1 && m_target.kind == 2)
        t = selectedPath(d);
    return t;
}

void PenTool::paintOverlay(QPainter& p)
{
    const Target t = liveTarget();
    if (t.valid() && (t.kind != m_target.kind || t.layer != m_target.layer || t.index != m_target.index))
        m_drawing = -1;
    if (!t.valid() && m_drag != Freeform)
        return;
    const VectorPath& path = m_drag != None ? m_target.path : t.path;
    draw(p, m_view, path, m_settings->penVariant == 5 ? PointSet() : m_selected, true);
    if (m_settings->penVariant == 5 && m_selected.size() == 1) { // the picked point, without handles
        const auto [s, i] = *m_selected.begin();
        if (s < int(path.subs.size()) && i < int(path.subs[size_t(s)].pts.size())) {
            const QPointF v = m_view->imageToView(path.subs[size_t(s)].pts[size_t(i)].p);
            p.fillRect(QRectF(v.x() - 3, v.y() - 3, 6, 6), kPathColor);
        }
    }
    // Rubber band from the last point to the cursor while drawing.
    if (m_drawing >= 0 && m_drag == None && m_hoverValid && m_settings->penRubberBand
        && m_drawing < int(path.subs.size()) && !path.subs[size_t(m_drawing)].pts.empty()) {
        const PathPoint& last = path.subs[size_t(m_drawing)].pts.back();
        QPainterPath seg;
        if (m_settings->penVariant == 5) {
            // How the curve would run with a point here.
            VectorPath preview;
            preview.subs = {path.subs[size_t(m_drawing)]};
            SubPath& sp = preview.subs[0];
            sp.pts.push_back(PathPoint{m_hover, m_hover, m_hover, true});
            autoCurve(sp, int(sp.pts.size()) - 1);
            if (sp.pts.size() > 3)
                sp.pts.erase(sp.pts.begin(), sp.pts.end() - 3);
            seg = preview.outline(0);
        } else {
            seg.moveTo(last.p);
            seg.cubicTo(last.out, m_hover, m_hover);
        }
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(0x22, 0xa0, 0xff, 160), 1, Qt::DashLine));
        p.drawPath(viewTransform(m_view).map(seg));
        p.restore();
    }
    if (m_drag == Freeform && m_free.size() > 1) {
        p.save();
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(0x22, 0xa0, 0xff), 1));
        p.drawPolyline(viewTransform(m_view).map(m_free));
        p.restore();
    }
}

QCursor PenTool::cursor() const
{
    return Qt::CrossCursor;
}

void PenTool::deactivate()
{
    m_drawing = -1;
    m_drag = None;
    m_selected.clear();
}

// ------------------------------------------------------------------ Path / Direct Selection

void PathSelectTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    m_target = current(d);
    m_press = m_last = e.pos;
    m_moved = false;
    m_band = false;
    m_handleSub = -1;
    Hit h = m_target.valid() ? hitTest(m_view, m_target.path, e.pos, m_points) : Hit();
    if (h.part < 0) {
        // Maybe a click on another shape layer: select it.
        Layer* hit = nullptr;
        std::function<void(Layer*)> walk = [&](Layer* g) {
            for (const auto& c : g->children) {
                if (!c->visible)
                    continue;
                if (c->isGroup)
                    walk(c.get());
                else if (c->shape && Shapes::current(*c).path.toPainterPath().contains(e.pos))
                    hit = c.get();
            }
        };
        walk(d->root());
        if (hit && hit != m_target.layer) {
            d->setActiveLayer(hit);
            m_target = current(d);
            m_subs.clear();
            m_points.clear();
            h = hitTest(m_view, m_target.path, e.pos, m_points);
        }
    }
    if (!m_target.valid()) {
        status("Select a shape layer, or a path in the Paths panel, to edit it.");
        return;
    }
    if ((m_target.kind == 1 || m_target.kind == 3) && d->refusesEdit(m_target.layer))
        return;
    m_before = m_target.path;
    const bool add = e.modifiers & Qt::ShiftModifier;
    if (!direct()) {
        if (h.part >= 0) {
            if (!add && !m_subs.count(h.sub))
                m_subs.clear();
            m_subs.insert(h.sub);
            if ((e.modifiers & Qt::AltModifier)) {
                // Alt-drag copies the selected sub-paths.
                std::set<int> copies;
                for (int s : m_subs) {
                    m_target.path.subs.push_back(m_target.path.subs[size_t(s)]);
                    copies.insert(int(m_target.path.subs.size()) - 1);
                }
                m_subs = copies;
            }
            m_dragging = true;
        } else {
            m_subs.clear();
        }
        updateView();
        return;
    }
    // Direct selection.
    if (h.part == 1 || h.part == 2) {
        m_handleSub = h.sub;
        m_handlePt = h.pt;
        m_handle = h.part;
        m_dragging = true;
    } else if (h.part == 0) {
        if (add && m_points.count({h.sub, h.pt})) {
            m_points.erase({h.sub, h.pt});
        } else {
            if (!add && !m_points.count({h.sub, h.pt}))
                m_points.clear();
            m_points.insert({h.sub, h.pt});
        }
        m_dragging = true;
    } else if (h.part == 3) {
        // A segment: select both ends and drag them together.
        if (!add)
            m_points.clear();
        const int n = int(m_target.path.subs[size_t(h.sub)].pts.size());
        m_points.insert({h.sub, h.pt});
        m_points.insert({h.sub, (h.pt + 1) % n});
        m_dragging = true;
    } else if (h.part == 4) {
        if (!add)
            m_points.clear();
        for (int i = 0; i < int(m_target.path.subs[size_t(h.sub)].pts.size()); ++i)
            m_points.insert({h.sub, i});
        m_dragging = true;
    } else {
        if (!add)
            m_points.clear();
        m_band = true;
        m_dragging = true;
    }
    updateView();
}

void PathSelectTool::moveSelection(const QPointF& delta)
{
    if (!direct()) {
        for (int s : m_subs)
            if (s < int(m_target.path.subs.size()))
                for (PathPoint& p : m_target.path.subs[size_t(s)].pts) {
                    p.p += delta;
                    p.in += delta;
                    p.out += delta;
                }
        return;
    }
    for (const auto& sel : m_points) {
        if (sel.first >= int(m_target.path.subs.size()) || sel.second >= int(m_target.path.subs[size_t(sel.first)].pts.size()))
            continue;
        PathPoint& p = m_target.path.subs[size_t(sel.first)].pts[size_t(sel.second)];
        p.p += delta;
        p.in += delta;
        p.out += delta;
    }
}

void PathSelectTool::move(const ToolEvent& e)
{
    if (!m_dragging)
        return;
    if (dist(e.pos, m_press) * m_view->zoom() > 2)
        m_moved = true;
    if (!m_moved)
        return;
    if (m_band) {
        m_last = e.pos;
        updateView();
        return;
    }
    QPointF pos = e.pos;
    if (m_handleSub >= 0) {
        PathPoint& p = m_target.path.subs[size_t(m_handleSub)].pts[size_t(m_handlePt)];
        QPointF& h = m_handle == 1 ? p.in : p.out;
        QPointF& other = m_handle == 1 ? p.out : p.in;
        h = pos;
        if (p.smooth && !(e.modifiers & Qt::AltModifier)) {
            const double len = dist(other, p.p);
            const QPointF dir = p.p - h;
            const double dl = std::hypot(dir.x(), dir.y());
            if (dl > 1e-9)
                other = p.p + dir / dl * len;
        } else {
            p.smooth = false;
        }
    } else {
        if (e.modifiers & Qt::ShiftModifier)
            pos = constrain45(m_press, pos);
        moveSelection(pos - m_last);
        m_last = pos;
    }
    store(doc(), m_target, m_target.path, QString());
    updateView();
}

void PathSelectTool::release(const ToolEvent&)
{
    if (!m_dragging)
        return;
    m_dragging = false;
    if (m_band) {
        m_band = false;
        if (m_moved) {
            const QRectF r = QRectF(m_press, m_last).normalized();
            for (int s = 0; s < int(m_target.path.subs.size()); ++s)
                for (int i = 0; i < int(m_target.path.subs[size_t(s)].pts.size()); ++i)
                    if (r.contains(m_target.path.subs[size_t(s)].pts[size_t(i)].p))
                        m_points.insert({s, i});
        }
        updateView();
        return;
    }
    if (m_moved || m_target.path.subs.size() != m_before.subs.size())
        store(doc(), m_target, m_target.path, direct() ? "Drag Anchor Point" : "Move Path");
    updateView();
}

bool PathSelectTool::key(QKeyEvent* e)
{
    Document* d = doc();
    m_target = current(d);
    if (!m_target.valid())
        return false;
    QPointF delta;
    const double step = (e->modifiers() & Qt::ShiftModifier) ? 10 : 1;
    switch (e->key()) {
    case Qt::Key_Left: delta = QPointF(-step, 0); break;
    case Qt::Key_Right: delta = QPointF(step, 0); break;
    case Qt::Key_Up: delta = QPointF(0, -step); break;
    case Qt::Key_Down: delta = QPointF(0, step); break;
    case Qt::Key_Delete:
    case Qt::Key_Backspace: {
        if (!direct() && !m_subs.empty()) {
            std::vector<SubPath> keep;
            for (int s = 0; s < int(m_target.path.subs.size()); ++s)
                if (!m_subs.count(s))
                    keep.push_back(m_target.path.subs[size_t(s)]);
            m_target.path.subs = keep;
            m_subs.clear();
            store(d, m_target, m_target.path, "Delete Path");
            updateView();
            return true;
        }
        if (direct() && !m_points.empty()) {
            for (auto it = m_points.rbegin(); it != m_points.rend(); ++it) {
                auto& pts = m_target.path.subs[size_t(it->first)].pts;
                if (it->second < int(pts.size()))
                    pts.erase(pts.begin() + it->second);
            }
            m_target.path.subs.erase(std::remove_if(m_target.path.subs.begin(), m_target.path.subs.end(),
                                                    [](const SubPath& s) { return s.pts.empty(); }),
                                     m_target.path.subs.end());
            m_points.clear();
            store(d, m_target, m_target.path, "Delete Anchor Point");
            updateView();
            return true;
        }
        return false;
    }
    default: return false;
    }
    if ((!direct() && m_subs.empty()) || (direct() && m_points.empty()))
        return false;
    moveSelection(delta);
    store(d, m_target, m_target.path, "Nudge Path");
    updateView();
    return true;
}

void PathSelectTool::paintOverlay(QPainter& p)
{
    const Target t = m_dragging ? m_target : current(doc());
    if (!t.valid())
        return;
    if (!direct()) {
        // Selected sub-paths show all their anchors filled.
        PointSet all;
        for (int s : m_subs)
            if (s < int(t.path.subs.size()))
                for (int i = 0; i < int(t.path.subs[size_t(s)].pts.size()); ++i)
                    all.insert({s, i});
        draw(p, m_view, t.path, all, !m_subs.empty());
    } else {
        draw(p, m_view, t.path, m_points, true);
    }
    if (m_band && m_moved) {
        p.save();
        p.setPen(QPen(QColor(0x22, 0xa0, 0xff), 1, Qt::DashLine));
        p.drawRect(QRectF(m_view->imageToView(m_press), m_view->imageToView(m_last)).normalized());
        p.restore();
    }
}

// ------------------------------------------------------------------ Shape tools

VectorPath ShapeTool::shapeFor(const ToolSettings& s, const QPointF& a, const QPointF& b, QRectF* box)
{
    const QRectF r = QRectF(a, b).normalized();
    if (box)
        *box = r;
    switch (s.shapeKind) {
    case 2: return Shapes::ellipse(r);
    case 3: return Shapes::triangle(r);
    case 4: return Shapes::polygon(r, s.polygonSides, s.starRatio);
    case 5: return Shapes::line(a, b, s.lineWeight);
    case 6: return Shapes::custom(s.customShape, r);
    default: return Shapes::rectangle(r, s.shapeRadius);
    }
}

QPointF ShapeTool::endPoint(const ToolEvent& e) const
{
    QPointF end = e.pos;
    if (e.modifiers & Qt::ShiftModifier) {
        if (m_settings->shapeKind == 5) {
            end = constrain45(m_start, end);
        } else {
            const QPointF d = end - m_start;
            // Equal sides, or a custom shape's own proportions.
            const double k = m_settings->shapeKind == 6 ? Shapes::customAspect(m_settings->customShape) : 1.0;
            const double m = std::max(std::abs(d.x()) / k, std::abs(d.y()));
            end = m_start + QPointF(d.x() < 0 ? -m * k : m * k, d.y() < 0 ? -m : m);
        }
    }
    return end;
}

void ShapeTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    m_dragging = true;
    m_start = m_end = e.pos;
    m_mods = e.modifiers;
}

void ShapeTool::move(const ToolEvent& e)
{
    if (!m_dragging)
        return;
    m_end = endPoint(e);
    m_mods = e.modifiers;
    updateView();
}

void ShapeTool::release(const ToolEvent& e)
{
    if (!m_dragging)
        return;
    m_dragging = false;
    m_end = endPoint(e);
    QPointF a = m_start, b = m_end;
    if ((e.modifiers & Qt::AltModifier) && m_settings->shapeKind != 5) {
        // Alt: draw from the centre.
        a = m_start - (m_end - m_start);
    }
    if (QLineF(a, b).length() * m_view->zoom() < 3) {
        updateView();
        return;
    }
    Document* d = doc();
    QRectF box;
    const VectorPath shape = shapeFor(*m_settings, a, b, &box);
    static const char* names[] = {"Shape", "Rectangle", "Ellipse", "Triangle", "Polygon", "Line", "Shape"};
    const QString name = names[std::clamp(m_settings->shapeKind, 0, 6)];
    if (m_settings->shapeMode == 2) {
        // Pixels: fill straight onto the active layer.
        Layer* l = ToolUtil::paintableLayer(m_view, d);
        if (!l)
            return;
        ToolUtil::ensureCoversCanvas(l, d->size());
        Shapes::fillPath(l->image, l->offset, shape.toPainterPath(), m_settings->foreground);
        d->refresh();
        d->commit(name + " Tool");
        updateView();
        return;
    }
    Target t = current(d);
    const bool combine = m_settings->pathOp != 0 || (m_settings->shapeMode == 1);
    if (m_settings->shapeMode == 1) {
        if (t.kind != 2)
            t = workPath(d);
    } else if (!(t.kind == 1 && m_settings->pathOp != 0)) {
        t = newShapeLayer(d, *m_settings, name);
        t.path = VectorPath();
    }
    VectorPath path = t.path;
    const int joinOp = (combine && !path.subs.empty()) ? m_settings->pathOp : 0;
    bool firstSub = true;
    for (SubPath sp : shape.subs) {
        if (firstSub || sp.op == 0) // (custom shapes with holes keep how their parts combine)
            sp.op = joinOp;
        firstSub = false;
        path.subs.push_back(sp);
    }
    if (t.kind == 1) {
        if (d->refusesEdit(t.layer))
            return;
        ShapeData sd = Shapes::current(*t.layer);
        const bool fresh = sd.path.isEmpty();
        sd.path = path;
        if (fresh) {
            // A brand-new shape keeps its live properties (Properties panel can resize it).
            sd.kind = m_settings->shapeKind <= 5 ? m_settings->shapeKind : 0;
            sd.box = box;
            sd.radius = m_settings->shapeRadius;
            sd.sides = m_settings->polygonSides;
            sd.starRatio = m_settings->starRatio;
            sd.lineWeight = m_settings->lineWeight;
        } else {
            sd.kind = 0;
        }
        Shapes::render(t.layer, sd, d->size());
        d->refresh();
        d->commit(fresh ? QString("New %1 Layer").arg(name) : QString("Combine Shapes"));
    } else {
        store(d, t, path, name + " Path");
    }
    updateView();
}

void ShapeTool::paintOverlay(QPainter& p)
{
    if (!m_dragging)
        return;
    QPointF a = m_start;
    if ((m_mods & Qt::AltModifier) && m_settings->shapeKind != 5)
        a = m_start - (m_end - m_start);
    QRectF box;
    const VectorPath v = shapeFor(*m_settings, a, m_end, &box);
    draw(p, m_view, v, {}, false);
    ToolUtil::drawReadout(p, m_view->cursorViewPos(),
                          {QString("W: %1 px").arg(qRound(box.width())), QString("H: %1 px").arg(qRound(box.height()))});
}
