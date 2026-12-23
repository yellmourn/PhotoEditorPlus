#pragma once

#include "GradientDef.h"

#include <QDialog>

#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class QToolButton;
class QTimer;

// The gradient with its stops: opacity stops above, colour stops below, and diamonds for the midpoints next to
// the selected stop. Click beside the bar to add a stop, drag one far away from it to remove it.
class GradientBar : public QWidget
{
    Q_OBJECT
public:
    explicit GradientBar(QWidget* parent = nullptr);
    void setDef(const GradientDef& d, const QColor& fg, const QColor& bg);
    const GradientDef& def() const { return m_def; }

    enum Kind { None, Color, Alpha, ColorMid, AlphaMid };
    Kind kind() const { return m_kind; }
    int index() const { return m_index; }
    void select(Kind kind, int index);
    void removeSelected();
    GradientDef& edit() { return m_def; } // call touched() afterwards
    void touched();

signals:
    void changed();
    void selectionChanged();
    void colorRequested(); // double-click on a colour stop

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;

private:
    QRectF bar() const;
    double toX(double pos) const;
    double toPos(double x) const;
    bool hit(const QPointF& p, Kind* kind, int* index) const;

    GradientDef m_def;
    QColor m_fg = Qt::black, m_bg = Qt::white;
    Kind m_kind = Color;
    int m_index = 0;
    bool m_dragging = false, m_dropped = false;
    GradientDef m_before; // while a stop is pulled off the bar
};

// Two handles on a line, for the limits of a noise gradient's colours.
class RangeBar : public QWidget
{
    Q_OBJECT
public:
    explicit RangeBar(QWidget* parent = nullptr);
    void setRange(double lo, double hi);
    double low() const { return m_lo; }
    double high() const { return m_hi; }
    void setGradient(const QGradientStops& s);

signals:
    void changed();

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;

private:
    double m_lo = 0, m_hi = 1;
    int m_drag = 0;
    QGradientStops m_stops;
};

class GradientDialog : public QDialog
{
    Q_OBJECT
public:
    // Opens the Gradient Editor on `def`. `live` is called while it changes. False when cancelled.
    static bool edit(GradientDef& def, QWidget* parent, const QColor& fg, const QColor& bg,
                     const std::function<void(const GradientDef&)>& live = {});

    GradientDialog(const GradientDef& def, const QColor& fg, const QColor& bg, QWidget* parent);
    void setDef(const GradientDef& def);
    GradientDef def() const;

signals:
    void edited();

private:
    void fillPresets();
    void syncStops();   // the Stops fields follow the selected stop
    void syncNoise();
    void somethingChanged();
    void pickColor();

    QColor m_fg, m_bg;
    QListWidget* m_presets;
    QLineEdit* m_name;
    QComboBox* m_type;
    QStackedWidget* m_pages;
    GradientBar* m_bar;
    QSpinBox *m_smooth, *m_opacity, *m_opacityAt, *m_colorAt;
    QPushButton *m_opacityDelete, *m_colorDelete;
    QToolButton* m_color;
    QComboBox* m_source;
    QLabel* m_noiseView;
    QSpinBox* m_rough;
    QComboBox* m_model;
    RangeBar* m_ranges[3];
    QLabel* m_rangeNames[3];
    QCheckBox *m_restrict, *m_transparent;
    bool m_loading = false;
};
