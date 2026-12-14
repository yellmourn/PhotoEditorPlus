#pragma once

#include <QDialog>
#include <QPoint>
#include <QSize>

class QCheckBox;
class QComboBox;
class QSpinBox;
class QLabel;

class ImageSizeDialog : public QDialog
{
    Q_OBJECT
public:
    ImageSizeDialog(const QSize& current, QWidget* parent);
    QSize newSize() const;
    bool smooth() const;

private:
    QSize m_current;
    QSpinBox* m_w;
    QSpinBox* m_h;
    QCheckBox* m_constrain;
    QComboBox* m_resample;
    QLabel* m_info;
    bool m_updating = false;
};

class CanvasSizeDialog : public QDialog
{
    Q_OBJECT
public:
    CanvasSizeDialog(const QSize& current, QWidget* parent);
    QSize newSize() const;
    QPoint anchor() const { return m_anchor; }

private:
    QSpinBox* m_w;
    QSpinBox* m_h;
    QPoint m_anchor{0, 0};
};
