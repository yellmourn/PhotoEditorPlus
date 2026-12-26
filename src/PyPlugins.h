#pragma once

#include "Filters.h"
#include "Script.h"

#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <functional>
#include <memory>
#include <vector>

// Plug-ins written in Python: small text files that add filters, commands and tools (the Plug-ins menu). Python comes with
// the program (folder python/ next to it), nothing has to be installed. They run in a process of their own, pyhost/host.py,
// and see the program through the module pyhost/pep; pyhost/GUIDE.md is the description for whoever writes one.
// (Plugins.h is something else: Photoshop's .8bf filters.)
namespace PyPlugins {

struct Item {
    enum Kind { Filter, Command, Tool };
    Kind kind = Filter;
    QString id;                      // "py:<plug-in>/<name>"
    QString plugin;                  // Plugin::key
    QString name, about;
    QJsonArray settings;             // as pep.slider() and the others describe them
    QString shortcut;
    bool needsDocument = true;       // Command
    QString cursor, hint;    // Tool
    bool hover = false, keys = false;
    bool colors = false;             // Filter: looks at the foreground and background colors
};

struct Plugin {
    enum State { Off, On, New, Changed, Broken }; // New and Changed wait for the person's yes
    QString key;                     // the file's name without its ending
    QString path;                    // a .py file, or a folder with an __init__.py
    bool builtIn = false;            // came with the program
    QString hash;
    State state = Off;
    QString name, version, author, about;
    QStringList needs;               // "internet", "files", "programs"
    QString error, details;          // Broken: in plain words, and all that Python said
    int line = 0;
    std::vector<Item> items;         // known once it was loaded
};

bool available();                    // Python is there
QString guide();                     // the text of GUIDE.md
QString userFolder();                // where the person's plug-ins are (made when it isn't there)
QString dataFolder(const QString& key);

class Catalog : public QObject
{
    Q_OBJECT
public:
    static Catalog& get();
    const std::vector<Plugin>& plugins() const { return m_plugins; }
    const Plugin* find(const QString& key) const;
    // Of plug-ins that are on, by id.
    const Item* item(const QString& id) const;
    std::vector<Item> items(Item::Kind kind) const;

    // Looks at the folders again. With `wait` everything that is on is loaded before it returns; otherwise what isn't known
    // from last time is loaded in the background, and changed() tells when it's there.
    void rescan(bool wait = false);
    void setOn(const QString& key, bool on); // on = the person says yes to the file as it is now
    void setSeen(const QString& key);        // asked about, not now
    // Reads what a file says about itself, without running it. False when it can't work.
    bool peek(Plugin& p);
    // Puts a file, a folder or a text into the person's folder; returns its key, "" with *error when it can't.
    QString add(const QString& path, QString* error);
    QString addText(const QString& code, const QString& name, QString* error);
    bool remove(const QString& key, QString* error);

signals:
    void changed();

private:
    Catalog() = default;
    void load(Plugin& p);
    void take(Plugin& p, const QVariantMap& description);
    void publish();                  // hands the filters and tools to the rest of the program
    std::vector<Plugin> m_plugins;
    int m_round = 0;
};

// ---- running

// The process plug-ins run in. One job at a time; from any thread.
class Host
{
public:
    Host();
    ~Host();
    struct Handlers {
        std::function<QVariant(const QString& fn, const QVariantList& args, QString* error)> call;
        std::function<bool(float percent)> alive; // asked all the time; false = stop. Below 0 = not said
    };
    // Returns the answer: "ok", and "error", "line", "details" or "stopped" when it didn't work.
    QVariantMap run(const QVariantMap& job, const Handlers& handlers);
    bool dead() const;

private:
    class Thread;
    std::unique_ptr<Thread> m_thread;
};

// One of the waiting processes, or a new one. Goes back by itself.
std::shared_ptr<Host> borrowHost();
void endWaitingHosts();

QVariantMap jobFor(const Item& item, const QJsonObject& settings); // what every job needs
// Problems of a run in words for a message; `details` = for whoever wrote the plug-in.
QString problemText(const QVariantMap& answer);

// Runs a command. Everything it does is one history step; when it fails everything is taken back.
QVariantMap runCommand(const Item& item, const QJsonObject& settings, const Script::App& app, const std::function<bool(float)>& alive,
                       const std::function<void(const QString& fn)>& beforeCall = {});

// ---- filters: ordinary ones for the rest of the program (smart filters, actions, Last Filter), found by Filters::find
const Filters::Def* filterDef(const QString& id);
Filters::Def settingsDef(const Item& item); // its settings for FilterParamPanel; no run
// What went wrong in the last Filters::run() of a plug-in's filter on this thread; empty = nothing.
QVariantMap lastProblem();
void setProgress(const std::function<bool(float)>& alive);
// The next Filters::run() of this filter on these pixels takes `result` instead of working it out again.
void remember(const QString& id, const QJsonObject& params, const QImage& input, const QImage& result);
// The work itself, on any thread. Null = didn't work (see *problem).
QImage runFilter(const Item& item, const QImage& premultiplied, const QJsonObject& params, const Filters::Context& c, QVariantMap* problem,
                 const std::function<bool(float)>& alive);

// ---- what tools need from the main window (it sets these)
struct Window {
    std::function<Script::App()> app;
    std::function<void(const Item&, const QVariantMap& answer)> problem;
    std::function<void(bool on)> quiet; // while a plug-in runs, commands use their saved settings and nothing gets recorded
};
bool opensWindow(const QString& fn); // a call after which the program may wait for the person: no Stop window then
Window& window();
QJsonObject toolSettings(const QString& id);
void setToolSettings(const QString& id, const QJsonObject& s);
QString currentTool();               // the plug-in tool in hand, by id
void setCurrentTool(int number);     // number in items(Tool)

} // namespace PyPlugins
