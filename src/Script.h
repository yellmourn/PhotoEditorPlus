#pragma once

#include "Actions.h"

#include <QColor>
#include <QString>
#include <QVariant>

#include <functional>
#include <memory>
#include <vector>

class Document;
class QWidget;
class ScriptHost;

// Runs .jsx scripts (File > Scripts > Browse). The objects a script sees are written in resources/scripts/dom.js
// on top of the functions of ScriptHost in Script.cpp.
namespace Script {

// What scripts need from the program. Every function must be set.
struct App {
    QWidget* window = nullptr;
    std::function<std::vector<Document*>()> documents;
    std::function<Document*()> active;
    std::function<void(Document*)> activate;
    std::function<Document*(const QString& path, QString* why)> open;
    std::function<void(Document*)> add;               // shows a new document
    std::function<void(Document*, int how)> close;    // 0 save changes, 1 throw them away, 2 ask
    std::function<void(Document*)> settle;            // finish what a tool is doing
    std::function<QString(const ActionStep&)> play;   // filters and menu commands; empty = fine, else what went wrong
    std::function<QString(const QString& set, const QString& action)> playAction;
    std::function<QColor(bool foreground)> color;
    std::function<void(bool foreground, const QColor&)> setColor;
    // Questions. Null ones use normal message windows.
    std::function<void(const QString& text)> alert;
};

struct Result {
    bool ok = true;
    bool stopped = false;  // Esc
    QString error;         // in plain words, with the line
    QString log;           // what the script wrote with $.writeln
};

// The same functions for programs in another language: plug-ins call them by name (PyPlugins.h). Pictures go in and out as
// QImage (straight RGBA8888 or RGBA32FPx4, masks Grayscale8). Everything done to a document becomes one history step.
class Bridge
{
public:
    explicit Bridge(const App& app);
    ~Bridge();
    QVariant call(const QString& name, const QVariantList& args, QString* error);
    int idOf(Document* d);
    void finish(const QString& title, bool keep); // makes the history steps, or takes everything back

private:
    std::unique_ptr<ScriptHost> m_host;
    App m_app;
};

Result run(const QString& code, const QString& path, const App& app);
// ExtendScript lines the engine doesn't know (#target, #include "file") worked in. `why` is set when a file is missing.
QString prepare(const QString& code, const QString& folder, QString* why, int depth = 0);

} // namespace Script
