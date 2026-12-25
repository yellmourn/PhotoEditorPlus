#pragma once

#include "Model3d.h"

#include <QRect>

#include <array>
#include <memory>

// Where the model is looked at from.
struct ModelCamera {
    QVector3D target;
    double distance = 3; // from the target to the eye
    double yaw = 30, pitch = 15; // degrees; 0, 0 = from the front (looking along -Z)
    double fov = 35; // degrees, top to bottom
    bool flat = false; // no perspective

    void frame(const Model3d& model); // the whole model in the view
    QVector3D direction() const; // from the target to the eye
    QVector3D right() const;
    QVector3D up() const;
};

// Turns points into places on the screen. A point goes to (X, Y, W): the pixel is (X/W, Y/W), and W is how far away it is.
struct ModelProjection {
    double m[3][4] = {};
    QSize size;
    double pixel = 1; // how wide a pixel is at distance 1
    QVector3D eye; // (a far away one without perspective)
    ModelProjection() = default;
    ModelProjection(const ModelCamera& camera, const QSize& size);
    void map(const QVector3D& p, double* out) const
    {
        for (int i = 0; i < 3; ++i)
            out[i] = m[i][0] * p.x() + m[i][1] * p.y() + m[i][2] * p.z() + m[i][3];
    }
    QPointF point(const QVector3D& p) const;
    void ray(const QPointF& at, QVector3D* from, QVector3D* direction) const;
};

// A picture together with smaller and smaller versions of it, so that far away parts look smooth.
class MipImage {
public:
    // `own`: keeps a copy, so that somebody who goes on painting the picture doesn't have to make one each time.
    void set(const QImage& image, bool own = false);
    // The picture changed inside `rect`; `image` is its new version, of the same size.
    void update(const QImage& image, const QRect& rect);
    bool isNull() const { return m_levels.isEmpty(); }
    const QImage& level(int i) const { return m_levels[i]; }
    int levels() const { return int(m_levels.size()); }
    QSize size() const { return m_levels.isEmpty() ? QSize() : m_levels[0].size(); }

private:
    void reduce(int level, const QRect& rect); // makes this level from the one above it
    QVector<QImage> m_levels; // ARGB32_Premultiplied
};

// Draws a model on the processor, on all cores.
class ModelRender {
public:
    enum Light { Studio, Daylight, Evening, Unlit, LightCount };
    static QString lightName(int light);
    struct Look {
        int light = Studio;
        double turn = 0; // the lights around the model, degrees
        bool wire = false; // shows the triangles
        int only = -1; // unlit: shows this map (Model3d::Map)
        float bump = 1;
        int faded = -1; // everything except this material is shown paler (-1 = nothing)
    };
    struct Surface {
        std::array<std::shared_ptr<MipImage>, Model3d::MapCount> maps; // null = the material's plain value
        std::array<int, Model3d::MapCount> channel{{-1, -1, -1, -1, -1, -1}};
        std::array<bool, Model3d::MapCount> inverted{};
    };

    // What a pixel shows. `triangle` is -1 where there is nothing.
    struct Pixel {
        int triangle = -1;
        float b = 0, c = 0; // how much of its second and third corner
        float w = 0; // distance
    };

    void setModel(const ModelPtr& model);
    const ModelPtr& model() const { return m_model; }
    // Triangles that are left out, so that one can reach what is behind them (1 = hidden; empty = none).
    void setHidden(const QVector<uchar>& hidden) { m_hidden = hidden; }
    bool isHidden(int triangle) const { return triangle < m_hidden.size() && m_hidden[triangle]; }
    // Works out what every pixel shows; needed after each change of the camera or the size.
    // `holes`: for each material its color texture (ARGB32), whose empty texels let through what is behind; null = none.
    void trace(const ModelProjection& projection, const QVector<QImage>& holes = {});
    const ModelProjection& projection() const { return m_projection; }
    const QVector<Pixel>& pixels() const { return m_pixels; }
    QSize size() const { return m_projection.size; }
    const Pixel& at(int x, int y) const { return m_pixels[y * m_projection.size.width() + x]; }

    // Draws into `out` (of size(), RGB32) where `rect` is; with a material and a part of its texture only what shows that part.
    // Returns the rectangle that was drawn again.
    QRect shade(QImage& out, const QVector<Surface>& surfaces, const Look& look, const QRect& rect, int material = -1, const QRect& texture = QRect(),
                const QSize& textureSize = QSize());
    // One material's texture as it is seen from here, as big as asked, without light and with its see-through parts.
    QImage flat(const MipImage& texture, int material, const QSize& size) const;
    static QRgb backdrop(int y, int height);

private:
    ModelPtr m_model;
    ModelProjection m_projection;
    QVector<Pixel> m_pixels;
    QVector<uchar> m_hidden;
    QVector<float> m_detail; // for each triangle: how texture size and distance go together
};
