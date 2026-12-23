#pragma once

#include "Actions.h"

#include <QColor>
#include <QString>

#include <functional>
#include <vector>

class Document;
class QWidget;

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

Result run(const QString& code, const QString& path, const App& app);
// ExtendScript lines the engine doesn't know (#target, #include "file") worked in. `why` is set when a file is missing.
QString prepare(const QString& code, const QString& folder, QString* why, int depth = 0);

} // namespace Script
