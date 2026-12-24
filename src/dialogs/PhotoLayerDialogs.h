#pragma once

#include "LiveFilter.h"

#include <QDialog>
#include <QImage>

#include <functional>
#include <memory>

class Document;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QSlider;
class QTimer;

// Layer > Live Mask > Edit Live Mask: brightness, color and detail ranges, with the canvas following along.
class LiveMaskDialog : public QDialog
{
    Q_OBJECT
public:
    LiveMaskDialog(Document* doc, quint64 layerId, const LiveMask& start, QWidget* parent);
    const LiveMask& result() const { return m_mask; }

private:
    void push();        // the settings onto the layer, picture redrawn
    void showMask();
    QSlider* slider(class QGridLayout* g, int row, const QString& label, double min, double max, double value, const QString& suffix,
                    const std::function<void(double)>& set, const QString& tip = {});
    Document* m_doc;
    quint64 m_layer;
    LiveMask m_mask;
    QLabel* m_preview;
    QTimer* m_timer;
};

// Filter > Other > Frequency Separation: how the layer is split.
class FrequencyDialog : public QDialog
{
    Q_OBJECT
public:
    FrequencyDialog(const QImage& picture, QWidget* parent);
    double radius() const;
    int method() const; // 0 Gaussian, 1 Median, 2 Surface Blur

private:
    void refresh();
    QImage m_crop;
    QLabel* m_preview;
    QDoubleSpinBox* m_radius;
    QComboBox* m_method;
    QComboBox* m_show;
    QTimer* m_timer;
};
