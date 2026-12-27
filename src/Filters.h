#pragma once

#include <QColor>
#include <QImage>
#include <QJsonObject>
#include <QPoint>
#include <QSize>
#include <QString>
#include <QStringList>

#include <functional>
#include <vector>

// Filter menu: every filter is described once (name, menu, settings) and run by Filters::run.
// The same code runs smart filters on smart objects (SmartObjects::setFilterRunner).
namespace Filters {

struct Param {
    enum Type { Int, Double, Choice, Bool, Angle, Color, Seed, Text, File, Folder }; // (the last three: plug-ins)
    QString key;
    QString label;
    Type type = Int;
    double min = 0, max = 100, def = 0;
    int decimals = 0;
    QStringList choices; // Choice
    QString suffix;      // " px", " %", "°"
    QString text;        // Text, File, Folder: the starting value
    bool lines = false;  // Text: several lines
    bool save = false;   // File: one to write
    QString fileTypes;   // File: "*.png *.jpg"
};

struct Context {
    QSize docSize;           // document size (for filters that look at the whole canvas)
    QPoint offset;           // image's top-left in the document
    QColor foreground = Qt::black;
    QColor background = Qt::white;
};

struct Def {
    QString id;              // stable id, saved with smart filters ("gaussianBlur")
    QString menu;            // submenu ("Blur")
    QString name;            // "Gaussian Blur"
    std::vector<Param> params;
    // img is ARGB32 premultiplied; change it in place.
    std::function<void(QImage& img, const QJsonObject& p, const Context& c)> run;
    QString shortcut;
    bool usesColors = false; // needs foreground/background colours (saved with smart filters)
};

const std::vector<Def>& all();
const Def* find(const QString& id);       // also finds external ones (.8bf, G'MIC, Python plug-ins)
// Filters from plug-ins (ids "8bf:..."). Call once at start-up, before the Filter menu is built.
void registerExternal(std::vector<Def> defs);
void addExternal(std::vector<Def> defs);  // more of them, e.g. G'MIC's (ids "gmic:...")
const std::vector<Def>& external();
QStringList menus();         // submenu order
QJsonObject defaults(const Def& d);
// Relight's "depth map" option: a document-sized Grayscale16 map (near = bright) made by the offline AI.
void setDepthMap(const QImage& depth);
const QImage& depthMap();

// Runs a filter (params missing a key use defaults).
void run(const QString& id, QImage& img, const QJsonObject& params, const Context& c);

// Smart filter entry {id, name, params, enabled, opacity} and installing the smart object hook.
QJsonObject smartEntry(const Def& d, const QJsonObject& params, const Context& c);
void installSmartFilterRunner();

// Shared helpers (also used by the Filter Gallery).
void gaussianBlur(QImage& img, double radius);
QRgb sampleBilinear(const QImage& img, double x, double y, int edge = 0); // edge: 0 transparent, 1 repeat, 2 wrap

} // namespace Filters
