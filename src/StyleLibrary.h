#pragma once

#include "LayerStyle.h"

#include <QImage>
#include <QString>

#include <vector>

struct StylePreset {
    QString name;
    LayerStyle style;
};

namespace StyleLibrary {
std::vector<StylePreset> builtIn();
std::vector<StylePreset> all();                     // built-in, then the user's (QSettings "styles/user")
void saveUser(const std::vector<StylePreset>& user);
void addUser(const QString& name, const LayerStyle& style);
QImage thumb(const LayerStyle& style, int px = 48); // the style on a rounded square
} // namespace StyleLibrary
