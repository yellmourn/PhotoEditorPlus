#pragma once

#include <QWidget>

class QLabel;
class QLineEdit;
class QToolButton;
class QSlider;
class QFrame;

// A compact number box like the familiar editor's option fields:
//   "Opacity: [100%][v]"
// - drag left/right on the label to scrub the value,
// - type a value (Enter to apply), Up/Down arrows step it (Shift: x10),
// - the small arrow pops out a slider.
class ScrubField : public QWidget
{
    Q_OBJECT
public:
    ScrubField(const QString& label, int min, int max, const QString& suffix, bool popupSlider,
               QWidget* parent = nullptr);

    int value() const { return m_value; }
    void setValue(int v); // does not emit valueChanged
    void setRange(int min, int max);
    void setFieldWidth(int w);
    void setSliderMax(int max); // slider range can be shorter than the typed range (e.g. brush size)

signals:
    void valueChanged(int value);      // every change while dragging/typing
    void editingFinished();            // the user let go / pressed Enter

protected:
    bool eventFilter(QObject* obj, QEvent* e) override;

private:
    void commitText();
    void applyValue(int v, bool finished);
    void showPopup();
    void updateText();

    QLabel* m_label = nullptr;
    QLineEdit* m_edit = nullptr;
    QToolButton* m_arrow = nullptr;
    QFrame* m_popup = nullptr;
    QSlider* m_slider = nullptr;
    QString m_suffix;
    int m_min, m_max, m_value;
    int m_sliderMax;
    bool m_scrubbing = false;
    int m_scrubStartX = 0;
    int m_scrubStartValue = 0;
};
