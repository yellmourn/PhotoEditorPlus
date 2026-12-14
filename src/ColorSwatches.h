#pragma once

#include <QColor>
#include <QWidget>

// Foreground / background colour squares at the bottom of the tool bar.
class ColorSwatches : public QWidget
{
    Q_OBJECT
public:
    explicit ColorSwatches(QWidget* parent = nullptr);

    QColor foreground() const { return m_fg; }
    QColor background() const { return m_bg; }
    void setForeground(const QColor& c);
    void setBackground(const QColor& c);
    void swap();
    void reset();

    QSize sizeHint() const override { return QSize(44, 46); }

signals:
    void foregroundChanged(const QColor& c);
    void backgroundChanged(const QColor& c);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    QRect fgRect() const;
    QRect bgRect() const;
    QRect swapRect() const;
    QRect resetRect() const;

    QColor m_fg = Qt::black;
    QColor m_bg = Qt::white;
};
