#pragma once

#include <QWidget>

#include <array>

// One Blend If bar (Layer Style > Blending Options): a gradient with black and white handles.
// Dragging a handle moves both of its halves; Alt-drag pulls the halves apart for a soft fade.
class BlendIfSlider : public QWidget
{
    Q_OBJECT
public:
    explicit BlendIfSlider(QWidget* parent = nullptr);
    void setRange(const std::array<unsigned char, 4>& r);
    std::array<unsigned char, 4> range() const { return m_r; }
    void setChannel(int channel); // 0 grey, 1 red, 2 green, 3 blue (colours the bar)
    QSize sizeHint() const override { return {260, 34}; }

signals:
    void rangeChanged();

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;

private:
    double xOf(int v) const;
    int valueAt(double x) const;
    std::array<unsigned char, 4> m_r{{0, 0, 255, 255}};
    int m_channel = 0;
    int m_drag = -1;   // index into m_r
    bool m_split = false;
};
