#pragma once

#include "Addon.h"

// One pack with what its JSON files say about models. Read when it is asked for the first time. The game itself, when it is
// installed, is one more of these: addons leave out what they take over from it.
struct Addon::Source {
    std::shared_ptr<AddonFiles> files;
    QString root;
    bool java = false;
    bool own = true; // part of the addon (not the game's)

    QString entry(const QString& inPack) const { return root + inPack; }
    QJsonObject json(const QString& inPack) const { return LooseJson::parse(files->read(entry(inPack))).toObject(); }
    // The file of a texture that is named without its ending; empty = not here.
    QString texture(const QString& id) const;

    // ---- Bedrock
    struct Entity {
        QString id;
        QHash<QString, QString> textures, geometries; // by their short names
        bool solid = false; // see-through texels are shown all the same
    };
    struct Block {
        QString id, geometry;
        QHash<QString, QString> materials; // name of the material or side -> short name of the texture
    };
    const QJsonObject& geometry(const QString& id) const; // with "bones", "texture_width"...; empty = not here
    const QVector<Entity>& entities() const;
    const QVector<Block>& blocks() const; // from the behavior pack, or blocks.json of the resource pack
    const QHash<QString, QStringList>& terrain() const; // short name of a block texture -> its files
    const QSet<QString>& flipbooks() const; // animated ones
    const QHash<QString, QString>& skins() const; // texture file -> geometry

    // ---- Java: "minecraft:block/stone"
    QJsonObject model(const QString& id) const;
    const QStringList& models() const;

private:
    void readGeometry() const;
    QStringList list(const QString& folder) const; // the .json files in it, within the pack
    mutable bool m_geometryRead = false;
    mutable QHash<QString, QJsonObject> m_geometry;
    mutable std::unique_ptr<QVector<Entity>> m_entities;
    mutable std::unique_ptr<QVector<Block>> m_blocks;
    mutable std::unique_ptr<QHash<QString, QStringList>> m_terrain;
    mutable std::unique_ptr<QSet<QString>> m_flipbooks;
    mutable std::unique_ptr<QHash<QString, QString>> m_skins;
    mutable std::unique_ptr<QStringList> m_models;
    mutable QHash<QString, QJsonObject> m_javaModels;
};
