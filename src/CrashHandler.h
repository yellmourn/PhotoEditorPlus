#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

// What catches a crash and writes "<prefix>-<time>.txt" about it: used by the program itself (through CrashLog) and by the
// AI helper, which is a process of its own. Qt Core only.
namespace CrashHandler {

struct Setup {
    QString folder;                 // must exist
    QString prefix = "crash";       // "crash" = the editor, "helper" = the AI helper
    QString program = "Editor";
    bool memoryFile = true;         // Windows: also a .dmp file. It can hold bits of pictures and texts, so it never leaves the PC
};
void install(const Setup& setup);
void watchThread();                 // first thing in a thread of our own: Windows asks each thread what to do with an error nobody handled
void push(const QByteArray& line);  // remembered (the last 80) for the report
QStringList recent();
void report(const QByteArray& what); // writes a report right now (something fatal that isn't a crash)
QString version();
QString system();                   // "Windows 11 Version 24H2 (x86_64), Qt 6.8.3"

} // namespace CrashHandler
