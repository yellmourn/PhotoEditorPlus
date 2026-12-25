#include "ModelImport.h"

#include "formats/DocReader.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>

#include <cmath>
#include <cstring>

// USD (.usd, .usda, .usdc, .usdz): the helper docreader/ puts the scene together, this turns what it wrote into a model.
// The format of scene.json and scene.bin is at the top of docreader/src/scene.rs.

namespace {

QColor shown(const QJsonArray& linear)
{
    auto part = [&](int i) {
        const double v = std::clamp(linear.at(i).toDouble(), 0.0, 1.0);
        return float(v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1 / 2.4) - 0.055);
    };
    return QColor::fromRgbF(part(0), part(1), part(2));
}

struct Lists {
    QByteArray data;
    // The list `name` of a part, as numbers of 4 bytes; null when there is none.
    template <class T> const T* get(const QJsonObject& part, const char* name, qsizetype* count) const
    {
        const QJsonArray a = part[QLatin1String(name)].toArray();
        const qsizetype from = qsizetype(a.at(0).toDouble()), n = qsizetype(a.at(1).toDouble());
        *count = 0;
        if (a.size() != 2 || n <= 0 || from < 0 || n > data.size() / 4 || from > data.size() / 4 - n)
            return nullptr;
        *count = n;
        return reinterpret_cast<const T*>(data.constData()) + from;
    }
};

} // namespace

bool ModelImport::readUsd(const QString& path, Model3d& model, QString* error)
{
    const QTemporaryDir dir;
    if (!dir.isValid() || !DocReader::run("read", path, dir.path(), error))
        return false;
    auto load = [&](const QString& name) {
        QFile f(dir.filePath(name));
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    };
    const QJsonObject top = QJsonDocument::fromJson(load("scene.json")).object();
    const Lists lists{load("scene.bin")};

    const QJsonArray materials = top["materials"].toArray();
    for (const QJsonValue& v : materials) {
        const QJsonObject o = v.toObject();
        Model3d::Material m;
        m.name = o["name"].toString();
        if (o.contains("color"))
            m.color = shown(o["color"].toArray());
        if (o.contains("glow"))
            m.glow = shown(o["glow"].toArray());
        m.roughness = float(std::clamp(o["rough"].toDouble(m.roughness), 0.0, 1.0));
        m.metal = float(std::clamp(o["metal"].toDouble(m.metal), 0.0, 1.0));
        const QJsonObject maps = o["maps"].toObject();
        for (auto it = maps.begin(); it != maps.end(); ++it) {
            const int map = Model3d::mapFromId(it.key());
            if (map < 0)
                continue;
            const QJsonObject p = it.value().toObject();
            Model3d::Picture& pic = m.maps[size_t(map)];
            pic.path = p["path"].toString();
            pic.channel = p["channel"].toInt(-1);
            if (p.contains("file")) {
                pic.data = load(p["file"].toString());
                pic.found = !pic.data.isEmpty();
            }
        }
        model.materials.append(m);
    }

    const QJsonArray parts = top["parts"].toArray();
    for (const QJsonValue& v : parts) {
        const QJsonObject o = v.toObject();
        PolyMesh mesh;
        qsizetype points = 0, counts = 0, corners = 0, uvs = 0, normals = 0, faces = 0;
        const float* p = lists.get<float>(o, "points", &points);
        const quint32* c = lists.get<quint32>(o, "counts", &counts);
        const quint32* k = lists.get<quint32>(o, "corners", &corners);
        if (!p || !c || !k)
            continue;
        mesh.points.resize(points / 3);
        std::memcpy(static_cast<void*>(mesh.points.data()), p, size_t(points / 3) * 12);
        mesh.starts.reserve(counts + 1);
        mesh.starts << 0;
        qint64 at = 0;
        for (qsizetype i = 0; i < counts; ++i)
            mesh.starts << int(std::min<qint64>(at += c[i], corners));
        mesh.corners.resize(corners);
        for (qsizetype i = 0; i < corners; ++i)
            mesh.corners[i] = k[i] < quint32(mesh.points.size()) ? int(k[i]) : 0;
        if (const float* u = lists.get<float>(o, "uvs", &uvs); u && uvs == corners * 2) {
            mesh.uvs.resize(corners);
            std::memcpy(static_cast<void*>(mesh.uvs.data()), u, size_t(corners) * 8);
        }
        if (const float* n = lists.get<float>(o, "normals", &normals); n && normals == corners * 3) {
            mesh.normals.resize(corners);
            std::memcpy(static_cast<void*>(mesh.normals.data()), n, size_t(corners) * 12);
        }
        mesh.smoothAngle = float(o["angle"].toDouble(180));
        const int material = o["material"].toInt();
        const quint32* f = lists.get<quint32>(o, "faces", &faces);
        mesh.materials.fill(material, counts);
        for (qsizetype i = 0; f && i < std::min(faces, counts); ++i)
            mesh.materials[i] = int(f[i]);
        const QJsonArray m = o["m"].toArray();
        QMatrix4x4 place;
        for (int i = 0; i < 16; ++i)
            place(i / 4, i % 4) = float(m.at(i).toDouble());
        model.parts << o["name"].toString();
        mesh.addTo(model, place, int(model.parts.size()) - 1);
    }
    const QJsonArray notes = top["notes"].toArray();
    for (const QJsonValue& n : notes)
        model.notes << n.toString();
    if (top["up"].toString() == "Z")
        model.zUpToYUp();
    if (model.triangles.isEmpty() && error)
        *error = "There are no surfaces to paint on in this file.";
    return !model.triangles.isEmpty();
}
