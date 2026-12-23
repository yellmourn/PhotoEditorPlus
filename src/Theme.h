#pragma once

class QApplication;
class QWidget;

namespace Theme {
void apply(QApplication& app);
// A button or bar size: larger with Preferences > Interface > Larger buttons for touch screens.
int touch(int px);
void darkTitleBar(QWidget* window); // Windows: dark window title bar to match the panels
}
