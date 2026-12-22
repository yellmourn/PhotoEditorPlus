#include "HistoryPixels.h"

#include <cstring>
#include <vector>

namespace {
constexpr int kTile = 128;

void copyTile(QImage& to, const QRect& r, const QImage& from, const QPoint& fromTopLeft)
{
    const size_t bpp = size_t(to.depth() / 8);
    for (int y = 0; y < r.height(); ++y)
        std::memcpy(to.scanLine(r.y() + y) + size_t(r.x()) * bpp,
                    from.constScanLine(fromTopLeft.y() + y) + size_t(fromTopLeft.x()) * bpp, size_t(r.width()) * bpp);
}

bool sameTile(const QImage& a, const QImage& b, const QRect& r)
{
    const size_t bpp = size_t(a.depth() / 8);
    for (int y = r.top(); y <= r.bottom(); ++y)
        if (std::memcmp(a.constScanLine(y) + size_t(r.x()) * bpp, b.constScanLine(y) + size_t(r.x()) * bpp,
                        size_t(r.width()) * bpp) != 0)
            return false;
    return true;
}
} // namespace

QRect HistoryPixels::tileRect(const QSize& size, int index)
{
    const int cols = (size.width() + kTile - 1) / kTile;
    return QRect((index % cols) * kTile, (index / cols) * kTile, kTile, kTile) & QRect(QPoint(0, 0), size);
}

void HistoryPixels::swapTiles(QImage& img, Tiles& tiles)
{
    for (auto& [index, tile] : tiles) {
        const QRect r = tileRect(img.size(), index);
        QImage old = img.copy(r);
        copyTile(img, r, tile, QPoint(0, 0));
        tile = old;
    }
}

HistoryPixels::Ptr HistoryPixels::create(const QImage& whole)
{
    auto n = std::make_shared<HistoryPixels>();
    n->m_whole = whole;
    return n;
}

HistoryPixels::Ptr HistoryPixels::advance(const Ptr& prev, const QImage& now, const QRect& rect)
{
    makeWhole(prev);
    auto next = std::make_shared<HistoryPixels>();
    next->m_whole = std::move(prev->m_whole);
    prev->m_whole = QImage();
    prev->m_next = next;
    QImage& img = next->m_whole;
    const QRect r = rect & img.rect();
    if (r.isEmpty())
        return next;
    const int cols = (img.width() + kTile - 1) / kTile;
    for (int ty = r.top() / kTile; ty <= r.bottom() / kTile; ++ty)
        for (int tx = r.left() / kTile; tx <= r.right() / kTile; ++tx) {
            const int index = ty * cols + tx;
            const QRect t = tileRect(img.size(), index);
            if (sameTile(img, now, t))
                continue;
            prev->m_tiles[index] = img.copy(t);
            copyTile(img, t, now, t.topLeft());
        }
    return next;
}

void HistoryPixels::makeWhole(const Ptr& node)
{
    if (!node || node->isWhole())
        return;
    std::vector<Ptr> path;
    for (Ptr n = node; n; n = n->m_next)
        path.push_back(n);
    // Walk back from the step that has the image, turning each link around.
    for (size_t i = path.size() - 1; i > 0; --i) {
        HistoryPixels& from = *path[i];
        HistoryPixels& to = *path[i - 1];
        QImage img = std::move(from.m_whole);
        from.m_whole = QImage();
        to.m_next.reset();
        swapTiles(img, to.m_tiles); // to.m_tiles now hold what `from` looks like there
        from.m_tiles = std::move(to.m_tiles);
        to.m_tiles.clear();
        from.m_next = path[i - 1];
        to.m_whole = std::move(img);
    }
}

void HistoryPixels::joinUnused(const Ptr& node)
{
    while (node && node->m_next && node->m_next.use_count() == 1 && !node->m_next->isWhole()) {
        const Ptr gone = std::move(node->m_next);
        for (auto& [index, tile] : gone->m_tiles)
            node->m_tiles.emplace(index, tile); // this step's own tiles win
        node->m_next = std::move(gone->m_next);
    }
}

QImage HistoryPixels::pixels() const
{
    if (isWhole())
        return m_whole;
    std::vector<const HistoryPixels*> path;
    const HistoryPixels* n = this;
    for (; n && !n->isWhole(); n = n->m_next.get())
        path.push_back(n);
    if (!n)
        return QImage();
    QImage img = n->m_whole;
    for (auto it = path.rbegin(); it != path.rend(); ++it)
        for (const auto& [index, tile] : (*it)->m_tiles)
            copyTile(img, tileRect(img.size(), index), tile, QPoint(0, 0));
    return img;
}

qint64 HistoryPixels::tileBytes() const
{
    qint64 n = 0;
    for (const auto& [index, tile] : m_tiles)
        n += tile.sizeInBytes();
    return n;
}
