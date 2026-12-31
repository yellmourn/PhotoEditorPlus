#pragma once

#include "Portrait.h"

#include <QImage>
#include <QPolygonF>
#include <QRect>
#include <QString>
#include <QStringList>
#include <QTransform>

#include <vector>

// Best faces for group photos: the same people in several shots, and one photo with the best face of each. Everything here
// works without AI once it is known where the faces are, and in any thread.
namespace GroupShot {

struct Face {
    QRectF box;             // in the photo
    Portrait::Marks marks;
    bool measured = false;  // the outlines were found
    bool byHand = false;    // somebody marked it
    std::vector<float> look; // colors of hair, skin and clothes, to tell people apart
    // How good it is, see judge().
    double open = 0.3, smile = 0, front = 1, sharp = 50;
    double score = 50;      // 0..100
    QStringList why;        // "Eyes closed", "Blurry"

    double size() const { return std::max(box.width(), box.height()); }
};
// From the outlines (478 points) or the five points of a face.
Face faceOf(const QRectF& box, const std::array<QPointF, 5>& points, const std::vector<QPointF>& mesh);
// A face somebody marked by drawing around it.
Face faceByHand(const QRectF& box);

struct Shot {
    QString path;
    QSize size;             // of the photo
    QImage small;           // at most kSmall pixels
    double scale = 1;       // small / photo
    std::vector<Face> faces;
};
constexpr int kSmall = 1600;
Shot makeShot(const QString& path, const QImage& photo, std::vector<Face> faces);
void addLook(Shot& s, Face& f); // sharpness and colors of a face, from the small picture

// How the camera moved: from the pixels of `from` to those of `to`. Works from what stands still.
QTransform camera(const Shot& from, const Shot& to);

// The people: for each one which face of every shot is theirs (-1 = not found there), from left to right.
struct Person {
    std::vector<int> face;
};
std::vector<Person> people(const std::vector<Shot>& shots);
// Where a face marked by hand in shot `in` is in another one; a null box = nowhere.
Face follow(const Shot& in, const Face& face, const Shot& other, const QTransform& toOther);
// Fills in score and why for the faces of one person, compared with each other.
void judge(std::vector<Shot>& shots, const Person& who);

struct Options {
    double area = 1;        // how much around the face comes along, 0.6..1.6
    bool colors = true;     // match brightness and colors
};
// A face from another shot, ready to lie on the main photo.
struct Swap {
    QPoint at;              // in the main photo
    QImage image;           // ARGB32 premultiplied
    QImage mask;            // Grayscale8, same size
    double misfit = 0;      // how visible the seam may be: above kPoor look closely
    QString error;          // why there's no image
};
constexpr double kPoor = 20;
// `toMain`: the camera's movement from the other shot to the main photo. `others`: the faces next to it in the main photo,
// `othersThere`: in the other shot; they stay out.
Swap swap(const QImage& mainPhoto, const Face& inMain, const std::vector<Face>& others, const QImage& other, const Face& inOther,
          const std::vector<Face>& othersThere, const QTransform& toMain, const Options& o);
void put(QImage& photo, const Swap& s); // lays it on the picture

} // namespace GroupShot
