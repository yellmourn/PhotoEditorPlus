#pragma once

// Ink and color libraries: spot inks (HKS, DIC, Pantone books...) with their names and measured colors.
// Reads Photoshop color books (.acb), Adobe Swatch Exchange files (.ase) and ICC named color profiles
// (.icc/.icm). Books come from Photoshop when it is on the PC and from the user's own folder; none ship
// with the program (they belong to their makers).

#include <QColor>
#include <QList>
#include <QString>
#include <QStringList>

#include <vector>

namespace InkLibraries {

struct Ink {
    QString name;
    QColor color;
};
struct Book {
    QString title;
    std::vector<Ink> inks;
};

bool read(const QString& path, Book& book, QString* error = nullptr);

struct Entry {
    QString title;
    QString path;
};
QString userFolder();    // AppData/Color Books
QList<Entry> list();     // every library found, by title
// Copies files into userFolder(); returns how many worked. `errors` lists files that can't be read.
int importFiles(const QStringList& files, QStringList* errors);
QString fileFilter();

} // namespace InkLibraries
