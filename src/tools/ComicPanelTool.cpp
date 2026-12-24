#include "tools/ComicPanelTool.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"

#include <QKeyEvent>
#include <QLineF>
#include <QPainter>

#include <cmath>

namespace {

double distance(const QPointF& p, const QPointF& a, const QPointF& b)
{
    const QPointF d = b - a;
    const double l = QPointF::dotProduct(d, d);
    const double t = l > 0 ? std::clamp(QPointF::dotProduct(p - a, d) / l, 0.0, 1.0) : 0;
    return QLineF(p, a + d * t).length();
}

double fromShape(const QPolygonF& s, const QPointF& p)
{
    if (s.containsPoint(p, Qt::OddEvenFill))
        return 0;
    double best = 1e18;
    for (int i = 0; i < s.size(); ++i)
        best = std::min(best, distance(p, s[i], s[(i + 1) % s.size()]));
    return best;
}

} // namespace

Comic::Look ComicPanelTool::look(const ToolSettings& s)
{
    return {double(s.comicGutter), double(s.comicMargin), double(s.comicBorder)};
}

Layer* ComicPanelTool::activePanel() const
{
    for (Layer* l = doc()->activeLayer(); l; l = l->parent)
        if (!Comic::shape(l).isEmpty())
            return l;
    return nullptr;
}

Layer* ComicPanelTool::panelAt(const QPointF& pos) const
{
    const auto all = Comic::panels(doc());
    for (auto it = all.rbegin(); it != all.rend(); ++it)
        if (Comic::shape(*it).containsPoint(pos, Qt::OddEvenFill))
            return *it;
    return nullptr;
}

ComicPanelTool::Hit ComicPanelTool::hit(const QPointF& pos) const
{
    const double z = m_view->zoom();
    Layer* active = activePanel();
    if (active) {
        const QPolygonF s = Comic::shape(active);
        for (int i = 0; i < s.size(); ++i)
            if (QLineF(pos, s[i]).length() * z < 9)
                return {Corner, active, i};
    }
    Hit best;
    double near = 6 / z;
    for (Layer* p : Comic::panels(doc())) {
        const QPolygonF s = Comic::shape(p);
        for (int i = 0; i < s.size(); ++i) {
            const double d = distance(pos, s[i], s[(i + 1) % s.size()]);
            if (d < near || (d == near && p == active)) {
                near = d;
                best = {EdgeMove, p, i};
            }
        }
    }
    return best;
}

std::vector<Layer*> ComicPanelTool::cutting() const
{
    std::vector<Layer*> out;
    if (m_mode != Line)
        return out;
    const double len = QLineF(m_start, m_end).length();
    const int steps = std::max(2, int(len / 2));
    for (Layer* p : Comic::panels(doc())) {
        const QPolygonF s = Comic::shape(p);
        int in = 0;
        for (int i = 0; i <= steps; ++i)
            in += s.containsPoint(m_start + (m_end - m_start) * (double(i) / steps), Qt::OddEvenFill);
        // Enough of the line has to be inside, so that a neighbour that is only touched stays whole.
        const QRectF b = s.boundingRect();
        if (len * in / (steps + 1) > std::min(b.width(), b.height()) * 0.25)
            out.push_back(p);
    }
    return out;
}

void ComicPanelTool::aim(const ToolEvent& e)
{
    m_end = e.pos;
    if (m_mode != Line)
        return;
    QPointF d = m_end - m_start;
    const double len = std::hypot(d.x(), d.y());
    if (len < 1 || (e.modifiers & Qt::ControlModifier))
        return;
    const double pi = std::acos(-1.0);
    double a = std::atan2(d.y(), d.x());
    const double step = e.modifiers & Qt::ShiftModifier ? pi / 12 : pi / 2;
    const double to = std::round(a / step) * step;
    if ((e.modifiers & Qt::ShiftModifier) || std::fabs(a - to) < 5 * pi / 180)
        a = to; // nearly level or upright means level or upright (Ctrl: exactly as drawn)
    m_end = m_start + QPointF(std::cos(a), std::sin(a)) * len;
}

void ComicPanelTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    m_changed = false;
    m_start = m_end = e.pos;
    if (e.modifiers & Qt::AltModifier) {
        // Join the two panels nearest to this spot.
        std::vector<std::pair<double, Layer*>> near;
        for (Layer* p : Comic::panels(d))
            near.push_back({fromShape(Comic::shape(p), e.pos), p});
        std::sort(near.begin(), near.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        if (near.size() < 2 || near[1].first > m_settings->comicGutter * 1.5 + 8 / m_view->zoom()) {
            status("Alt+click the space between two panels to join them.");
            return;
        }
        Layer *a = near[0].second, *b = near[1].second;
        if (d->refusesEdit(a) || d->refusesEdit(b))
            return;
        if (b->parent == a->parent && b->indexInParent() > a->indexInParent())
            std::swap(a, b); // the one read first stays
        Comic::join(a, b);
        d->setActiveLayer(Comic::drawing(a));
        d->commit("Join Panels");
        updateView();
        return;
    }
    const Hit h = hit(e.pos);
    if (h.panel) {
        if (d->refusesEdit(h.panel))
            return;
        m_mode = h.mode;
        m_panel = h.panel->id();
        m_index = h.index;
        m_old = Comic::shape(h.panel);
        m_moving.clear();
        if (h.mode == EdgeMove) {
            const Comic::Edge e0{h.panel, h.index};
            const auto edges = e.modifiers & Qt::ControlModifier ? std::vector<Comic::Edge>{e0}
                                                                 : Comic::facing(Comic::panels(d), e0, m_settings->comicGutter);
            for (const Comic::Edge& x : edges)
                if (x.panel == h.panel || !x.panel->isLocked(Layer::LockAll))
                    m_moving.push_back({x, Comic::shape(x.panel)});
        }
        return;
    }
    m_mode = Line;
}

void ComicPanelTool::move(const ToolEvent& e)
{
    Document* d = doc();
    if (m_mode == None) {
        m_hover = hit(e.pos);
        m_view->viewport()->setCursor(cursor());
        updateView();
        return;
    }
    if (m_mode == Line || m_mode == Draw) {
        aim(e);
        m_mode = Line;
        if (cutting().empty() && !panelAt(m_start) && !panelAt(e.pos)) {
            m_mode = Draw;
            m_end = e.pos;
        }
        updateView();
        return;
    }
    const QPointF by = e.pos - m_start;
    QRectF changed;
    if (m_mode == Corner) {
        Layer* p = d->findLayer(m_panel);
        if (!p)
            return;
        QPolygonF s = m_old;
        s[m_index] += by;
        // A corner in line with one of its neighbours clicks in place.
        if (!(e.modifiers & Qt::ControlModifier)) {
            const int n = int(s.size());
            for (int k : {(m_index + n - 1) % n, (m_index + 1) % n}) {
                if (std::fabs(s[k].x() - s[m_index].x()) * m_view->zoom() < 6)
                    s[m_index].setX(s[k].x());
                if (std::fabs(s[k].y() - s[m_index].y()) * m_view->zoom() < 6)
                    s[m_index].setY(s[k].y());
            }
        }
        changed = Comic::shape(p).boundingRect() | s.boundingRect();
        Comic::setShape(p, s);
    } else {
        const int n = int(m_old.size());
        const QPointF a = m_old[m_index], b = m_old[(m_index + 1) % n];
        const double len = QLineF(a, b).length();
        if (len < 1)
            return;
        const QPointF normal((b - a).y() / len, -(b - a).x() / len);
        const double out = QPointF::dotProduct(by, normal);
        for (auto& [edge, old] : m_moving) {
            if (!edge.panel || !d->findLayer(edge.panel->id()))
                continue;
            const QPolygonF s = Comic::withEdgeMoved(old, edge.index, QPointF::dotProduct(old[(edge.index + 1) % old.size()] - old[edge.index], b - a) > 0 ? out : -out);
            changed |= Comic::shape(edge.panel).boundingRect() | s.boundingRect();
            Comic::setShape(edge.panel, s);
        }
    }
    m_changed = true;
    d->refresh(changed.toAlignedRect().adjusted(-4, -4, 4, 4));
    updateView();
}

void ComicPanelTool::release(const ToolEvent& e)
{
    Document* d = doc();
    const Mode mode = m_mode;
    if (mode == None)
        return;
    if (mode == Line)
        aim(e);
    const auto cuts = cutting();
    m_mode = None;
    m_moving.clear();
    const bool click = QLineF(m_start, e.pos).length() * m_view->zoom() < 5;
    if (mode == Corner || mode == EdgeMove) {
        Layer* p = d->findLayer(m_panel);
        if (p && activePanel() != p)
            d->setActiveLayer(Comic::drawing(p));
        if (m_changed)
            d->commit("Change Panels");
    } else if (click) {
        if (Layer* p = panelAt(e.pos)) {
            d->setActiveLayer(Comic::drawing(p));
            status(p->name + ": drag its corners and edges, or drag across it to cut it.");
        }
    } else if (mode == Draw) {
        QRectF r = QRectF(m_start, e.pos).normalized().intersected(QRectF(QPointF(0, 0), QSizeF(d->size())));
        if (r.width() > 8 && r.height() > 8)
            Comic::addPanel(d, QPolygonF({r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()}), look(*m_settings));
    } else if (cuts.empty()) {
        status("Drag right across a panel to cut it in two.");
    } else if (Comic::cut(d, cuts, m_start, m_end, m_settings->comicGutter)) {
        d->commit("Cut Panel");
    }
    m_hover = {};
    updateView();
}

bool ComicPanelTool::key(QKeyEvent* e)
{
    if (e->key() == Qt::Key_Escape && m_mode != None) {
        Document* d = doc();
        for (auto& [edge, old] : m_moving)
            if (d->findLayer(edge.panel->id()))
                Comic::setShape(edge.panel, old);
        if (m_mode == Corner)
            if (Layer* p = d->findLayer(m_panel))
                Comic::setShape(p, m_old);
        m_moving.clear();
        m_mode = None;
        d->refresh(QRect(QPoint(0, 0), d->size()));
        updateView();
        return true;
    }
    if (e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) {
        if (Layer* p = activePanel()) {
            Layer* page = p->parent;
            doc()->deleteLayer(p);
            Q_UNUSED(page);
            updateView();
            return true;
        }
    }
    return false;
}

void ComicPanelTool::leave()
{
    m_hover = {};
}

void ComicPanelTool::deactivate()
{
    m_mode = None;
    m_moving.clear();
    m_hover = {};
}

QCursor ComicPanelTool::cursor() const
{
    if (m_hover.mode == Corner)
        return Qt::SizeAllCursor;
    if (m_hover.mode == EdgeMove && m_hover.panel) {
        const QPolygonF s = Comic::shape(m_hover.panel);
        if (m_hover.index < s.size()) {
            const QPointF d = s[(m_hover.index + 1) % s.size()] - s[m_hover.index];
            return std::fabs(d.x()) > std::fabs(d.y()) ? Qt::SplitVCursor : Qt::SplitHCursor;
        }
    }
    return Qt::CrossCursor;
}

void ComicPanelTool::paintOverlay(QPainter& p)
{
    Document* d = doc();
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    auto toView = [&](const QPolygonF& s) {
        QPolygonF out;
        for (const QPointF& q : s)
            out << m_view->imageToView(q);
        return out;
    };
    const QColor blue(0x3d, 0xa5, 0xff);
    Layer* active = activePanel();
    p.setBrush(Qt::NoBrush);
    for (Layer* l : Comic::panels(d)) {
        QColor c = blue;
        c.setAlpha(l == active ? 255 : 130);
        p.setPen(QPen(c, l == active ? 2 : 1));
        p.drawPolygon(toView(Comic::shape(l)));
    }
    if (active) {
        p.setPen(QPen(blue, 1.5));
        p.setBrush(Qt::white);
        for (const QPointF& c : toView(Comic::shape(active)))
            p.drawRect(QRectF(c.x() - 4, c.y() - 4, 8, 8));
    }
    const QColor red(0xff, 0x4d, 0x4d);
    if (m_mode == Draw) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(red, 1.5));
        p.drawRect(QRectF(m_view->imageToView(m_start), m_view->imageToView(m_end)).normalized());
    } else if (m_mode == Line && m_start != m_end) {
        // How the panels will look: the gutter that the cut leaves.
        for (Layer* l : cutting()) {
            QPolygonF one, two;
            if (Comic::split(Comic::shape(l), m_start, m_end, m_settings->comicGutter, &one, &two)) {
                p.setPen(QPen(red, 1.5));
                p.setBrush(QColor(255, 77, 77, 30));
                p.drawPolygon(toView(one));
                p.drawPolygon(toView(two));
            }
        }
        p.setPen(QPen(red, 1, Qt::DashLine));
        p.drawLine(m_view->imageToView(m_start), m_view->imageToView(m_end));
    }
    p.restore();
}
