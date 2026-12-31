#pragma once

#include <QImage>
#include <QJsonObject>
#include <QRect>
#include <QString>

#include <vector>

// Many small pictures on one sheet for games and web pages, with a list of where each one is, and the way back.
namespace SpriteSheet {

struct Sprite {
    QString name;
    QImage image;
    // Frames of an animation (SpriteAnim.h): which one, and how it plays.
    QString animation;
    int fps = 0;
    bool backAndForth = false, once = false;
};
// Settings (the window's values): order (0 tight, 1 rows and columns, 2 a row for each animation), columns (0 = by itself), gap, edge (pixels repeated
// around each one), trim (empty edges), power (sizes 256, 512, 1024...), square.
struct Place {
    QString name;
    QRect at;       // on the sheet
    QPoint trimmed; // where that part was in the picture
    QSize full;     // the picture's own size
    QString animation;
    int fps = 0;
    bool backAndForth = false, once = false;
};
struct Sheet {
    QImage image;
    std::vector<Place> places;
};
Sheet pack(const std::vector<Sprite>& sprites, const QJsonObject& s);

// The list of places: "json" (what most game engines read), "xml" (Starling, Sparrow, Phaser), "css" (web pages).
QByteArray list(const Sheet& sheet, const QString& format, const QString& pictureFile);

// The way back: every cell of a grid, or every piece surrounded by nothing (`gap`: pieces closer than this belong together).
std::vector<QRect> grid(const QImage& sheet, QSize cell, int margin, int gap, bool skipEmpty);
std::vector<QRect> pieces(const QImage& sheet, int gap, int smallest = 4);
// Pieces in reading order, as rows: which ones stand side by side.
std::vector<std::vector<QRect>> rows(const std::vector<QRect>& pieces);
// Without the sheet's own background color, when it has one (the color of its corners).
QImage withoutBackground(const QImage& sheet);

} // namespace SpriteSheet
