// PhotoEditorPlus setup: installs, updates and removes PhotoEditorPlus.
//   PEPSetup                       install or update (files come from the folder beside it)
//   PEPSetup --uninstall           remove the copy this program sits in (restarts from a temporary folder)
//   PEPSetup --uninstall-from DIR  remove the copy in DIR (used by --uninstall)

#include "Installer.h"
#include "SetupWindow.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QMessageBox>

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    // The app's own organisation and name, so settings and data folders are the app's.
    QApplication::setOrganizationName("PhotoEditorPlus");
    QApplication::setApplicationName("PhotoEditorPlus");
    QApplication::setStyle("Fusion");
    const QStringList args = app.arguments();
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
