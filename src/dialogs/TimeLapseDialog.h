#pragma once

#include "TimeLapse.h"

#include <QDialog>

class QComboBox;
class QLabel;
class QSlider;
class QTimer;
class QToolButton;
class ScrubField;

// File > Time-Lapse > Save as Video: looks through the recording and says how the film should be.
class TimeLapseDialog : public QDialog
{
    Q_OBJECT
public:
    explicit TimeLapseDialog(const QStringList& files, QWidget* parent = nullptr);
    TimeLapse::Options options() const;
    QString suffix() const;

private:
    void show(int index);
    void describe();
    QStringList m_files;
    QLabel *m_picture, *m_text;
    QSlider* m_slider;
    QToolButton* m_play;
    QTimer* m_timer;
    ScrubField *m_seconds, *m_hold;
    QComboBox *m_format, *m_size;
};
