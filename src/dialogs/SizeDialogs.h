#pragma once

#include <QColor>
#include <QDialog>
#include <QImage>
#include <QPoint>
#include <QSize>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QSpinBox;
class QDoubleSpinBox;
class QSlider;
class QTimer;
class QLabel;

// Image > Image Size: pixels or print units, resolution, and how new pixels are worked out (with a live sample).
class ImageSizeDialog : public QDialog
{
    Q_OBJECT
public:
    ImageSizeDialog(const QSize& current, double dpi, const QImage& picture, QWidget* parent);
    QSize newSize() const;
    double dpi() const { return m_dpi; }
    bool resample() const;       // off: the pixels stay, only the print size changes
    int method() const;          // Resample::Method
    int noiseReduction() const;
    bool scaleStyles() const;

private:
    enum Unit { Percent, Pixels, Inches, Centimeters, Millimeters, Points };
    double toUnit(double px, bool width) const;
    double fromUnit(double v, bool width) const;
    void showValues();                  // state -> fields
    void edited(int which, double value); // 0 width, 1 height, 2 resolution
    void updateSample();

    QSize m_current;
    double m_startDpi;
    double m_pw, m_ph;            // wanted size in pixels
    double m_dpi;
    QImage m_picture;
    QDoubleSpinBox* m_w;
    QDoubleSpinBox* m_h;
    QDoubleSpinBox* m_res;
    QComboBox* m_unit;
    QComboBox* m_resUnit;
    QComboBox* m_fit;
    QCheckBox* m_constrain;
    QCheckBox* m_resampleOn;
    QCheckBox* m_styles;
    QComboBox* m_method;
    QSlider* m_noise;
    QLabel* m_noiseLabel;
    QLabel* m_info;
    QLabel* m_sample;
    QTimer* m_timer;
    bool m_updating = false;
};

class CanvasSizeDialog : public QDialog
{
    Q_OBJECT
public:
    CanvasSizeDialog(const QSize& current, double dpi, const QColor& fg, const QColor& bg, QWidget* parent);
    QSize newSize() const;
    QPoint anchor() const { return m_anchor; }
    QColor extension() const; // for new areas of the Background layer

private:
    double perUnit(bool vertical) const; // pixels in one of the chosen unit
    void refresh();
    void typed(bool vertical);
    bool follow(bool vertical);
    void showSide(bool vertical);
    void drawAnchor();

    QSize m_current;
    double m_dpi;
    QColor m_fg, m_bg, m_custom = Qt::white;
    double m_pw, m_ph; // the new size in pixels
    QDoubleSpinBox* m_w;
    QDoubleSpinBox* m_h;
    QComboBox* m_unit;
    QCheckBox* m_constrain;
    QCheckBox* m_relative;
    QComboBox* m_color;
    QLabel* m_info;
    QButtonGroup* m_group;
    QPoint m_anchor{0, 0};
    bool m_updating = false;
};
