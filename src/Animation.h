#pragma once

#include <QImage>
#include <QJsonObject>
#include <QString>

#include <vector>

class Document;
class Layer;

// Frame animation (Window > Timeline). Each frame remembers, per layer, whether it is visible,
// where it sits and its opacity; the layers themselves are shared by every frame. The data lives
// on the root layer, so undo covers it, and is saved in our PSD data.
//   {"frames":[{"d":0.1,"layers":{"<id>":{"v":true,"x":0,"y":0,"op":255}}}], "cur":0, "loops":0}
// Editing layers while a frame is selected changes that frame (it is stored when another frame
// is selected, before playing and before exporting).
namespace Anim {

bool has(const Document* doc);
int count(const Document* doc);
int current(const Document* doc);
double delay(const Document* doc, int frame);  // seconds
int loops(const Document* doc);                 // 0 = forever

// Each of these is one undo step.
void create(Document* doc);                     // first frame from the document as it is
void select(Document* doc, int frame);
void newFrame(Document* doc);                   // copy of the current frame, placed after it
void deleteFrames(Document* doc, std::vector<int> frames);
void moveFrame(Document* doc, int from, int to);
void setDelay(Document* doc, const std::vector<int>& frames, double seconds);
void setLoops(Document* doc, int loops);
void reverse(Document* doc);
void framesFromLayers(Document* doc);
// Adds `steps` in-between frames from frame a towards frame b (b = a + 1 or a - 1).
void tween(Document* doc, int a, int b, int steps, bool position, bool opacity);
void remove(Document* doc);                     // Delete Animation

// The image of one frame (does not change the document).
QImage render(const Document* doc, int frame);
std::vector<QImage> renderAll(const Document* doc, std::vector<double>* delays = nullptr);

// Playback: shows a frame on the canvas without a history step; restore() puts the current
// frame back (call when playing stops).
void show(Document* doc, int frame);
void restore(Document* doc);

// Onion skins: neighbouring frames drawn faintly over the canvas while editing a frame.
struct OnionSkin {
    bool on = false;
    int before = 1, after = 1;       // frames each side (0..8)
    int maxOpacity = 50, minOpacity = 25; // %, nearest frame first
    bool multiply = true;            // blend mode Multiply (otherwise Normal)
};
OnionSkin& onionSkin();              // shared by all documents (saved in QSettings anim/onion*)
void saveOnionSkin();
bool playing();                      // true while the Timeline plays (onion skins hide)
void setPlaying(bool on);

// Opens an animated GIF: one layer per frame and a frame for each. nullptr if it isn't animated.
Document* loadAnimatedGif(const QString& path, QString* error, QObject* parent);

} // namespace Anim
