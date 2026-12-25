#include "ModelImport.h"

#include "formats/DocReader.h"

#include <ufbx.h>

#include <assimp/GltfMaterial.h>
#include <assimp/Importer.hpp>
#include <assimp/config.h>
#include <assimp/material.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

#include <QDataStream>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QSet>

#include <cmath>

namespace ModelImport {

const QList<Format>& formats()
{
    static const QList<Format> list = {
        {"3ds Max scene", {"max"}},
        {"3ds Max export", {"3ds", "prj", "ase", "ask"}},
        {"Autodesk FBX", {"fbx"}},
        {"Wavefront OBJ", {"obj"}},
        {"Blender", {"blend", "blend1"}},
        {"glTF", {"glb", "gltf", "vrm"}},
        {"Universal Scene Description", {"usd", "usda", "usdc", "usdz"}},
        {"Maya", {"ma", "mb"}},
        {"ZBrush", {"ztl", "zpr", "goz"}},
        {"Collada", {"dae", "zae"}},
        {"Stereolithography", {"stl"}},
        {"Stanford PLY", {"ply"}},
        {"3D Manufacturing", {"3mf", "amf"}},
        {"LightWave", {"lwo", "lws"}},
        {"DirectX", {"x"}},
        {"X3D", {"x3d"}},
        {"AutoCAD DXF", {"dxf"}},
        {"AC3D", {"ac", "acc", "ac3d"}},
        {"Blitz3D", {"b3d"}},
        {"TrueSpace", {"cob", "scn"}},
        {"Quake", {"md2", "md3", "md5mesh", "mdl"}},
        {"Half-Life", {"smd", "vta"}},
        {"3D GameStudio", {"hmp"}},
        {"MilkShape 3D", {"ms3d"}},
        {"Neutral File Format", {"nff", "enff"}},
        {"Object File Format", {"off"}},
        {"OpenGEX", {"ogex"}},
        {"XGL", {"xgl", "zgl"}},
    };
    // (USD goes through the helper program)
    static const QList<Format> here = [] {
        QList<Format> l = list;
        if (!DocReader::available())
            l.removeIf([](const Format& f) { return f.suffixes.contains("usd"); });
        return l;
    }();
    return here;
}

QStringList suffixes()
{
    static const QStringList all = [] {
        QStringList l;
        for (const Format& f : formats())
            l += f.suffixes;
        return l;
    }();
    return all;
}

bool canRead(const QString& path)
{
    const QString s = QFileInfo(path).suffix().toLower();
    if (!suffixes().contains(s))
        return false;
    // Endings that other kinds of files use as well.
    static const QStringList shared = {"ase", "x", "prj", "scn", "max", "off", "ac", "ma", "mb", "ztl", "zpr", "goz"};
    if (!shared.contains(s))
        return true;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return true; // (reading says what is wrong)
    const QByteArray head = f.read(4096);
    if (s == "ase")
        return head.contains("*3DSMAX_ASCIIEXPORT");
    if (s == "x")
        return head.startsWith("xof ");
    if (s == "prj")
        return head.startsWith("MM") || head.startsWith(QByteArray("\x3d\xc2", 2));
    if (s == "scn")
        return head.startsWith("Caligari");
    if (s == "max")
        return head.startsWith(QByteArray::fromHex("d0cf11e0a1b11ae1"));
    if (s == "ma")
        return head.contains("Maya") || head.contains("createNode");
    if (s == "mb")
        return head.startsWith("FOR4") || head.startsWith("FOR8");
    if (s == "ztl" || s == "zpr" || s == "goz")
        return head.startsWith("ZBrush File.") || head.startsWith("GoZb");
    if (s == "off")
        return head.trimmed().contains("OFF");
    return head.startsWith("AC3D");
}

QString fileFilter()
{
    QStringList all, each;
    for (const Format& f : formats()) {
        QStringList marks;
        for (const QString& s : f.suffixes)
            marks << "*." + s;
        all += marks;
        each << f.name + " (" + marks.join(' ') + ")";
    }
    return "3D models (" + all.join(' ') + ");;" + each.join(";;");
}

// ---------------------------------------------------------------------------------------------------------------- pictures

void findPictures(Model3d& model, const QString& extraFolder)
{
    const QFileInfo source(model.sourcePath);
    QStringList folders;
    if (!extraFolder.isEmpty())
        folders << extraFolder;
    folders << source.absolutePath();
    bool indexed = false;
    QHash<QString, QString> index; // lower case file name -> path, everything near the model
    auto buildIndex = [&] {
        indexed = true;
        QStringList roots = folders;
        // Next door too: "scenes/house.max" with "maps/brick.jpg" beside the folder.
        for (const char* near : {"textures", "texture", "maps", "map", "tex", "images", "materials", "sourceimages", "bitmaps"})
            roots << QDir(source.absolutePath()).absoluteFilePath(QStringLiteral("../") + near);
        int seen = 0;
        for (const QString& root : roots) {
            if (!QDir(root).exists())
                continue;
            const int depth0 = int(QDir::cleanPath(root).count('/'));
            QDirIterator it(root, QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext() && seen < 20000) {
                it.next();
                ++seen;
                if (QDir::cleanPath(it.filePath()).count('/') - depth0 > 4)
                    continue;
                const QString key = it.fileName().toLower();
                if (!index.contains(key))
                    index.insert(key, QDir::cleanPath(it.filePath()));
            }
        }
    };
    for (Model3d::Material& m : model.materials)
        for (Model3d::Picture& p : m.maps) {
            if (p.path.isEmpty() || p.found)
                continue;
            QString path = p.path;
            path.replace('\\', '/');
            const QString file = path.section('/', -1);
            const bool tiles = file.contains("<UDIM>", Qt::CaseInsensitive);
            auto exists = [&](const QString& at) {
                if (!tiles)
                    return QFileInfo(at).isFile();
                QString one = at;
                return QFileInfo(one.replace("<UDIM>", "1001", Qt::CaseInsensitive)).isFile();
            };
            // (a path on the network or a device is not touched: a model file from the internet shouldn't make us call out)
            const bool remote = path.startsWith("//") || path.contains("://");
            if (!remote && QFileInfo(path).isAbsolute() && exists(path)) {
                p.path = path;
                p.found = true;
                continue;
            }
            for (const QString& folder : folders) {
                if (!remote && !QFileInfo(path).isAbsolute() && !path.contains(':') && exists(QDir(folder).absoluteFilePath(path))) {
                    p.path = QDir::cleanPath(QDir(folder).absoluteFilePath(path));
                    p.found = true;
                    break;
                }
                if (exists(folder + '/' + file)) {
                    p.path = folder + '/' + file;
                    p.found = true;
                    break;
                }
            }
            if (p.found)
                continue;
            if (!indexed)
                buildIndex();
            QString key = file.toLower();
            if (tiles)
                key.replace("<udim>", "1001");
            const QString at = index.value(key);
            if (!at.isEmpty()) {
                p.path = QFileInfo(at).absolutePath() + '/' + (tiles ? file : QFileInfo(at).fileName());
                p.found = true;
            }
        }
}

// ---------------------------------------------------------------------------------------------------------------- FBX, OBJ

namespace {

QString str(const ufbx_string& s) { return QString::fromUtf8(s.data, qsizetype(s.length)); }
QVector3D vec(const ufbx_vec3& v) { return QVector3D(float(v.x), float(v.y), float(v.z)); }
QColor toColor(double r, double g, double b)
{
    // Files keep the light, screens want the gamma.
    auto f = [](double v) { return float(std::pow(std::clamp(std::isfinite(v) ? v : 0.0, 0.0, 1.0), 1 / 2.2)); };
    return QColor::fromRgbF(f(r), f(g), f(b));
}

void takeTexture(const ufbx_texture* t, Model3d::Picture& to)
{
    if (!t)
        return;
    if (t->type != UFBX_TEXTURE_FILE && t->file_textures.count > 0)
        t = t->file_textures.data[0];
    if (t->content.size > 0)
        to.data = QByteArray(static_cast<const char*>(t->content.data), qsizetype(t->content.size));
    to.path = str(t->relative_filename.length ? t->relative_filename : t->filename.length ? t->filename : t->absolute_filename);
    if (!to.path.isEmpty() && t->absolute_filename.length) {
        const QString full = str(t->absolute_filename);
        if (!full.startsWith("//") && !full.startsWith("\\\\") && QFileInfo(full).isFile())
            to.path = full;
    }
}

} // namespace

bool readUfbx(const QString& path, Model3d& model, QString* error)
{
    ufbx_load_opts opts = {};
    opts.target_axes = ufbx_axes_right_handed_y_up;
    opts.generate_missing_normals = true;
    opts.evaluate_skinning = true;
    opts.load_external_files = true;
    opts.ignore_missing_external_files = true;
    opts.obj_search_mtl_by_filename = true;
    opts.obj_split_groups = false;
    opts.temp_allocator.memory_limit = size_t(6) << 30;
    opts.result_allocator.memory_limit = size_t(6) << 30;
    ufbx_error e;
    const QByteArray file = path.toUtf8();
    ufbx_scene* scene = ufbx_load_file_len(file.constData(), size_t(file.size()), &opts, &e);
    if (!scene) { // a broken material file beside it shouldn't keep the model shut
        opts.load_external_files = false;
        scene = ufbx_load_file_len(file.constData(), size_t(file.size()), &opts, &e);
    }
    if (!scene) {
        if (error)
            *error = QStringLiteral("The file could not be read (%1).").arg(QString::fromUtf8(e.description.data, qsizetype(e.description.length)));
        return false;
    }
    std::unique_ptr<ufbx_scene, void (*)(ufbx_scene*)> keep(scene, ufbx_free_scene);

    const bool obj = scene->metadata.file_format == UFBX_FILE_FORMAT_OBJ;
    QVector<QByteArray> uvSet; // for each material: the UV set its picture asks for
    for (const ufbx_material* m : scene->materials) {
        Model3d::Material out;
        out.name = str(m->name);
        const ufbx_vec4 c = m->pbr.base_color.has_value ? m->pbr.base_color.value_vec4 : m->fbx.diffuse_color.value_vec4;
        const double k = m->pbr.base_factor.has_value ? m->pbr.base_factor.value_real : 1.0;
        out.color = obj ? QColor::fromRgbF(float(std::clamp(c.x, 0., 1.)), float(std::clamp(c.y, 0., 1.)), float(std::clamp(c.z, 0., 1.)))
                        : toColor(c.x * k, c.y * k, c.z * k);
        if (m->pbr.roughness.has_value)
            out.roughness = float(std::clamp(m->pbr.roughness.value_real, 0.0, 1.0));
        if (m->pbr.metalness.has_value)
            out.metal = float(std::clamp(m->pbr.metalness.value_real, 0.0, 1.0));
        else if (scene->metadata.exporter == UFBX_EXPORTER_BLENDER_BINARY || scene->metadata.exporter == UFBX_EXPORTER_BLENDER_ASCII)
            out.metal = float(std::clamp(m->fbx.reflection_factor.value_real, 0.0, 1.0)); // (where Blender puts it)
        const double ek = m->pbr.emission_factor.has_value ? m->pbr.emission_factor.value_real : 1.0;
        const ufbx_vec4 ev = m->pbr.emission_color.value_vec4;
        out.glow = toColor(ev.x * ek, ev.y * ek, ev.z * ek);
        auto either = [](const ufbx_material_map& a, const ufbx_material_map& b) {
            return a.texture && a.texture_enabled ? a.texture : b.texture && b.texture_enabled ? b.texture : nullptr;
        };
        const ufbx_texture* color = either(m->pbr.base_color, m->fbx.diffuse_color);
        takeTexture(color, out.maps[Model3d::Color]);
        takeTexture(either(m->pbr.roughness, m->pbr.diffuse_roughness), out.maps[Model3d::Roughness]);
        if (out.maps[Model3d::Roughness].empty() && m->pbr.glossiness.texture) {
            takeTexture(m->pbr.glossiness.texture, out.maps[Model3d::Roughness]);
            out.maps[Model3d::Roughness].inverted = true;
        }
        takeTexture(either(m->pbr.metalness, m->pbr.metalness), out.maps[Model3d::Metal]);
        takeTexture(either(m->pbr.normal_map, m->fbx.normal_map), out.maps[Model3d::Normal]);
        takeTexture(m->fbx.bump.texture, out.maps[Model3d::Bump]);
        takeTexture(either(m->pbr.emission_color, m->fbx.emission_color), out.maps[Model3d::Glow]);
        out.twoSided = m->features.double_sided.enabled;
        // With a picture the color only tints, and most programs leave it out.
        model.materials.append(out);
        uvSet.append(color ? QByteArray(color->uv_set.data, qsizetype(color->uv_set.length)) : QByteArray());
    }
    const int noMaterial = int(model.materials.size());
    bool useNone = false;
    int subdivided = 0;
    QVector<uint32_t> tri;
    for (const ufbx_node* node : scene->nodes) {
        const ufbx_mesh* mesh = node->mesh;
        if (!mesh || mesh->num_faces == 0)
            continue;
        if (mesh->subdivision_display_mode == UFBX_SUBDIVISION_DISPLAY_SMOOTH)
            ++subdivided;
        const int part = int(model.parts.size());
        model.parts << (node->name.length ? str(node->name) : QStringLiteral("Part %1").arg(part + 1));
        const bool skinned = mesh->skinned_position.exists;
        const ufbx_vertex_vec3& pos = skinned ? mesh->skinned_position : mesh->vertex_position;
        const ufbx_vertex_vec3& nrm = skinned && mesh->skinned_normal.exists ? mesh->skinned_normal : mesh->vertex_normal;
        const bool local = !skinned || mesh->skinned_is_local;
        const ufbx_matrix place = node->geometry_to_world;
        const ufbx_matrix forNormals = ufbx_matrix_for_normals(&place);
        const bool mirrored = local && ufbx_matrix_determinant(&place) < 0;
        const int base = int(model.points.size());
        for (size_t i = 0; i < pos.values.count; ++i)
            model.points.append(vec(local ? ufbx_transform_position(&place, pos.values.data[i]) : pos.values.data[i]));
        // Where materials ask for different UV sets, every one gets its own.
        QVector<const ufbx_vertex_vec2*> uvFor(int(mesh->materials.count) + 1, &mesh->vertex_uv);
        QVector<int> matFor(int(mesh->materials.count) + 1, noMaterial);
        for (size_t i = 0; i < mesh->materials.count; ++i) {
            const ufbx_material* m = i < node->materials.count ? node->materials.data[i] : mesh->materials.data[i];
            if (!m)
                continue;
            matFor[int(i)] = int(m->typed_id);
            const QByteArray& want = uvSet[int(m->typed_id)];
            if (!want.isEmpty())
                for (const ufbx_uv_set& s : mesh->uv_sets)
                    if (QByteArray(s.name.data, qsizetype(s.name.length)) == want)
                        uvFor[int(i)] = &s.vertex_uv;
        }
        tri.resize(int(mesh->max_face_triangles) * 3);
        for (size_t f = 0; f < mesh->num_faces; ++f) {
            const uint32_t n = ufbx_triangulate_face(tri.data(), size_t(tri.size()), mesh, mesh->faces.data[f]);
            int slot = int(mesh->materials.count);
            if (mesh->face_material.count && mesh->face_material.data[f] < mesh->materials.count)
                slot = int(mesh->face_material.data[f]);
            Model3d::Triangle t;
            t.part = part;
            t.material = matFor[slot];
            useNone |= t.material == noMaterial;
            const ufbx_vertex_vec2& uv = *uvFor[slot];
            for (uint32_t k = 0; k < n; ++k) {
                for (int j = 0; j < 3; ++j) {
                    const uint32_t c = tri[int(k * 3 + uint32_t(mirrored ? 2 - j : j))];
                    t.v[j] = base + int(pos.indices.data[c]);
                    const ufbx_vec3 nv = nrm.exists ? ufbx_get_vertex_vec3(&nrm, c) : ufbx_vec3{};
                    model.normals.append(vec(local ? ufbx_transform_direction(&forNormals, nv) : nv));
                    const ufbx_vec2 u = uv.exists ? ufbx_get_vertex_vec2(&uv, c) : ufbx_vec2{};
                    model.uvs.append(QVector2D(float(u.x), float(1 - u.y)));
                }
                model.triangles.append(t);
            }
        }
    }
    if (useNone)
        model.materials.append(Model3d::Material());
    if (subdivided)
        model.notes << QStringLiteral("Smoothing by subdivision is not applied: the model shows its base shape. The texture fits all the same.");
    if (model.triangles.isEmpty() && error)
        *error = QStringLiteral("There are no surfaces to paint on in this file.");
    return !model.triangles.isEmpty();
}

// ---------------------------------------------------------------------------------------------------------------- the others

namespace {

struct AssimpReader {
    const aiScene* scene;
    Model3d& model;
    QHash<QString, aiMatrix4x4> nodes; // places of all nodes, for the bones

    static QString text(const aiString& s) { return QString::fromUtf8(s.C_Str()); }

    void collect(const aiNode* n, const aiMatrix4x4& parent)
    {
        const aiMatrix4x4 at = parent * n->mTransformation;
        nodes.insert(text(n->mName), at);
        for (unsigned i = 0; i < n->mNumChildren; ++i)
            collect(n->mChildren[i], at);
    }

    bool take(const aiMaterial* m, aiTextureType type, Model3d::Picture& to, int* uv = nullptr)
    {
        aiString file;
        unsigned index = 0;
        if (m->GetTextureCount(type) == 0 || m->GetTexture(type, 0, &file, nullptr, &index) != aiReturn_SUCCESS)
            return false;
        if (uv)
            *uv = int(index);
        const auto inside = scene->GetEmbeddedTextureAndIndex(file.C_Str());
        if (const aiTexture* t = inside.first) {
            if (t->mHeight == 0) {
                to.data = QByteArray(reinterpret_cast<const char*>(t->pcData), qsizetype(t->mWidth));
            } else if (t->mWidth && qint64(t->mWidth) * t->mHeight < 400000000) {
                QImage img(reinterpret_cast<const uchar*>(t->pcData), int(t->mWidth), int(t->mHeight), int(t->mWidth) * 4, QImage::Format_ARGB32);
                to.data = QByteArray("PEPRAW");
                QDataStream s(&to.data, QIODevice::Append);
                s << img;
            }
            const QString name = text(t->mFilename);
            to.path = name.startsWith('*') ? QString() : name;
            return !to.data.isEmpty();
        }
        to.path = text(file);
        if (to.path.startsWith("file:///"))
            to.path = to.path.mid(8);
        else if (to.path.startsWith("file://"))
            to.path = to.path.mid(7);
        if (to.path.startsWith("data:") || to.path.startsWith("blob:"))
            to.path.clear();
        return !to.path.isEmpty();
    }

    QVector<int> uvOf; // UV set of each material

    void materials()
    {
        for (unsigned i = 0; i < scene->mNumMaterials; ++i) {
            const aiMaterial* m = scene->mMaterials[i];
            Model3d::Material out;
            aiString name;
            if (m->Get(AI_MATKEY_NAME, name) == aiReturn_SUCCESS)
                out.name = text(name);
            if (out.name == AI_DEFAULT_MATERIAL_NAME)
                out.name.clear();
            aiColor4D c;
            const bool gltf = m->Get(AI_MATKEY_BASE_COLOR, c) == aiReturn_SUCCESS;
            if (gltf)
                out.color = toColor(c.r, c.g, c.b);
            else if (m->Get(AI_MATKEY_COLOR_DIFFUSE, c) == aiReturn_SUCCESS)
                out.color = QColor::fromRgbF(std::clamp(c.r, 0.f, 1.f), std::clamp(c.g, 0.f, 1.f), std::clamp(c.b, 0.f, 1.f));
            if (m->Get(AI_MATKEY_COLOR_EMISSIVE, c) == aiReturn_SUCCESS)
                out.glow = toColor(c.r, c.g, c.b);
            ai_real v = 0;
            if (m->Get(AI_MATKEY_ROUGHNESS_FACTOR, v) == aiReturn_SUCCESS)
                out.roughness = std::clamp(float(v), 0.f, 1.f);
            if (m->Get(AI_MATKEY_METALLIC_FACTOR, v) == aiReturn_SUCCESS)
                out.metal = std::clamp(float(v), 0.f, 1.f);
            int two = 0;
            if (m->Get(AI_MATKEY_TWOSIDED, two) == aiReturn_SUCCESS)
                out.twoSided = two != 0;
            int uv = 0;
            if (!take(m, aiTextureType_BASE_COLOR, out.maps[Model3d::Color], &uv))
                take(m, aiTextureType_DIFFUSE, out.maps[Model3d::Color], &uv);
            uvOf.append(uv);
            // glTF keeps roughness in the green and metal in the blue channel of one picture.
            if (take(m, aiTextureType_GLTF_METALLIC_ROUGHNESS, out.maps[Model3d::Roughness])) {
                out.maps[Model3d::Metal] = out.maps[Model3d::Roughness];
                out.maps[Model3d::Roughness].channel = 1;
                out.maps[Model3d::Metal].channel = 2;
            } else {
                take(m, aiTextureType_DIFFUSE_ROUGHNESS, out.maps[Model3d::Roughness]);
                take(m, aiTextureType_METALNESS, out.maps[Model3d::Metal]);
            }
            take(m, aiTextureType_NORMALS, out.maps[Model3d::Normal]);
            take(m, aiTextureType_HEIGHT, out.maps[Model3d::Bump]);
            if (!take(m, aiTextureType_EMISSION_COLOR, out.maps[Model3d::Glow]))
                take(m, aiTextureType_EMISSIVE, out.maps[Model3d::Glow]);
            model.materials.append(out);
        }
    }

    void mesh(const aiMesh* mesh, const aiMatrix4x4& at, int part)
    {
        const int base = int(model.points.size());
        QVector<aiVector3D> p(int(mesh->mNumVertices)), n(int(mesh->mNumVertices));
        if (mesh->HasBones()) {
            QVector<float> weight(p.size(), 0);
            for (unsigned b = 0; b < mesh->mNumBones; ++b) {
                const aiBone* bone = mesh->mBones[b];
                const aiMatrix4x4 m = nodes.value(text(bone->mName)) * bone->mOffsetMatrix;
                aiMatrix3x3 mn(m);
                mn.Inverse().Transpose();
                for (unsigned w = 0; w < bone->mNumWeights; ++w) {
                    const unsigned v = bone->mWeights[w].mVertexId;
                    if (v >= mesh->mNumVertices)
                        continue;
                    const float k = bone->mWeights[w].mWeight;
                    p[int(v)] += (m * mesh->mVertices[v]) * k;
                    if (mesh->HasNormals())
                        n[int(v)] += (mn * mesh->mNormals[v]) * k;
                    weight[int(v)] += k;
                }
            }
            for (int v = 0; v < p.size(); ++v) {
                if (weight[v] > 1e-4f) {
                    p[v] /= weight[v];
                } else {
                    p[v] = at * mesh->mVertices[v];
                    if (mesh->HasNormals())
                        n[v] = aiMatrix3x3(at) * mesh->mNormals[v];
                }
            }
        } else {
            aiMatrix3x3 mn(at);
            mn.Inverse().Transpose();
            for (int v = 0; v < p.size(); ++v) {
                p[v] = at * mesh->mVertices[v];
                if (mesh->HasNormals())
                    n[v] = mn * mesh->mNormals[v];
            }
        }
        const bool mirrored = !mesh->HasBones() && at.Determinant() < 0;
        for (const aiVector3D& v : p)
            model.points.append(QVector3D(float(v.x), float(v.y), float(v.z)));
        int set = int(mesh->mMaterialIndex) < uvOf.size() ? uvOf[int(mesh->mMaterialIndex)] : 0;
        if (set < 0 || set >= AI_MAX_NUMBER_OF_TEXTURECOORDS || !mesh->HasTextureCoords(unsigned(set)))
            set = 0;
        const aiVector3D* uv = mesh->mTextureCoords[set];
        for (unsigned f = 0; f < mesh->mNumFaces; ++f) {
            const aiFace& face = mesh->mFaces[f];
            if (face.mNumIndices != 3)
                continue;
            Model3d::Triangle t;
            t.part = part;
            t.material = int(mesh->mMaterialIndex);
            for (int j = 0; j < 3; ++j) {
                const unsigned v = face.mIndices[mirrored ? 2 - j : j];
                if (v >= mesh->mNumVertices) {
                    t.v[j] = -1;
                    model.normals.append(QVector3D());
                    model.uvs.append(QVector2D());
                    continue;
                }
                t.v[j] = base + int(v);
                model.normals.append(QVector3D(float(n[int(v)].x), float(n[int(v)].y), float(n[int(v)].z)));
                model.uvs.append(uv ? QVector2D(float(uv[v].x), float(1 - uv[v].y)) : QVector2D());
            }
            model.triangles.append(t);
        }
    }

    void walk(const aiNode* n, const aiMatrix4x4& parent)
    {
        const aiMatrix4x4 at = parent * n->mTransformation;
        if (n->mNumMeshes) {
            const int part = int(model.parts.size());
            QString name = text(n->mName);
            if (name.isEmpty() || name.startsWith('<'))
                name = QStringLiteral("Part %1").arg(part + 1);
            model.parts << name;
            for (unsigned i = 0; i < n->mNumMeshes; ++i)
                mesh(scene->mMeshes[n->mMeshes[i]], at, part);
        }
        for (unsigned i = 0; i < n->mNumChildren; ++i)
            walk(n->mChildren[i], at);
    }
};

} // namespace

bool readAssimp(const QString& path, Model3d& model, QString* error)
{
    Assimp::Importer importer;
    importer.SetPropertyInteger(AI_CONFIG_PP_SBP_REMOVE, aiPrimitiveType_POINT | aiPrimitiveType_LINE);
    importer.SetPropertyFloat(AI_CONFIG_PP_GSN_MAX_SMOOTHING_ANGLE, 45.f);
    const QByteArray file = path.toUtf8();
    const aiScene* scene = nullptr;
    QString why;
    try {
        scene = importer.ReadFile(file.constData(),
                                  aiProcess_Triangulate | aiProcess_GenSmoothNormals | aiProcess_TransformUVCoords | aiProcess_GenUVCoords);
        why = QString::fromUtf8(importer.GetErrorString());
        if (why.contains("Draco"))
            why = QStringLiteral("it is packed with Draco compression. Export it again without compression");
    } catch (const std::exception& e) {
        why = QString::fromUtf8(e.what());
    }
    if (!scene || !scene->mRootNode) {
        if (error)
            *error = why.isEmpty() ? QStringLiteral("The file could not be read.") : QStringLiteral("The file could not be read (%1).").arg(why);
        return false;
    }
    AssimpReader r{scene, model, {}, {}};
    r.collect(scene->mRootNode, aiMatrix4x4());
    r.materials();
    r.walk(scene->mRootNode, aiMatrix4x4());
    if (model.triangles.isEmpty() && error)
        *error = QStringLiteral("There are no surfaces to paint on in this file.");
    return !model.triangles.isEmpty();
}

// ---------------------------------------------------------------------------------------------------------------- read

std::shared_ptr<Model3d> read(const QString& path, QString* error)
{
    const QFileInfo info(path);
    if (!info.isFile()) {
        if (error)
            *error = QStringLiteral("The file isn't there.");
        return nullptr;
    }
    auto model = std::make_shared<Model3d>();
    model->name = info.completeBaseName();
    model->sourcePath = info.absoluteFilePath();
    const QString s = info.suffix().toLower();
    QString why;
    bool ok = false;
    try {
        if (s == "blend" || s == "blend1")
            ok = readBlend(path, *model, &why);
        else if (s == "max")
            ok = readMax(path, *model, &why);
        else if (s == "fbx" || s == "obj")
            ok = readUfbx(path, *model, &why);
        else if (s == "usd" || s == "usda" || s == "usdc" || s == "usdz")
            ok = readUsd(path, *model, &why);
        else if (s == "ma" || s == "mb")
            ok = readMaya(path, *model, &why);
        else if (s == "ztl" || s == "zpr" || s == "goz")
            ok = readZBrush(path, *model, &why);
        else
            ok = readAssimp(path, *model, &why);
    } catch (const std::bad_alloc&) {
        ok = false;
        why = QStringLiteral("The model needs more memory than this computer has free.");
    } catch (const std::exception& e) {
        ok = false;
        why = QStringLiteral("The file is damaged (%1).").arg(QString::fromUtf8(e.what()));
    }
    if (ok) {
        // These programs have their Z axis pointing up, and the files don't say so.
        static const QStringList zUp = {"stl", "3mf", "amf", "smd", "vta", "ply"};
        if (zUp.contains(s))
            model->zUpToYUp();
        ok = model->finish();
        if (!ok && why.isEmpty())
            why = QStringLiteral("There are no surfaces to paint on in this file.");
    }
    if (!ok) {
        if (error) {
            *error = why.isEmpty() ? QStringLiteral("The file could not be read.") : why;
            // What the reader found out before it gave up helps to know what to do.
            if (!model->needsWhy.isEmpty())
                *error += "\n\n" + model->needsWhy.join('\n');
        }
        return nullptr;
    }
    findPictures(*model);
    return model;
}

} // namespace ModelImport
