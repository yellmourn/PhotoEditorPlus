#pragma once

#include <QWidget>

#include <QColor>

// Grid of saved colours. Click: foreground colour. Ctrl/Alt+click: background.
// "+" adds the foreground colour; right-click to rename or delete; menu loads/saves .aco files.
class SwatchesPanel : public QWidget
{
    Q_OBJECT
public:
    explicit SwatchesPanel(QWidget* parent = nullptr);
    void setForeground(const QColor& c);

signals:
    void foregroundPicked(const QColor& c);
    void backgroundPicked(const QColor& c);

private:
    class SwatchGrid* m_grid;
    QColor m_fg = Qt::black;
};
