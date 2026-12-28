// PhotoEditorPlus setup: installs, updates and removes PhotoEditorPlus.
//   PEPSetup                       install or update (files come from the folder beside it)
//   PEPSetup --update              the editor's update window started it: updates an older copy without asking
//   PEPSetup --uninstall           remove the copy this program sits in (restarts from a temporary folder)
//   PEPSetup --uninstall-from DIR  remove the copy in DIR (used by --uninstall)

#include "Installer.h"
#include "SetupWindow.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFontInfo>
#include <QMessageBox>
#include <QSettings>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTextStream>
#include <QThread>
#include <QTimer>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
// Build-machine check: system check, install into DIR, check the result, uninstall, check again.
int selfTest(const QString& dir)
{
    QTextStream out(stdout);
    int fails = 0;
    auto expect = [&](bool ok, const QString& what) {
        out << (ok ? "ok   " : "FAIL ") << what << "\n";
        out.flush();
        if (!ok)
            ++fails;
    };
    const Setup::SystemInfo info = Setup::check();
    out << "System: " << info.os << " | " << info.cpu << " | " << info.ramMB << " MB | " << info.gpu << " ("
        << info.vramMB << " MB) | DX11 " << info.d3d11 << " DX12 " << info.d3d12 << " Vulkan " << info.vulkan
        << " OpenGL " << info.opengl << "\n";
    expect(info.ramMB > 0 && !info.cpu.isEmpty(), "system check found processor and memory");
    {
        Setup::SetupWindow w(Setup::SetupWindow::Mode::Install, {});
        w.show();
        QApplication::processEvents();
        const QString problem = w.layoutProblem();
        out << "Font: " << QFontInfo(w.font()).family() << " " << QFontInfo(w.font()).pixelSize() << " px\n";
        expect(problem.isEmpty(), "setup pages fit in the window " + problem);
    }
    const QString shots = qEnvironmentVariable("PEP_SETUP_SHOTS");
    auto shot = [&](const QString& name) { return shots.isEmpty() ? QString() : shots + "/" + name + ".png"; };
    Setup::forgetAgreed();
    {
        Setup::SetupWindow w(Setup::SetupWindow::Mode::Install, {});
        w.show();
        const QString problem = w.agreementProblem(shot("agreement-new"));
        expect(problem.isEmpty(), "a new install needs the agreement and the age " + problem);
    }
    using Found = Setup::Found;
    using Window = Setup::SetupWindow;
    auto copy = [&](const QString& version) { return Setup::Existing{true, dir, version, false}; };
    expect(Setup::compare({}, "0.1.9") == Found::Nothing && Setup::compare(copy("0.1.99"), "0.1.100") == Found::Older
               && Setup::compare(copy("0.1.100"), "0.1.100") == Found::Same && Setup::compare(copy("0.1.101"), "0.1.100") == Found::Newer
               && Setup::compare(copy(""), "0.1.100") == Found::Older && Setup::compare(copy("0.2"), "0.1.100") == Found::Newer,
           "versions are compared as numbers");
    QDir().mkpath(dir);
    for (const auto& [name, version] : {std::pair<QString, QString>{"older", "0.0.1"}, {"same", Setup::setupVersion()}, {"newer", "999.0"}}) {
        Window w(Window::Mode::Install, copy(version));
        w.show();
        const QString problem = w.installedProblem(shot("installed-" + name));
        expect(problem.isEmpty(), "first page with the " + name + " version installed " + problem);
    }
    Setup::Options o;
    o.dir = dir;
    o.writeSettings = false;
    Setup::InstallJob job(o);
    bool copied = false;
    QObject::connect(&job, &Setup::InstallJob::copied, [&](bool ok) { copied = ok; });
    job.copyFiles();
    expect(copied, "files copied: " + job.error());
    QString err;
    expect(job.finish(&err), "shortcuts and entries: " + err);
    expect(QFile::exists(dir + "/PhotoEditorPlus.exe") && QFile::exists(dir + "/install-files.txt"), "program in place");
    // Core-Only (no AI tier): no AI helper and no AI engine.
    expect(!QFile::exists(dir + "/PhotoEditorPlus.AIWorker.exe") && !QFile::exists(dir + "/ai/dml/onnxruntime.dll"),
           "Core-Only install has no AI files");
    const bool sourceHasAi = QFile::exists(Setup::sourceDir() + "/PhotoEditorPlus.AIWorker.exe");
    if (sourceHasAi) {
        // With an AI tier the helper and the DirectML engine are installed; the helper loads its engine.
        Setup::Options ai = o;
        ai.aiTier = 1;
        Setup::InstallJob aiJob(ai);
        bool aiCopied = false;
        QObject::connect(&aiJob, &Setup::InstallJob::copied, [&](bool ok) { aiCopied = ok; });
        aiJob.copyFiles();
        expect(aiCopied && QFile::exists(dir + "/PhotoEditorPlus.AIWorker.exe") && QFile::exists(dir + "/ai/dml/onnxruntime.dll"),
               "AI tier install has the AI helper and engine");
        QProcess probe;
        probe.start(dir + "/PhotoEditorPlus.AIWorker.exe", {"--probe"});
        const bool ran = probe.waitForFinished(60000);
        const QByteArray answer = probe.readAllStandardOutput().trimmed();
        out << "AI helper probe: " << answer << "\n";
        expect(ran && answer.contains("\"dml\":{\"ok\":true"), "AI helper loads the DirectML engine");
        // Updating and repairing go straight to work and keep what was chosen: the AI helper, and no desktop shortcut.
        ai.desktopShortcut = false;
        Setup::InstallJob noShortcut(ai);
        noShortcut.copyFiles();
        noShortcut.finish(&err);
        const QString settings = QString::number(Setup::savedSetting("setup/aiTier"));
        {
            Window w(Window::Mode::Install, copy("0.0.1"));
            w.show();
            const QString problem = w.agreementProblem(shot("agreement-update"));
            expect(problem.isEmpty(), "an update from a version without the agreement asks for it " + problem);
        }
        {
            Window w(Window::Mode::Install, copy("0.0.1"));
            w.show();
            w.updateNow();
            expect(w.waitsForAgreement(), "an update started by the program asks for it too");
        }
        {
            QFile::remove(dir + "/PhotoEditorPlus.exe");
            Window w(Window::Mode::Install, copy("0.0.1"));
            w.show();
            const QString problem = w.tryAction(Window::Action::Update, shot("update-done"));
            expect(problem.isEmpty() && QFile::exists(dir + "/PhotoEditorPlus.exe"), "update goes straight to the end " + problem);
            expect(Setup::agreedBefore(), "the agreement is remembered, the repair below doesn't ask again");
        }
        expect(QFile::exists(dir + "/PhotoEditorPlus.AIWorker.exe") && !Setup::hasDesktopShortcut()
                   && settings == QString::number(Setup::savedSetting("setup/aiTier")), "update keeps the choices made before");
        {
            QFile::remove(dir + "/PhotoEditorPlus.exe");
            QFile::remove(dir + "/PhotoEditorPlus.AIWorker.exe");
            const Setup::Existing damaged = Setup::findExisting();
            expect(damaged.found, "a damaged copy is found");
            Window w(Window::Mode::Install, copy(Setup::setupVersion()));
            w.show();
            const QString problem = w.tryAction(Window::Action::Repair, shot("repair-done"));
            expect(problem.isEmpty() && QFile::exists(dir + "/PhotoEditorPlus.exe") && QFile::exists(dir + "/PhotoEditorPlus.AIWorker.exe"),
                   "repair puts missing files back " + problem);
        }
        // Installing over a broken copy repairs it (its uninstaller runs further down).
        const QString self = QFileInfo(QCoreApplication::applicationFilePath()).fileName();
        QFile::remove(dir + "/Qt6Network.dll");
        QFile stale(dir + "/" + self);
        stale.remove();
        if (stale.open(QIODevice::WriteOnly))
            stale.write("an uninstaller that can't start");
        stale.close();
        // Back to Core-Only: the AI files go again.
        Setup::InstallJob back(o);
        back.copyFiles();
        expect(!QFile::exists(dir + "/PhotoEditorPlus.AIWorker.exe"), "switching to Core-Only removes the AI helper");
        expect(QFileInfo(dir + "/" + self).size() == QFileInfo(QCoreApplication::applicationFilePath()).size(),
               "installing again repairs a broken copy");
    }
#ifdef Q_OS_WIN
    const Setup::Existing e = Setup::findExisting();
    expect(e.found && QDir(e.dir) == QDir(dir), "installed copy found again (" + e.dir + ")");
#endif
    QFile mine(dir + "/my-notes.txt");
    if (mine.open(QIODevice::WriteOnly))
        mine.write("keep");
    mine.close();
    // The way Windows does it: start the installed copy, which starts itself again from a temporary folder.
    // Only Windows' own folders are searched for DLLs, so a file missing from that copy shows up here
    // even when the build machine has Qt.
    const QString report = QDir::tempPath() + "/pep-uninstall-check.txt";
    QFile::remove(report);
    QProcess un;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
#ifdef Q_OS_WIN
    const QString root = env.value("SystemRoot");
    env.insert("PATH", root + "\\System32;" + root);
    SetErrorMode(SEM_FAILCRITICALERRORS); // a program that can't start ends instead of showing a message
#endif
    env.remove("QT_PLUGIN_PATH");
    env.remove("QT_QPA_PLATFORM_PLUGIN_PATH");
    un.setProcessEnvironment(env);
    // The second copy inherits these, and a pipe would be closed by the time it writes to it.
    un.setStandardOutputFile(QProcess::nullDevice());
    un.setStandardErrorFile(QProcess::nullDevice());
    un.start(dir + "/" + QFileInfo(QCoreApplication::applicationFilePath()).fileName(), {"--uninstall", "--check", report});
    expect(un.waitForFinished(60000) && un.exitStatus() == QProcess::NormalExit && un.exitCode() == 0, "installed uninstaller starts");
    QString said;
    for (int i = 0; i < 600 && said.isEmpty(); ++i) {
        QThread::msleep(200);
        QFile f(report);
        if (f.open(QIODevice::ReadOnly))
            said = QString::fromUtf8(f.readAll());
    }
    QFile::remove(report);
    expect(said == "ok", "its copy in the temporary folder starts and removes the program: " + (said.isEmpty() ? QString("never started") : said));
    expect(!QFile::exists(dir + "/PhotoEditorPlus.exe"), "program removed");
    expect(QFile::exists(dir + "/my-notes.txt"), "other files in the folder kept");
    expect(!Setup::findExisting().found, "no installed copy listed any more");
    out << (fails ? QString("SETUP CHECK FAILED %1\n").arg(fails) : QString("SETUP CHECK PASSED\n"));
    return fails ? 1 : 0;
}
} // namespace

// The uninstall window without anyone to press its buttons (selfTest): shows it, removes the program and
// writes "ok" or what went wrong into REPORT.
static int uninstallCheck(const QString& dir, const QString& report)
{
    QString said;
    {
        Setup::SetupWindow w(Setup::SetupWindow::Mode::Uninstall, {true, dir, {}, false});
        w.show();
        QApplication::processEvents();
        QThread::msleep(2000); // the copy that started this one is closing: its files are in use until then
    }
    Setup::UninstallJob job(dir, false, false);
    QObject::connect(&job, &Setup::UninstallJob::done, [&](bool ok, const QString& e) {
        if (!ok || !e.isEmpty())
            said += " " + (e.isEmpty() ? QString("removing failed") : e);
    });
    job.run();
    QFile f(report + ".part");
    if (!f.open(QIODevice::WriteOnly))
        return 1;
    f.write(said.isEmpty() ? QByteArray("ok") : said.toUtf8());
    f.close();
    f.rename(report);
    Setup::scheduleSelfCleanup();
    return 0;
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    // The app's own organisation and name, so settings and data folders are the app's.
    QApplication::setOrganizationName("PhotoEditorPlus");
    QApplication::setApplicationName("PhotoEditorPlus");
    QApplication::setStyle("Fusion");
    const QStringList args = app.arguments();
    const int st = args.indexOf("--selftest");
    if (st >= 0 && st + 1 < args.size())
        return selfTest(QDir::fromNativeSeparators(args[st + 1]));
    const int ch = args.indexOf("--check");
    const QString report = ch >= 0 && ch + 1 < args.size() ? args[ch + 1] : QString();
    if (args.contains("--uninstall")) {
        const QString dir = QApplication::applicationDirPath();
        if (!QFile::exists(dir + "/PhotoEditorPlus.exe")) {
            QMessageBox::warning(nullptr, "Remove PhotoEditorPlus", "PhotoEditorPlus wasn't found next to this program.");
            return 1;
        }
        if (Setup::relaunchForUninstall(dir, report.isEmpty() ? QStringList() : QStringList{"--check", report}))
            return 0;
        QMessageBox::warning(nullptr, "Remove PhotoEditorPlus", "Setup couldn't prepare the uninstall (temporary folder).");
        return 1;
    }
    const int at = args.indexOf("--uninstall-from");
    if (at >= 0 && at + 1 < args.size()) {
        if (!report.isEmpty())
            return uninstallCheck(QDir::fromNativeSeparators(args[at + 1]), report);
        auto* w = new Setup::SetupWindow(Setup::SetupWindow::Mode::Uninstall, {true, QDir::fromNativeSeparators(args[at + 1]), {}, false});
        w->setAttribute(Qt::WA_DeleteOnClose);
        w->show();
        return app.exec();
    }
    auto* w = new Setup::SetupWindow(Setup::SetupWindow::Mode::Install, Setup::findExisting());
    w->setAttribute(Qt::WA_DeleteOnClose);
    w->show();
    if (args.contains("--update"))
        QTimer::singleShot(0, w, &Setup::SetupWindow::updateNow);
    return app.exec();
}
