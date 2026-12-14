#include "Filters.h"
#include "MainWindow.h"
#include "Theme.h"

#include <QApplication>
#include <QIcon>
#include <QImageReader>

int main(int argc, char* argv[])
{
    QApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication app(argc, argv);
    QApplication::setApplicationName("PhotoEditorPlus");
    QApplication::setOrganizationName("PhotoEditorPlus");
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
