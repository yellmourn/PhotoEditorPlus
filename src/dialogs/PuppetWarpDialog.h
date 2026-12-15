#pragma once

#include "Puppet.h"

#include <QDialog>
#include <QImage>

class QCheckBox;
class QComboBox;
class QSpinBox;
class PuppetCanvas;

// Edit > Puppet Warp: pin points on the layer and drag them to bend it naturally.
class PuppetWarpDialog : public QDialog
{
    Q_OBJECT
public:
    PuppetWarpDialog(const QImage& source, const QPoint& offset, const QJsonObject& start, QWidget* parent);
    QJsonObject params() const;

private:
    friend class PuppetCanvas;
    QComboBox* m_mode;
    QComboBox* m_density;
    QSpinBox* m_expansion;
    QCheckBox* m_showMesh;
    PuppetCanvas* m_canvas;
};
