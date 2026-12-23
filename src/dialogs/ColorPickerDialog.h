#pragma once

#include <QColor>
#include <QDialog>

class QCheckBox;
class QLabel;
class QLineEdit;
class QRadioButton;
class QSpinBox;

// The Color Picker: a large colour field with a hue strip, the new and current
// colour, and HSB / RGB / Lab / CMYK / hex values.
class ColorPickerDialog : public QDialog
{
    Q_OBJECT
public:
    ColorPickerDialog(const QColor& initial, const QString& title, QWidget* parent = nullptr);
    QColor color() const { return m_color.toRgb(); }

    // Shows the picker; returns an invalid colour if cancelled.
    // `addToSwatches` is set when the user pressed "Add to Swatches".
    static QColor getColor(const QColor& initial, QWidget* parent, const QString& title, bool* addToSwatches = nullptr);

protected:
    bool eventFilter(QObject* obj, QEvent* e) override;

private:
    friend class PickerField;
    friend class PickerStrip;
    void setColor(const QColor& c, QObject* source = nullptr);
    void updateFields(QObject* source);
    // The channel the field/strip are built around: 0 H, 1 S, 2 B, 3 R, 4 G, 5 B.
    int channel() const { return m_channel; }

    QColor m_color; // always has a hue, also for black, white and greys
    QColor m_original;
    int m_channel = 0;
    bool m_updating = false;
    bool m_addToSwatches = false;
    class PickerField* m_field = nullptr;
    class PickerStrip* m_strip = nullptr;
    QLabel* m_newSwatch = nullptr;
    QLabel* m_oldSwatch = nullptr;
    QSpinBox* m_h = nullptr;
    QSpinBox* m_s = nullptr;
    QSpinBox* m_b = nullptr;
    QSpinBox* m_r = nullptr;
    QSpinBox* m_g = nullptr;
    QSpinBox* m_bl = nullptr;
    QSpinBox* m_L = nullptr;
    QSpinBox* m_a = nullptr;
    QSpinBox* m_bb = nullptr;
    QSpinBox* m_c = nullptr;
    QSpinBox* m_m = nullptr;
    QSpinBox* m_y = nullptr;
    QSpinBox* m_k = nullptr;
    QLineEdit* m_hex = nullptr;
    QCheckBox* m_webOnly = nullptr;
    QRadioButton* m_radios[6] = {};
};
