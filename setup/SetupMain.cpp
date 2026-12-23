// PhotoEditorPlus setup: installs, updates and removes PhotoEditorPlus.
//   PEPSetup                       install or update (files come from the folder beside it)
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
#include <QTextStream>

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
        Setup::SetupWindow w(Setup::SetupWindow::Mode::Install);
        w.show();
        QApplication::processEvents();
        const QString problem = w.layoutProblem();
        out << "Font: " << QFontInfo(w.font()).family() << " " << QFontInfo(w.font()).pixelSize() << " px\n";
        expect(problem.isEmpty(), "setup pages fit in the window " + problem);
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
        // Back to Core-Only: the AI files go again.
        Setup::InstallJob back(o);
        back.copyFiles();
        expect(!QFile::exists(dir + "/PhotoEditorPlus.AIWorker.exe"), "switching to Core-Only removes the AI helper");
    }
#ifdef Q_OS_WIN
    const Setup::Existing e = Setup::findExisting();
    expect(e.found && QDir(e.dir) == QDir(dir), "installed copy found again (" + e.dir + ")");
#endif
    QFile mine(dir + "/my-notes.txt");
    if (mine.open(QIODevice::WriteOnly))
        mine.write("keep");
    mine.close();
    Setup::UninstallJob un(dir, false, false);
    bool removed = false;
    QObject::connect(&un, &Setup::UninstallJob::done, [&](bool ok, const QString& e2) { removed = ok; err = e2; });
    un.run();
    expect(removed, "uninstall ran " + err);
    expect(!QFile::exists(dir + "/PhotoEditorPlus.exe"), "program removed");
    expect(QFile::exists(dir + "/my-notes.txt"), "other files in the folder kept");
    expect(!Setup::findExisting().found, "no installed copy listed any more");
    out << (fails ? QString("SETUP CHECK FAILED %1\n").arg(fails) : QString("SETUP CHECK PASSED\n"));
    return fails ? 1 : 0;
}
} // namespace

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
    if (args.contains("--uninstall")) {
        const QString dir = QApplication::applicationDirPath();
        if (!QFile::exists(dir + "/PhotoEditorPlus.exe")) {
            QMessageBox::warning(nullptr, "Remove PhotoEditorPlus", "PhotoEditorPlus wasn't found next to this program.");
            return 1;
        }
        if (Setup::relaunchForUninstall(dir))
            return 0;
        QMessageBox::warning(nullptr, "Remove PhotoEditorPlus", "Setup couldn't prepare the uninstall (temporary folder).");
        return 1;
    }
    const int at = args.indexOf("--uninstall-from");
    if (at >= 0 && at + 1 < args.size()) {
        auto* w = new Setup::SetupWindow(Setup::SetupWindow::Mode::Uninstall, QDir::fromNativeSeparators(args[at + 1]));
        w->setAttribute(Qt::WA_DeleteOnClose);
        w->show();
        return app.exec();
    }
    auto* w = new Setup::SetupWindow(Setup::SetupWindow::Mode::Install);
    w->setAttribute(Qt::WA_DeleteOnClose);
    w->show();
    return app.exec();
}
