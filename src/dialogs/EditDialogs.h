#pragma once

#include <QColor>
#include <QDialog>
#include <QJsonObject>

class QCheckBox;
class QComboBox;
class QSpinBox;
class QToolButton;
class QButtonGroup;

// Edit > Fill: what to fill the selection (or layer) with.
class FillDialog : public QDialog
{
    Q_OBJECT
public:
    enum Contents { Foreground, Background, Color, Pattern, History, Black, Gray, White, ContentAware };
    FillDialog(const QColor& fg, const QColor& bg, QWidget* parent = nullptr);
    Contents contents() const;
    QColor color() const;   // for the colour choices
    int pattern() const;
    int opacity() const;
    int mode() const;       // BlendMode
    bool preserveTransparency() const;
    bool colorAdaptation() const;
    // For actions: the chosen settings, and setting them without showing the window.
    QJsonObject values() const;
    void setValues(const QJsonObject& o);

private:
    QComboBox* m_contents;
    QComboBox* m_pattern;
    QSpinBox* m_opacity;
    QComboBox* m_mode;
    QCheckBox* m_preserve;
    QCheckBox* m_adapt;
    QColor m_fg, m_bg, m_custom = Qt::red;
};

// Edit > Stroke: draws a line along the edge of the selection.
class StrokeDialog : public QDialog
{
    Q_OBJECT
public:
    enum Location { Inside, Center, Outside };
    StrokeDialog(const QColor& color, QWidget* parent = nullptr);
    int width() const;
    QColor color() const { return m_color; }
    Location location() const;
    int opacity() const;
    int mode() const; // BlendMode
    bool preserveTransparency() const;

private:
    QSpinBox* m_width;
    QToolButton* m_swatch;
    QButtonGroup* m_location;
    QSpinBox* m_opacity;
    QComboBox* m_mode;
    QCheckBox* m_preserve;
    QColor m_color;
};
