#pragma once

#include "PoseFigure.h"
#include "dialogs/PreviewDialog.h"

#include <QWidget>

class PoseDialog;

// The figure in front of the picture, with a dot at every joint.
class PoseView : public QWidget
{
    Q_OBJECT
public:
    PoseView(PoseDialog* dialog, const QImage& behind);
    void show(const QImage& figure);
    QRect frame() const;                // where the picture is in this widget
    QSize sizeHint() const override { return {760, 720}; }
    int selected() const { return m_selected; }
    QPointF dot(int joint) const;       // widget coordinates

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void resizeEvent(QResizeEvent*) override;
    void leaveEvent(QEvent*) override;

private:
    int jointAt(const QPointF& p) const;
    PoseDialog* m_dialog;
    QImage m_behind, m_figure;
    int m_hover = -1, m_drag = -1, m_selected = -1;
    enum { None, Joint, Orbit, Pan } m_mode = None;
    QPointF m_last, m_grab;
};

// Layer > New > Pose Figure: a 3D figure or hand to draw from.
class PoseDialog : public PreviewDialog
{
    Q_OBJECT
public:
    // `old` = the settings of a figure that is changed (empty = a new one).
    PoseDialog(const QImage& picture, const QSize& pixels, const QJsonObject& old, QWidget* parent = nullptr);

    PoseFigure::Scene scene() const;
    QJsonObject recipe() const;
    QImage result() const;              // as big as the document, transparent around the figure
    PoseView* view() const { return m_view; }
    PoseFigure::Pose& pose() { return m_pose; }

    void dragJoint(int joint, const QPointF& to, const QSize& frame, bool whole);
    void orbit(double dx, double dy);
    void pan(double dx, double dy);
    void zoom(double steps);
    void joint(int which);              // chosen: the twist slider is for it
    void begun();                       // a drag starts: a step to go back to
    void settled();                     // ... is over: draw it carefully
    void usePose(int index);
    void fitView(); // the whole figure in the picture
    void undo();

private:
    void setHands();
    PoseView* m_view = nullptr;
    QLabel* m_jointLabel = nullptr;
    QSize m_pixels;
    PoseFigure::Pose m_pose;
    std::vector<PoseFigure::Pose> m_steps;
    double m_yaw = 20, m_pitch = 5, m_zoom = 1, m_panX = 0, m_panY = 0;
    double m_shiftX = 0, m_shiftY = 0, m_magnify = 1; // the layer was moved or resized after it was placed
    int m_twist = 0;
    bool m_quick = false, m_ready = false;
};
