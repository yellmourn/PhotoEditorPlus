#pragma once

#include "Portrait.h"
#include "ai/AiMake.h"
#include "dialogs/PreviewDialog.h"

class QComboBox;
class QLabel;

// The windows of the photo helpers. Each works on the visible picture and says what it made; MainWindowMaker.cpp puts it
// on a layer.

// Filter > Portrait Touch-Up.
class PortraitDialog : public PreviewDialog
{
    Q_OBJECT
public:
    // `exact`: the marks of a face are its measured outlines.
    PortraitDialog(const QImage& picture, const std::vector<Portrait::Marks>& faces, QWidget* parent = nullptr);
    QImage result(QRect* rect) const; // full size; what changed, and where

private:
    struct Face {
        Portrait::Marks marks;
        QJsonObject set;
        bool byHand = false;
    };
    void addByHand();
    void faceList();
    static QImage make(const QImage& picture, const std::vector<Face>& faces, const std::vector<QPointF>& keep, double scale);
    void showFace(int i);

    QImage m_picture, m_small;
    double m_scale = 1;
    std::vector<Face> m_faces;
    std::vector<QPointF> m_keep;
    QComboBox* m_who;
    QLabel* m_note;
    int m_grabFace = -1, m_grabPoint = -1;
    bool m_switching = false;
};

// Filter > Render > Fog with Depth.
class FogDialog : public PreviewDialog
{
    Q_OBJECT
public:
    using DepthFor = std::function<QImage(const QString& source, QWidget* parent, QString* why)>;
    FogDialog(const QImage& picture, const DepthFor& depth, bool ai, QWidget* parent = nullptr);
    QImage result() const; // the fog alone, the picture's size

private:
    bool useDepth(const QString& source);
    QImage m_picture, m_small, m_depth;
    double m_scale = 1;
    DepthFor m_depthFor;
    QString m_source;
};

// Filter > Repair Old Photo.
class RepairDialog : public PreviewDialog
{
    Q_OBJECT
public:
    RepairDialog(const QImage& picture, QWidget* parent = nullptr);
    QImage damage() const { return m_mask; } // what's marked (full size)
    int unfade() const { return int(num("unfade")); }

private:
    void find();
    void paint(QPointF at);
    QImage m_picture, m_found, m_painted, m_erased, m_mask;
    QPointF m_last;
    bool m_stale = true;
};

// Image > Adjustments > Film Negative.
class NegativeDialog : public PreviewDialog
{
    Q_OBJECT
public:
    NegativeDialog(const QImage& picture, const QJsonObject& params, QWidget* parent = nullptr);
    QJsonObject params() const;

private:
    void measure();
    QImage m_small;
    double m_scale = 1;
    QJsonObject m_measured;
    bool m_picking = false;
};
