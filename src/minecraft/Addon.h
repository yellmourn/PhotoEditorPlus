#pragma once

#include "AddonFiles.h"

#include "../model/Model3d.h"

#include <QHash>
#include <QImage>
#include <QJsonObject>
#include <QSet>
#include <QVector>

#include <functional>
#include <memory>

// Minecraft writes its JSON files with comments and stray commas; Qt's reader wants neither.
namespace LooseJson {
QJsonValue parse(const QByteArray& text); // undefined = not JSON at all
// Where a value stands in the text: "header/version", "dependencies/0/uuid"... to change it without touching the rest.
struct Span {
    qsizetype from = 0, to = 0;
};
QHash<QString, Span> spans(const QByteArray& text);
}

// An opened Minecraft addon (Bedrock) or resource pack or mod (Java): which packs and textures are in it, and which 3D
// models of the addon wear them.
class Addon
{
public:
    struct Pack {
        enum Kind { Resources, Behavior, Skins, JavaResources, JavaMod };
        Kind kind = Resources;
        QString root; // what the names of its files start with
        QString name, description;
        bool locked = false; // bought in the Marketplace: scrambled
        bool java() const { return kind == JavaResources || kind == JavaMod; }
    };
    struct Texture {
        QString entry; // its name in files()
        int pack = 0;
        QString name; // "cow_brown"
        QString group; // "Blocks", "Items", "Mobs"...
    };
    // A way to show a texture in 3D. `build` goes by the id.
    struct Shape {
        enum Kind { Bedrock, BedrockBlock, Java, Cube, Player } kind = Cube;
        QString id, label;
    };

    static std::shared_ptr<Addon> open(const QString& path, QString* error);
    static std::shared_ptr<Addon> skin(const QString& picture); // a player skin on its own
    static bool canOpen(const QString& path); // by the ending
    static QStringList suffixes();

    AddonFiles& files() { return *m_files; }
    const AddonFiles& files() const { return *m_files; }
    QString path() const { return m_files->path(); }
    QString name() const;
    QString edition() const; // "Bedrock addon", "Java mod"...
    bool java() const;
    bool isSkin() const { return m_skin; }
    bool isWorld() const { return m_world; }
    const QVector<Pack>& packs() const { return m_packs; }
    const QVector<Texture>& textures() const { return m_textures; }
    int indexOf(const QString& entry) const;
    QStringList groups() const; // those that have textures, in a good order

    QImage picture(const QString& entry) const; // null = can't be read
    static QImage decode(const QByteArray& bytes, const QString& name);
    // The file for a changed picture. Pixels that are the same as in `before` keep their exact numbers, also the color of
    // see-through ones, which some textures of the game use.
    static QByteArray encode(const QImage& image, const QString& name, const QByteArray& before, QString* error);
    // One picture of an animated texture, or everything when it stands still.
    QSize frame(const QString& entry, const QSize& size) const;

    QVector<Shape> shapesFor(const QString& entry) const; // the best first
    // `entries` gets the texture of each material: empty = there is none, "+name" = a picture of the game itself, with the
    // name it would have in the addon.
    std::shared_ptr<Model3d> build(const Shape& shape, const QString& entry, QStringList* entries) const;

    // Writes files. The first time a file is changed, the original is kept (see original()). Returns false with a reason.
    bool write(QMap<QString, QByteArray> files, QString* error);
    QByteArray original(const QString& entry) const; // empty = never changed here
    QStringList changed() const;
    bool restore(const QStringList& entries, QString* error);
    // Minecraft (Bedrock) takes an addon it knows only when its version number went up: write() raises it once, and again
    // after this was called.
    void raiseVersionAgain() { m_raised = false; }
    QString version() const; // of the pack with the textures, "1.0.3"

    // A Java resource pack with only the changed textures, for using them without changing the mod.
    QByteArray changesAsPack(const QString& name) const;

    QString dataDir() const; // where originals and layers of this addon are kept

private:
    struct Source;
    Addon() = default;
    bool scan(QString* error);
    void raiseVersions(QMap<QString, QByteArray>& files) const;
    std::shared_ptr<Source> source(int pack) const;
    QVector<std::shared_ptr<Source>> sources(int first) const; // this pack, the others, the game itself

    std::shared_ptr<AddonFiles> m_files;
    QVector<Pack> m_packs;
    QVector<Texture> m_textures;
    QHash<QString, int> m_index;
    bool m_skin = false, m_world = false, m_raised = false;
    mutable QHash<int, std::shared_ptr<Source>> m_sources;
};

// Where Minecraft is on this computer.
namespace MinecraftHome {
QString java(); // the .minecraft folder; empty = not there
QString javaJar(); // the newest version of the game
QString bedrockData(); // com.mojang
QString bedrockVanilla(); // the folder with the game's own resource packs
}
