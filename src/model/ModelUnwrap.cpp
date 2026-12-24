#include "ModelUnwrap.h"

#include <xatlas.h>

#include <cmath>
#include <memory>

namespace ModelUnwrap {

float shared(const Model3d& model, int material)
{
    const int size = 512;
    QVector<quint8> count(size * size, 0);
    for (int t = 0; t < model.triangles.size(); ++t) {
        if (model.triangles[t].material != material)
            continue;
        const QVector2D* uv = &model.uvs[t * 3];
        double x[3], y[3];
        for (int k = 0; k < 3; ++k) {
            x[k] = uv[k].x() * size;
            y[k] = uv[k].y() * size;
        }
        double area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
        if (std::abs(area) < 1e-6)
            continue;
        if (area < 0) {
            std::swap(x[1], x[2]);
            std::swap(y[1], y[2]);
        }
        const double low = std::min({y[0], y[1], y[2]}), high = std::max({y[0], y[1], y[2]});
        const double left = std::min({x[0], x[1], x[2]}), right = std::max({x[0], x[1], x[2]});
        if (high - low > size * 8 || right - left > size * 8)
            return 1; // the picture repeats many times
        for (int py = int(std::ceil(low - 0.5)); py + 0.5 < high; ++py)
            for (int px = int(std::ceil(left - 0.5)); px + 0.5 < right; ++px) {
                bool in = true;
                for (int k = 0; in && k < 3; ++k) {
                    const int n = (k + 1) % 3;
                    // A little inside, so neighbours never count as lying on top of each other.
                    const double e = (x[n] - x[k]) * (py + 0.5 - y[k]) - (y[n] - y[k]) * (px + 0.5 - x[k]);
                    in = e > 0.05 * std::hypot(x[n] - x[k], y[n] - y[k]);
                }
                if (!in)
                    continue;
                quint8& c = count[((py % size + size) % size) * size + (px % size + size) % size];
                if (c < 255)
                    ++c;
            }
    }
    int used = 0, twice = 0;
    for (quint8 c : count) {
        used += c > 0;
        twice += c > 1;
    }
    return used ? float(twice) / float(used) : 0;
}

QSet<int> needed(const Model3d& model)
{
    QSet<int> out;
    for (int m = 0; m < model.materials.size(); ++m)
        if (!model.materials[m].hasUv)
            out.insert(m);
    return out;
}

bool unwrap(Model3d& model, const QSet<int>& materials, int textureSize, const std::function<bool(int)>& progress)
{
    QVector<int> list(materials.begin(), materials.end());
    std::sort(list.begin(), list.end());
    for (int n = 0; n < list.size(); ++n) {
        const int material = list[n];
        // Points shared by several parts stay shared, so soft surfaces are cut as rarely as possible.
        QVector<int> faces;
        QVector<uint32_t> index;
        QVector<float> place, direction;
        QHash<QPair<int, quint64>, uint32_t> known; // a point, and how the light falls there
        for (int t = 0; t < model.triangles.size(); ++t) {
            if (model.triangles[t].material != material)
                continue;
            faces << t;
            for (int k = 0; k < 3; ++k) {
                const QVector3D p = model.points[model.triangles[t].v[k]], d = model.normals[t * 3 + k];
                auto pack = [](float v) { return quint64(std::lround((v + 1) * 1000)) & 0xFFFF; };
                const QPair<int, quint64> key(model.triangles[t].v[k], pack(d.x()) | pack(d.y()) << 16 | pack(d.z()) << 32);
                auto it = known.constFind(key);
                if (it == known.constEnd()) {
                    it = known.insert(key, uint32_t(place.size() / 3));
                    // (measured from the box, so very small and very big models work alike)
                    const QVector3D q = (p - model.center()) / model.radius() * 100;
                    place << q.x() << q.y() << q.z();
                    direction << d.x() << d.y() << d.z();
                }
                index << it.value();
            }
        }
        if (faces.isEmpty())
            continue;
        std::unique_ptr<xatlas::Atlas, void (*)(xatlas::Atlas*)> atlas(xatlas::Create(), xatlas::Destroy);
        struct Watch {
            const std::function<bool(int)>* tell;
            int done, count;
        } watch{&progress, n, int(list.size())};
        if (progress)
            xatlas::SetProgressCallback(
                atlas.get(),
                [](xatlas::ProgressCategory category, int percent, void* data) {
                    const Watch* w = static_cast<Watch*>(data);
                    static const int from[4] = {0, 5, 60, 95}, to[4] = {5, 60, 95, 100};
                    const int c = std::clamp(int(category), 0, 3);
                    return (*w->tell)((w->done * 100 + from[c] + (to[c] - from[c]) * percent / 100) / w->count);
                },
                &watch);
        xatlas::MeshDecl mesh;
        mesh.vertexCount = uint32_t(place.size() / 3);
        mesh.vertexPositionData = place.constData();
        mesh.vertexPositionStride = 12;
        mesh.vertexNormalData = direction.constData();
        mesh.vertexNormalStride = 12;
        mesh.indexCount = uint32_t(index.size());
        mesh.indexData = index.constData();
        mesh.indexFormat = xatlas::IndexFormat::UInt32;
        if (xatlas::AddMesh(atlas.get(), mesh) != xatlas::AddMeshError::Success)
            return false;
        xatlas::ChartOptions charts;
        charts.maxCost = 4; // rather a few big pieces than many small ones: seams are where paint is hardest
        charts.maxIterations = faces.size() < 20000 ? 4 : 1;
        xatlas::ComputeCharts(atlas.get(), charts);
        xatlas::PackOptions pack;
        pack.resolution = uint32_t(std::clamp(textureSize, 256, 4096));
        pack.padding = uint32_t(std::max(2, int(pack.resolution) / 256));
        pack.bruteForce = atlas->chartCount < 60;
        xatlas::PackCharts(atlas.get(), pack);
        if (progress && !progress((n + 1) * 100 / int(list.size())))
            return false;
        if (atlas->meshCount != 1 || !atlas->width || !atlas->height || atlas->meshes[0].indexCount != uint32_t(index.size()))
            return false;
        // (more than one sheet only happens when a piece didn't fit: they are put side by side)
        const int sheets = std::max(1, int(atlas->atlasCount)), across = int(std::ceil(std::sqrt(double(sheets))));
        const float side = float(std::max(atlas->width, atlas->height)) * float(across);
        const xatlas::Mesh& out = atlas->meshes[0];
        for (int f = 0; f < faces.size(); ++f)
            for (int k = 0; k < 3; ++k) {
                const xatlas::Vertex& v = out.vertexArray[out.indexArray[f * 3 + k]];
                const int sheet = std::max(0, v.atlasIndex);
                model.uvs[faces[f] * 3 + k] = QVector2D((v.uv[0] + float(sheet % across * int(atlas->width))) / side,
                                                        (v.uv[1] + float(sheet / across * int(atlas->height))) / side);
            }
        model.materials[material].hasUv = true;
        model.materials[material].beyondTile = false;
        // Pictures made for the old layout don't fit the new one.
        for (Model3d::Picture& p : model.materials[material].maps)
            p = Model3d::Picture();
    }
    return true;
}

} // namespace ModelUnwrap
