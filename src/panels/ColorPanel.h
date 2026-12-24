#pragma once

#include <QColor>
#include <QWidget>
#include <functional>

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
    // The other workspace styles show the two colors here too, and how strongly the brush covers.
    void setSwatches(class ColorSwatches* main);
    std::function<int()> opacity;          // 1-100
    std::function<void(int)> setOpacity;
    void refreshOpacity();

signals:
    void colorEdited(const QColor& c);
    void eyedropperRequested();

private:
    void fromControls();
    void applyLook();
    friend class ColorLook;
    class ColorLook* m_look = nullptr;     // what those styles show instead
    QWidget* m_standard = nullptr;
    ColorSwatches* m_main = nullptr;
    bool m_more = false;                   // Paint.NET style: the number fields
    void refreshGradients();

    ColorField* m_field = nullptr;
    QSlider* m_sliders[3] = {};
    QSpinBox* m_spins[3] = {};
    QLineEdit* m_hex = nullptr;
    QLabel* m_preview = nullptr;
    QColor m_color = Qt::black;
    bool m_updating = false;
};
