#pragma once

#include "TextEngine.h"

#include <QDialog>

class QComboBox;
class QRadioButton;
class SliderRow;

// Type > Warp Text: bend type into an arc, flag, wave... The text stays editable.
class WarpTextDialog : public QDialog
{
    Q_OBJECT
public:
    WarpTextDialog(const TextWarp& warp, QWidget* parent = nullptr);
    TextWarp warp() const;

signals:
    void previewChanged(const TextWarp& warp);

private:
    void sync();
    QComboBox* m_style;
    QRadioButton* m_horizontal;
    QRadioButton* m_vertical;
    SliderRow* m_bend;
    SliderRow* m_h;
    SliderRow* m_v;
};
