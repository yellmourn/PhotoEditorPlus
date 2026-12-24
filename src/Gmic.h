#pragma once

#include "Filters.h"

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QObject>
#include <QPointF>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <vector>

class QProcess;

// G'MIC's own collection of filters (https://gmic.eu, CeCILL license): Filter > G'MIC.
// The filters run in a small helper program (gmichost/main.cpp) so that one that crashes, hangs or eats all
// memory can't take the editor down. They come from the file gmic_stdlib.gmic beside it, which also says in
// comments ("#@gui") which settings each filter has. Nothing is ever fetched from the internet.
namespace Gmic {

struct Param {
    enum Type { Int, Float, Bool, Choice, Color, Text, File, Folder, Button, Point, Value, Note, Link, Separator };
    Type type = Note;
    QString name;
    bool redraws = true;             // the preview changes with it
    double min = 0, max = 100;
    QStringList choices;
    bool alpha = false;              // Color: with transparency
    bool lines = false;              // Text: several lines
    bool save = false;               // File: one to write
    QString def;                     // the starting value, as G'MIC takes it
    QString text;                    // Note, Link
    QString url;                     // Link
    QColor color;                    // Point: how it is drawn
    bool removable = false;          // Point: may be taken away ("nan,nan")
    double radius = 6;               // Point: below 0 = percent of the preview's diagonal
    int visible = 2;                 // 0 hidden, 1 greyed out, 2 shown
    int spread = 0;                  // passes that on to the notes 1 above it, 2 below it
    bool hasValue() const { return type < Note; }
};

struct Filter {
    QString id;                      // "gmic:<command>"
    QString category;
    QString name;
    QString command;
    QString preview;                 // the command that makes the preview; "_none_" = there is none
    double zoom = -1;                // the preview is right only at: 0 = 100%, 1 = whole picture, more = that much closer; -1 = any
    bool wholePicture = false;       // the preview command wants the whole picture, not the visible part
    QChar input;                     // which layers it is made for: . this one, * all, + this and below, - this and above, x none, 0 = not said
    QString settings;                // the text of its settings, see params()
};

bool available();                    // the helper and its files are there
const std::vector<Filter>& filters();
const Filter* find(const QString& id);
QStringList categories();
std::vector<Param> params(const Filter& f);
QStringList defaults(const std::vector<Param>& ps); // one entry for each parameter with a value
// "command value,value,..."; missing or broken values are filled in with the starting ones.
QString commandLine(const Filter& f, const std::vector<Param>& ps, const QStringList& values, bool preview);
QStringList valuesOf(const QJsonObject& params);
// The settings in words, for the Smart Filter Inspector.
QStringList describe(const QString& id, const QJsonObject& params);

struct Picture {
    QImage image;                    // straight (not premultiplied) RGBA8888 or RGBA32FPx4
    QString name;                    // layer name
    QPoint pos;                      // where it lies in the document
    double opacity = 1;
    QString mode;                    // blend mode in G'MIC's words
};
Picture picture(const QImage& premultiplied, const QString& name, const QPoint& pos = {}, double opacity = 1, const QString& mode = {});
QImage premultiplied(const QImage& straight); // ARGB32_Premultiplied or RGBA32FPx4_Premultiplied

struct Request {
    QString command;
    QString variables;               // "_name=value _name=value"
    QByteArray memory;               // what the filter kept from its last run
    quint32 seed = 1;                // the same number gives the same random pattern
    std::vector<Picture> pictures;   // topmost layer first
};
struct Outcome {
    bool ok = false;
    bool aborted = false;
    QString error;                   // in plain words
    QString details;                 // what G'MIC said
    QStringList values;              // settings the filter changed itself (null = as they were)
    QList<int> visible;              // and which are shown (-1 = not said)
    QByteArray memory;
    std::vector<Picture> pictures;
};

// One helper process that stays there between runs.
class Helper : public QObject
{
    Q_OBJECT
public:
    explicit Helper(QObject* parent = nullptr);
    ~Helper() override;
    quint32 start(const Request& r); // one at a time: stops a run that is still going
    void cancel();
    bool busy() const { return m_running != 0; }
    void wait(const std::function<bool(float)>& progress); // until finished() was sent; `progress` false = stop

signals:
    void progress(quint32 id, float percent); // below 0 = unknown
    void finished(quint32 id, const Gmic::Outcome& outcome);

private:
    bool ensure();
    void drop();
    void read();
    void message(char kind, const QByteArray& body);
    void gone();
    QProcess* m_process = nullptr;
    QByteArray m_in;
    quint32 m_next = 1;
    quint32 m_running = 0;           // 0 = nothing
    QByteArray m_errors;
};

// Runs one and waits for it, on any thread, in a helper of its own.
Outcome run(const Request& r, const std::function<bool(float)>& progress = {});

// Registers every filter as an ordinary one, so that smart filters, actions, Last Filter and live filters know them.
void addFilters();
// What went wrong in the last Filters::run() of a G'MIC filter on this thread; empty = nothing.
QString lastError();
// Called while a filter runs through Filters::run(); returns false to stop it.
void setProgress(const std::function<bool(float)>& progress);
// The next Filters::run() of this filter on these pixels takes `result` instead of working it out again.
void remember(const QString& id, const QJsonObject& params, const QImage& input, const QImage& result);
// All pictures of a result as one, `size` large.
QImage flatten(const std::vector<Picture>& pictures, const QSize& size);

} // namespace Gmic
