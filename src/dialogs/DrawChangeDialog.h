#pragma once

#include "ai/AiDraw.h"

#include <QDialog>
#include <QImage>
#include <QList>

class AiModelBox;
class MaskCanvas;
class QButtonGroup;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class SliderRow;

// AI > Draw a Change: the picture to draw arrows, scribbles and rough shapes on.
class DrawChangeDialog : public QDialog
{
    Q_OBJECT
public:
    // canFinish: an image model is installed. Without one, moving, coloring and taking away work, drawing something new doesn't.
    DrawChangeDialog(const QImage& picture, bool canFinish, QWidget* parent = nullptr);

    QList<AiDraw::Mark> marks() const { return m_marks; }
    QString drawing() const;   // what the rough drawing shows
    bool finish() const;       // the image model has something to do
    bool finishGaps() const;   // let it go over what was moved and taken away
    int quality() const;       // working size in pixels
    int variations() const;
    void remember() const;     // the model, quality and number for the next time; never what was typed

    void chooseTool(AiDraw::Mark::Kind k);
    void addMark(const AiDraw::Mark& m);

protected:
    void keyPressEvent(QKeyEvent* e) override;

private:
    bool has(AiDraw::Mark::Kind k) const;
    void undo();
    void redo();
    void changed();
    void toolChanged();
    void setColor(const QColor& c);
    double lineWidth() const;

    MaskCanvas* m_canvas;
    QButtonGroup* m_tools;
    QLabel* m_how;
    QLabel* m_status;
    QFormLayout* m_form;
    QWidget* m_colors;
    QPushButton* m_color;
    SliderRow* m_size;
    QLineEdit* m_what;
    class QCheckBox* m_finish;
    AiModelBox* m_model;
    QComboBox* m_quality;
    QSpinBox* m_count;
    QPushButton *m_undo, *m_redo, *m_clear, *m_ok;
    QList<AiDraw::Mark> m_marks, m_undone;
    QColor m_ink{225, 40, 45};
    double m_unit = 1;         // picture pixels for each step of the size slider
    bool m_canFinish, m_drawing = false;
};
