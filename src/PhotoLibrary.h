#pragma once

#include <QDateTime>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QSize>
#include <QString>
#include <QStringList>

// What the photo browser knows about files: stars, color labels and picks (kept in a small file of our
// own, never inside the photos), the notes in them, and small pictures kept on disk.
namespace PhotoLibrary {

struct Mark {
    int stars = 0;      // 0..5
    int label = 0;      // 0 none, 1 red, 2 yellow, 3 green, 4 blue, 5 purple
    int flag = 0;       // 1 pick, -1 rejected
    bool isEmpty() const { return !stars && !label && !flag; }
    bool operator==(const Mark& o) const { return stars == o.stars && label == o.label && flag == o.flag; }
};
QStringList labelNames();       // "No Label", "Red", ...

class Marks : public QObject
{
    Q_OBJECT
public:
    static Marks& get();
    // `known`: true when the person set something here (an empty mark counts too).
    Mark of(const QString& path, bool* known = nullptr) const;
    void set(const QStringList& paths, const Mark& mark);
    void moved(const QString& from, const QString& to);  // also whole folders
    void copied(const QString& from, const QString& to);
    void removed(const QString& path);
    // Stars also go into a small .xmp file beside the photo, which other photo programs read.
    static bool writesSidecars();
    static void setWritesSidecars(bool on);
    void setFile(const QString& file);          // for checks
    void flush();

signals:
    void changed(const QStringList& paths);

private:
    Marks();
    void later();
    QString m_file;
    QHash<QString, Mark> m_marks;
    bool m_dirty = false;
};

// Read from the file itself (slow: call from another thread).
struct Facts {
    bool read = false;
    int stars = 0;                              // from the file or its .xmp
    QString title, author, words, camera;       // words = keywords and description
    QDateTime taken;
    QSize size;
};
Facts facts(const QString& path);
QStringList picture(const QString& path);       // lines for the info panel: "Camera\tCanon ..."

bool isPhoto(const QString& path);              // anything the editor can open as a picture
// A small picture (longest side `box`), from the store on disk when it is still right.
QImage thumbnail(const QString& path, int box = 320);
void tidyThumbnails(qint64 most = 600ll << 20); // the oldest ones go when there are too many

} // namespace PhotoLibrary
