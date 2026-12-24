// Just the workspace style checks (LooksChecks.cpp) as a program of its own: CI runs it on real Windows, with the canvas
// drawn by the (software) graphics card, because windows inside windows behave differently there.
#include "Theme.h"

#include <QApplication>
#include <QIcon>

int runLooksChecks();
int runPagesUiChecks(); // PagesChecks.cpp

int main(int argc, char* argv[])
{
    QApplication::setApplicationName("PhotoEditorPlus-lookscheck"); // (settings of its own)
    QApplication::setOrganizationName("PhotoEditorPlus-lookscheck");
    QApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings); // as in main.cpp
    QApplication app(argc, argv);
    QApplication::setWindowIcon(QIcon(":/icons/app.png"));
    Theme::apply(app);
    if (app.arguments().contains("--pages")) // documents with several pages: both pages of a spread on the canvas
        return runPagesUiChecks() ? 1 : 0;
    return runLooksChecks() ? 1 : 0;
}
