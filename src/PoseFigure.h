#pragma once

#include "Render3d.h"

#include <QColor>
#include <QImage>
#include <QJsonObject>
#include <QPointF>
#include <QRect>
#include <QSize>
#include <QStringList>

#include <array>
#include <functional>
#include <vector>

// A 3D figure to draw from (Layer > New > Pose Figure): a jointed body or a single hand, posed, lit and drawn into a
// picture. Lengths are in heads; the figure faces +z, its left is +x, y goes up and the ground is y = 0.
namespace PoseFigure {

using Render3d::V3;

struct Basis {
    V3 x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1};
    void turn(const V3& axis, float angle);
};

// Side 0 = the figure's left, 1 = its right.
struct Hand {
    std::array<float, 5> curl{0.15f, 0.2f, 0.25f, 0.3f, 0.35f}; // thumb to little finger: 0 straight, 1 closed
    float spread = 0.3f;
    float thumbOut = 0.5f;
};
struct Pose {
    V3 root{0, 4, 0};           // middle of the pelvis
    Basis pelvis, chest, head;
    V3 upper[2]{{0.12f, -1, 0}, {-0.12f, -1, 0}}, fore[2]{{0.05f, -1, 0.1f}, {-0.05f, -1, 0.1f}};
    V3 thigh[2]{{0.05f, -1, 0}, {-0.05f, -1, 0}}, shin[2]{{0, -1, -0.03f}, {0, -1, -0.03f}};
    Basis hand[2];              // y = along the fingers, z = out of the palm
    Basis foot[2];              // z = towards the toes, y = up
    Hand fingers[2];

    QJsonObject toJson() const;
    static Pose fromJson(const QJsonObject& o);
    Pose mirrored() const;
};

struct Build {
    float heads = 7.5f;         // how many heads high
    float shoulders = 1, hips = 1, waist = 1, limbs = 1, bulk = 1; // 1 = average
};

enum Joint { Head, Neck, Waist, Pelvis, ElbowL, ElbowR, WristL, WristR, HandL, HandR, KneeL, KneeR, AnkleL, AnkleR, ToeL, ToeR, JointCount };
QString jointName(int joint);

QStringList poseNames();
Pose pose(int index, const Build& b);          // standing on the ground
QStringList handNames();
Hand hand(int index);
QStringList buildNames();
Build build(int index);

// Where the thumb of a hand is, seen from its middle (side 0 = left, 1 = right).
V3 towardsThumb(const Basis& hand, int side);
std::array<V3, JointCount> joints(const Pose& p, const Build& b);
// Drags a joint to a place (as near as its limbs reach). `whole` moves the entire figure with the pelvis.
void drag(Pose& p, const Build& b, int joint, const V3& to, const V3& view, bool whole = false);
void twist(Pose& p, int joint, float angle);   // about its own length (radians)
void toGround(Pose& p, const Build& b);        // the lowest foot (or knee, or pelvis) touches it

enum Look { Clay, TwoTone, Lines, LookCount };
struct Scene {
    bool handOnly = false;      // the left hand of the pose alone, big
    bool rightHand = false;     // ... mirrored
    Pose pose;
    Build build;
    float yaw = 0.35f, pitch = 0.08f, zoom = 1; // of the camera
    float panX = 0, panY = 0;   // parts of the picture's height
    // The finished figure was moved or resized as a layer: seen just the same, but elsewhere (halves of the height, y up).
    float shiftX = 0, shiftY = 0, magnify = 1;
    float lens = 0.22f;         // 0.05 = from far away, 0.8 = very wide
    float lightYaw = -0.7f, lightPitch = 0.8f;
    int look = Clay;
    QColor color{0xd9, 0xc2, 0xa8};
    float line = 1;             // width of the lines
    bool guides = true, ground = true, filled = true;
};
Render3d::Camera camera(const Scene& s);
void fit(Scene& s, const QSize& size); // zoom and place so that the whole figure is in the picture
QPointF project(const Scene& s, const V3& p, const QSize& size, float* distance = nullptr); // pixels
// The place at the same distance as `depthOf` under a pixel.
V3 unproject(const Scene& s, const QPointF& pixel, const QSize& size, const V3& depthOf);

// A placed figure (its recipe, with "placed" from `remember`) whose layer is now at `now` in a picture of size `doc`:
// the recipe that draws it there.
QJsonObject remember(QJsonObject recipe, const QRect& placed, const QSize& doc);
QJsonObject followed(QJsonObject recipe, const QRect& now, const QSize& doc);

// Transparent around the figure. Quick = while something is dragged.
QImage render(const Scene& s, const QSize& size, bool quick);

} // namespace PoseFigure
