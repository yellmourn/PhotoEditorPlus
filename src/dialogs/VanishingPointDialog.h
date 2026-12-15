#pragma once

#include <QDialog>
#include <QImage>

class QButtonGroup;
class QLabel;
class QSpinBox;
class VPCanvas;

// Filter > Vanishing Point: draw a perspective plane, then clone or paste in that perspective.
class VanishingPointDialog : public QDialog
{
    Q_OBJECT
public:
    // `image` is the layer's pixels (document sized is best).
    VanishingPointDialog(const QImage& image, QWidget* parent);
    QImage result() const;

private:
    friend class VPCanvas;
    QButtonGroup* m_tools;
    QSpinBox* m_grid;
    QSpinBox* m_brush;
    QSpinBox* m_hardness;
    QSpinBox* m_pasteSize;
    QLabel* m_hint;
    VPCanvas* m_canvas;
};
