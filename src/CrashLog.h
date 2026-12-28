#pragma once

#include <QApplication>
#include <QDateTime>
#include <QString>

// Crash reports and an error log, so problems can be traced afterwards.
// - Every run writes a session log (warnings, errors, recent commands) to the CrashReports folder.
// - A crash writes "crash-<time>.txt" (what happened, where, the stack, recent commands and log lines)
//   and on Windows also "crash-<time>.dmp" (a minidump that a debugger can open).
// - An error thrown inside a command is caught, logged as "error-<time>.txt" and shown, and the app keeps running.
// - The AI helper writes "helper-<time>.txt" when it crashes (CrashHandler); if it couldn't, writeHelperReport does.
// - The next start shows the report without private names and asks whether to send it (CrashSend, CrashReportDialog).
namespace CrashLog {

void install();                       // call first thing in main(), after the app name is set
void note(const QString& breadcrumb); // "Menu: Filter > Blur > Gaussian Blur…", "Tool: Brush" …
QString folder();                     // where reports are written
QString lastSessionReport();          // set when the previous run ended unexpectedly (report path, may be empty)
bool previousRunCrashed();
void markCleanExit();                 // call when the app quits normally
QString writeErrorReport(const QString& what); // logs a caught error; returns the report path
QString diagnosticText();             // system info + recent log, for Help > Save Diagnostic Report
void writeHelperReport(const QDateTime& since, int code, const QString& details); // unless it wrote one itself since then
QStringList reports();                // all report files, newest first
void showStartupNotice(QWidget* parent); // "closed unexpectedly last time" dialog, if needed
void showReports(QWidget* parent);    // Help > Send Crash Report

// QApplication that catches exceptions thrown from event handlers instead of closing.
class Application : public QApplication
{
public:
    Application(int& argc, char** argv);
    bool notify(QObject* receiver, QEvent* event) override;
};

} // namespace CrashLog
