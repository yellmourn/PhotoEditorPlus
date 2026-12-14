#pragma once

#include <QColor>
#include <QWidget>

class QSlider;
class QSpinBox;
class QLineEdit;
class QLabel;

// RGB sliders and hex field that edit the foreground colour.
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

    QSlider* m_sliders[3] = {};
    QSpinBox* m_spins[3] = {};
    QLineEdit* m_hex = nullptr;
    QLabel* m_preview = nullptr;
    QColor m_color = Qt::black;
    bool m_updating = false;
};
