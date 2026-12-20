#pragma once

#include <QApplication>
#include <QString>

// Crash reports and an error log, so problems can be traced afterwards.
// - Every run writes a session log (warnings, errors, recent commands) to the CrashReports folder.
// - A crash writes "crash-<time>.txt" (what happened, where, the stack, recent commands and log lines)
//   and on Windows also "crash-<time>.dmp" (a minidump that a debugger can open).
// - An error thrown inside a command is caught, logged as "error-<time>.txt" and shown, and the app keeps running.
// - The next start notices an unexpected exit and offers to open the report.
namespace CrashLog {

void install();                       // call first thing in main(), after the app name is set
void note(const QString& breadcrumb); // "Menu: Filter > Blur > Gaussian Blur…", "Tool: Brush" …
QString folder();                     // where reports are written
QString lastSessionReport();          // set when the previous run ended unexpectedly (report path, may be empty)
bool previousRunCrashed();
void markCleanExit();                 // call when the app quits normally
QString writeErrorReport(const QString& what); // logs a caught error; returns the report path
QString diagnosticText();             // system info + recent log, for Help > Save Diagnostic Report
void showStartupNotice(QWidget* parent); // "closed unexpectedly last time" dialog, if needed

// QApplication that catches exceptions thrown from event handlers instead of closing.
class Application : public QApplication
{
public:
    Application(int& argc, char** argv);
    bool notify(QObject* receiver, QEvent* event) override;
};

} // namespace CrashLog
