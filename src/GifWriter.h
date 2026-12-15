#pragma once

#include <QImage>
#include <QString>

#include <vector>

// Writes (animated) GIF files. Qt can read GIFs but not write them.
namespace Gif {

struct Options {
    int colors = 256;        // 2..256
    int palette = 2;         // 0 exact (falls back to adaptive), 1 web, 2 adaptive
    bool dither = true;
    bool transparency = true;
    int loops = 0;           // 0 = forever, otherwise how many times the animation plays
};

// frames: same-size images; delays in seconds (one per frame).
bool write(const QString& path, const std::vector<QImage>& frames, const std::vector<double>& delays,
           const Options& opt, QString* error = nullptr);
// Same, into memory (used for the file size shown in Save for Web).
QByteArray encode(const std::vector<QImage>& frames, const std::vector<double>& delays, const Options& opt);
// The colour-reduced look of a frame (for previews).
QImage preview(const QImage& frame, const Options& opt);

} // namespace Gif
