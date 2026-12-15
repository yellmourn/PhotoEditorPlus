#pragma once

#include "Liquify.h"

#include <QDialog>
#include <QImage>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QSpinBox;
class LiquifyCanvas;

// Filter > Liquify: push, pull, twirl, pucker and bloat pixels with a brush.
class LiquifyDialog : public QDialog
{
    Q_OBJECT
public:
    // `source`: the layer pixels, placed at `offset` in the document. `start`: an earlier field to keep editing.
    LiquifyDialog(const QImage& source, const QPoint& offset, const QJsonObject& start, QWidget* parent);
    QJsonObject params() const;

protected:
    void keyPressEvent(QKeyEvent* e) override;

private:
    friend class LiquifyCanvas;
    void setTool(Liquify::Tool t);
    QSpinBox* m_size;
    QSpinBox* m_density;
    QSpinBox* m_pressure;
    QSpinBox* m_rate;
    QCheckBox* m_stylus;
    QCheckBox* m_showMask;
    QCheckBox* m_showMesh;
    QComboBox* m_zoom;
    QButtonGroup* m_tools;
    LiquifyCanvas* m_canvas;
};
