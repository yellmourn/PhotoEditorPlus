#pragma once

#include <QWidget>

#include <QColor>
#include <QList>

// Grid of saved colours. Click: foreground colour. Ctrl/Alt+click: background.
// "+" adds the foreground colour; right-click to rename or delete; menu loads/saves .aco files.
class SwatchesPanel : public QWidget
{
    Q_OBJECT
public:
    explicit SwatchesPanel(QWidget* parent = nullptr);
    void setForeground(const QColor& c);
    // Adds a colour to the "recent colours" row straight away (foreground changes are added after a short pause).
    void noteColorUsed(const QColor& c);
    QList<QColor> recentColors() const;

signals:
    void foregroundPicked(const QColor& c);
    void backgroundPicked(const QColor& c);

private:
    class SwatchGrid* m_grid;
    class RecentRow* m_recent;
    class QTimer* m_recentTimer;
    QColor m_fg = Qt::black;
};
