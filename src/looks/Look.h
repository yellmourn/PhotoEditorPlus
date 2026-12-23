#pragma once

#include <QColor>
#include <QObject>
#include <QString>

class QWidget;

// How the program looks in the workspace style in use (UiStyle.h). The interface is written in the grays of
// the Standard look; the other styles translate them into their own colors:
//  - style sheets: every setStyleSheet() is translated by itself (Theme installs the filter). A sheet that shows
//    a color as content (a swatch, a gradient) has the comment kKeep in it and stays as written.
//  - painting by hand: Look::ui(QColor(0x26, 0x26, 0x26)).
//  - icons: Icons::get() (Icons.h).
namespace Look {

inline constexpr const char* kKeep = "/*color*/";

int style();                 // UiStyle::Style
bool standard();
bool light();                // dark text on a light window (Paint.NET style)

QColor ui(const QColor& standardColor);
QString sheet(const QString& standardSheet);   // translated
QString extraSheet();                          // the style's own rules, after the translated program sheet

QColor accent();             // selection and focus
QColor accentText();
QColor window();
QColor text();
QColor canvas();             // around the picture

// Translates a widget's own style sheet when needed (called from the program's event filter).
void adoptSheet(QWidget* w);
void adoptAll();             // after the style changed

// Tells the widgets that draw themselves differently per style (value fields, panels, the tool box) to do so.
class Notifier : public QObject
{
    Q_OBJECT
signals:
    void changed();
};
Notifier* notifier();

} // namespace Look
