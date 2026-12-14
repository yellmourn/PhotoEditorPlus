#pragma once

#include <QColor>
#include <QDialog>
#include <QImage>

class Document;
class QComboBox;
class QLabel;
class QCheckBox;
class QSlider;
class QSpinBox;

// A labelled slider with a number box, used by the selection dialogs.
class SliderRow : public QWidget
{
    Q_OBJECT
public:
    SliderRow(const QString& label, int min, int max, int value, const QString& suffix, QWidget* parent = nullptr);
    int value() const;
    void setValue(int v);
signals:
    void valueChanged(int v);
private:
    QSlider* m_slider;
    QSpinBox* m_spin;
};

// Select > Color Range: pick a colour (or a preset range) and how far around it to select.
class ColorRangeDialog : public QDialog
{
    Q_OBJECT
public:
    ColorRangeDialog(Document* doc, const QColor& start, QWidget* parent = nullptr);
    QImage mask() const; // full size, for the document
protected:
    bool eventFilter(QObject* obj, QEvent* e) override;
private:
    QImage compute(const QImage& src) const;
    void updatePreview();

    Document* m_doc;
    QImage m_small;          // downscaled image for the preview
    QColor m_color;
    QComboBox* m_select;
    SliderRow* m_fuzz;
    QCheckBox* m_invert;
    QLabel* m_preview;
    QLabel* m_swatch;
    bool m_showImage = false;
};

// Select and Mask: refine the selection edge and choose where the result goes.
class SelectAndMaskDialog : public QDialog
{
    Q_OBJECT
public:
    enum Output { ToSelection, ToLayerMask, ToNewLayer, ToNewLayerWithMask };
    SelectAndMaskDialog(Document* doc, QWidget* parent = nullptr);
    QImage mask() const; // refined, full size
    Output output() const;
private:
    void updatePreview();

    Document* m_doc;
    QImage m_smallImage, m_smallMask;
    double m_scale = 1.0;
    QComboBox* m_view;
    QComboBox* m_output;
    SliderRow* m_smooth;
    SliderRow* m_feather;
    SliderRow* m_contrast;
    SliderRow* m_shift;
    QLabel* m_preview;
};
