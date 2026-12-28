// Just the workspace style checks (LooksChecks.cpp) as a program of its own: CI runs it on real Windows, with the canvas
// drawn by the (software) graphics card, because windows inside windows behave differently there.
#include "Theme.h"

#include <QApplication>
#include <QIcon>

int runLooksChecks();
int runPagesUiChecks(); // PagesChecks.cpp
int runModelChecks();   // ModelChecks.cpp
int runAddonChecks();   // AddonChecks.cpp
int runSaveChecks();    // SaveChecks.cpp
int runSaveLoop(const QString& file);
int runCrashChecks();   // CrashChecks.cpp
int runCrashNow(const QString& folder, const QString& prefix);
int runFormatChecks();  // FormatChecks.cpp
int runPluginChecks();  // PluginChecks.cpp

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
    if (app.arguments().contains("--model")) // painting on 3D models, with the 3D view beside the canvas
        return runModelChecks() ? 1 : 0;
    if (app.arguments().contains("--addon")) // textures of Minecraft addons
        return runAddonChecks() ? 1 : 0;
    if (app.arguments().value(1) == "--save-loop") // started, and killed, by the save checks
        return runSaveLoop(app.arguments().value(2));
    if (app.arguments().value(1) == "--crash-now") // started by the crash report checks
        return runCrashNow(app.arguments().value(2), app.arguments().value(3));
    if (app.arguments().contains("--crash")) // crash reports and sending them
        return runCrashChecks() ? 1 : 0;
    if (app.arguments().contains("--save")) // files stay whole when the program dies while saving
        return runSaveChecks() ? 1 : 0;
    if (app.arguments().contains("--plugins")) // Python plug-ins
        return runPluginChecks() ? 1 : 0;
    if (app.arguments().contains("--formats")) // files of other programs
        return runFormatChecks() ? 1 : 0;
    return runLooksChecks() ? 1 : 0;
}
