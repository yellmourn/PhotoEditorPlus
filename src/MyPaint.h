#pragma once

#include <QByteArray>
#include <QImage>
#include <QJsonObject>
#include <QPointF>
#include <QRect>
#include <QString>
#include <QStringList>

#include <memory>
#include <unordered_map>
#include <vector>

struct MyPaintBrush;

// MyPaint brushes: the brush engine of libmypaint (third_party/libmypaint) on our own surface, with the 196 brushes of
// the mypaint-brushes package (CC0, resources/mypaint) and the person's own .myb files.
namespace MyPaint {

struct Preset {
    QString name, group;
    QJsonObject settings;
    QImage preview;
    QString file;        // the person's own: path of the .myb file
    QString id() const { return group + "/" + name; }
    double size() const; // diameter in pixels
};
const std::vector<Preset>& presets();
const Preset& preset(const QString& id); // the first one when it isn't there
// Reads a .myb file (the JSON kind of MyPaint 1.2 and later, and the older text kind).
bool read(const QByteArray& data, QJsonObject* settings, QString* why);
int import(const QStringList& files, QString* why); // copies them into the person's folder
bool remove(const QString& id);

// What dabs are drawn on: premultiplied floats, 64-pixel tiles taken from a picture when first touched.
class Surface
{
public:
    explicit Surface(const QImage& base); // any premultiplied format
    ~Surface();
    void* api() const;                    // a MyPaintSurface2
    QRect takeDirty();
    const float* pixel(int x, int y);     // four values
    QSize size() const { return m_size; }

    int dab(float x, float y, float radius, float r, float g, float b, float opaque, float hardness, float alpha,
            float ratio, float angle, float lockAlpha, float colorize, float posterize, float levels, float pigment);
    void color(float x, float y, float radius, float* r, float* g, float* b, float* a);

private:
    struct Api;
    float* tile(int tx, int ty);
    QImage m_base; // RGBA32FPx4_Premultiplied parts are made as needed
    QSize m_size;
    QRect m_dirty;
    std::unordered_map<quint32, std::vector<float>> m_tiles;
    std::unique_ptr<Api> m_api;
};

// One brush with its settings; keeps the state of a stroke.
class Brush
{
public:
    Brush();
    ~Brush();
    void load(const QJsonObject& settings);
    void setColor(const QColor& c);
    void setSize(double diameter);
    void setOpacity(double factor);
    void setErase(bool on);
    void begin(Surface& s, const QPointF& at, double zoom);
    // pressure 0..1, tilt -1..1, seconds since the last call
    void to(Surface& s, const QPointF& p, double pressure, const QPointF& tilt, double seconds, double zoom, double rotation = 0);

private:
    MyPaintBrush* m_brush;
    double m_opaque = 1;
};

// A sample stroke (for brushes without a preview picture).
QImage sample(const QJsonObject& settings, const QSize& size);

} // namespace MyPaint
