#pragma once

#include <QWidget>

class QLabel;
class QLineEdit;
class QToolButton;
class QSlider;
class QFrame;
class ValueBar;

// A compact number box like the familiar editor's option fields:
//   "Opacity: [100%][v]"
// - drag left/right on the label to scrub the value,
// - type a value or a sum ("100+20", "*2"), Enter applies it,
// - Up/Down arrows or the mouse wheel step it (Shift: x10), Page Up/Down step by 10,
// - double-click the label to go back to the default value,
// - the small arrow pops out a slider.
// The Krita, GIMP and Paint.NET workspace styles show it as a filled bar instead (ValueBar): drag in the bar,
// double-click to type.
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
    void setScrubStep(int step) { m_scrubStep = step; } // change per pixel dragged (0 = from the range)
    void setDefaultValue(int v) { m_default = v; m_hasDefault = true; } // double-click the label to reset
    void setBarWidth(int w);    // room for the bar of those styles (0 = by itself, -1 = all there is)
    void setBarLabel(const QString& label); // another caption in those styles
    int defaultValue() const { return m_hasDefault ? m_default : m_min; }
    void resetToDefault();

signals:
    void valueChanged(int value);      // every change while dragging/typing
    void editingFinished();            // the user let go / pressed Enter

protected:
    void changeEvent(QEvent* e) override;
    bool eventFilter(QObject* obj, QEvent* e) override;

private:
    friend class ValueBar;
    void applyLook();
    void layoutBar();
    void commitText();
    void applyValue(int v, bool finished);
    void showPopup();
    void updateText();

    ValueBar* m_bar = nullptr;
    QFrame* m_box = nullptr;
    QString m_barLabel;
    int m_barWidth = 0;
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
    int m_scrubStep = 0;
    int m_default = 0;
    bool m_hasDefault = false;
};
