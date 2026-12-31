#pragma once

#include "PaperModel.h"
#include "model/ModelGeometry.h"
#include "model/ModelRender.h"

#include <QVector3D>

#include <array>
#include <cmath>
#include <mutex>

// What a paper model is made of, for PaperModel.cpp and its checks.
namespace PaperModel {

constexpr double kPi = 3.14159265358979;
constexpr double kFlat = 2.5 * kPi / 180; // faces that meet at less than this lie in one plane

struct Vec {
    double x = 0, y = 0, z = 0;
    Vec() = default;
    Vec(double a, double b, double c) : x(a), y(b), z(c) {}
    explicit Vec(const QVector3D& v) : x(v.x()), y(v.y()), z(v.z()) {}
    Vec operator+(const Vec& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec operator-(const Vec& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec operator*(double k) const { return {x * k, y * k, z * k}; }
    double dot(const Vec& o) const { return x * o.x + y * o.y + z * o.z; }
    Vec cross(const Vec& o) const { return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x}; }
    double length() const { return std::sqrt(dot(*this)); }
    Vec unit() const
    {
        const double l = length();
        return l > 1e-30 ? *this * (1 / l) : Vec();
    }
    QVector3D q() const { return QVector3D(float(x), float(y), float(z)); }
};

// A triangle of the paper model.
struct Face {
    int v[3] = {0, 0, 0};
    int orig = -1;         // the model's own triangle it is (a part of); -1 = after the shape was reduced
    float at[3][2] = {};   // where in that triangle its corners lie (how much of the second and third corner)
};

struct Mesh {
    std::vector<Vec> points; // as in the model file
    std::vector<Face> faces;
    int pieces = 0, tooSmall = 0, inside = 0;
    bool reduced = false;
};

// For each edge of each face the one it meets, as face * 3 + edge; -1 = open. With `turn`, faces that run the wrong way round
// are turned over first, so that all of a surface look to the same side.
std::vector<int> twinsOf(std::vector<Face>& faces, bool turn, std::vector<char>* turned = nullptr);

enum Crease { Away, Toward, Level }; // mountain fold, valley fold, none

struct Tab {
    int edge = -1;
    QPointF p[4]; // from the start of the edge outside round to its end
    int crease = Away;
};
struct Mark {
    QPointF at; // its middle
    double angle = 0, height = 2.5; // radians, mm
    QString text;
    bool part = false; // the number of the part, in a circle
    bool light = false; // on dark paint
    int over = -1; // the face it lies on
};
struct Piece {
    std::vector<int> faces;
    int number = 0, page = -1;
    int flats = 1;
    QRectF box;
    std::vector<Tab> tabs;
    std::vector<Mark> marks;
    std::vector<QPolygonF> cuts; // closed lines
};
struct Crossing { // a fold line
    QLineF line;
    int crease = Away;
    int piece = 0;
};

struct Source::Data {
    ModelPtr model;
    std::shared_ptr<const ModelGeometry> geometry;
    std::vector<MipImage> colors;
    std::vector<double> density; // for each triangle
    std::vector<char> turned;    // triangles that look to the other side in the file
    std::vector<char> empty;     // nothing is painted there (pixelated models)
    std::vector<Face> faces;     // of the model, tidied up
    std::vector<int> piece;      // for each of them: which piece of the model
    int pieces = 0;
    double longest = 1;          // of the box around it
    mutable std::mutex lock;
    mutable std::vector<char> hidden; // for each piece, once somebody asked
    mutable std::vector<std::pair<QByteArray, std::shared_ptr<const Mesh>>> kept;

    const std::vector<char>& hiddenPieces() const;
    std::shared_ptr<const Mesh> mesh(int most, double small, bool leaveHidden, const Progress& progress) const;
    QRgb colorAt(int triangle, float b, float c, double unitsPerPixel) const;
};

struct Plan::Data {
    SourcePtr source;
    double scale = 1; // mm for each unit of the model
    std::vector<Vec> points; // as in the model file
    std::vector<Face> faces;
    std::vector<Vec> normals;
    std::vector<int> twin;
    std::vector<double> bend; // for each edge: the angle between the two faces; more than 0 = the fold goes away from you
    std::vector<char> fold;   // for each edge: joined (1) or cut
    std::vector<std::array<QPointF, 3>> flat; // on the page, in mm
    std::vector<int> pieceOf;
    std::vector<Piece> pieces; // in the order of their numbers
    std::vector<Crossing> folds;
    std::vector<int> cutByHand;
    int sheets = 0;
    bool guide = false, showFolds = true, tabs = true;
    double margin = 10;
    QString title;
    std::shared_ptr<const Model3d> solid; // to draw it in 3D
    mutable std::once_flag once;
    mutable std::array<QImage, 4> views;

    QPointF from(int e) const { return flat[size_t(e / 3)][size_t(e % 3)]; }
    QPointF to(int e) const { return flat[size_t(e / 3)][size_t((e % 3 + 1) % 3)]; }
    int crease(int e) const { return std::abs(bend[size_t(e)]) < kFlat ? Level : bend[size_t(e)] > 0 ? Away : Toward; }

    struct Finder { // where on the model the last pixel was
        float last = -1;
    };
    QRgb paint(int face, double b, double c, double mmPerPixel, Finder& finder) const;
    void paintPage(QImage& img, int page, double dpi) const; // premultiplied
    void drawGuide(QPainter& p, const Plan& plan) const;
};

} // namespace PaperModel
