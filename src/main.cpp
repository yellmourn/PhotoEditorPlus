#include "Filters.h"
#include "MainWindow.h"
#include "Theme.h"

#include <QApplication>
#include <QIcon>
#include <QImageReader>
#include <QSettings>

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
    QApplication app(argc, argv);
    QApplication::setApplicationVersion(APP_VERSION);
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

    return app.exec();
}
