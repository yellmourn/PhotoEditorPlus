#pragma once

#include <QImage>
#include <QString>

#include <vector>

// Pattern library used by the Pattern Stamp, Fill and brush Texture.
// Built-in patterns are drawn by the app; Edit > Define Pattern adds the user's own.
struct Pattern {
    QString name;
    QImage image;   // ARGB32_Premultiplied
    bool builtIn = true;
    QString id;     // of patterns that came with Photoshop files; styles and brushes ask for them by it
    QString file;   // in the user's pattern folder
};

namespace Patterns {
const std::vector<Pattern>& all();
const Pattern& at(int index);   // index is clamped
int add(const QString& name, const QImage& image, const QString& id = {}); // saves to the user's pattern folder
int latest();                   // the user's own newest one, -1 = none
int find(const QString& id, const QString& name); // -1 = not here
void remove(int index);         // user patterns only
QImage thumbnail(int index, int size);
// Grey value (0..1) of a pattern at a document position, for brush textures.
float grayAt(int index, double x, double y, double scale);
} // namespace Patterns
