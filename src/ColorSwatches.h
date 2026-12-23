#pragma once

#include <QColor>
#include <QWidget>

// Foreground / background colour squares at the bottom of the tool bar.
class ColorSwatches : public QWidget
{
    Q_OBJECT
public:
    explicit ColorSwatches(QWidget* parent = nullptr);
    // Shows and changes the colors of another one (the tool box holds the real one).
    ColorSwatches(ColorSwatches* follow, QWidget* parent);
    // Standard tool bar, GIMP, Krita's tool bar, Paint.NET's Colors window, Affinity's tool bar and Color panel.
    enum Kind { ToolBar, Large, Compact, Window, Circles, CirclesWide };
    void setLook(Kind kind);

    QColor foreground() const { return m_main ? m_main->foreground() : m_fg; }
    QColor background() const { return m_main ? m_main->background() : m_bg; }
    void setForeground(const QColor& c);
    void setBackground(const QColor& c);
    void swap();
    void reset();

    QSize sizeHint() const override;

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

    Kind m_kind = ToolBar;
    ColorSwatches* m_main = nullptr;
    QColor m_fg = Qt::black;
    QColor m_bg = Qt::white;
};
