#pragma once

#include <QIcon>
#include <QString>
#include <functional>

// The program's icons. Every icon file is written in the light gray of the Standard look; Icons::get draws it in
// the colors of the workspace style in use, or takes the style's own picture when there is one
// (resources/looks/<style>/<name>.svg). An icon follows the style by itself, also after switching.
class QPainter;

namespace Icons {

QIcon get(const QString& path);          // ":/icons/brush.svg"
QIcon named(const QString& name);        // "brush"
QPixmap pixmap(const QString& name, int size, qreal dpr, const QColor& color = {}); // in one color
// A little picture drawn by code, on a size x size field: `line` is the icon color of the style in use.
QIcon drawn(int size, const std::function<void(QPainter& p, const QColor& line)>& draw);
void forget();                           // after the style or its colors changed

} // namespace Icons
