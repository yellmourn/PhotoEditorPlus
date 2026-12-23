#pragma once

#include <QImage>
#include <QObject>
#include <QSize>
#include <QString>
#include <QStringList>
#include <vector>

class Document;

// Ready-made designs (File > New from Template): posts, posters, cards, thumbnails... Each one is a description in
// resources/templates/templates.json that becomes a normal layered document: real type, shapes, and frames for
// pictures. The person's own templates are layered files in the app's data folder (File > Save as Template).
namespace Templates {

struct Info {
    QString id;          // file name for the person's own
    QString name, category, about;
    QSize size;          // pixels
    double dpi = 72;
    bool own = false;
    QString sizeText;    // "1080 × 1080 px" or "18 × 24 in"
};

// The typefaces the designs use, ready for every type layer in the app. Call once at the start.
void loadFonts();
QStringList categories();            // in display order, the person's own not included
std::vector<Info> all();             // the person's own first
QImage preview(const Info& t);       // small picture
// A new document made from the template (null + `error` when that fails). The caller owns it.
Document* create(const Info& t, QString* error = nullptr, QObject* parent = nullptr);

// The person's own.
QString ownFolder();
bool saveOwn(Document* doc, const QString& name, QString* error);
bool removeOwn(const Info& t);

} // namespace Templates
