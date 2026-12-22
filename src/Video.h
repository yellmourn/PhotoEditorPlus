#pragma once

#include <QImage>
#include <QRgb>
#include <QString>

#include <functional>
#include <vector>

class Document;
class Layer;

// Video timeline (Window > Timeline > Create Video Timeline). Every layer is a clip that starts
// and ends at a time, with optional fades; a "video layer" (a group made from a video file) shows
// one child per frame. The data lives in the root layer's animation object under "video", so undo
// covers it and it is saved with our PSD data:
//   {"video":{"fps":30,"dur":5,"clips":{"<layer id>":{"s":0,"d":5,"fi":0,"fo":0,"seq":false}}}}
// The playhead time is not part of the document (moving it is not an undo step).
namespace Video {

// How a clip starts or ends over its fade time.
enum class Transition {
    Fade,      // opacity
    CrossFade, // dissolves from / into the clip that ends / starts there (on any track)
    Black,     // fades from / to black
    White,
    Color,     // fades from / to the clip's transition colour
    WipeLeft,  // a wipe that moves in from the left edge
    WipeRight,
    WipeUp,    // moves in from the bottom edge upwards
    WipeDown,
    Iris,      // a circle that opens from / closes to the middle
    Count
};
QString transitionName(Transition t);

struct Clip {
    double start = 0;     // seconds
    double length = 0;    // seconds; 0 = to the end of the timeline
    double fadeIn = 0;    // seconds
    double fadeOut = 0;
    bool sequence = false; // group made from a video: children are frames (bottom child first)
    double inPoint = 0;    // video layers: seconds trimmed off the front of the video
    double videoFps = 30;  // video layers: frames per second of the video itself
    Transition inType = Transition::Fade;  // used over fadeIn seconds
    Transition outType = Transition::Fade; // used over fadeOut seconds
    QRgb color = 0xff000000;               // Transition::Color
};

// Everything the timeline does to a layer at one moment.
struct LayerState {
    double opacity = 1;    // 0 = not shown
    int frame = -1;        // video layers: child frame shown (-1 none)
    int wipe = 0;          // see Layer::TimeFx
    double reveal = 1;
    QRgb tint = 0;
    double tintAmount = 0;
};
LayerState stateAt(const Document* doc, const Layer* layer, double t);

bool has(const Document* doc);
double fps(const Document* doc);
double duration(const Document* doc);          // seconds
int frameCount(const Document* doc);
double time(const Document* doc);              // playhead, seconds
bool hasClip(const Document* doc, const Layer* layer);
Clip clip(const Document* doc, const Layer* layer); // a layer without its own clip spans the whole timeline
double clipEnd(const Document* doc, const Layer* layer);

// Each of these is one undo step.
void create(Document* doc);                    // replaces a frame animation
void remove(Document* doc);
void setClip(Document* doc, const Layer* layer, const Clip& c, const QString& history = "Move Clip");
// Cuts a clip in two at the playhead: the layer is copied, the copy plays from the playhead on.
bool splitAt(Document* doc, Layer* layer, double t);
// The longest a video layer can play from its in-point (seconds); 0 = no limit.
double maxLength(const Document* doc, const Layer* layer);
void setFps(Document* doc, double fps);
void setDuration(Document* doc, double seconds);
// Adds a group of frames as a video layer at the top, starting at the playhead.
Layer* addVideoLayer(Document* doc, const QString& name, const std::vector<QImage>& frames, double fps);

// Moves the playhead and shows that moment on the canvas (no history step).
void setTime(Document* doc, double seconds);
// Shows the playhead time on the canvas (after undo, edits or opening); returns true if anything changed.
bool apply(Document* doc);
// How visible a layer is at a time (0..1) and, for video layers, which child frame shows (-1 none).
double visibility(const Document* doc, const Layer* layer, double t, int* sequenceFrame = nullptr);

// Renders frames `from`..`to` (inclusive, timeline frames). `progress` may cancel by returning false.
std::vector<QImage> render(Document* doc, int from, int to, const std::function<bool(int)>& progress = {});

} // namespace Video

// Reading and writing video files (Windows Media Foundation; other systems report an error).
namespace VideoIO {

bool supported();
QStringList readableSuffixes();               // mp4, mov, m4v, wmv, avi
// Reads up to `maxFrames` frames, scaled down to fit `maxSide` (0 = full size).
bool read(const QString& path, int maxFrames, int maxSide, std::vector<QImage>* frames, double* fps, QString* error);
// Writes H.264 MP4. Frames are asked for one by one; `frame(i)` returns the image of frame i.
bool writeMp4(const QString& path, int count, double fps, const QSize& size, int kbps,
              const std::function<QImage(int)>& frame, QString* error);

} // namespace VideoIO
