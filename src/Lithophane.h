#pragma once

#include <QImage>
#include <QJsonObject>

#include <array>
#include <memory>
#include <vector>

struct Model3d;

// A photo as a thin panel of white plastic for a 3D printer: thick where the photo is dark, thin where it is light. With a
// light behind it, the photo appears. Everything here works on any thread. Lengths are millimeters.
namespace Lithophane {

enum Shape { Flat, Curved, Lamp }; // Lamp = a closed ring, open at the top and the bottom

struct Settings {
    int shape = Flat;
    double width = 120;     // the whole panel with its frame (curved: measured along the curve); Lamp: across, outside
    double curve = 120;     // Curved: degrees
    double thin = 0.8, thick = 3; // the plastic where the photo is white / black
    double frame = 4;       // how wide; 0 = none (Lamp: only at the top and the bottom)
    bool foot = true;       // Flat: a base, so that it stands by itself
    bool lying = false;     // Flat without a base: lies on its back in the file, otherwise everything stands upright
    double detail = 0.3;    // distance of the points
    bool stretch = true;    // the darkest place of the photo gets the thickest plastic, the lightest the thinnest
    int brightness = 0, contrast = 0; // -100..100
    int sharpen = 30, smooth = 0;     // 0..100

    // shape ("flat", "curved", "lamp"), width, across, curve, thin, thick, frame, foot, lying, detail (0..2), stretch, brightness, contrast, sharpen, smooth
    static Settings from(const QJsonObject& o);
};

// How much light comes through, compared with the thinnest place (0..1, as light is measured, not as it looks).
double light(double thickness, const Settings& s);
// How thick the plastic must be for a gray of the photo (0..1, as light is measured).
double thickness(double gray, const Settings& s);

// A closed surface. Y points up, the picture faces +Z.
struct Mesh {
    std::vector<std::array<float, 3>> points;
    std::vector<std::array<quint32, 3>> triangles; // counter-clockwise from outside; first those with the picture
    std::vector<std::array<float, 2>> places;      // for the points with the picture: where on the panel (0..1, from the top left)
    size_t front = 0;                              // so many triangles have the picture
    size_t back = 0;                               // up to here come those of the smooth back, then the edges
    double size[3] = {};                           // of the box around it: across, up, deep
    double volume = 0;                             // cubic centimeters
    double grams() const { return volume * 1.24; } // PLA
};
Mesh build(const QImage& photo, const Settings& s);

// The file's contents. "3mf" knows that the numbers are millimeters, "stl" is what every slicer reads.
QByteArray file(const Mesh& mesh, const Settings& s, const QString& ending);

// Draws the panel, lit from behind or as it looks in daylight, from any side.
class Preview {
public:
    Preview(const QImage& photo, const Settings& s);
    QImage draw(double yaw, double pitch, bool lit, const QSize& size) const;
    const Mesh& mesh() const { return m_mesh; } // coarser than the one for the printer

private:
    Settings m_settings;
    Mesh m_mesh;
    std::shared_ptr<const Model3d> m_model;
    int m_w = 0, m_h = 0;
    double m_pitchX = 1, m_pitchY = 1;
    std::vector<float> m_thick; // the whole panel, from the top left
};

} // namespace Lithophane
