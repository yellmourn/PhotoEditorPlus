#pragma once

#include <QDateTime>
#include <QImage>
#include <QList>
#include <QRectF>
#include <QString>
#include <QStringList>

#include <vector>

// Sorting a photo shoot: how sharp and well exposed each photo is, whether everybody has their eyes open, which photos
// show the same thing, and which one of those is the best.
namespace PhotoSort {

struct Shot {
    QString path;
    bool readable = false;
    QSize size;
    QDateTime taken;
    double sharp = 0;           // 0..100, of what is in focus (or of the faces)
    double dark = 0, burnt = 0; // share of the picture without any detail, 0..1
    int faces = 0;              // that count (the large ones)
    int shut = 0;               // of them, with their eyes closed
    std::vector<float> look;    // a tiny version of the picture, for finding similar ones
    int group = -1;             // photos of the same thing have the same number
    double score = 0;           // 0..100
    bool best = false;          // the best one of its group
    int verdict = 0;            // 1 keep, -1 leave out, 0 undecided
    QStringList why;            // "Blurry", "Eyes closed"
};

struct Face {
    QRectF box;
    double open[2] = {0.3, 0.3};
    bool measured = false;      // the eyes were
};

// `img`: the photo at about 1600 pixels.
Shot look(const QString& path, const QImage& img, const QDateTime& taken);
// Adds what the faces tell (`img` as above).
void addFaces(Shot& s, const QImage& img, const std::vector<Face>& faces);
// 0..100 for a part of the picture (null = where it is sharpest).
double sharpness(const QImage& img, const QRect& part = QRect());

struct Rules {
    int blurry = 35;            // below this a photo counts as blurry
    bool eyes = true, exposure = true, similar = true;
    int alike = 50;             // 0..100: how different two photos may be and still show the same thing
    int keep = 1;               // how many of each group to keep
};
// Fills in group, score, best, verdict and why. The list ends up in the order the photos were taken.
void judge(std::vector<Shot>& shots, const Rules& rules);

} // namespace PhotoSort
