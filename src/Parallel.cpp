#include "Parallel.h"

#include <QSemaphore>
#include <QThread>
#include <QThreadPool>

#include <algorithm>
#include <memory>

void parallelBands(int y0, int y1, int pixelsPerRow, const std::function<void(int, int)>& fn)
{
    const int rows = y1 - y0 + 1;
    if (rows <= 0)
        return;
    static const int cores = std::clamp(QThread::idealThreadCount(), 1, 16);
    thread_local bool inside = false;
    const int bands = inside ? 1 : int(std::min<qint64>({cores, rows, qint64(rows) * std::max(1, pixelsPerRow) / 12000 + 1}));
    if (bands <= 1) {
        fn(y0, y1);
        return;
    }
    static QThreadPool* pool = [] {
        auto* p = new QThreadPool; // lives as long as the program
        p->setMaxThreadCount(std::max(1, cores - 1));
        p->setExpiryTimeout(-1);
        return p;
    }();
    // Shared: the last thread may still be inside release() when acquire() returns here.
    const auto done = std::make_shared<QSemaphore>();
    auto band = [&](int i) { fn(y0 + int(qint64(rows) * i / bands), y0 + int(qint64(rows) * (i + 1) / bands) - 1); };
    for (int i = 1; i < bands; ++i)
        pool->start([&band, i, done] {
            inside = true;
            band(i);
            done->release();
        });
    band(0);
    done->acquire(bands - 1);
}
