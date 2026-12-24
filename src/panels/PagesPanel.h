#pragma once

#include <QPointer>
#include <QWidget>

#include <vector>

class Document;
class QCheckBox;
class QLabel;
class QMenu;
class QToolButton;

// Window > Pages: the pages of the document as small pictures, two by two when they face each other, and below them the
// master pages. A click works on a page, dragging puts pages in another order. Everything else goes through command(),
// which the main window carries out (MainWindowPages.cpp): the menu and the panel do the same things.
class PagesPanel : public QWidget
{
    Q_OBJECT
public:
    explicit PagesPanel(QWidget* parent = nullptr);
    void setDocument(Document* doc);
    // The highlighted pages in reading order; the page being worked on when nothing else is.
    std::vector<quint64> selected() const;
    bool sizesReady() const;          // every picture that can be seen is drawn (for checks)

public slots:
    void fillPanelMenu(QMenu* menu);

signals:
    void command(const QString& what); // see MainWindow::pageCommand
    void openPage(quint64 id);
    void movePages(const std::vector<quint64>& ids, int before);

private:
    class Grid;
    void refresh();
    QPointer<Document> m_doc;
    Grid* m_grid;
    QCheckBox* m_facing;
    QLabel* m_where;
    QLabel* m_hint;
    QToolButton* m_add;
    QToolButton* m_copy;
    QToolButton* m_master;
    QToolButton* m_remove;
    QList<QMetaObject::Connection> m_conns;
};
