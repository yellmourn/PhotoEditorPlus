#pragma once

#include <QImage>
#include <QString>
#include <QStringList>

#include <functional>
#include <vector>

// Video through a bundled FFmpeg (the "ffmpeg" folder next to the app, added by the Windows build).
// FFmpeg runs as a separate program: frames travel through a pipe as raw RGBA, so a damaged file
// can't take the app down. Reads nearly every video format; writes H.264, H.265, VP9 and ProRes.
namespace VideoFFmpeg {

bool available();
QString ffmpegPath();
QStringList readableSuffixes();

struct Info {
    int width = 0, height = 0; // as shown (rotation applied)
    double fps = 30;
    double duration = 0;       // seconds
};
bool probe(const QString& path, Info* info, QString* error);
bool read(const QString& path, int maxFrames, int maxSide, std::vector<QImage>* frames, double* fps, QString* error);

// Output kinds: "h264" (MP4), "hevc" (MP4), "vp9" (WebM), "prores" (MOV).
struct Codec { const char* id; const char* name; const char* suffix; };
const std::vector<Codec>& codecs();
bool write(const QString& path, const QString& codec, int count, double fps, const QSize& size, int quality /*0..3*/,
           const std::function<QImage(int)>& frame, QString* error);

} // namespace VideoFFmpeg
