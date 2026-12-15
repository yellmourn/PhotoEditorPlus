#pragma once

class QApplication;
class QWidget;

namespace Theme {
void apply(QApplication& app);
void darkTitleBar(QWidget* window); // Windows: dark window title bar to match the panels
}
