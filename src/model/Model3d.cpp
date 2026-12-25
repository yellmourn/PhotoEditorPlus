#include "Model3d.h"

#include <QCoreApplication>
#include <QDataStream>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <cmath>
#include <limits>

namespace {

const char* const kNames[] = {"Color", "Roughness", "Metal", "Bump", "Glow", "Normal"};
const char* const kIds[] = {"color", "roughness", "metal", "bump", "glow", "normal"};

bool sane(const QVector3D& p)
{
    return std::isfinite(p.x()) && std::isfinite(p.y()) && std::isfinite(p.z()) && std::abs(p.x()) < 1e18f && std::abs(p.y()) < 1e18f
        && std::abs(p.z()) < 1e18f;
}

// Cuts a flat-ish face into triangles; the answer lists corners of the face.
void triangulate(const QVector<QVector3D>& p, QVector<int>& out)
{
    const int n = int(p.size());
    out.clear();
    if (n < 3)
        return;
    if (n == 3) {
        out = {0, 1, 2};
        return;
    }
    QVector3D normal;
    for (int i = 0; i < n; ++i) {
        const QVector3D &a = p[i], &b = p[(i + 1) % n];
        normal += QVector3D((a.y() - b.y()) * (a.z() + b.z()), (a.z() - b.z()) * (a.x() + b.x()), (a.x() - b.x()) * (a.y() + b.y()));
    }
    if (n == 4) {
        // The shorter diagonal, unless that one runs outside.
        auto good = [&](int a, int b, int c) { return QVector3D::dotProduct(QVector3D::crossProduct(p[b] - p[a], p[c] - p[a]), normal) > 0; };
        const bool first = good(0, 1, 2) && good(0, 2, 3), second = good(1, 2, 3) && good(1, 3, 0);
        const bool shorter = (p[2] - p[0]).lengthSquared() <= (p[3] - p[1]).lengthSquared() * 1.0001f;
        if ((first && shorter) || !second)
            out = {0, 1, 2, 0, 2, 3};
        else
            out = {1, 2, 3, 1, 3, 0};
        return;
    }
    // Ears, one after the other, on the plane the face lies in.
    const float ax = std::abs(normal.x()), ay = std::abs(normal.y()), az = std::abs(normal.z());
    QVector<QVector2D> q(n);
    for (int i = 0; i < n; ++i) {
        if (ax >= ay && ax >= az)
            q[i] = normal.x() > 0 ? QVector2D(p[i].y(), p[i].z()) : QVector2D(p[i].z(), p[i].y());
        else if (ay >= az)
            q[i] = normal.y() > 0 ? QVector2D(p[i].z(), p[i].x()) : QVector2D(p[i].x(), p[i].z());
        else
            q[i] = normal.z() > 0 ? QVector2D(p[i].x(), p[i].y()) : QVector2D(p[i].y(), p[i].x());
    }
    auto side = [&](int a, int b, int c) {
        return double(q[b].x() - q[a].x()) * (q[c].y() - q[a].y()) - double(q[b].y() - q[a].y()) * (q[c].x() - q[a].x());
    };
    QVector<int> left(n);
    for (int i = 0; i < n; ++i)
        left[i] = i;
    int i = 0, misses = 0;
    while (left.size() > 3) {
        const int m = int(left.size());
        const int a = left[(i + m - 1) % m], b = left[i % m], c = left[(i + 1) % m];
        bool ear = side(a, b, c) > 0;
        for (int k = 0; ear && k < m && n <= 4096; ++k) {
            const int o = left[k];
            if (o == a || o == b || o == c || q[o] == q[a] || q[o] == q[b] || q[o] == q[c])
                continue;
            if (side(a, b, o) >= 0 && side(b, c, o) >= 0 && side(c, a, o) >= 0)
                ear = false;
        }
        if (ear || misses > m) {
            out << a << b << c;
            left.remove(i % m);
            misses = 0;
            i = i % m;
            if (i >= left.size())
                i = 0;
        } else {
            ++misses;
            i = (i + 1) % m;
        }
    }
    out << left[0] << left[1] << left[2];
}

} // namespace

QString Model3d::mapName(int map) { return map >= 0 && map < MapCount ? QString::fromLatin1(kNames[map]) : QString(); }
QString Model3d::mapId(int map) { return map >= 0 && map < MapCount ? QString::fromLatin1(kIds[map]) : QString(); }

int Model3d::mapFromId(const QString& id)
{
    for (int i = 0; i < MapCount; ++i)
        if (id == QLatin1String(kIds[i]))
            return i;
    return -1;
}

bool Model3d::finish()
{
    const int pointCount = int(points.size());
    if (normals.size() != triangles.size() * 3)
        normals.resize(triangles.size() * 3);
    if (uvs.size() != triangles.size() * 3)
        uvs.resize(triangles.size() * 3);
    if (materials.isEmpty())
        materials.append(Material());
    for (QVector3D& p : points)
        if (!sane(p))
            p = QVector3D();

    int kept = 0;
    for (int i = 0; i < triangles.size(); ++i) {
        Triangle t = triangles[i];
        bool ok = true;
        for (int v : t.v)
            ok &= v >= 0 && v < pointCount;
        if (!ok || t.v[0] == t.v[1] || t.v[1] == t.v[2] || t.v[0] == t.v[2])
            continue;
        const QVector3D flat = QVector3D::crossProduct(points[t.v[1]] - points[t.v[0]], points[t.v[2]] - points[t.v[0]]);
        if (!(flat.lengthSquared() > 0))
            continue;
        const QVector3D face = flat.normalized();
        t.material = std::clamp(t.material, 0, int(materials.size()) - 1);
        t.part = std::clamp(t.part, 0, std::max(0, int(parts.size()) - 1));
        for (int k = 0; k < 3; ++k) {
            QVector3D n = normals[i * 3 + k];
            if (!sane(n) || n.lengthSquared() < 1e-12f)
                n = face;
            normals[kept * 3 + k] = n.normalized();
            QVector2D uv = uvs[i * 3 + k];
            if (!std::isfinite(uv.x()) || !std::isfinite(uv.y()) || std::abs(uv.x()) > 1e6f || std::abs(uv.y()) > 1e6f)
                uv = QVector2D();
            uvs[kept * 3 + k] = uv;
        }
        triangles[kept++] = t;
    }
    triangles.resize(kept);
    normals.resize(kept * 3);
    uvs.resize(kept * 3);
    if (!kept)
        return false;

    // Points nobody uses would make the box too big.
    QVector<int> to(pointCount, -1);
    QVector<QVector3D> used;
    for (Triangle& t : triangles)
        for (int& v : t.v) {
            if (to[v] < 0) {
                to[v] = int(used.size());
                used.append(points[v]);
            }
            v = to[v];
        }
    points = used;

    for (Material& m : materials) {
        m.triangles = 0;
        m.hasUv = m.beyondTile = false;
    }
    QVector<double> area(materials.size(), 0);
    for (int i = 0; i < kept; ++i) {
        Material& m = materials[triangles[i].material];
        ++m.triangles;
        const QVector2D *u = &uvs[i * 3];
        area[triangles[i].material] += std::abs(double(u[1].x() - u[0].x()) * (u[2].y() - u[0].y()) - double(u[1].y() - u[0].y()) * (u[2].x() - u[0].x()));
        for (int k = 0; k < 3; ++k)
            m.beyondTile |= u[k].x() < -0.001f || u[k].y() < -0.001f || u[k].x() > 1.001f || u[k].y() > 1.001f;
    }
    // Some files keep the same material several times over: those become one.
    QVector<int> same(materials.size());
    for (int i = 0; i < materials.size(); ++i) {
        same[i] = i;
        for (int j = 0; j < i && same[i] == i && !materials[i].name.isEmpty(); ++j) {
            const Material &a = materials[i], &b = materials[j];
            bool equal = same[j] == j && a.name == b.name && a.color == b.color && a.glow == b.glow && a.roughness == b.roughness && a.metal == b.metal;
            for (int m = 0; equal && m < MapCount; ++m)
                equal = a.maps[m].path == b.maps[m].path && a.maps[m].data == b.maps[m].data && a.maps[m].channel == b.maps[m].channel;
            if (equal)
                same[i] = j;
        }
        if (same[i] != i) {
            Material& m = materials[same[i]];
            m.triangles += materials[i].triangles;
            m.beyondTile |= materials[i].beyondTile;
            m.twoSided |= materials[i].twoSided;
            area[same[i]] += area[i];
            materials[i].triangles = 0;
        }
    }
    for (Triangle& t : triangles)
        t.material = same[t.material];
    // Materials nothing is made of are left out, the others get names that differ.
    QVector<int> where(materials.size(), 0);
    QVector<Material> list;
    QSet<QString> names;
    for (int i = 0; i < materials.size(); ++i) {
        if (!materials[i].triangles)
            continue;
        where[i] = int(list.size());
        Material m = materials[i];
        m.hasUv = area[i] > 1e-9;
        const QString base = m.name.trimmed().isEmpty() ? QStringLiteral("Material") : m.name.trimmed();
        m.name = base;
        for (int n = 2; names.contains(m.name.toLower()); ++n)
            m.name = base + ' ' + QString::number(n);
        names.insert(m.name.toLower());
        list.append(m);
    }
    materials = list;
    for (Triangle& t : triangles)
        t.material = where[t.material];
    if (parts.isEmpty())
        parts << (name.isEmpty() ? QStringLiteral("Model") : name);

    low = QVector3D(1, 1, 1) * std::numeric_limits<float>::max();
    high = -low;
    for (const QVector3D& p : points) {
        low = QVector3D(std::min(low.x(), p.x()), std::min(low.y(), p.y()), std::min(low.z(), p.z()));
        high = QVector3D(std::max(high.x(), p.x()), std::max(high.y(), p.y()), std::max(high.z(), p.z()));
    }
    return true;
}

void Model3d::zUpToYUp()
{
    auto turn = [](QVector3D& p) { p = QVector3D(p.x(), p.z(), -p.y()); };
    for (QVector3D& p : points)
        turn(p);
    for (QVector3D& n : normals)
        turn(n);
    turn(low);
    turn(high);
    if (low.z() > high.z()) {
        const float z = low.z();
        low.setZ(high.z());
        high.setZ(z);
    }
}

namespace {
const QRegularExpression& tileMark()
{
    static const QRegularExpression re(QStringLiteral("<UDIM>|(?<![0-9])1[0-9]{3}(?=\\.[^.]*$)"), QRegularExpression::CaseInsensitiveOption);
    return re;
}
}

bool Model3d::looksLikeTiles() const
{
    for (int m = 0; m < materials.size(); ++m) {
        if (!materials[m].beyondTile)
            continue;
        const QString file = QFileInfo(materials[m].maps[Color].path).fileName();
        if (!file.contains(tileMark()))
            continue;
        return true;
    }
    return false;
}

int Model3d::splitTiles()
{
    QHash<quint64, int> made; // (material, tile) -> material
    int added = 0;
    const int before = int(materials.size());
    for (int i = 0; i < triangles.size(); ++i) {
        const int m = triangles[i].material;
        if (m >= before || !materials[m].beyondTile)
            continue;
        QVector2D* u = &uvs[i * 3];
        const QVector2D middle = (u[0] + u[1] + u[2]) / 3;
        // Tiles count upwards from the bottom row; our v runs down.
        const int tx = std::clamp(int(std::floor(middle.x())), 0, 9);
        const int ty = std::clamp(int(std::floor(1 - middle.y())), 0, 99);
        for (int k = 0; k < 3; ++k)
            u[k] = QVector2D(u[k].x() - tx, u[k].y() + ty);
        const quint64 key = quint64(m) << 32 | quint64(ty * 10 + tx);
        auto it = made.find(key);
        if (it == made.end()) {
            const QString number = QString::number(1001 + tx + ty * 10);
            Material copy = materials[m];
            copy.name = materials[m].name + ' ' + number;
            for (Picture& p : copy.maps)
                if (!p.path.isEmpty()) {
                    const QFileInfo info(p.path);
                    QString file = info.fileName();
                    if (file.contains(tileMark())) {
                        file.replace(tileMark(), number);
                        p.path = info.path() == "." ? file : info.path() + '/' + file;
                        p.found = QFileInfo::exists(p.path);
                    }
                }
            it = made.insert(key, int(materials.size()));
            materials.append(copy);
            ++added;
        }
        triangles[i].material = it.value();
    }
    if (added)
        finish();
    return added;
}

int Model3d::tileOf(int material) const
{
    static const QRegularExpression re(QStringLiteral("^(.*) (1[0-9]{3})$"));
    const QRegularExpressionMatch mine = re.match(materials.value(material).name);
    if (!mine.hasMatch())
        return 0;
    for (int m = 0; m < materials.size(); ++m)
        if (m != material)
            if (const QRegularExpressionMatch other = re.match(materials[m].name); other.hasMatch() && other.captured(1) == mine.captured(1))
                return mine.captured(2).toInt();
    return 0;
}

QByteArray Model3d::save() const
{
    QByteArray raw;
    QDataStream s(&raw, QIODevice::WriteOnly);
    s.setVersion(QDataStream::Qt_6_0);
    s.setByteOrder(QDataStream::LittleEndian);
    s.setFloatingPointPrecision(QDataStream::SinglePrecision);
    s << quint32(pixelated ? 2 : 1) << name << sourcePath << parts << notes;
    s << quint32(materials.size());
    for (const Material& m : materials) {
        s << m.name << m.color << m.glow << m.roughness << m.metal << m.twoSided;
        for (const Picture& p : m.maps)
            s << p.path << p.data << p.found << qint32(p.channel) << p.inverted;
        if (pixelated)
            s << m.solid;
    }
    auto block = [&s](const void* d, qsizetype bytes) { s.writeRawData(static_cast<const char*>(d), int(bytes)); };
    s << quint32(points.size()) << quint32(triangles.size());
    block(points.constData(), points.size() * qsizetype(sizeof(QVector3D)));
    block(triangles.constData(), triangles.size() * qsizetype(sizeof(Triangle)));
    // Normals as whole numbers: a third of the room, and nobody can see the difference.
    QVector<qint16> n16(normals.size() * 3);
    for (int i = 0; i < normals.size(); ++i)
        for (int k = 0; k < 3; ++k)
            n16[i * 3 + k] = qint16(std::lround(std::clamp(normals[i][k], -1.f, 1.f) * 32767));
    block(n16.constData(), n16.size() * 2);
    block(uvs.constData(), uvs.size() * qsizetype(sizeof(QVector2D)));
    return "PEP3D001" + qCompress(raw, 6);
}

std::shared_ptr<Model3d> Model3d::load(const QByteArray& data)
{
    if (!data.startsWith("PEP3D001"))
        return nullptr;
    const QByteArray raw = qUncompress(data.mid(8));
    if (raw.isEmpty())
        return nullptr;
    QDataStream s(raw);
    s.setVersion(QDataStream::Qt_6_0);
    s.setByteOrder(QDataStream::LittleEndian);
    s.setFloatingPointPrecision(QDataStream::SinglePrecision);
    auto m = std::make_shared<Model3d>();
    quint32 version = 0, count = 0;
    s >> version >> m->name >> m->sourcePath >> m->parts >> m->notes >> count;
    if (version < 1 || version > 2 || s.status() != QDataStream::Ok || count > 100000)
        return nullptr;
    m->pixelated = version == 2;
    for (quint32 i = 0; i < count; ++i) {
        Material mat;
        s >> mat.name >> mat.color >> mat.glow >> mat.roughness >> mat.metal >> mat.twoSided;
        for (Picture& p : mat.maps) {
            qint32 channel = -1;
            s >> p.path >> p.data >> p.found >> channel >> p.inverted;
            p.channel = channel;
        }
        if (m->pixelated)
            s >> mat.solid;
        if (s.status() != QDataStream::Ok)
            return nullptr;
        m->materials.append(mat);
    }
    quint32 np = 0, nt = 0;
    s >> np >> nt;
    const qint64 need = qint64(np) * 12 + qint64(nt) * (qint64(sizeof(Triangle)) + 18 + 24);
    if (s.status() != QDataStream::Ok || need > raw.size())
        return nullptr;
    m->points.resize(np);
    m->triangles.resize(nt);
    m->normals.resize(qsizetype(nt) * 3);
    m->uvs.resize(qsizetype(nt) * 3);
    QVector<qint16> n16(qsizetype(nt) * 9);
    auto block = [&s](void* d, qsizetype bytes) { return s.readRawData(static_cast<char*>(d), int(bytes)) == bytes; };
    if (!block(m->points.data(), qsizetype(np) * 12) || !block(m->triangles.data(), qsizetype(nt) * qsizetype(sizeof(Triangle)))
        || !block(n16.data(), n16.size() * 2) || !block(m->uvs.data(), m->uvs.size() * 8))
        return nullptr;
    for (int i = 0; i < m->normals.size(); ++i)
        m->normals[i] = QVector3D(n16[i * 3], n16[i * 3 + 1], n16[i * 3 + 2]) / 32767.f;
    // (finish() keeps the order of the materials: documents know them by their number)
    return m->finish() ? m : nullptr;
}

void PolyMesh::addFace(std::initializer_list<int> c, int material, quint32 smooth)
{
    if (starts.isEmpty())
        starts.append(0);
    for (int v : c)
        corners.append(v);
    starts.append(int(corners.size()));
    materials.append(material);
    smoothing.append(smooth);
}

void PolyMesh::addTo(Model3d& model, const QMatrix4x4& place, int part) const
{
    const int faceCount = faces();
    if (faceCount <= 0)
        return;
    const int base = int(model.points.size());
    const int pointCount = int(points.size());
    const bool mirrored = place.determinant() < 0;
    QVector<QVector3D> at(pointCount);
    for (int i = 0; i < pointCount; ++i)
        at[i] = place.map(points[i]);
    model.points += at;

    const int cornerCount = int(corners.size());
    const bool ownNormals = normals.size() == cornerCount;
    // A normal goes the "inverse transpose" way so it stays upright on squashed models.
    const QMatrix3x3 forNormals = place.normalMatrix();
    auto turned = [&](const QVector3D& n) {
        return QVector3D(forNormals(0, 0) * n.x() + forNormals(0, 1) * n.y() + forNormals(0, 2) * n.z(),
                         forNormals(1, 0) * n.x() + forNormals(1, 1) * n.y() + forNormals(1, 2) * n.z(),
                         forNormals(2, 0) * n.x() + forNormals(2, 1) * n.y() + forNormals(2, 2) * n.z());
    };
    QVector<QVector3D> faceNormal(ownNormals ? 0 : faceCount);
    QVector<int> first, facesAt; // which faces meet at a point
    QVector<int> faceOf(ownNormals ? 0 : cornerCount);
    auto valid = [&](int f) {
        const int a = starts[f], b = starts[f + 1];
        if (a < 0 || b > cornerCount || b - a < 3)
            return false;
        for (int c = a; c < b; ++c)
            if (corners[c] < 0 || corners[c] >= pointCount)
                return false;
        return true;
    };
    if (!ownNormals) {
        first.fill(0, pointCount + 1);
        for (int f = 0; f < faceCount; ++f) {
            if (!valid(f))
                continue;
            const int a = starts[f], b = starts[f + 1];
            QVector3D n;
            const QVector3D o = at[corners[a]]; // (relative, so far away models don't lose digits)
            for (int c = a; c < b; ++c) {
                const QVector3D p = at[corners[c]] - o, q = at[corners[c + 1 < b ? c + 1 : a]] - o;
                n += QVector3D::crossProduct(p, q);
                ++first[corners[c] + 1];
                faceOf[c] = f;
            }
            faceNormal[f] = mirrored ? -n : n; // (its length is the size of the face, so big faces count more)
        }
        for (int i = 0; i < pointCount; ++i)
            first[i + 1] += first[i];
        facesAt.resize(first.last());
        QVector<int> next = first;
        for (int f = 0; f < faceCount; ++f)
            if (valid(f))
                for (int c = starts[f]; c < starts[f + 1]; ++c)
                    facesAt[next[corners[c]]++] = f;
    }
    const float limit = smoothAngle >= 179.9f ? -2.f : std::cos(smoothAngle * 3.14159265f / 180);
    auto cornerNormal = [&](int f, int c) {
        if (ownNormals)
            return turned(normals[c]).normalized();
        const quint32 bits = smoothing.isEmpty() ? 1u : smoothing[f];
        if (!bits)
            return faceNormal[f].normalized();
        const QVector3D mine = faceNormal[f].normalized();
        QVector3D sum;
        const int p = corners[c];
        // (a point where thousands of faces meet, like the tip of a cone, is cut short)
        const int end = std::min(first[p + 1], first[p] + 512);
        for (int k = first[p]; k < end; ++k) {
            const int g = facesAt[k];
            if (g != f && !((smoothing.isEmpty() ? 1u : smoothing[g]) & bits))
                continue;
            if (g != f && limit > -1.5f && QVector3D::dotProduct(faceNormal[g].normalized(), mine) < limit)
                continue;
            sum += faceNormal[g];
        }
        return sum.lengthSquared() > 0 ? sum.normalized() : mine;
    };

    QVector<QVector3D> poly;
    QVector<int> cut;
    for (int f = 0; f < faceCount; ++f) {
        if (!valid(f))
            continue;
        const int a = starts[f], n = starts[f + 1] - a;
        poly.resize(n);
        for (int k = 0; k < n; ++k)
            poly[k] = at[corners[a + k]] - at[corners[a]];
        triangulate(poly, cut);
        for (int k = 0; k + 2 < cut.size(); k += 3) {
            Model3d::Triangle t;
            t.part = part;
            t.material = materials.isEmpty() ? 0 : materials[f];
            for (int j = 0; j < 3; ++j) {
                const int c = a + cut[k + (mirrored ? 2 - j : j)];
                t.v[j] = base + corners[c];
                model.normals.append(cornerNormal(f, c));
                model.uvs.append(uvs.size() == cornerCount ? uvs[c] : QVector2D());
            }
            model.triangles.append(t);
        }
    }
}

void PolyMesh::toLimit()
{
    const int count = int(points.size());
    QVector<QVector3D> across(count), rim(count);
    QHash<quint64, QPair<int, int>> edges; // how many faces, where the edge starts
    QVector<int> valence(count, 0), rims(count, 0);
    for (int f = 0; f < faces(); ++f) {
        const int a = starts[f];
        if (starts[f + 1] - a != 4)
            return;
        for (int k = 0; k < 4; ++k) {
            const int v = corners[a + k], w = corners[a + (k + 1) % 4];
            across[v] += points[corners[a + (k + 2) % 4]];
            ++edges[quint64(std::min(v, w)) << 32 | quint64(std::max(v, w))].first;
        }
    }
    QVector<QVector3D> beside(count);
    for (auto it = edges.cbegin(); it != edges.cend(); ++it) {
        const int v = int(it.key() >> 32), w = int(it.key() & 0xffffffff);
        for (const auto& [p, q] : {std::pair(v, w), std::pair(w, v)}) {
            beside[p] += points[q];
            ++valence[p];
            if (it.value().first != 2) {
                rim[p] += points[q];
                ++rims[p];
            }
        }
    }
    QVector<QVector3D> to = points;
    for (int i = 0; i < count; ++i) {
        const float n = float(valence[i]);
        if (rims[i] == 2)
            to[i] = (points[i] * 4 + rim[i]) / 6;
        else if (!rims[i] && valence[i] >= 3)
            to[i] = (points[i] * n * n + beside[i] * 4 + across[i]) / (n * (n + 5));
    }
    points = to;
}

PolyMesh PolyMesh::subdivided(bool keepCorners) const
{
    PolyMesh out;
    const int faceCount = faces(), pointCount = int(points.size());
    const bool uv = uvs.size() == corners.size();
    struct Edge {
        int a = 0, b = 0, faces = 0;
        QVector3D middles;
    };
    QVector<Edge> edges;
    QHash<quint64, int> edgeOf;
    QVector<int> cornerEdge(corners.size(), -1); // from this corner to the next
    QVector<QVector3D> middle(faceCount);
    QVector<bool> good(faceCount, false);
    for (int f = 0; f < faceCount; ++f) {
        const int a = starts[f], b = starts[f + 1];
        bool ok = a >= 0 && b <= corners.size() && b - a >= 3;
        for (int c = a; ok && c < b; ++c)
            ok = corners[c] >= 0 && corners[c] < pointCount;
        good[f] = ok;
        if (!ok)
            continue;
        for (int c = a; c < b; ++c)
            middle[f] += points[corners[c]];
        middle[f] /= float(b - a);
        for (int c = a; c < b; ++c) {
            const int v = corners[c], w = corners[c + 1 < b ? c + 1 : a];
            const quint64 key = quint64(std::min(v, w)) << 32 | quint64(std::max(v, w));
            auto it = edgeOf.find(key);
            if (it == edgeOf.end()) {
                it = edgeOf.insert(key, int(edges.size()));
                edges.append({v, w, 0, {}});
            }
            Edge& e = edges[it.value()];
            ++e.faces;
            e.middles += middle[f];
            cornerEdge[c] = it.value();
        }
    }
    // The old points move towards the middle of what surrounds them.
    QVector<QVector3D> sumFace(pointCount), sumEdge(pointCount), sumRim(pointCount);
    QVector<int> nFace(pointCount, 0), nEdge(pointCount, 0), nRim(pointCount, 0);
    for (int f = 0; f < faceCount; ++f)
        if (good[f])
            for (int c = starts[f]; c < starts[f + 1]; ++c) {
                sumFace[corners[c]] += middle[f];
                ++nFace[corners[c]];
            }
    for (const Edge& e : edges) {
        const QVector3D m = (points[e.a] + points[e.b]) / 2;
        for (int v : {e.a, e.b}) {
            sumEdge[v] += m;
            ++nEdge[v];
            if (e.faces != 2) {
                sumRim[v] += m;
                ++nRim[v];
            }
        }
    }
    out.points.resize(pointCount + edges.size() + faceCount);
    for (int i = 0; i < pointCount; ++i) {
        const QVector3D& p = points[i];
        if (nRim[i] == 2 && !(keepCorners && nFace[i] == 1))
            out.points[i] = (sumRim[i] + p * 2) / 4;
        else if (nRim[i] || nEdge[i] < 3 || !nFace[i])
            out.points[i] = p;
        else
            out.points[i] = (sumFace[i] / float(nFace[i]) + sumEdge[i] * 2 / float(nEdge[i]) + p * float(nEdge[i] - 3)) / float(nEdge[i]);
    }
    for (int i = 0; i < edges.size(); ++i) {
        const Edge& e = edges[i];
        out.points[pointCount + i] = e.faces == 2 ? (points[e.a] + points[e.b] + e.middles) / 4 : (points[e.a] + points[e.b]) / 2;
    }
    const int firstMiddle = pointCount + int(edges.size());
    out.starts.append(0);
    for (int f = 0; f < faceCount; ++f) {
        out.points[firstMiddle + f] = middle[f];
        if (!good[f])
            continue;
        const int a = starts[f], n = starts[f + 1] - a;
        QVector2D mid;
        if (uv) {
            for (int k = 0; k < n; ++k)
                mid += uvs[a + k];
            mid /= float(n);
        }
        for (int k = 0; k < n; ++k) {
            const int c = a + k, next = a + (k + 1) % n, last = a + (k + n - 1) % n;
            out.corners << corners[c] << pointCount + cornerEdge[c] << firstMiddle + f << pointCount + cornerEdge[last];
            if (uv)
                out.uvs << uvs[c] << (uvs[c] + uvs[next]) / 2 << mid << (uvs[c] + uvs[last]) / 2;
            out.starts.append(int(out.corners.size()));
            if (!materials.isEmpty())
                out.materials.append(materials[f]);
            if (!smoothing.isEmpty())
                out.smoothing.append(smoothing[f]);
        }
    }
    out.smoothAngle = smoothAngle;
    return out;
}
