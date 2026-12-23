#pragma once

#include <QByteArray>
#include <QObject>
#include <QSet>
#include <QSizeF>
#include <QString>

#include <map>
#include <vector>

class Document;
class Layer;
class QTimer;

// File > Generate > Image Assets: layers named like files ("logo.png", "200% logo@2x.png + logo.jpg80%")
// are saved as pictures next to the document, and again whenever they change.
namespace ImageAssets {

struct Asset {
    QString folder;       // inside the assets folder; empty = directly in it
    QString file;         // with ending
    QString format;       // png, jpg, gif, svg, webp
    double scale = 1;     // when no size is given
    QSizeF size;          // pixels; 0 = follows the other side
    int quality = 90;     // jpg, webp
    int bits = 32;        // png: 8, 24 or 32
    QString path() const { return folder.isEmpty() ? file : folder + "/" + file; }
};

// What a layer's name asks for; empty when it isn't a file name.
std::vector<Asset> parse(const QString& layerName, double dpi = 72);
// The same with the document's "default 50% small/ + 200% big/@2x" layer applied.
std::vector<Asset> assetsFor(const Document* doc, const Layer* layer);

// A layer or group as an SVG picture: shapes and type as outlines, everything else as pixels. `whole`: the size
// of the document instead of the layer's own.
QByteArray svg(Document* doc, const Layer* layer, bool whole);
bool write(Document* doc, const Layer* layer, const Asset& a, const QString& path, QString* why);

QString folderFor(Document* doc);
bool enabled(const Document* doc);
void setEnabled(Document* doc, bool on); // saved with the document

// Watches one document; made once for every open document (does nothing while the switch is off).
class Watcher : public QObject
{
    Q_OBJECT
public:
    explicit Watcher(Document* doc);
    static Watcher* of(Document* doc); // makes it when needed
    void start();                      // looks for changes soon
    int runNow();                      // brings every picture up to date; how many were written

private:
    bool step();                       // writes one picture; false when there is nothing (left) to do
    QByteArray signature(const Layer* l) const;

    Document* m_doc;
    QTimer* m_timer;
    std::map<QString, QByteArray> m_done; // path -> what it was made from
    QSet<QString> m_written;              // files made by us since the document was opened
    int m_count = 0;
};

} // namespace ImageAssets
