#include "tools/TileTool.h"

#include "CanvasView.h"
#include "Document.h"
#include "Layer.h"

#include <QPainter>

#include <algorithm>
#include <cmath>

namespace {
int wrapped(int i, int n) { return ((i % n) + n) % n; }

Layer* topMap(const Layer* g)
{
    for (auto it = g->children.rbegin(); it != g->children.rend(); ++it) {
        if (PixelArt::isMap(it->get()))
            return it->get();
        if (Layer* l = topMap(it->get()))
            return l;
    }
    return nullptr;
}
} // namespace

void TileTool::turn(ToolSettings* s, char how)
{
    const int w = std::max(1, s->tilesWide), h = std::max(1, int(s->tiles.size()) / w);
    std::vector<quint32> out(s->tiles.size());
    const int nw = how == 'r' ? h : w;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const quint32 c = PixelArt::turned(s->tiles[size_t(y * w + x)], how);
            const int nx = how == 'h' ? w - 1 - x : how == 'v' ? x : h - 1 - y, ny = how == 'h' ? y : how == 'v' ? h - 1 - y : x;
            out[size_t(ny * nw + nx)] = c;
        }
    s->tiles = out;
    s->tilesWide = nw;
}

Layer* TileTool::target(bool make)
{
    Document* d = doc();
    Layer* l = d->activeLayer();
    if (PixelArt::isMap(l))
        return l;
    l = topMap(d->root());
    if (!make)
        return l;
    if (PixelArt::of(d).tiles.empty()) {
        status("There are no tiles yet. Make some in the Pixel Art panel (Window menu) first.");
        return nullptr;
    }
    if (l)
        d->setActiveLayer(l);
    else
        l = d->insertLayer(PixelArt::newMap(d, "Tile Map"));
    return l;
}

QPoint TileTool::cellAt(const QPointF& p, const Layer* l) const
{
    const QSize t = PixelArt::of(doc()).tile;
    const QPointF q = p - (l ? QPointF(l->offset) : QPointF());
    return {int(std::floor(q.x() / t.width())), int(std::floor(q.y() / t.height()))};
}

quint32 TileTool::blockAt(int x, int y) const
{
    const auto& t = m_settings->tiles;
    if (t.empty())
        return 0;
    const int w = std::clamp(m_settings->tilesWide, 1, int(t.size())), h = std::max(1, int(t.size()) / w);
    return t[size_t(wrapped(y - m_start.y(), h) * w + wrapped(x - m_start.x(), w))];
}

void TileTool::putCell(int x, int y, quint32 cell)
{
    if (x < 0 || y < 0 || x >= m_map.w || y >= m_map.h)
        return;
    const PixelArt::Data& d = PixelArt::of(doc());
    if ((cell & PixelArt::Index) > d.tiles.size())
        cell = 0;
    quint32& c = m_map.cells[size_t(y) * m_map.w + x];
    if (c == cell)
        return;
    c = cell;
    PixelArt::paintCell(m_layer->image, d, x, y, cell);
    m_dirty = m_dirty.united(QRect(x, y, 1, 1));
    m_changed = true;
}

void TileTool::put(const QPoint& cell)
{
    if (m_erase) {
        putCell(cell.x(), cell.y(), 0);
        return;
    }
    // The whole block that this place belongs to.
    const int w = std::clamp(m_settings->tilesWide, 1, std::max(1, int(m_settings->tiles.size()))), h = std::max(1, int(m_settings->tiles.size()) / w);
    const int x0 = cell.x() - wrapped(cell.x() - m_start.x(), w), y0 = cell.y() - wrapped(cell.y() - m_start.y(), h);
    for (int y = y0; y < y0 + h; ++y)
        for (int x = x0; x < x0 + w; ++x)
            putCell(x, y, blockAt(x, y));
}

void TileTool::fill(const QPoint& cell)
{
    if (cell.x() < 0 || cell.y() < 0 || cell.x() >= m_map.w || cell.y() >= m_map.h)
        return;
    const quint32 from = m_map.at(cell.x(), cell.y());
    std::vector<char> seen(m_map.cells.size(), 0);
    std::vector<QPoint> todo{cell}, all;
    seen[size_t(cell.y()) * m_map.w + cell.x()] = 1;
    while (!todo.empty()) {
        const QPoint p = todo.back();
        todo.pop_back();
        all.push_back(p);
        for (const QPoint& s : {QPoint(1, 0), QPoint(-1, 0), QPoint(0, 1), QPoint(0, -1)}) {
            const QPoint q = p + s;
            if (q.x() < 0 || q.y() < 0 || q.x() >= m_map.w || q.y() >= m_map.h)
                continue;
            char& k = seen[size_t(q.y()) * m_map.w + q.x()];
            if (k || m_map.at(q.x(), q.y()) != from)
                continue;
            k = 1;
            todo.push_back(q);
        }
    }
    for (const QPoint& p : all)
        putCell(p.x(), p.y(), m_erase ? 0 : blockAt(p.x(), p.y()));
}

void TileTool::press(const ToolEvent& e)
{
    if (e.button != Qt::LeftButton)
        return;
    Document* d = doc();
    if (e.modifiers & Qt::AltModifier) { // takes tiles from the map
        Layer* l = target(false);
        if (!l)
            return;
        m_layer = l;
        m_map = PixelArt::mapOf(l);
        m_picking = true;
        m_start = m_now = cellAt(e.pos, l);
        updateView();
        return;
    }
    Layer* l = target(true);
    if (!l || d->refusesEdit(l))
        return;
    if (!l->visible) {
        status("The tile layer is hidden. Show it first to work on it.");
        return;
    }
    m_layer = l;
    m_map = PixelArt::mapOf(l);
    m_painting = true;
    m_changed = false;
    m_dirty = QRect();
    m_erase = m_settings->tileMode == 2;
    m_rect = m_settings->tileMode != 1 && (e.modifiers & Qt::ShiftModifier);
    m_start = m_last = m_now = cellAt(e.pos, l);
    if (m_settings->tileMode == 1)
        fill(m_start);
    else if (!m_rect)
        put(m_start);
    move(e);
}

void TileTool::move(const ToolEvent& e)
{
    m_hover = true;
    const QPoint before = m_now;
    m_now = cellAt(e.pos, m_layer ? m_layer : target(false));
    if (m_painting && !m_rect && m_settings->tileMode != 1) {
        // Every place between the last one and this one.
        const QPoint d = m_now - m_last;
        const int n = std::max(std::abs(d.x()), std::abs(d.y()));
        for (int i = 1; i <= n; ++i)
            put(m_last + QPoint(int(std::lround(double(d.x()) * i / n)), int(std::lround(double(d.y()) * i / n))));
        m_last = m_now;
    }
    if (m_painting && !m_dirty.isEmpty()) {
        const QSize t = PixelArt::of(doc()).tile;
        const QRect r(m_dirty.x() * t.width(), m_dirty.y() * t.height(), m_dirty.width() * t.width(), m_dirty.height() * t.height());
        m_dirty = QRect();
        doc()->refresh(r.translated(m_layer->offset));
    }
    if (m_now != before || m_painting)
        updateView();
}

void TileTool::release(const ToolEvent& e)
{
    if (m_picking) {
        m_now = cellAt(e.pos, m_layer);
        m_picking = false;
        m_layer = nullptr;
        const QRect r = QRect(m_start, m_now).normalized() & QRect(0, 0, m_map.w, m_map.h);
        if (r.isEmpty())
            return;
        std::vector<quint32> t;
        for (int y = r.top(); y <= r.bottom(); ++y)
            for (int x = r.left(); x <= r.right(); ++x)
                t.push_back(m_map.at(x, y));
        if (std::all_of(t.begin(), t.end(), [](quint32 c) { return c == 0; })) {
            status("There is no tile here.");
            return;
        }
        m_settings->tiles = t;
        m_settings->tilesWide = r.width();
        emit m_view->toolSettingsChanged();
        updateView();
        return;
    }
    if (!m_painting)
        return;
    move(e);
    if (m_rect) {
        const QRect r = QRect(m_start, m_now).normalized() & QRect(0, 0, m_map.w, m_map.h);
        for (int y = r.top(); y <= r.bottom(); ++y)
            for (int x = r.left(); x <= r.right(); ++x)
                putCell(x, y, m_erase ? 0 : blockAt(x, y));
    }
    m_painting = false;
    if (m_changed) {
        PixelArt::setMap(m_layer, m_map);
        m_layer->hi = QImage();
        doc()->commit(m_erase ? "Erase Tiles" : "Place Tiles");
    }
    m_layer = nullptr;
    updateView();
}

void TileTool::leave()
{
    m_hover = false;
    updateView();
}

void TileTool::deactivate()
{
    if (m_painting && m_changed) {
        PixelArt::setMap(m_layer, m_map);
        doc()->commit("Place Tiles");
    }
    m_painting = m_picking = false;
    m_layer = nullptr;
    m_hover = false;
}

void TileTool::paintOverlay(QPainter& p)
{
    Document* d = doc();
    if (!d)
        return;
    const PixelArt::Data& data = PixelArt::of(d);
    Layer* l = m_layer ? m_layer : target(false);
    const PixelArt::Map m = m_layer ? m_map : l ? PixelArt::mapOf(l) : PixelArt::Map();
    const int w = data.tile.width(), h = data.tile.height();
    const QPointF o = l ? QPointF(l->offset) : QPointF();
    auto spot = [&](double x, double y) { return m_view->imageToView(o + QPointF(x * w, y * h)); };
    p.save();
    if (m_settings->tileGrid && m_view->zoom() * std::min(w, h) >= 5) {
        const int cols = l ? m.w : (d->width() + w - 1) / w, rows = l ? m.h : (d->height() + h - 1) / h;
        // Only the lines that can be seen.
        const QPointF a = m_view->viewToImage(QPointF(0, 0)) - o, b = m_view->viewToImage(QPointF(m_view->viewport()->width(), m_view->viewport()->height())) - o;
        const int x0 = std::clamp(int(std::min(a.x(), b.x()) / w) - 1, 0, cols), x1 = std::clamp(int(std::max(a.x(), b.x()) / w) + 1, 0, cols);
        const int y0 = std::clamp(int(std::min(a.y(), b.y()) / h) - 1, 0, rows), y1 = std::clamp(int(std::max(a.y(), b.y()) / h) + 1, 0, rows);
        for (const QPen& pen : {QPen(QColor(0, 0, 0, 90), 1), QPen(QColor(255, 255, 255, 110), 1, Qt::DotLine)}) {
            p.setPen(pen);
            for (int x = x0; x <= x1; ++x)
                p.drawLine(spot(x, y0), spot(x, y1));
            for (int y = y0; y <= y1; ++y)
                p.drawLine(spot(x0, y), spot(x1, y));
        }
    }
    const QColor mark(0x3b, 0x9c, 0xff);
    if (m_picking || m_rect) {
        const QRect r = QRect(m_start, m_now).normalized();
        if (m_picking || m_painting) {
            p.setPen(QPen(mark, 2));
            p.setBrush(QColor(0x3b, 0x9c, 0xff, 60));
            p.drawPolygon(QPolygonF{spot(r.left(), r.top()), spot(r.right() + 1, r.top()), spot(r.right() + 1, r.bottom() + 1), spot(r.left(), r.bottom() + 1)});
        }
    } else if (m_hover && !m_painting) {
        // What a click would put here.
        const int bw = m_settings->tileMode == 2 ? 1 : std::max(1, m_settings->tilesWide), bh = m_settings->tileMode == 2 ? 1 : std::max(1, int(m_settings->tiles.size()) / bw);
        if (m_settings->tileMode != 2 && !data.tiles.empty()) {
            p.setOpacity(0.7);
            for (int y = 0; y < bh; ++y)
                for (int x = 0; x < bw; ++x) {
                    const QImage t = PixelArt::tile(data, m_settings->tiles[size_t(y * bw + x)]);
                    if (!t.isNull())
                        p.drawImage(QRectF(spot(m_now.x() + x, m_now.y() + y), spot(m_now.x() + x + 1, m_now.y() + y + 1)), t);
                }
            p.setOpacity(1);
        }
        p.setPen(QPen(m_settings->tileMode == 2 ? QColor(255, 96, 80) : mark, 2));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(spot(m_now.x(), m_now.y()), spot(m_now.x() + bw, m_now.y() + bh)));
    }
    p.restore();
}
