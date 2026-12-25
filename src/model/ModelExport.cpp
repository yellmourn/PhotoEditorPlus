#include "ModelExport.h"

#include "../Parallel.h"
#include "../TextureSet.h"

#include <QBuffer>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QtEndian>

#include <cmath>
#include <cstring>

namespace ModelExport {
namespace {

QString plain(QString s)
{
    for (QChar& c : s)
        if (!c.isLetterOrNumber() && c != '-' && c != '_' && c != ' ' && c != '.')
            c = '_';
    return s.trimmed();
}

QByteArray png(const QImage& image)
{
    QByteArray out;
    QBuffer buffer(&out);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return out;
}

double linear(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }

struct Corner {
    QVector3D p, n;
    QVector2D uv;
    bool operator==(const Corner& o) const { return p == o.p && n == o.n && uv == o.uv; }
};
size_t qHash(const Corner& c, size_t seed = 0) { return qHashBits(&c, sizeof(Corner), seed); }

} // namespace

namespace {
// "robot_Body" and, for the tiles of a layout (UDIM), their number
QString baseName(const Model3d& model, int material, QString* tile)
{
    QString base = plain(QFileInfo(model.name).completeBaseName().isEmpty() ? model.name : QFileInfo(model.name).completeBaseName());
    if (base.isEmpty())
        base = QStringLiteral("model");
    const QString name = model.materials.value(material).name;
    const int number = model.tileOf(material);
    tile->clear();
    if (number) {
        *tile = '.' + QString::number(number);
        const QString rest = name.left(name.size() - 5);
        for (const Model3d::Material& m : model.materials)
            if (!m.name.startsWith(rest + ' '))
                return base + '_' + plain(rest);
        return base; // (all tiles belong to the only material)
    }
    return model.materials.size() > 1 ? base + '_' + plain(name) : base;
}
} // namespace

QString pictureName(const Model3d& model, int material, int map, const QString& ending)
{
    QString tile;
    const QString base = baseName(model, material, &tile);
    return base + '_' + Model3d::mapName(map) + tile + '.' + ending;
}

QImage normalOf(const std::array<QImage, Model3d::MapCount>& maps)
{
    const QImage &own = maps[Model3d::Normal], &bump = maps[Model3d::Bump];
    if (bump.isNull())
        return own.isNull() ? QImage() : own.convertToFormat(QImage::Format_RGB32);
    const QImage fine = normalFromBump(bump);
    if (own.isNull())
        return fine;
    // The bumps lean on the direction that is there already.
    QImage out = own.convertToFormat(QImage::Format_RGB32);
    if (out.width() < fine.width())
        out = out.scaled(fine.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
    const QImage over = fine.size() == out.size() ? fine : fine.scaled(out.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB32);
    uchar* bits = out.bits();
    const auto stride = out.bytesPerLine();
    parallelBands(0, out.height() - 1, out.width() * 4, [&](int first, int last) {
        for (int y = first; y <= last; ++y) {
            QRgb* o = reinterpret_cast<QRgb*>(bits + y * stride);
            const QRgb* f = reinterpret_cast<const QRgb*>(over.constScanLine(y));
            for (int x = 0; x < over.width(); ++x) {
                auto v = [](int c) { return float(c) / 127.5f - 1; };
                const float ax = v(qRed(o[x])), ay = v(qGreen(o[x])), az = v(qBlue(o[x])) + 1;
                const float bx = -v(qRed(f[x])), by = -v(qGreen(f[x])), bz = v(qBlue(f[x]));
                const float k = (ax * bx + ay * by + az * bz) / std::max(1e-3f, az);
                const float nx = ax * k - bx, ny = ay * k - by, nz = az * k - bz, l = 127.5f / std::max(1e-6f, std::sqrt(nx * nx + ny * ny + nz * nz));
                auto byte = [](float c) { return std::clamp(int(std::lround(c)), 0, 255); };
                o[x] = qRgb(byte(nx * l + 127.5f), byte(ny * l + 127.5f), byte(nz * l + 127.5f));
            }
        }
    });
    return out;
}

QVector<QPair<QString, QImage>> filesFor(const QString& program, const Model3d& model, int material, const std::array<QImage, Model3d::MapCount>& maps, const QImage& shade)
{
    const Model3d::Material& m = model.materials[material];
    QSize size;
    for (const QImage& i : maps)
        if (i.width() > size.width())
            size = i.size();
    if (size.isEmpty())
        size = QSize(64, 64); // (only plain values)
    auto fit = [&](const QImage& i, QImage::Format format, const QColor& other) {
        if (i.isNull()) {
            QImage p(size, format);
            p.fill(other);
            return p;
        }
        return (i.size() == size ? i : i.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)).convertToFormat(format);
    };
    auto grey = [](float v) { return QColor::fromRgbF(v, v, v); };
    TextureSet::Maps set;
    set.color = fit(maps[Model3d::Color], QImage::Format_ARGB32, m.color);
    set.rough = fit(maps[Model3d::Roughness], QImage::Format_Grayscale8, grey(m.roughness));
    set.metal = fit(maps[Model3d::Metal], QImage::Format_Grayscale8, grey(m.metal));
    set.shade = fit(shade, QImage::Format_Grayscale8, Qt::white);
    set.height = fit(maps[Model3d::Bump], QImage::Format_Grayscale16, QColor(128, 128, 128));
    set.normal = fit(normalOf(maps), QImage::Format_RGB32, QColor(128, 128, 255));
    for (const TextureSet::Program& p : TextureSet::programs())
        if (program == p.id && p.directx) // green points down there
            for (int y = 0; y < set.normal.height(); ++y) {
                QRgb* o = reinterpret_cast<QRgb*>(set.normal.scanLine(y));
                for (int x = 0; x < set.normal.width(); ++x)
                    o[x] = qRgb(qRed(o[x]), 255 - qGreen(o[x]), qBlue(o[x]));
            }
    QString tile;
    const QString base = (program == "unreal" ? "T_" : "") + baseName(model, material, &tile);
    QVector<QPair<QString, QImage>> out;
    for (const TextureSet::File& f : TextureSet::files(set, program)) {
        const QString what = f.suffix.toLower();
        if ((what == "_height" && maps[Model3d::Bump].isNull()) || (what == "_occlusion" && shade.isNull()))
            continue;
        out.append({base + f.suffix + tile, f.image});
    }
    if (!maps[Model3d::Glow].isNull())
        out.append({base + (program == "unity" ? "_Emission" : program == "unreal" ? "_Emissive" : "_emission") + tile, fit(maps[Model3d::Glow], QImage::Format_RGB32, Qt::black)});
    return out;
}

QImage normalFromBump(const QImage& bump, float strength)
{
    const QImage grey = bump.convertToFormat(QImage::Format_Grayscale16);
    QImage out(grey.size(), QImage::Format_RGB32);
    const int w = grey.width(), h = grey.height();
    // Steeper on big pictures: the same dent takes more pixels there.
    const float k = strength * 4 * float(std::max(w, h)) / 1024.f;
    uchar* bits = out.bits();
    const auto stride = out.bytesPerLine();
    parallelBands(0, h - 1, w, [&](int first, int last) {
        for (int y = first; y <= last; ++y) {
            auto row = [&](int r) { return reinterpret_cast<const quint16*>(grey.constScanLine((r + h) % h)); };
            const quint16 *up = row(y - 1), *mid = row(y), *down = row(y + 1);
            QRgb* o = reinterpret_cast<QRgb*>(bits + y * stride);
            for (int x = 0; x < w; ++x) {
                const float dx = float(mid[(x + w - 1) % w] - mid[(x + 1) % w]) / 65535 * k;
                const float dy = float(down[x] - up[x]) / 65535 * k; // (green points up)
                const float n = 1 / std::sqrt(dx * dx + dy * dy + 1);
                o[x] = qRgb(int(std::lround((dx * n + 1) * 127.5f)), int(std::lround((dy * n + 1) * 127.5f)), int(std::lround((n + 1) * 127.5f)));
            }
        }
    });
    return out;
}

bool writeGlb(const Model3d& model, const Pictures& pictures, const QString& path, QString* error)
{
    QByteArray bin;
    QJsonArray views, accessors, images, textures, materials, meshes, nodes;
    auto view = [&](const QByteArray& data, int target) {
        while (bin.size() % 4)
            bin += '\0';
        QJsonObject v{{"buffer", 0}, {"byteOffset", double(bin.size())}, {"byteLength", double(data.size())}};
        if (target)
            v["target"] = target;
        bin += data;
        views.append(v);
        return int(views.size()) - 1;
    };
    auto texture = [&](const QImage& image) {
        images.append(QJsonObject{{"bufferView", view(png(image), 0)}, {"mimeType", "image/png"}});
        textures.append(QJsonObject{{"source", int(images.size()) - 1}, {"sampler", 0}});
        return QJsonObject{{"index", int(textures.size()) - 1}};
    };
    for (int m = 0; m < model.materials.size(); ++m) {
        const Model3d::Material& mat = model.materials[m];
        const auto maps = pictures.value(m);
        QJsonObject pbr;
        QJsonObject o{{"name", mat.name}, {"doubleSided", mat.twoSided}};
        if (!maps[Model3d::Color].isNull()) {
            pbr["baseColorTexture"] = texture(maps[Model3d::Color]);
            if (maps[Model3d::Color].hasAlphaChannel()) {
                const QImage a = maps[Model3d::Color].convertToFormat(QImage::Format_ARGB32);
                bool clear = false;
                for (int y = 0; !clear && y < a.height(); y += 3)
                    for (int x = 0; !clear && x < a.width(); x += 3)
                        clear = qAlpha(reinterpret_cast<const QRgb*>(a.constScanLine(y))[x]) < 250;
                if (clear)
                    o["alphaMode"] = "BLEND";
            }
        } else {
            pbr["baseColorFactor"] = QJsonArray{linear(mat.color.redF()), linear(mat.color.greenF()), linear(mat.color.blueF()), 1};
        }
        const QImage &rough = maps[Model3d::Roughness], &metal = maps[Model3d::Metal];
        if (!rough.isNull() || !metal.isNull()) {
            // One picture holds both: green = roughness, blue = metal.
            const QSize size = rough.isNull() ? metal.size() : rough.size();
            const QImage r = rough.isNull() ? QImage() : rough.convertToFormat(QImage::Format_Grayscale8);
            const QImage t = metal.isNull() ? QImage() : metal.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_Grayscale8);
            QImage both(size, QImage::Format_RGB32);
            for (int y = 0; y < size.height(); ++y) {
                QRgb* d = reinterpret_cast<QRgb*>(both.scanLine(y));
                const uchar *a = r.isNull() ? nullptr : r.constScanLine(y), *b = t.isNull() ? nullptr : t.constScanLine(y);
                for (int x = 0; x < size.width(); ++x)
                    d[x] = qRgb(255, a ? a[x] : int(mat.roughness * 255), b ? b[x] : int(mat.metal * 255));
            }
            pbr["metallicRoughnessTexture"] = texture(both);
        } else {
            pbr["roughnessFactor"] = double(mat.roughness);
            pbr["metallicFactor"] = double(mat.metal);
        }
        o["pbrMetallicRoughness"] = pbr;
        if (!maps[Model3d::Glow].isNull()) {
            o["emissiveTexture"] = texture(maps[Model3d::Glow].convertToFormat(QImage::Format_RGB32));
            o["emissiveFactor"] = QJsonArray{1, 1, 1};
        } else if (mat.glow != QColor(Qt::black)) {
            o["emissiveFactor"] = QJsonArray{linear(mat.glow.redF()), linear(mat.glow.greenF()), linear(mat.glow.blueF())};
        }
        if (const QImage normal = normalOf(maps); !normal.isNull())
            o["normalTexture"] = texture(normal);
        materials.append(o);
    }
    // One node for each part, with a piece for each of its materials.
    QMap<QPair<int, int>, QVector<int>> groups;
    for (int t = 0; t < model.triangles.size(); ++t)
        groups[{model.triangles[t].part, model.triangles[t].material}] << t;
    int lastPart = -1;
    QJsonArray primitives, sceneNodes;
    auto close = [&] {
        if (primitives.isEmpty())
            return;
        const QString name = model.parts.value(lastPart);
        meshes.append(QJsonObject{{"name", name}, {"primitives", primitives}});
        nodes.append(QJsonObject{{"name", name}, {"mesh", int(meshes.size()) - 1}});
        sceneNodes.append(int(nodes.size()) - 1);
        primitives = QJsonArray();
    };
    for (auto it = groups.constBegin(); it != groups.constEnd(); ++it) {
        if (it.key().first != lastPart)
            close();
        lastPart = it.key().first;
        QHash<Corner, quint32> known;
        QByteArray place, normal, uv, index;
        QVector3D low = model.points[model.triangles[it->first()].v[0]], high = low;
        auto put = [](QByteArray& to, float v) {
            quint32 bits;
            std::memcpy(&bits, &v, 4);
            bits = qToLittleEndian(bits);
            to.append(reinterpret_cast<const char*>(&bits), 4);
        };
        for (int t : *it)
            for (int k = 0; k < 3; ++k) {
                const Corner c{model.points[model.triangles[t].v[k]], model.normals[t * 3 + k], model.uvs[t * 3 + k]};
                auto f = known.constFind(c);
                if (f == known.constEnd()) {
                    f = known.insert(c, quint32(known.size()));
                    for (int a = 0; a < 3; ++a) {
                        put(place, c.p[a]);
                        put(normal, c.n[a]);
                        low[a] = std::min(low[a], c.p[a]);
                        high[a] = std::max(high[a], c.p[a]);
                    }
                    put(uv, c.uv.x());
                    put(uv, c.uv.y());
                }
                const quint32 i = qToLittleEndian(*f);
                index.append(reinterpret_cast<const char*>(&i), 4);
            }
        auto accessor = [&](const QByteArray& data, int target, int component, int count, const char* type) {
            accessors.append(QJsonObject{{"bufferView", view(data, target)}, {"componentType", component}, {"count", count}, {"type", type}});
            return int(accessors.size()) - 1;
        };
        const int n = int(known.size());
        const int position = accessor(place, 34962, 5126, n, "VEC3");
        QJsonObject withBox = accessors[position].toObject();
        withBox["min"] = QJsonArray{double(low.x()), double(low.y()), double(low.z())};
        withBox["max"] = QJsonArray{double(high.x()), double(high.y()), double(high.z())};
        accessors[position] = withBox;
        const int normals = accessor(normal, 34962, 5126, n, "VEC3"), uvs = accessor(uv, 34962, 5126, n, "VEC2");
        primitives.append(QJsonObject{{"attributes", QJsonObject{{"POSITION", position}, {"NORMAL", normals}, {"TEXCOORD_0", uvs}}},
                                      {"indices", accessor(index, 34963, 5125, int(it->size()) * 3, "SCALAR")},
                                      {"material", it.key().second}});
    }
    close();
    while (bin.size() % 4)
        bin += '\0';
    QJsonObject root{{"asset", QJsonObject{{"version", "2.0"}, {"generator", "PhotoEditorPlus"}}},
                     {"scene", 0},
                     {"scenes", QJsonArray{QJsonObject{{"nodes", sceneNodes}}}},
                     {"nodes", nodes},
                     {"meshes", meshes},
                     {"materials", materials},
                     {"accessors", accessors},
                     {"bufferViews", views},
                     {"buffers", QJsonArray{QJsonObject{{"byteLength", double(bin.size())}}}}};
    if (!textures.isEmpty()) {
        root["textures"] = textures;
        root["images"] = images;
        root["samplers"] = QJsonArray{QJsonObject{{"magFilter", 9729}, {"minFilter", 9987}, {"wrapS", 10497}, {"wrapT", 10497}}};
    }
    QByteArray json = QJsonDocument(root).toJson(QJsonDocument::Compact);
    while (json.size() % 4)
        json += ' ';
    if (qint64(bin.size()) + json.size() > 0xFFFFFFF0ll) {
        if (error)
            *error = QStringLiteral("The model is too big for this file format (4 GB at most).");
        return false;
    }
    QSaveFile file(path);
    auto number = [&](quint32 v) {
        v = qToLittleEndian(v);
        file.write(reinterpret_cast<const char*>(&v), 4);
    };
    if (file.open(QIODevice::WriteOnly)) {
        file.write("glTF");
        number(2);
        number(quint32(12 + 8 + json.size() + 8 + bin.size()));
        number(quint32(json.size()));
        file.write("JSON");
        file.write(json);
        number(quint32(bin.size()));
        file.write("BIN\0", 4);
        file.write(bin);
        if (file.commit())
            return true;
    }
    if (error)
        *error = file.errorString();
    return false;
}

bool writeObj(const Model3d& model, const Pictures& pictures, const QString& path, QString* error, QStringList* written)
{
    const QFileInfo info(path);
    const QDir dir = info.absoluteDir();
    const QString mtlName = info.completeBaseName() + ".mtl";
    QByteArray obj, mtl;
    auto num = [](float v) { return QByteArray::number(double(v), 'g', 8); };
    auto oneWord = [](QString s) { return s.replace(' ', '_').toUtf8(); };
    auto save = [&](const QString& name, const QByteArray& data) {
        QSaveFile f(dir.filePath(name));
        if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
            if (error)
                *error = f.errorString();
            return false;
        }
        if (written)
            *written << dir.filePath(name);
        return true;
    };
    mtl = "# PhotoEditorPlus\n";
    for (int m = 0; m < model.materials.size(); ++m) {
        const Model3d::Material& mat = model.materials[m];
        const auto maps = pictures.value(m);
        mtl += "\nnewmtl " + oneWord(mat.name) + '\n';
        const QColor c = maps[Model3d::Color].isNull() ? mat.color : QColor(Qt::white);
        mtl += "Kd " + num(float(c.redF())) + ' ' + num(float(c.greenF())) + ' ' + num(float(c.blueF())) + '\n';
        mtl += "Pr " + num(mat.roughness) + "\nPm " + num(mat.metal) + "\nillum 2\n";
        static const char* keys[Model3d::MapCount] = {"map_Kd", "map_Pr", "map_Pm", "map_Bump", "map_Ke", "norm"};
        for (int k = 0; k < Model3d::MapCount; ++k) {
            if (maps[k].isNull())
                continue;
            const QString name = pictureName(model, m, k).replace(' ', '_');
            if (!save(name, png(maps[k])))
                return false;
            if (k == Model3d::Glow)
                mtl += "Ke 1 1 1\n";
            mtl += QByteArray(keys[k]) + ' ' + name.toUtf8() + '\n';
        }
    }
    obj = "# PhotoEditorPlus\nmtllib " + mtlName.toUtf8() + '\n';
    for (const QVector3D& p : model.points)
        obj += "v " + num(p.x()) + ' ' + num(p.y()) + ' ' + num(p.z()) + '\n';
    QHash<Corner, int> normals, uvs; // (each uses its own part of the corner)
    QVector<int> n(model.normals.size()), u(model.uvs.size());
    for (int i = 0; i < model.normals.size(); ++i) {
        const Corner direction{{}, model.normals[i], {}}, place{{}, {}, model.uvs[i]};
        auto it = normals.constFind(direction);
        if (it == normals.constEnd()) {
            it = normals.insert(direction, int(normals.size()) + 1);
            obj += "vn " + num(model.normals[i].x()) + ' ' + num(model.normals[i].y()) + ' ' + num(model.normals[i].z()) + '\n';
        }
        n[i] = *it;
        auto t = uvs.constFind(place);
        if (t == uvs.constEnd()) {
            t = uvs.insert(place, int(uvs.size()) + 1);
            obj += "vt " + num(model.uvs[i].x()) + ' ' + num(1 - model.uvs[i].y()) + '\n';
        }
        u[i] = *t;
    }
    QMap<QPair<int, int>, QVector<int>> groups;
    for (int t = 0; t < model.triangles.size(); ++t)
        groups[{model.triangles[t].part, model.triangles[t].material}] << t;
    int part = -1;
    for (auto it = groups.constBegin(); it != groups.constEnd(); ++it) {
        if (it.key().first != part)
            obj += "o " + oneWord(model.parts.value(it.key().first)) + '\n';
        part = it.key().first;
        obj += "usemtl " + oneWord(model.materials[it.key().second].name) + '\n';
        for (int t : *it) {
            obj += 'f';
            for (int k = 0; k < 3; ++k)
                obj += ' ' + QByteArray::number(model.triangles[t].v[k] + 1) + '/' + QByteArray::number(u[t * 3 + k]) + '/' + QByteArray::number(n[t * 3 + k]);
            obj += '\n';
        }
    }
    return save(mtlName, mtl) && save(info.fileName(), obj);
}

} // namespace ModelExport
