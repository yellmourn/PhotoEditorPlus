#pragma once

#include <QColor>
#include <QImage>
#include <QJsonObject>
#include <QPainterPath>
#include <QSizeF>
#include <QString>
#include <QStringList>

#include <memory>
#include <vector>

class QPainter;
class MakerChecks; // tests/MakerChecks.cpp

// File > Automate > Craft Pattern: a photo becomes something to do by hand, on pages to print.
//
// Paint by number and "simple shapes" coloring pages: the picture is evened out and reduced to a few colors, areas too
// small to paint join the neighbor that looks most like them, and the borders between areas are followed once each and
// smoothed, so two neighbors always share one clean line. Coloring pages drawn as lines: differences across edges,
// gathered along the edges (a "flow" of the picture), which gives long, calm strokes instead of crumbs.
// Cross-stitch: one cell per stitch, real thread colors, and a chart cut into pages.
namespace Craft {

enum Kind { PaintByNumber, ColoringPage, CrossStitch };

struct PaperSize {
    const char* name;
    double w, h; // mm, upright
};
const std::vector<PaperSize>& papers();
int usualPaper(); // Letter or A4, by country
bool inches();    // the country measures in inches

struct Thread {
    QString code, name;
    QColor color;
};
const std::vector<Thread>& threads();

// One color of the pattern.
struct Ink {
    QColor color;
    QString code;      // thread number; empty = not a thread
    QString name;
    double share = 0;  // of the picture, 0..1
    int stitches = 0;
};

// A finished pattern: drawn from shapes, so it is sharp at every size. Never changed once made, any thread may draw it.
class Pattern
{
public:
    enum Part { Fill = 1, Lines = 2, Marks = 4, Key = 8, All = 15 }; // Marks = numbers and stitch symbols
    struct Layer {
        int part;
        QString name;
        bool visible;
    };

    QSizeF paper;                    // of every page, in mm
    int pages = 1;
    std::vector<Ink> inks;
    int areas = 0;                   // paint by number: how many places to paint
    QSize stitches;                  // cross-stitch
    QSizeF finishedMm;               // cross-stitch: size on the fabric
    int skeins = 0;

    std::vector<Layer> layers(int page) const; // what a page is made of, bottom to top
    void draw(QPainter& p, int page, int parts = All) const; // in mm; without the white of the paper
    QImage render(int page, double dpi, int parts = All) const; // on white when it is all of it, else see-through
    QImage finished(int longest) const;        // what it looks like when the work is done; null for coloring pages
    bool writePdf(const QString& path, QString* why) const;

private:
    friend class Maker;
    friend class ::MakerChecks;
    struct Line {
        QPolygonF points;            // mm on the page
        bool closed = false;
    };
    struct Number {
        QPointF at;
        double height;
        int ink;
    };
    void drawPainting(QPainter& p, int page, int parts) const;
    void drawStitches(QPainter& p, int page, int parts) const;
    void drawKey(QPainter& p, const QRectF& r, int first, int count, int columns) const;
    void drawThreads(QPainter& p, const QRectF& r, int first, int count) const;
    int m_kind = 0;
    QString m_title;
    double m_margin = 10;
    QRectF m_picture;                // where it lies on the page, mm
    QRectF m_key;                    // paint by number: the colors below the picture; empty = on a page of their own
    int m_keyColumns = 1, m_keyRows = 1; // on one page
    std::vector<QPainterPath> m_fills; // one for each ink
    std::vector<Line> m_lines;
    std::vector<Number> m_numbers;
    double m_lineWidth = 0.2;
    QColor m_lineColor = Qt::black;
    QImage m_ink;                    // drawn lines, Alpha8
    std::vector<short> m_cells;      // stitches, -1 = empty
    double m_cell = 3;               // mm on paper
    int m_look = 0, m_count = 14, m_strands = 2;
    QSize m_perPage;                 // stitches on one chart page
    QSize m_sheets;                  // chart pages side by side and one below the other
    int m_threadsFirst = 0, m_threadsMore = 0; // threads listed on the first page and on each of the next ones
    int keyPages() const;
};
using PatternPtr = std::shared_ptr<const Pattern>;

// Works on any thread. See-through parts of the picture stay empty. `quick` = good enough for the screen.
// Settings: kind, title, paper, lying (0 = like the picture, 1 upright, 2 lying), margin;
// paint by number: colors, smallest (mm), smooth, gray (% darkness of lines and numbers), key (0 below, 1 own page, 2 none);
// coloring page: style (0 drawn lines, 1 simple shapes), detail, thick (tenths of a mm);
// cross-stitch: stitches (across), threads, fabric (index of fabrics()), look (0 color + symbols, 1 symbols, 2 color),
// square (tenths of a mm), tidy (0..2).
PatternPtr make(const QImage& picture, const QJsonObject& settings, bool quick = false);

struct Fabric {
    const char* name;
    int count;   // stitches per inch
    int strands; // of thread, usually
};
const std::vector<Fabric>& fabrics();
int skeinsFor(int stitches, int count, int strands); // how many skeins of thread to buy
constexpr int kMostThreads = 60;
constexpr int kMostPages = 60;

// Symbols of the chart: 0 .. kMostThreads - 1, all different. Fits a 1 x 1 square around 0,0.
QPainterPath symbol(int i);

} // namespace Craft
