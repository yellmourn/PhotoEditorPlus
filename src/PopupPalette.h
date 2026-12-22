#pragma once

#include <QColor>
#include <QImage>
#include <QWidget>

#include <vector>

// The Krita-style pop-up palette (right-click on the canvas in the Krita workspace style): a ring
// of brush presets around a hue ring and a saturation / brightness square for the foreground colour.
class PopupPalette : public QWidget
{
    Q_OBJECT
public:
    explicit PopupPalette(const QColor& color, QWidget* parent = nullptr);
    void popup(const QPoint& globalCentre);

signals:
    void colorChanged(const QColor& c);
    void presetChosen(int index); // index in BrushLibrary::presets()

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;

private:
    enum Part { None, Hue, Square, Preset };
    Part partAt(const QPointF& p, int* preset) const;
    void pick(const QPointF& p);
    QRectF squareRect() const;
    QPointF presetCentre(int i) const;

    QColor m_color;
    double m_hue = 0, m_sat = 0, m_val = 1;
    Part m_drag = None;
    int m_hover = -1;
    std::vector<QImage> m_thumbs;
    std::vector<QString> m_names;
};
