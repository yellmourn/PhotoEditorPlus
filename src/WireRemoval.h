#pragma once

#include <QImage>

#include <vector>

// Finding and removing thin lines such as power lines (Filter > Noise > Remove Wires and Power Lines,
// and the Remove Wire brush).
namespace WireRemoval {

struct Options {
    int thickness = 3;          // px
    int minLength = 80;         // px; shorter pieces are left alone
    double sensitivity = 60;    // 0..100
    int color = 0;              // 0 darker, 1 lighter, 2 both
    bool smoothOnly = true;     // only start from pieces over a smooth background (sky)
    bool follow = true;         // follow found wires across busy parts of the picture
    int fill = 0;               // 0 automatic, 1 smooth colour, 2 copied texture (Content-Aware)
};

// 0/1 mask (width*height) of the wire pixels. region (optional, width*height): only look where non-zero.
std::vector<float> find(const QImage& img, const Options& o, const std::vector<uchar>* region = nullptr);
// Removes the wires from img (ARGB32 premultiplied); returns how many pixels were filled.
int remove(QImage& img, const Options& o, const std::vector<uchar>* region = nullptr);

} // namespace WireRemoval
