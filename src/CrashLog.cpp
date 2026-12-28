// Crash reports, error log and the "closed unexpectedly" notice. What catches the crash itself is CrashHandler.
#include "CrashLog.h"

#include "CrashHandler.h"
#include "Preferences.h"
#include "dialogs/CrashReportDialog.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMessageBox>
#include <QMutex>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTextStream>
#include <QThread>
#include <QUrl>

#include <exception>
#include <new>
#include <utility>

namespace CrashLog {
namespace {

QString g_folder;
QFile* g_session = nullptr;
QMutex g_logMutex;
bool g_previousCrashed = false;
QString g_previousReport;
QtMessageHandler g_prevHandler = nullptr;

QString stamp() { return QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss.zzz"); }

void logLine(const QString& kind, const QString& text)
{
    const QString line = stamp() + "  " + kind + "  " + text;
    CrashHandler::push(line.toUtf8());
    QMutexLocker lock(&g_logMutex);
    if (g_session && g_session->isOpen()) {
        g_session->write(line.toUtf8() + "\n");
        g_session->flush();
    }
}

void messageHandler(QtMsgType type, const QMessageLogContext& ctx, const QString& msg)
{
    static const char* kinds[] = {"debug", "warning", "CRITICAL", "FATAL", "info"};
    const int k = int(type) >= 0 && int(type) < 5 ? int(type) : 0;
    if (type != QtDebugMsg) {
        QString where;
        if (ctx.file)
            where = QString(" [%1:%2]").arg(QFileInfo(QString::fromUtf8(ctx.file)).fileName()).arg(ctx.line);
        logLine(kinds[k], msg + where);
    }
    if (type == QtFatalMsg)
        CrashHandler::report(("Fatal error: " + msg).toUtf8().left(400));
    if (g_prevHandler)
        g_prevHandler(type, ctx, msg);
}

QString lockPath() { return g_folder + "/running.lock"; }

} // namespace

// ---------------------------------------------------------------- public

QString folder() { return g_folder; }
bool previousRunCrashed() { return g_previousCrashed; }
QString lastSessionReport() { return g_previousReport; }

void install()
{
    g_folder = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/CrashReports";
    QDir().mkpath(g_folder);
    // Did the last run end without saying goodbye?
    QFileInfo lock(lockPath());
    if (lock.exists()) {
        g_previousCrashed = true;
        const QDateTime since = lock.lastModified();
        QDateTime newest;
        QDirIterator it(g_folder, {"crash-*.txt"}, QDir::Files);
        while (it.hasNext()) {
            it.next();
            const QFileInfo fi = it.fileInfo();
            if (fi.lastModified() >= since.addSecs(-2) && (!newest.isValid() || fi.lastModified() > newest)) {
                newest = fi.lastModified();
                g_previousReport = fi.absoluteFilePath();
            }
        }
    }
    {
        QFile f(lockPath());
        if (f.open(QIODevice::WriteOnly))
            f.write(QByteArray::number(QCoreApplication::applicationPid()));
    }
    CrashHandler::install({g_folder});
    // Session log: this run, with the previous one kept beside it.
    const QString sessionPath = g_folder + "/session.log";
    QFile::remove(g_folder + "/session-previous.log");
    QFile::rename(sessionPath, g_folder + "/session-previous.log");
    g_session = new QFile(sessionPath);
    if (g_session->open(QIODevice::WriteOnly | QIODevice::Text))
        g_session->write(QString("PhotoEditorPlus %1 started %2 on %3\n").arg(CrashHandler::version(), stamp(), CrashHandler::system()).toUtf8());
    // Keep only the newest 40 files.
    QFileInfoList old = QDir(g_folder).entryInfoList({"crash-*", "error-*", "helper-*"}, QDir::Files, QDir::Time);
    for (int i = 40; i < old.size(); ++i)
        QFile::remove(old[i].absoluteFilePath());

    g_prevHandler = qInstallMessageHandler(messageHandler);
    logLine("info", "session started");
}

void note(const QString& breadcrumb) { logLine("did", breadcrumb); }

void markCleanExit()
{
    logLine("info", "closed normally");
    QFile::remove(lockPath());
}

QString diagnosticText()
{
    QString s;
    QTextStream t(&s);
    t << "PhotoEditorPlus diagnostic report\n";
    t << "Version: " << CrashHandler::version() << "\n";
    t << "System:  " << CrashHandler::system() << "\n";
    t << "Time:    " << stamp() << "\n";
    if (QScreen* sc = QGuiApplication::primaryScreen())
        t << "Screen:  " << sc->size().width() << "x" << sc->size().height() << " at " << sc->devicePixelRatio() * 100 << "%\n";
    t << "Threads: " << QThread::idealThreadCount() << "\n";
    t << "Reports: " << QDir::toNativeSeparators(g_folder) << "\n\nRecent commands and messages:\n";
    for (const QString& line : CrashHandler::recent())
        t << "  " << line << "\n";
    return s;
}

QString writeErrorReport(const QString& what)
{
    logLine("ERROR", what);
    const QString path = g_folder + "/error-" + QDateTime::currentDateTime().toString("yyyyMMdd-hhmmss") + ".txt";
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        f.write(("An error was caught (the program kept running)\nProgram: Editor\nProblem: " + what + "\n\n").toUtf8());
        f.write(diagnosticText().toUtf8());
    }
    return path;
}

void writeHelperReport(const QDateTime& since, int code, const QString& details)
{
    if (g_folder.isEmpty())
        return;
    for (const QFileInfo& fi : QDir(g_folder).entryInfoList({"helper-*.txt"}, QDir::Files))
        if (fi.lastModified() >= since)
            return; // it wrote one itself, with the place in the program where it happened
    QFile f(g_folder + "/helper-" + QDateTime::currentDateTime().toString("yyyyMMdd-hhmmss") + ".txt");
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text))
        return;
    QString s = QString("PhotoEditorPlus crash report\n============================\nProgram: AI helper\nVersion: %1\nSystem:  %2\nTime:    %3\n"
                        "Problem: The AI helper stopped without a word: exit code 0x%4\nDetail:  %5\n\nRecent commands and messages (oldest first):\n")
                    .arg(CrashHandler::version(), CrashHandler::system(), QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss"),
                         QString("%1").arg(quint32(code), 8, 16, QChar('0')).toUpper(), details);
    for (const QString& line : CrashHandler::recent())
        s += "  " + line + "\n";
    f.write(s.toUtf8());
}

QStringList reports()
{
    QStringList l;
    if (!g_folder.isEmpty())
        for (const QFileInfo& fi : QDir(g_folder).entryInfoList({"crash-*.txt", "error-*.txt", "helper-*.txt"}, QDir::Files, QDir::Time))
            l << fi.absoluteFilePath();
    return l;
}

// Crashes nobody was asked about yet, newest first. From now on they count as asked.
static QStringList unseenReports()
{
    QSettings st;
    const bool first = !st.contains("crashReports/seen");
    const QStringList seen = st.value("crashReports/seen").toStringList();
    QStringList names, fresh;
    for (const QString& f : reports()) {
        const QString name = QFileInfo(f).fileName();
        names << name;
        // (Reports of versions that couldn't send any are left alone, except the one of just now.)
        if (!name.startsWith("error") && (first ? f == g_previousReport : !seen.contains(name)))
            fresh << f;
    }
    st.setValue("crashReports/seen", names);
    return fresh;
}

void showStartupNotice(QWidget* parent)
{
    const bool crashed = std::exchange(g_previousCrashed, false);
    const QStringList fresh = unseenReports();
    if (!Preferences::get().askCrashReports)
        return;
    if (!fresh.isEmpty()) {
        const bool helper = QFileInfo(fresh.first()).fileName().startsWith("helper");
        CrashReportDialog(fresh, helper && !crashed ? "The AI helper stopped unexpectedly last time" : "PhotoEditorPlus closed unexpectedly last time", true, parent).exec();
        return;
    }
    if (!crashed)
        return;
    QMessageBox box(parent);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle("PhotoEditorPlus");
    box.setText("PhotoEditorPlus closed unexpectedly last time.");
    box.setInformativeText("No crash report was written (the program may have been stopped from outside, or the PC lost power).\n"
                           "The log of that session is saved as session-previous.log.");
    QPushButton* open = box.addButton("Open Reports Folder", QMessageBox::ActionRole);
    box.addButton(QMessageBox::Close);
    box.exec();
    if (box.clickedButton() == open)
        QDesktopServices::openUrl(QUrl::fromLocalFile(g_folder));
}

void showReports(QWidget* parent)
{
    const QStringList all = reports();
    if (all.isEmpty())
        QMessageBox::information(parent, "Crash Report", "There is no crash report on this PC: nothing has gone wrong so far.");
    else
        CrashReportDialog(all, "Send a crash report", false, parent).exec();
}

// After an error the program survived: what happened, and the way to the report.
static void tellError(const QString& text, const QString& path)
{
    QMessageBox box(QMessageBox::Warning, "PhotoEditorPlus", text, QMessageBox::Close, QApplication::activeWindow());
    QPushButton* send = box.addButton("Send a Report…", QMessageBox::ActionRole);
    box.setDefaultButton(QMessageBox::Close);
    box.exec();
    if (box.clickedButton() == send)
        CrashReportDialog({path}, "Something went wrong", false, QApplication::activeWindow()).exec();
}

// ---------------------------------------------------------------- Application

Application::Application(int& argc, char** argv) : QApplication(argc, argv) {}

bool Application::notify(QObject* receiver, QEvent* event)
{
    try {
        return QApplication::notify(receiver, event);
    } catch (const std::bad_alloc&) {
        const QString path = writeErrorReport("Out of memory while handling an event");
        tellError("There was not enough memory to finish that command.", path);
    } catch (const std::exception& e) {
        const QString path = writeErrorReport(QString("Error: ") + e.what());
        tellError(QString("Something went wrong: %1\n\nThe program kept running.").arg(e.what()), path);
    } catch (...) {
        const QString path = writeErrorReport("Unknown error while handling an event");
        tellError("Something went wrong.\n\nThe program kept running.", path);
    }
    return false;
}

} // namespace CrashLog
