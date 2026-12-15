#pragma once

#include <QDialog>
#include <QImage>
#include <QPointF>

#include <array>
#include <vector>

class PWCanvas;
class QLabel;
class QRadioButton;

// Edit > Perspective Warp: draw one or two planes over the picture (Layout), then drag their corners (Warp)
// to change the perspective. Planes that share an edge stay joined.
class PerspectiveWarpDialog : public QDialog
{
    Q_OBJECT
public:
    explicit PerspectiveWarpDialog(const QImage& image, QWidget* parent);
    QImage result() const;

    // Shared with the canvas.
    struct State {
        std::vector<QPointF> layout, warp;       // image coordinates
        std::vector<std::array<int, 4>> planes;  // corner indexes TL, TR, BR, BL
        bool warping = false;
    };
    static QImage render(const QImage& src, const State& s, double scale = 1.0);

private:
    friend class PWCanvas;
    QImage m_image;
    State m_state;
    PWCanvas* m_canvas;
    QRadioButton* m_layout;
    QRadioButton* m_warp;
    QLabel* m_hint;
    void straighten(bool vertical);
};
