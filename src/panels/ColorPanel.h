#pragma once

#include <QColor>
#include <QWidget>

class QSlider;
class QSpinBox;
class QLineEdit;
class QLabel;
class ColorField;

// A colour field (saturation/brightness square + hue strip), RGB sliders and hex field
// that edit the foreground colour.
class ColorPanel : public QWidget
{
    Q_OBJECT
public:
    explicit ColorPanel(QWidget* parent = nullptr);
    void setColor(const QColor& c);

signals:
    void colorEdited(const QColor& c);

private:
    void fromControls();
    void refreshGradients();

    ColorField* m_field = nullptr;
    QSlider* m_sliders[3] = {};
    QSpinBox* m_spins[3] = {};
    QLineEdit* m_hex = nullptr;
    QLabel* m_preview = nullptr;
    QColor m_color = Qt::black;
    bool m_updating = false;
};
