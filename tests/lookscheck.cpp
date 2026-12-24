// Just the workspace style checks (LooksChecks.cpp) as a program of its own: CI runs it on real Windows, with the canvas
// drawn by the (software) graphics card, because windows inside windows behave differently there.
#include "Theme.h"

#include <QApplication>
#include <QIcon>

int runLooksChecks();

int main(int argc, char* argv[])
{
    QApplication::setApplicationName("PhotoEditorPlus-lookscheck"); // (settings of its own)
    QApplication::setOrganizationName("PhotoEditorPlus-lookscheck");
    QApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings); // as in main.cpp
    QApplication app(argc, argv);
    QApplication::setWindowIcon(QIcon(":/icons/app.png"));
    Theme::apply(app);
    return runLooksChecks() ? 1 : 0;
}
