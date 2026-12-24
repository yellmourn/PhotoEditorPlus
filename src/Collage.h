#pragma once

#include <QRectF>
#include <QSizeF>
#include <QString>

#include <vector>

// Where photos go on a page: collages and sheets of prints.
namespace Collage {

struct Layout {
    QString name;
    std::vector<QRectF> cells; // 0..1 of the page, touching each other
    std::vector<double> angles; // scattered photos; empty = straight
};
// Every arrangement for this many photos. `shapes`: width / height of each photo, `page`: of the page (for the
// arrangements that show photos uncropped).
std::vector<Layout> layouts(int count, const std::vector<double>& shapes, double page, unsigned seed);

// Prints of given sizes, packed on as few sheets as possible (any unit).
struct Print {
    int item = 0;
    QSizeF size;
};
struct Placed {
    int item = 0;
    QRectF rect;
    bool turned = false;
};
std::vector<std::vector<Placed>> pack(const QSizeF& paper, double margin, double gap, const std::vector<Print>& prints);
// How many of one size fit on a sheet.
int fits(const QSizeF& paper, double margin, double gap, const QSizeF& size);

} // namespace Collage
