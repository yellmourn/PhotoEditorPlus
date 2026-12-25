#pragma once

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QMatrix4x4>
#include <QString>
#include <QStringList>
#include <QVector2D>
#include <QVector3D>
#include <QVector>

#include <array>
#include <memory>

// A 3D model to paint on: triangles with places in the texture ("UVs"), materials, and where their pictures come from.
// Y points up, triangles run counter-clockwise seen from outside, and a texture place (0, 0) is the top left corner.
// Never changed once it belongs to a document, so threads can read it freely.
struct Model3d {
    // The pictures a material can have. The first five can be painted, the normal map is only shown.
    enum Map { Color, Roughness, Metal, Bump, Glow, Normal, MapCount };
    static QString mapName(int map); // "Color", "Roughness"...
    static QString mapId(int map); // "color", as stored in files
    static int mapFromId(const QString& id); // -1 = none
    static bool isGreyMap(int map) { return map == Roughness || map == Metal || map == Bump; }

    // Where a picture of a material is: a file, or bytes that were inside the model file.
    struct Picture {
        QString path; // as found on this computer, or as written in the file when it is missing
        QByteArray data;
        bool found = false;
        int channel = -1; // 0..3 = only this channel of the picture counts
        bool inverted = false; // (a gloss map stands for roughness the other way round)
        bool empty() const { return path.isEmpty() && data.isEmpty(); }
    };
    struct Material {
        QString name;
        QColor color = QColor(204, 204, 204);
        QColor glow = Qt::black;
        float roughness = 0.6f, metal = 0;
        std::array<Picture, MapCount> maps;
        bool twoSided = false;
        bool solid = false; // pixelated models: see-through texels don't make holes
        // Worked out by finish():
        int triangles = 0;
        bool hasUv = false; // the triangles have places in the texture
        bool beyondTile = false; // some lie outside the first tile (repeating textures or UDIMs)
    };
    struct Triangle {
        int v[3] = {0, 0, 0};
        int material = 0;
        int part = 0;
    };

    QString name;
    QString sourcePath;
    // Made of few, big texels (Minecraft): they are shown with sharp edges, empty ones are holes, and tools paint whole ones.
    bool pixelated = false;
    QVector<QVector3D> points;
    QVector<Triangle> triangles;
    QVector<QVector3D> normals; // three for each triangle
    QVector<QVector2D> uvs; // three for each triangle
    QVector<Material> materials;
    QStringList parts;
    QStringList notes; // what the person should know about how the file was read
    // Something in the file that only the program it came from can work out ("blender", "3dsmax"; empty = nothing).
    QString needsProgram;
    QStringList needsWhy;

    QVector3D low, high; // the corners of the box around it, from finish()
    QVector3D center() const { return (low + high) / 2; }
    float radius() const { return std::max(1e-9f, (high - low).length() / 2); }

    bool isEmpty() const { return triangles.isEmpty(); }
    // Cleans up after reading: broken triangles, unused materials, names, the box. False = nothing to paint on.
    bool finish();
    // Model stands on another side: turns Z-up coordinates into Y-up ones.
    void zUpToYUp();
    // Gives every tile of a UDIM layout a material of its own (file names with <UDIM> or 1001 in them are followed).
    int splitTiles();
    bool looksLikeTiles() const;
    // The number of the tile a material stands for after splitTiles() (1001...); 0 = it is an ordinary one.
    int tileOf(int material) const;

    QByteArray save() const;
    static std::shared_ptr<Model3d> load(const QByteArray& data);
};

using ModelPtr = std::shared_ptr<const Model3d>;

// Faces with any number of corners, the way modeling programs keep them. Added to a model as triangles.
struct PolyMesh {
    QVector<QVector3D> points;
    QVector<int> starts; // first corner of every face, and one more at the end
    QVector<int> corners; // points
    QVector<QVector2D> uvs; // for each corner, or empty
    QVector<QVector3D> normals; // for each corner, or empty = worked out from the smoothing
    QVector<quint32> smoothing; // for each face: faces that share a bit run into each other softly; empty = all do
    QVector<int> materials; // for each face, or empty
    float smoothAngle = 180; // faces that meet at more than this stay sharp

    int faces() const { return int(starts.size()) - 1; }
    void addFace(std::initializer_list<int> c, int material = 0, quint32 smooth = 1);
    // Every face cut in four and rounded off (Catmull-Clark). Places in the texture stay where they are.
    PolyMesh subdivided(bool keepCorners = false) const; // keepCorners: corners of open edges stay put (as in 3ds Max)
    // Moves the points of a mesh that was subdivided to where they would end up after endlessly many times more.
    void toLimit();
    void addTo(Model3d& model, const QMatrix4x4& place, int part) const;
};
