#pragma once

#include <QImage>
#include <QJsonObject>
#include <QPoint>
#include <QSize>
#include <QString>

#include <functional>
#include <memory>
#include <vector>

class Document;
class Layer;
using LayerPtr = std::shared_ptr<Layer>;

// Pixel art: a palette nothing else can be painted with, lines without corners, and tile maps (a picture put together
// from small squares, where a change to one square shows up in all of its copies).
namespace PixelArt {

// ---- what a document has of it (on the root layer, so undo covers it; saved in our part of the PSD)
struct Data {
    std::vector<QRgb> palette;
    bool lock = false;         // every change is brought to the palette's colors
    bool hard = true;          // ... and has no half transparent pixels
    QSize tile{16, 16};
    std::vector<QImage> tiles; // ARGB32 premultiplied; a map counts them from 1
    bool together = true;      // painting on a tile changes all of its copies (otherwise that place gets a tile of its own)
    QJsonObject toJson() const;
    static Data fromJson(const QJsonObject& o);
};
const Data& of(const Document* doc);
void set(Document* doc, const Data& d); // the caller commits

// ---- palettes
struct Palette {
    QString name;
    std::vector<QRgb> colors;
};
const std::vector<Palette>& palettes();
std::vector<QRgb> colorsOf(const QImage& img, int most); // the picture's own colors, or the ones that suit it best
bool readPalette(const QString& path, std::vector<QRgb>* colors, QString* why); // .gpl .pal .hex .txt .aco .act or a picture
bool writePalette(const QString& path, const std::vector<QRgb>& colors);        // .gpl
QRgb nearest(QRgb c, const std::vector<QRgb>& palette); // opaque
// Brings the pixels of `rect` to the palette. Returns true if anything changed.
bool snap(QImage& img, const QRect& rect, const std::vector<QRgb>& palette, bool hard);

// ---- lines without corners: the squares a pen passes, one after the other, without the ones that make a step thick
class Line
{
public:
    // `even`: brushes with an even size sit between the squares.
    void begin(const QPointF& p, bool even, std::vector<QPointF>* dabs);
    void to(const QPointF& p, std::vector<QPointF>* dabs);
    void end(std::vector<QPointF>* dabs);

private:
    QPoint cell(const QPointF& p) const;
    QPointF middle(const QPoint& c) const;
    void add(const QPoint& c, std::vector<QPointF>* dabs);
    bool m_even = false, m_waiting = false;
    QPoint m_last, m_done, m_wait;
};

// ---- tile maps: pixel layers with a recipe {"kind": "tiles", "w", "h", "map"}
enum : quint32 { FlipH = 0x80000000u, FlipV = 0x40000000u, Swap = 0x20000000u, Index = 0x1fffffffu }; // as in Tiled
struct Map {
    int w = 0, h = 0;
    std::vector<quint32> cells; // 0 = empty
    quint32 at(int x, int y) const { return x >= 0 && y >= 0 && x < w && y < h ? cells[size_t(y) * w + x] : 0; }
};
bool isMap(const Layer* l);
Map mapOf(const Layer* l);
void setMap(Layer* l, const Map& m);              // the recipe only
QImage tile(const Data& d, quint32 cell);         // turned and flipped as the cell says; null for an empty one
QImage picture(const Data& d, const Map& m);
void paintCell(QImage& img, const Data& d, int x, int y, quint32 cell);
quint32 turned(quint32 cell, char how);           // 'h' or 'v' flipped, 'r' turned to the right
LayerPtr newMap(const Document* doc, const QString& name); // empty, covers the canvas
// Cuts a picture into tiles: the same ones (also mirrored or turned, if asked for) are kept once and added to `d`.
Map cut(const QImage& img, Data& d, bool turnedToo);
quint32 find(const Data& d, const QImage& img, bool turnedToo); // the cell that looks like this, 0 = none
// All tiles on one sheet.
QImage sheet(const Data& d, int columns);

// Files for games: "tmx" (Tiled, with the tile sheet beside it), "json" (Tiled as well) and "csv". Every tile layer goes in.
// Returns the files written, empty = failed (*why).
QStringList exportMap(const Document* doc, const QString& path, QString* why);

// ---- what a change does (called by Document before each history step): new pixels take the palette's colors, painting on a
// tile layer changes its tiles. `before` = the document's layers as they were.
bool watches(const Document* doc);
void afterChange(Document* doc, const Layer* before);

} // namespace PixelArt
