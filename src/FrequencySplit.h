#pragma once

#include <QImage>

// Frequency Separation: a picture as two layers, soft tones and colors below and the fine texture above
// (blend mode Linear Light), which together look exactly like the original.
namespace FrequencySplit {

struct Result {
    QImage tones, texture;         // ARGB32 premultiplied, as big as the picture
    QImage tonesDeep, textureDeep; // the same as floats when a deep picture was given
};
// `deep` = the picture as RGBA32FPx4 (may be null). method: 0 Gaussian, 1 Median, 2 Surface Blur.
Result split(const QImage& picture, const QImage& deep, double radius, int method);

} // namespace FrequencySplit
