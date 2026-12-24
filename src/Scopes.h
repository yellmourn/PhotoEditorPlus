#pragma once

#include <QImage>
#include <QSize>

#include <array>

// Measuring a picture: how many pixels have which brightness, and the scopes video editors use.
namespace Scopes {

struct Histogram {
    std::array<quint32, 256> r{}, g{}, b{}, l{};
    double count = 0;                       // pixels looked at (see-through ones count less)
    struct Numbers {
        double mean = 0, deviation = 0;
        int median = 0;
        double black = 0, white = 0;        // share of pixels at the very end, 0..1
    };
    Numbers numbers(const std::array<quint32, 256>& c) const;
};
// `mask`: null or Grayscale8 of the same size (only what is selected counts). Large pictures are thinned out.
Histogram histogram(const QImage& picture, const QImage& mask = {});

enum Scope { Waveform, Parade, Vectorscope };
QImage draw(Scope s, const QImage& picture, const QImage& mask, const QSize& size);

} // namespace Scopes
