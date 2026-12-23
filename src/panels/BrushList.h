#pragma once

#include <QHash>
#include <QPixmap>
#include <QWidget>

class QLineEdit;
class QMenu;
class QTreeWidget;
class QTreeWidgetItem;

// Every brush preset in its folder, each with its tip, a sample stroke and its name, and a search box on top.
// Used by the Brushes panel and by the brush popup of the options bar.
class BrushList : public QWidget
{
    Q_OBJECT
public:
    explicit BrushList(QWidget* parent = nullptr);
    int current() const;               // index in BrushLibrary::presets(), -1 = none
    QString currentGroup() const;      // folder of the current row
    void fillViewMenu(QMenu* menu);    // what the rows show, open/close all folders
    void showGroup(const QString& group);

signals:
    void chosen(int index);            // clicked
    void menuRequested(const QPoint& global);

protected:
    void showEvent(QShowEvent* e) override;

private:
    friend class BrushRowDelegate;
    void rebuild();
    void filter(const QString& text);
    void setGroupOpen(const QString& group, bool open);
    QPixmap stroke(int index, const QSize& size, qreal dpr) const;

    QLineEdit* m_search;
    QTreeWidget* m_tree;
    mutable QHash<int, QPixmap> m_tips, m_strokes;
    mutable QSize m_strokeSize;
    bool m_stale = true;
};
