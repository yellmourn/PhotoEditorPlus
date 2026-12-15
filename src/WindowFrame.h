#pragma once

#include <QByteArray>

class QMainWindow;
class QWidget;

// Main window without a separate title bar: the app icon sits left of the menus and the
// minimize / maximize / close buttons on the right end of the menu bar. The empty part of the
// menu bar drags the window (double-click maximizes). On Windows the native frame stays (resizing,
// snapping and the shadow keep working); only its caption is removed.
namespace WindowFrame {

void install(QMainWindow* window);
// Call from QMainWindow::nativeEvent. Returns true when the message was handled.
bool nativeEvent(QMainWindow* window, const QByteArray& eventType, void* message, qintptr* result);
// Keeps the maximize / restore icon right (call from changeEvent on WindowStateChange).
void stateChanged(QMainWindow* window);

} // namespace WindowFrame
