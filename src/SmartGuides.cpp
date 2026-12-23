#include "SmartGuides.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"
#include "Preferences.h"

#include <QFontMetrics>
#include <QHash>
#include <QPainter>

#include <algorithm>
#include <cmath>
#include <functional>

bool SmartGuides::enabled() const
{
    const ViewOptions& o = CanvasView::viewOptions();
    return o.extras && o.smartGuides;
}

QRect SmartGuides::contentRect(const Layer* l)
{
    if (!l || l->isGroup || l->image.isNull())
        return {};
    static QHash<qint64, QRect> cache;
    const qint64 key = l->image.cacheKey();
    auto it = cache.find(key);
    QRect local;
    if (it != cache.end()) {
        local = *it;
    } else {
        const QImage& img = l->image;
        int x0 = img.width(), y0 = img.height(), x1 = -1, y1 = -1;
        if (img.hasAlphaChannel()) {
            for (int y = 0; y < img.height(); ++y) {
                const QRgb* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
                for (int x = 0; x < img.width(); ++x)
                    if (qAlpha(row[x]) > 8) {
                        x0 = std::min(x0, x);
                        x1 = std::max(x1, x);
                        y0 = std::min(y0, y);
                        y1 = std::max(y1, y);
                    }
            }
            local = x1 >= 0 ? QRect(QPoint(x0, y0), QPoint(x1, y1)) : QRect();
        } else {
            local = img.rect();
        }
        if (cache.size() > 500)
            cache.clear();
        cache.insert(key, local);
    }
    return local.isValid() ? local.translated(l->offset) : QRect();
}

void SmartGuides::collect(Document* doc, const Layer* exclude)
{
    collect(doc, std::vector<const Layer*>{exclude});
}

void SmartGuides::collect(Document* doc, const std::vector<const Layer*>& exclude)
{
    m_x.clear();
    m_y.clear();
    m_lines.clear();
    if (!doc)
        return;
    auto addRect = [this](const QRectF& r) {
        for (double x : {r.left(), r.center().x(), r.right()})
            m_x.push_back({x, r.top(), r.bottom()});
        for (double y : {r.top(), r.center().y(), r.bottom()})
            m_y.push_back({y, r.left(), r.right()});
    };
    addRect(QRectF(0, 0, doc->width(), doc->height()));
    std::function<void(const Layer*)> walk = [&](const Layer* g) {
        for (const auto& c : g->children) {
            if (!c->visible || std::find(exclude.begin(), exclude.end(), c.get()) != exclude.end())
                continue;
            if (c->isGroup) {
                walk(c.get());
                continue;
            }
            if (c->isBackground)
                continue;
            const QRect r = contentRect(c.get());
            if (r.isValid())
                addRect(QRectF(r.left(), r.top(), r.width(), r.height()));
        }
    };
    walk(doc->root());
}

namespace {
// Best target for any of the features; returns the shift and the matching value.
bool bestShift(const std::vector<double>& features, const std::vector<double>& targets, double tol, double& shift)
{
    double best = tol;
    bool found = false;
    for (double f : features)
        for (double t : targets)
            if (std::fabs(t - f) < best) {
                best = std::fabs(t - f);
                shift = t - f;
                found = true;
            }
    return found;
}
} // namespace

bool SmartGuides::snapping() const
{
    return CanvasView::viewOptions().snap != m_invertSnap;
}

QPointF SmartGuides::snapRect(const QRectF& r, double tol)
{
    m_lines.clear();
    if (!enabled())
        return {};
    const bool snap = snapping();
    std::vector<double> tx, ty;
    for (const Target& t : m_x)
        tx.push_back(t.v);
    for (const Target& t : m_y)
        ty.push_back(t.v);
    double dx = 0, dy = 0;
    const std::vector<double> fx = {r.left(), r.center().x(), r.right()};
    const std::vector<double> fy = {r.top(), r.center().y(), r.bottom()};
    bestShift(fx, tx, tol, dx);
    bestShift(fy, ty, tol, dy);
    if (!snap) {
        // Without snapping, only show lines that already match exactly.
        dx = dy = 0;
    }
    const QRectF moved = r.translated(dx, dy);
    const double eps = snap ? 0.01 : 0.5;
    for (int i = 0; i < 3; ++i) {
        const double f = i == 0 ? moved.left() : i == 1 ? moved.center().x() : moved.right();
        for (const Target& t : m_x)
            if (std::fabs(t.v - f) < eps)
                m_lines.push_back({true, t.v, std::min(t.from, moved.top()), std::max(t.to, moved.bottom()), i == 0 ? 1 : i == 2 ? -1 : 0});
    }
    for (int i = 0; i < 3; ++i) {
        const double f = i == 0 ? moved.top() : i == 1 ? moved.center().y() : moved.bottom();
        for (const Target& t : m_y)
            if (std::fabs(t.v - f) < eps)
                m_lines.push_back({false, t.v, std::min(t.from, moved.left()), std::max(t.to, moved.right()), i == 0 ? 1 : i == 2 ? -1 : 0});
    }
    return QPointF(dx, dy);
}

QPointF SmartGuides::snapPoint(const QPointF& p, double tol, const QPointF& towards)
{
    m_lines.clear();
    if (!enabled())
        return p;
    const bool snap = snapping();
    double bx = p.x(), by = p.y(), dx = tol, dy = tol;
    const Target* hx = nullptr;
    const Target* hy = nullptr;
    for (const Target& t : m_x)
        if (std::fabs(t.v - p.x()) < dx) {
            dx = std::fabs(t.v - p.x());
            bx = t.v;
            hx = &t;
        }
    for (const Target& t : m_y)
        if (std::fabs(t.v - p.y()) < dy) {
            dy = std::fabs(t.v - p.y());
            by = t.v;
            hy = &t;
        }
    const QPointF out = snap ? QPointF(bx, by) : p;
    auto side = [](double v, double other) { return std::isnan(other) || std::fabs(other - v) < 1e-9 ? 0 : (other > v ? 1 : -1); };
    if (hx && (snap || dx < 0.5))
        m_lines.push_back({true, hx->v, std::min(hx->from, out.y()), std::max(hx->to, out.y()), side(hx->v, towards.x())});
    if (hy && (snap || dy < 0.5))
        m_lines.push_back({false, hy->v, std::min(hy->from, out.x()), std::max(hy->to, out.x()), side(hy->v, towards.y())});
    return out;
}

void SmartGuides::draw(QPainter& p, const CanvasView* view) const
{
    if (m_lines.empty())
        return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(QPen(Preferences::get().smartGuideColor, 1));
    for (const Line& l : m_lines) {
        const QPointF a = l.vertical ? QPointF(l.pos, l.from) : QPointF(l.from, l.pos);
        const QPointF b = l.vertical ? QPointF(l.pos, l.to) : QPointF(l.to, l.pos);
        const QPointF va = CanvasView::pixelAlign(view->imageToView(a)), vb = CanvasView::pixelAlign(view->imageToView(b));
        p.drawLine(va, vb);
        if (l.inside) {
            // Second pixel on the shape's side; the first one sits on the marching ants.
            const QPointF step = l.vertical ? QPointF(l.inside, 0) : QPointF(0, l.inside);
            p.drawLine(va + step, vb + step);
        }
    }
    p.restore();
}

namespace ToolUtil {

void drawReadout(QPainter& p, const QPointF& viewPos, const QStringList& lines)
{
    if (lines.isEmpty())
        return;
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);
    QFont f = p.font();
    f.setPointSizeF(8.5);
    p.setFont(f);
    const QFontMetrics fm(f);
    int w = 0;
    for (const QString& s : lines)
        w = std::max(w, fm.horizontalAdvance(s));
    const int lineH = fm.height();
    const QRectF box(viewPos.x() + 14, viewPos.y() - 14 - lineH * lines.size() - 8, w + 14, lineH * lines.size() + 8);
    p.setPen(QColor(20, 20, 20));
    p.setBrush(QColor(45, 45, 45, 235));
    p.drawRoundedRect(box, 3, 3);
    p.setPen(QColor(235, 235, 235));
    for (int i = 0; i < lines.size(); ++i)
        p.drawText(QPointF(box.left() + 7, box.top() + 4 + fm.ascent() + i * lineH), lines[i]);
    p.restore();
}

} // namespace ToolUtil
