#pragma once

#include "SpriteSheet.h"

#include <QImage>
#include <QRect>
#include <QString>

#include <vector>

class Document;
class Layer;

// Sprite animation (Window > Sprite Animation): every animation of a game figure is a group at the top level of the layers
// ("Walk", "Jump"...), and every frame is a layer (or a group) in it, the first one at the bottom. The canvas is as big as
// one frame. The group's recipe {"kind": "sprite", "fps", "way"} marks it, so undo and PSD files cover everything.
// Layers outside of these groups are a backdrop: seen while drawing, never part of a frame.
//
// Only one frame shows at a time: the one the active layer belongs to. Looking at another frame is no history step.
namespace Sprites {

enum Way { Loop, BackAndForth, Once };

bool is(const Layer* l);                     // an animation
std::vector<Layer*> all(const Document* doc); // in the order of the sheet
bool has(const Document* doc);
int speed(const Layer* anim);                // frames per second
Way way(const Layer* anim);
std::vector<Layer*> frames(const Layer* anim);

struct Place {
    Layer* anim = nullptr;
    int frame = -1; // -1 = the animation has none
};
Place current(const Document* doc);
// Shows this frame (and its animation) and makes its layer the active one. Not a history step.
void show(Document* doc, const Layer* anim, int frame);
// The active layer changed, or something was undone: shows its frame.
void follow(Document* doc);

// Each of these is one history step and shows the frame that was made or moved. They return false when a lock forbids it.
bool start(Document* doc, const QString& name);           // a new animation with one empty frame
bool fromLayers(Document* doc, const QString& name);      // the selected layers, or all but the backdrop, become its frames
bool canUseLayers(const Document* doc);
bool fromFrames(Document* doc, const std::vector<int>& frames); // copies of these frames become an animation of their own
bool duplicate(Document* doc);
bool remove(Document* doc);
bool move(Document* doc, int by);                         // earlier (-1) or later (1) on the sheet
bool rename(Document* doc, const QString& name);
bool setSpeed(Document* doc, int fps);
bool setWay(Document* doc, Way w);
bool newFrame(Document* doc);                             // an empty one after the current one
bool copyFrames(Document* doc, const std::vector<int>& frames);
bool removeFrames(Document* doc, std::vector<int> frames);
bool moveFrame(Document* doc, int from, int to);
bool setCount(Document* doc, int n);                      // empty frames are added, or the last ones go away
bool isEmpty(const Layer* frame);                         // nothing is drawn in it
QString freeName(const Document* doc, const QString& base = "Animation");

// A new document out of ready pictures, a list for each animation; smaller ones stand on the ground, in the middle.
Document* make(const std::vector<std::vector<QImage>>& animations, int fps);

QImage render(Document* doc, const Layer* frame); // one frame by itself, as big as the canvas
quint64 key(const Layer* frame);                  // another number whenever the frame looks different
std::vector<SpriteSheet::Sprite> forSheet(Document* doc);
// Which frame shows at step `n` of playing `count` frames; -1 = it is over.
int frameAt(int n, int count, Way w);

// The neighboring frames, faded, behind the one being drawn (shared by all documents, remembered).
struct Behind {
    int before = 1, after = 0;
    int strength = 35; // percent
};
const Behind& behind();
void setBehind(const Behind& b);
bool showsBehind(const Document* doc);
// That picture for a part of the canvas, already cut out where the current frame covers it.
QImage behindPart(const Document* doc, const QRect& part);

} // namespace Sprites
