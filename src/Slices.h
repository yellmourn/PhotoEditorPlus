#pragma once

#include <QColor>
#include <QImage>
#include <QJsonObject>
#include <QRect>
#include <QString>
#include <QStringList>

#include <functional>
#include <vector>

class Document;

// A part of the page that is saved as its own picture (Slice tool), with what a web page needs to know about it.
struct Slice {
    int id = 0;
    QRect rect;               // document pixels
    QString name;             // file name without the ending; empty = made from the document's name
    QString url, target, message, alt;
    bool image = true;        // false: the cell holds `text` instead of a picture
    QString text;             // may be HTML
    QColor background;        // behind see-through pictures and text; invalid = none
    quint64 layer = 0;        // follows this layer's bounds (Layer > New Layer Based Slice)
    QString format;           // "png", "jpg", "gif", "webp"; empty = the export window's choice
    int quality = 0;          // 1..100, 0 = the export window's choice

    QJsonObject toJson() const;
    static Slice fromJson(const QJsonObject& o);
};

// The document's slices, bottom to top. Kept on the root layer so undo covers them.
struct SliceList {
    std::vector<Slice> items;
    int nextId() const;
    int indexOf(int id) const;
    QJsonObject toJson() const;
    static SliceList fromJson(const QJsonObject& o);
};

namespace Slices {

SliceList list(const Document* doc);
void set(Document* doc, const SliceList& list, const QString& historyName); // empty name = no history step
QRect rect(const Document* doc, const Slice& s); // inside the canvas; empty when nothing is left of it

// The whole page cut up: the user's slices as far as they show, and automatic ones for the rest.
struct Cell {
    QRect rect;
    int slice = -1;           // Slice::id, -1 for an automatic slice
    int number = 0;           // 1, 2, 3... from the top left
};
std::vector<Cell> cells(const Document* doc);

// Splits a slice into equal parts.
void divide(SliceList& list, int id, const QRect& rect, int down, int across);
// One slice for every area between the guides.
SliceList fromGuides(const Document* doc);

struct WebOptions {
    QString folder;
    QString base = "index";   // <base>.html
    QString title;
    QString format = "png";
    int quality = 80;
    bool html = true;
    bool table = false;       // a table instead of placed boxes (for e-mail)
    int which = 0;            // 0 all slices, 1 user slices, 2 the selected ones
    QVector<int> selected;
    QString imageFolder = "images";
};
using Writer = std::function<bool(const QImage&, const QString& path, int quality, QString* why)>;
// Writes the pictures and the page. Returns the files written; `why` is set when something failed.
QStringList exportWeb(const Document* doc, const QImage& page, const WebOptions& o, const Writer& write, QString* why);
QString html(const Document* doc, const std::vector<Cell>& cells, const std::vector<QString>& files, const WebOptions& o);

// Photoshop's slices (image resource 1050).
QByteArray toPsd(const Document& doc);
bool fromPsd(const QByteArray& data, const QSize& size, SliceList* out);

} // namespace Slices
