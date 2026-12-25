#pragma once

#include <QByteArray>
#include <QMap>
#include <QString>
#include <QStringList>

#include <memory>

// The files inside a Minecraft addon, whatever it is kept in: a .mcaddon, .mcpack, .zip or .jar (all of them zip files),
// a folder, or one picture on its own. Packs inside a pack are looked into as well: "animals.mcpack!textures/cow.png" is a
// file inside animals.mcpack. Names always use "/".
class AddonFiles
{
public:
    static std::shared_ptr<AddonFiles> open(const QString& path, QString* error);
    static std::shared_ptr<AddonFiles> single(const QString& file); // just this file, as if it were alone in its folder
    ~AddonFiles();

    QString path() const { return m_path; }
    bool isFolder() const { return m_kind != Zip; }
    QStringList names() const { return m_names; }
    bool has(const QString& name) const;
    QByteArray read(const QString& name) const; // empty when it can't be read

    // Writes these files and leaves everything else exactly as it was. Names that aren't there yet are added.
    // The addon is written beside the old one first, so nothing is lost when something goes wrong.
    bool write(const QMap<QString, QByteArray>& files, QString* error);

    // A new zip file.
    static QByteArray makeZip(const QMap<QString, QByteArray>& files);
    // Everything of a folder in one zip file.
    QByteArray zipped() const;

private:
    enum Kind { Zip, Folder, Single };
    struct Archive;
    AddonFiles() = default;
    bool scan(QString* error);
    std::shared_ptr<Archive> archive(const QString& container, QString* error = nullptr) const;
    QString filePath(const QString& name) const;

    Kind m_kind = Zip;
    QString m_path;
    QStringList m_names;
    mutable QMap<QString, std::shared_ptr<Archive>> m_archives; // by container ("" = the file itself)
    mutable qint64 m_stamp = 0;
};
