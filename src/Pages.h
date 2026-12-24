#pragma once

#include "Layer.h"

#include <QImage>
#include <QJsonObject>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <mutex>
#include <vector>

class Document;
struct Guide;

// One page of a document with several pages, as it was when it was last left. Never changed once it is in a PageSet
// (only filled in: the layers of a page that came from a file are read when they are first needed), so history steps,
// auto-save and the document share it.
struct DocPage {
    quint64 id = 0;
    bool master = false;             // a master page: its layers show on every page that uses it
    QString name;                    // master pages: "Master A"
    quint64 usesMaster = 0;          // the master page shown on this page; 0 = none
    QString rev;                     // master pages: changes with every edit, so pages know when their copy is old
    QSize size;
    double dpi = 72;
    std::vector<int> activePath;
    QImage selection;
    bool codes = false;              // some type on it has a page number in it
    QString numbersDone;             // the "page/count" its own page numbers were drawn with
    QString masterDone;              // which state of the master page its copy shows

    // The layers. Reads them from `file` when they aren't there yet; null when that fails.
    LayerPtr tree() const;
    bool loaded() const;
    void setTree(const LayerPtr& root); // new layers: the file data and the picture no longer fit
    // Guides and document notes belong to a page too, but not to the history.
    struct Extras {
        QJsonObject meta;
        std::vector<Guide> guides;
    };
    Extras extras() const;           // those the page came with
    void setExtras(const Extras& e);
    // The page as PSD data, when it is known.
    QByteArray file() const;
    void setFile(const QByteArray& psd) const;
    // A small picture for the Pages panel; null = not drawn yet.
    QImage thumb() const;
    void setThumb(const QImage& img) const;
    void letGo() const;              // drops the layers when they can be read from `file` again

    DocPage() = default;
    DocPage(const DocPage& o);
    DocPage& operator=(const DocPage&) = delete;

private:
    void load() const;
    mutable std::mutex m_lock;
    mutable LayerPtr m_root;
    mutable std::shared_ptr<const Extras> m_extras;
    mutable QByteArray m_file;
    mutable QImage m_thumb;
};
using DocPagePtr = std::shared_ptr<const DocPage>;

struct PageSet {
    std::vector<DocPagePtr> pages;   // in reading order
    std::vector<DocPagePtr> masters;
    bool facing = false;             // pages lie side by side, like in a booklet
    bool cover = true;               // facing pages: the first page stands alone, on the right

    DocPagePtr find(quint64 id) const;
    int indexOf(quint64 id) const;   // among the pages; -1 = a master page or not there
    quint64 newId() const;
    // Facing pages: the page beside this one (-1 = none), and whether it lies to the left.
    int partner(int index, bool* left = nullptr) const;
    // Pages in groups that lie next to each other; -1 = an empty half.
    std::vector<std::vector<int>> spreads() const;
};
using PageSetPtr = std::shared_ptr<const PageSet>;

// Documents with several pages (Window > Pages). A page has its own layers, size, guides and paths. The document shows
// one of them; the others wait in Document::pages(). The first page is what other programs see of a saved file.
namespace Pages {

constexpr int kThumb = 320; // longest side of the pictures in the panel

int count(const Document* d);              // 1 for ordinary documents
int current(const Document* d);            // 0-based; -1 while a master page is shown
quint64 idAt(const Document* d, int index);
QString label(const Document* d, quint64 id); // "Page 3", "Master A"

// Each of these is one undo step.
void add(Document* d, int at, int howMany, quint64 master = 0);           // empty pages like the current one
void duplicate(Document* d, const std::vector<quint64>& ids);
void remove(Document* d, const std::vector<quint64>& ids);
void move(Document* d, const std::vector<quint64>& ids, int before);     // `before` = index they land in front of
void insert(Document* d, int at, const std::vector<Document*>& from, const QString& historyName);
void setFacing(Document* d, bool facing, bool cover);
quint64 newMaster(Document* d, bool fromCurrent);
void renameMaster(Document* d, quint64 id, const QString& name);
void applyMaster(Document* d, const std::vector<quint64>& pages, quint64 master); // 0 = none
void detachMaster(Document* d);            // the current page keeps the master's layers as its own
// Copies a layer to the facing page, where it carries on at the fold.
bool continueOnFacing(Document* d, Layer* layer, QString* why);

// Where the facing page lies next to the current one, in pixels of the current page. Empty = there is none.
QRectF facingRect(const Document* d, quint64* id = nullptr);
QImage facingPicture(const Document* d);   // cached, at most 2000 pixels on a side

QImage render(const Document* d, int index);
QImage thumbnail(const Document* d, quint64 id); // may take a while the first time
bool hasThumbnail(const Document* d, quint64 id);

// "1-4, 7, 10-" as 0-based page numbers. Empty when it makes no sense.
std::vector<int> parseRange(const QString& text, int count);
// A saddle-stitched booklet: which two pages (0-based, -1 = blank) each side of each sheet shows.
struct SheetSide { int left, right; };
std::vector<SheetSide> bookletSides(int pages);

enum class Layout { Single, Spreads, Booklet };
// What goes on paper: one side of a sheet, or one page of a PDF.
struct Sheet {
    std::vector<int> pages;          // left to right, -1 = blank
    QSizeF inches;                   // of the whole sheet
};
std::vector<Sheet> sheets(const Document* d, const std::vector<int>& pages, Layout layout);
void paint(const Document* d, const Sheet& s, class QPainter& p, const QRectF& target);
bool writePdf(const Document* d, const QString& path, const std::vector<int>& pages, Layout layout, QString* why,
              const std::function<bool(int, int)>& progress = {});

// For Document: the page brought up to date (master's layers, page numbers). The same object when nothing was old.
DocPagePtr prepared(const Document& d, const PageSet& set, const DocPagePtr& page);
bool hasPageCodes(const Layer& root);
void rememberPicture(const DocPagePtr& page, const QImage& composite); // for facingPicture()
std::vector<int> layerPath(const Layer* layer);
Layer* layerAt(Layer* root, const std::vector<int>& path);

} // namespace Pages
