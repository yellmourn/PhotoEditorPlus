#pragma once

#include <QImage>
#include <QPointF>
#include <QString>

#include <array>
#include <functional>
#include <vector>

// Night sky stacking (File > Automate > Stack Night Sky Photos): many short photos of the stars become
// one with less noise. The stars are found in every photo and lined up, although the sky turned in between.
namespace StarStack {

// One photo as linear light, three floats per pixel.
struct Frame {
    int w = 0, h = 0;
    std::vector<float> d;
    bool isNull() const { return d.empty(); }
};
Frame fromImage(const QImage& img);                     // gamma-coded 8 or 16 bits
Frame load(const QString& path, QString* why);          // camera RAW without automatic brightening
QImage toImage(const Frame& f);                         // Format_RGBA64_Premultiplied, gamma-coded

struct Star {
    QPointF at;
    float flux = 0;
};
// The brightest `most` stars, spread over the picture. Pixels are read as light (luminance).
std::vector<Star> findStars(const Frame& f, int most = 300);

// Where a point of the first photo is in another one: x' = sum of c[i] * {1, u, v, u*u, u*v, v*v}
// with u, v = centred coordinates divided by half the picture's width.
struct Warp {
    std::array<double, 6> x{}, y{};
    double cx = 0, cy = 0, scale = 1;
    int matched = 0;                                    // stars that agree; 0 = no match found
    QPointF map(double px, double py) const;
    static Warp identity(int w, int h);
};
Warp match(const std::vector<Star>& reference, const std::vector<Star>& stars, int w, int h);

enum class Mode { Clean, Average, Trails };             // Clean = leaves out planes and satellites

struct Options {
    Mode mode = Mode::Clean;
    bool keepGround = true;                             // the landscape stays sharp (photos from a tripod)
};
struct Result {
    Frame sky, ground;                                  // ground is empty when everything is sky
    QImage groundMask;                                  // Grayscale8, 255 = ground
    int used = 0;
    std::vector<QString> skipped;                       // files whose stars couldn't be lined up, or that didn't open
};
// `progress` gets 0..1 and a line of text; returning false stops (the result is then empty).
Result run(const QStringList& lights, const QStringList& darks, const Options& o,
           const std::function<bool(double, const QString&)>& progress, QString* why);
// For checks: photos that are already in memory.
Result runFrames(int count, const std::function<Frame(int)>& light, const Frame& dark, const Options& o,
                 const std::function<bool(double, const QString&)>& progress, QString* why);

// Finishing: takes away the glow of towns (0..1) and brightens what is faint (0..1).
struct Finish {
    double glow = 0.8, brighten = 0.5, saturation = 0.3;
};
// Works out the numbers once from the sky, then the same go for sky and ground (the ground keeps its glow).
void finish(Frame& sky, Frame& ground, const QImage& groundMask, const Finish& f);

} // namespace StarStack
