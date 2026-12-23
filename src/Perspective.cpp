#include "Perspective.h"

#include "CanvasView.h"
#include "Document.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QPainter>

#include <cmath>
#include <vector>

namespace Perspective {

static constexpr double kPi = 3.14159265358979323846;

bool Guide::operator==(const Guide& o) const
{
    return points == o.points && vp[0] == o.vp[0] && vp[1] == o.vp[1] && vp[2] == o.vp[2] && density == o.density &&
           opacity == o.opacity && assist == o.assist;
}

Guide load(const Document* doc)
{
    Guide g;
    if (!doc || !doc->meta().contains("perspective"))
        return g;
    const QJsonObject o = doc->meta().value("perspective").toObject();
    const QJsonArray v = o["vp"].toArray();
    g.points = std::clamp(o["points"].toInt(), 0, 3);
    for (int i = 0; i < 3; ++i)
        g.vp[i] = QPointF(v.at(i * 2).toDouble(), v.at(i * 2 + 1).toDouble());
    g.density = std::clamp(o["density"].toInt(24), 4, 90);
    g.opacity = std::clamp(o["opacity"].toInt(55), 5, 100);
    g.assist = o["assist"].toBool(true);
    return g;
}

void save(Document* doc, const Guide& g)
{
    if (!doc || g == load(doc))
        return;
    if (g.points == 0) {
        doc->meta().remove("perspective");
    } else {
        QJsonArray v;
        for (const QPointF& p : g.vp)
            v << p.x() << p.y();
        doc->meta()["perspective"] = QJsonObject{{"points", g.points}, {"vp", v}, {"density", g.density},
                                                 {"opacity", g.opacity}, {"assist", g.assist}};
    }
    doc->setModified(true);
    emit doc->annotationsChanged();
}

Guide standard(const Document* doc, int points)
{
    Guide g = load(doc);
    const double w = doc->width(), h = doc->height();
    g.points = points;
    if (points == 1) {
        g.vp[0] = QPointF(w * 0.5, h * 0.42);
    } else {
        g.vp[0] = QPointF(w * 0.03, h * 0.42);
        g.vp[1] = QPointF(w * 0.97, h * 0.42);
        g.vp[2] = QPointF(w * 0.5, h * 1.6);
    }
    return g;
}

void draw(QPainter& p, const CanvasView* view, const Guide& g, bool handles, int hot)
{
    if (!g.points || !view->document())
        return;
    static const QColor colors[3] = {QColor(0x3d, 0xa5, 0xff), QColor(0xff, 0x7a, 0x45), QColor(0x4c, 0xd1, 0x7a)};
    const Document* d = view->document();
    const QRectF canvas(view->imageToView(QPointF(0, 0)), view->imageToView(QPointF(d->width(), d->height())));
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.save();
    p.setClipRect(canvas, Qt::IntersectClip);
    for (int i = 0; i < g.points; ++i) {
        const QPointF c = view->imageToView(g.vp[i]);
        QColor col = colors[i];
        col.setAlphaF(float(g.opacity / 100.0));
        p.setPen(QPen(col, 1));
        double reach = 0; // to the far corner of the canvas
        for (const QPointF& k : {canvas.topLeft(), canvas.topRight(), canvas.bottomLeft(), canvas.bottomRight()})
            reach = std::max(reach, std::hypot(k.x() - c.x(), k.y() - c.y()));
        // The lines are spread over the part of the circle in which the canvas is seen from the point: the same number
        // of lines crosses the canvas whether the point is on it or far outside.
        double from = 0, span = 2 * kPi;
        if (!canvas.contains(c)) {
            const double mid = std::atan2(canvas.center().y() - c.y(), canvas.center().x() - c.x());
            double lo = 0, hi = 0;
            for (const QPointF& k : {canvas.topLeft(), canvas.topRight(), canvas.bottomLeft(), canvas.bottomRight()}) {
                const double a = std::remainder(std::atan2(k.y() - c.y(), k.x() - c.x()) - mid, 2 * kPi);
                lo = std::min(lo, a);
                hi = std::max(hi, a);
            }
            from = mid + lo;
            span = hi - lo;
        }
        for (int k = 0; k < g.density; ++k) {
            const double a = from + span * k / g.density;
            const QPointF u(std::cos(a), std::sin(a));
            p.drawLine(c + u * 6, c + u * reach);
        }
    }
    // The horizon.
    const QPointF a = view->imageToView(g.vp[0]);
    QPointF along(1, 0);
    if (g.points > 1) {
        const QPointF b = view->imageToView(g.vp[1]);
        const double len = std::hypot(b.x() - a.x(), b.y() - a.y());
        if (len > 1)
            along = (b - a) / len;
    }
    p.setPen(QPen(QColor(255, 255, 255, int(g.opacity * 2.2)), 3));
    p.drawLine(a - along * 100000, a + along * 100000);
    p.setPen(QPen(QColor(40, 40, 40, int(g.opacity * 2.4)), 1.2));
    p.drawLine(a - along * 100000, a + along * 100000);
    p.restore();
    if (handles)
        for (int i = 0; i < g.points; ++i) {
            const QPointF c = view->imageToView(g.vp[i]);
            p.setPen(QPen(QColor(0, 0, 0, 160), 4));
            p.setBrush(i == hot ? colors[i] : QColor(255, 255, 255, 60));
            p.drawEllipse(c, 9, 9);
            p.setPen(QPen(colors[i], 2.4));
            p.drawEllipse(c, 9, 9);
        }
    p.restore();
}

void Follower::begin(const Document* doc, const QPointF& start, bool on)
{
    m_guide = on ? load(doc) : Guide();
    m_on = m_guide.points > 0 && m_guide.assist;
    m_decided = false;
    m_start = start;
}

std::optional<QPointF> Follower::at(const QPointF& pos, double zoom)
{
    if (!m_on)
        return pos;
    const QPointF d = pos - m_start;
    const double len = std::hypot(d.x(), d.y());
    if (!m_decided) {
        if (len * zoom < 7)
            return std::nullopt;
        std::vector<QPointF> ways;
        for (int i = 0; i < m_guide.points; ++i) {
            const QPointF v = m_guide.vp[i] - m_start;
            const double l = std::hypot(v.x(), v.y());
            if (l > 1)
                ways.push_back(v / l);
        }
        QPointF level(1, 0);
        if (m_guide.points > 1) {
            const QPointF h = m_guide.vp[1] - m_guide.vp[0];
            const double l = std::hypot(h.x(), h.y());
            if (l > 1)
                level = h / l;
        }
        if (m_guide.points == 1)
            ways.push_back(level);
        if (m_guide.points < 3)
            ways.push_back(QPointF(-level.y(), level.x()));
        double best = -1;
        for (const QPointF& w : ways) {
            const double c = std::fabs(QPointF::dotProduct(w, d)) / len;
            if (c > best) {
                best = c;
                m_dir = w;
            }
        }
        m_decided = true;
    }
    return m_start + m_dir * QPointF::dotProduct(d, m_dir);
}

} // namespace Perspective
