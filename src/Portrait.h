#pragma once

#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QPolygonF>
#include <QRect>

#include <array>
#include <vector>

// Portrait touch-ups: whiter teeth, brighter eyes, less shine, softer dark circles, no blemishes. Everything is measured
// on the face's own skin, so it works the same in every light.
namespace Portrait {

// Where things are in a face (picture coordinates; left and right as seen in the picture).
struct Marks {
    std::array<QPolygonF, 2> eye, brow;
    std::array<QPointF, 2> iris;
    double irisSize = 0;       // radius
    QPolygonF lips, mouth;     // outside of the lips, and what's between them
    QPolygonF oval;            // the face without hair
    std::array<double, 2> open{{0.3, 0.3}}; // how far each eye is open: height / width (about 0.3; shut below 0.13)
    bool exact = false;        // measured outlines (else worked out from five points)
    std::array<QPointF, 5> points; // eyes, nose, corners of the mouth

    double size() const;       // distance between the eyes
    QRect area() const;        // everything the touch-ups can reach
};
// From the 478 points of the face mesh (AiMake::Face::mesh), or from five points set by hand.
Marks fromMesh(const std::vector<QPointF>& mesh, const std::array<QPointF, 5>& points);
Marks fromPoints(const std::array<QPointF, 5>& points);
Marks scaled(const Marks& m, double k);

// A small round spot of the skin (a pimple, a scar).
struct Spot {
    QPointF at;
    double r = 0;
};
// `strength` 0..100: how faint a spot may be.
std::vector<Spot> findSpots(const QImage& picture, const Marks& m, int strength);

// Settings (0..100 each): teeth, whites, iris, circles, shine, blemishes, skin.
// `keep`: spots near these points stay (a beauty mark). Returns the picture as ARGB32 premultiplied.
QImage retouch(const QImage& picture, const Marks& m, const QJsonObject& settings, const std::vector<QPointF>& keep = {});

} // namespace Portrait
