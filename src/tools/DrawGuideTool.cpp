#include "tools/DrawGuideTool.h"

#include "CanvasView.h"
#include "Document.h"

#include <QKeyEvent>
#include <QLineF>
#include <QPainter>

#include <algorithm>

bool DrawGuideTool::find(const QPointF& pos, int* guide, int* point) const
{
    const DrawGuides::Set s = DrawGuides::load(doc());
    const double z = m_view->zoom();
    double best = 11;
    *guide = *point = -1;
    for (int n = 0; n < int(s.list.size()); ++n)
        for (int i = 0; i < int(s.list[size_t(n)].pts.size()); ++i) {
            const double d = QLineF(pos, s.list[size_t(n)].pts[size_t(i)]).length() * z - (n == m_active ? 0.5 : 0);
            if (d < best)
                best = d, *guide = n, *point = i;
        }
    if (*guide >= 0)
        return true;
    best = 7;
    for (int n = 0; n < int(s.list.size()); ++n) {
        const double d = DrawGuides::distance(s.list[size_t(n)], pos) * z;
        if (d < best)
            best = d, *guide = n;
    }
    return *guide >= 0;
}

void DrawGuideTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    m_start = m_last = e.pos;
    int g = -1, p = -1;
    if (find(e.pos, &g, &p)) {
        m_active = g;
        m_point = p;
        DrawGuides::Set s = DrawGuides::load(doc());
        DrawGuides::Guide& guide = s.list[size_t(g)];
        if (e.modifiers & Qt::AltModifier) {
            if (guide.kind == DrawGuides::Curve && p >= 0 && guide.pts.size() > 2) {
                guide.pts.erase(guide.pts.begin() + p); // one point less
                DrawGuides::save(doc(), s);
                return;
            }
            if (guide.kind == DrawGuides::Curve && p < 0) { // one more, between the two it lies between
                size_t at = 1;
                double least = 1e18;
                for (size_t i = 0; i + 1 < guide.pts.size(); ++i) {
                    const double d = QLineF(e.pos, guide.pts[i]).length() + QLineF(e.pos, guide.pts[i + 1]).length() -
                                     QLineF(guide.pts[i], guide.pts[i + 1]).length();
                    if (d < least)
                        least = d, at = i + 1;
                }
                guide.pts.insert(guide.pts.begin() + long(at), e.pos);
                DrawGuides::save(doc(), s);
                m_point = int(at);
                p = m_point;
            }
        }
        m_mode = p >= 0 ? 1 : 2;
        updateView();
        return;
    }
    m_mode = 3;
}

void DrawGuideTool::move(const ToolEvent& e)
{
    if (!m_mode) {
        int g = -1, p = -1;
        find(e.pos, &g, &p);
        if (g != m_hotGuide || p != m_hotPoint) {
            m_hotGuide = g;
            m_hotPoint = p;
            m_view->viewport()->setCursor(cursor());
            updateView();
        }
        return;
    }
    DrawGuides::Set s = DrawGuides::load(doc());
    if (m_mode == 3) {
        if (QLineF(m_start, e.pos).length() * m_view->zoom() < 6)
            return;
        s.list.push_back(DrawGuides::make(m_settings->guideKind, m_start, e.pos));
        m_active = int(s.list.size()) - 1;
        m_mode = 4;
        CanvasView::viewOptions().drawGuides = true;
        DrawGuides::save(doc(), s);
        emit m_view->toolSettingsChanged();
        return;
    }
    if (m_active < 0 || size_t(m_active) >= s.list.size())
        return;
    DrawGuides::Guide& g = s.list[size_t(m_active)];
    const bool even = e.modifiers & Qt::ShiftModifier;
    if (m_mode == 4) {
        g = DrawGuides::make(m_settings->guideKind, m_start, e.pos);
        if (even)
            DrawGuides::movePoint(g, 1, g.pts[1], true);
    } else if (m_mode == 1) {
        DrawGuides::movePoint(g, m_point, e.pos, even);
    } else {
        for (QPointF& p : g.pts)
            p += e.pos - m_last;
    }
    m_last = e.pos;
    DrawGuides::save(doc(), s);
}

void DrawGuideTool::release(const ToolEvent&)
{
    if (m_mode == 3)
        status("Drag to place a guide of the kind chosen in the options bar.");
    m_mode = 0;
    updateView();
}

void DrawGuideTool::removeActive()
{
    DrawGuides::Set s = DrawGuides::load(doc());
    if (m_active < 0 || size_t(m_active) >= s.list.size())
        m_active = int(s.list.size()) - 1;
    if (m_active < 0)
        return;
    s.list.erase(s.list.begin() + m_active);
    m_active = std::max(0, int(s.list.size()) - 1);
    m_hotGuide = m_hotPoint = -1;
    DrawGuides::save(doc(), s);
    updateView();
}

bool DrawGuideTool::key(QKeyEvent* e)
{
    if ((e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) && !DrawGuides::load(doc()).list.empty()) {
        removeActive();
        return true;
    }
    return false;
}

QCursor DrawGuideTool::cursor() const
{
    return m_hotPoint >= 0 ? Qt::SizeAllCursor : m_hotGuide >= 0 ? Qt::OpenHandCursor : Qt::CrossCursor;
}

void DrawGuideTool::paintOverlay(QPainter& p)
{
    DrawGuides::draw(p, m_view, DrawGuides::load(doc()), true, m_active, m_mode == 1 ? m_point : m_hotGuide == m_active ? m_hotPoint : -1);
}
