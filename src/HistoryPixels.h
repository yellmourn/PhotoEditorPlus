#pragma once

#include <QImage>

#include <map>
#include <memory>

// A layer's pixels in one history step. The newest step of a painted layer holds the whole image;
// the steps before it only hold the small tiles that were different, plus a link to the step after.
// So a brush stroke costs memory and time for what it painted, not for the whole layer.
class HistoryPixels
{
public:
    using Ptr = std::shared_ptr<HistoryPixels>;

    static Ptr create(const QImage& whole);

    // Records the next step: `now` differs from `prev` only inside `rect`. The whole image moves on to the
    // returned step and `prev` keeps the old tiles.
    static Ptr advance(const Ptr& prev, const QImage& now, const QRect& rect);

    // Makes `node` the step that holds the whole image (the steps between swap their tiles).
    static void makeWhole(const Ptr& node);

    // Joins steps that nothing else uses any more (the history dropped them) into `node`.
    static void joinUnused(const Ptr& node);

    bool isWhole() const { return !m_whole.isNull(); }
    const QImage& whole() const { return m_whole; } // null unless isWhole()
    QImage pixels() const;                          // the step's image, put together when needed
    qint64 tileBytes() const;

    // cacheKey of the document's own copy of these pixels, to tell if the layer was changed since.
    qint64 liveKey = 0;

private:
    using Tiles = std::map<int, QImage>;
    static QRect tileRect(const QSize& size, int index);
    static void swapTiles(QImage& img, Tiles& tiles);

    QImage m_whole;
    Ptr m_next;    // the step these tiles are relative to (null when whole)
    Tiles m_tiles;
};
