#include "CrashLog.h"
#include "Filters.h"
#include "MainWindow.h"
#include "Theme.h"

#include <QApplication>
#include <QIcon>
#include <QImageReader>
#include <QSettings>
#include <QTimer>

#include <stdexcept>

int main(int argc, char* argv[])
{
    QApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication::setApplicationName("PhotoEditorPlus");
    QApplication::setOrganizationName("PhotoEditorPlus");
#ifdef Q_OS_WIN
    // Preferences > Tools > Pen tablet driver: Wintab instead of Windows Ink, for older
    // tablet drivers that don't report pen pressure through Windows Ink.
    if (QSettings().value("prefs/tabletDriver", 0).toInt() == 1 && qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "windows:nowmpointer");
#endif
    // Canvas views use OpenGL (Preferences > Performance > Use Graphics Processor) and can move
    // between windows (floating documents), so every OpenGL surface shares one set of textures.
    QApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    CrashLog::Application app(argc, argv);
    QApplication::setApplicationVersion(APP_VERSION);
    CrashLog::install(); // first, so everything after it is covered
    QApplication::setWindowIcon(QIcon(":/icons/app.png"));
    QImageReader::setAllocationLimit(4096); // allow very large photos (MB)

    Theme::apply(app);
    Filters::installSmartFilterRunner();

    MainWindow window;
    window.show();

    // Files passed on the command line, e.g. from "Open with".
    QStringList files = QApplication::arguments();
    files.removeFirst();
    window.openFiles(files);
    QTimer::singleShot(400, &window, [&window] {
        CrashLog::showStartupNotice(&window);
        window.recoverDocuments();
    });
    // Self-test of the crash reports: PEP_TEST_CRASH=throw or =crash.
    const QByteArray test = qgetenv("PEP_TEST_CRASH");
    if (!test.isEmpty())
        QTimer::singleShot(1500, &window, [test] {
            if (test == "throw")
                throw std::runtime_error("test error from PEP_TEST_CRASH");
            volatile int* p = nullptr;
            *p = 1;
        });

    const int code = app.exec();
    CrashLog::markCleanExit();
    return code;
}
