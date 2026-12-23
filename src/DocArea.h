#pragma once

#include <QPointer>
#include <QWidget>
#include <vector>

class QTabWidget;
class QSplitter;
class QTimer;
class DocWindow;

// The document area: open documents as tabs (one pane), tiled side by side in several panes
// (Window > Arrange: 2-up, 3-up, 4-up, 6-up, Tile All…), or floating in their own windows.
// Documents are numbered 0..count()-1 in the order they were opened, wherever they are shown;
// the API mirrors QTabWidget so callers can treat it like one.
class DocArea : public QWidget
{
    Q_OBJECT
public:
    enum Layout { Tabs, TwoUpVertical, TwoUpHorizontal, ThreeUpVertical, ThreeUpHorizontal, ThreeUpStacked,
                  FourUp, SixUp, TileVertically, TileHorizontally, TileGrid };

    explicit DocArea(QWidget* parent = nullptr);

    int count() const { return int(m_items.size()); }
    QWidget* widget(int index) const;
    int indexOf(QWidget* w) const;
    int currentIndex() const { return m_current; }
    QWidget* currentWidget() const { return widget(m_current); }
    void setCurrentIndex(int index);
    void setCurrentWidget(QWidget* w) { setCurrentIndex(indexOf(w)); }
    int addTab(QWidget* w, const QString& text);
    void removeTab(int index);
    void setTabText(int index, const QString& text);
    QString tabText(int index) const;
    void applyLook(); // tabs of the workspace style in use
    void setTabToolTip(int index, const QString& tip);

    // Arrange
    void arrange(Layout layout);
    Layout arrangement() const { return m_layout; }
    bool isFloating(QWidget* w) const;
    void floatView(QWidget* w, const QPoint& globalPos = QPoint());
    void floatAll();
    void dockView(QWidget* w, QTabWidget* pane = nullptr);
    void cascade();      // float every document, stepped down and right
    void tileWindows();  // float every document, side by side over the document area
    void bringAllToFront();
    void minimizeCurrent();
    std::vector<QWidget*> visibleViews() const; // the documents you can see (current tab of each pane + floating)
    // Keyboard shortcuts while a floating window is active: unmatched keys are tried against these widgets' actions.
    void setShortcutSource(QWidget* w) { m_shortcutSource = w; }

signals:
    void currentChanged(int index);
    void tabCloseRequested(int index);

protected:
    bool eventFilter(QObject* obj, QEvent* event) override;

private:
    friend class DocWindow;
    struct Item {
        QPointer<QWidget> view;
        QString text;
        QString tip;
        DocWindow* window = nullptr;
    };
    QTabWidget* newPane();
    QTabWidget* paneOf(QWidget* view) const;
    QTabWidget* activePane() const;
    void rebuildPanes(int paneCount);
    void setCurrentFromView(QWidget* view);
    void floatingMoved(DocWindow* win);
    void floatingReleased(DocWindow* win);
    void showDropHint(QTabWidget* pane);
    QTabWidget* paneUnderCursor(const QPoint& global) const;
    void cleanupEmptyPanes();
    bool forwardShortcut(QKeyEvent* event);

    std::vector<Item> m_items;
    std::vector<QTabWidget*> m_panes;
    QWidget* m_root = nullptr; // splitter tree or the single pane
    Layout m_layout = Tabs;
    int m_current = -1;
    bool m_rebuilding = false;
    QWidget* m_dropHint = nullptr;
    QPointer<QWidget> m_shortcutSource;
    // Tab dragged out of a tab bar
    QPoint m_pressPos;
    QPointer<QTabWidget> m_pressPane;
    QPointer<QWidget> m_pressView;
    QPointer<DocWindow> m_tearWindow; // window being dragged straight out of a tab bar
    QPoint m_tearOffset;
};

// A floating document window.
class DocWindow : public QWidget
{
    Q_OBJECT
public:
    DocWindow(DocArea* area, QWidget* view);
    QWidget* view() const { return m_view; }
    QWidget* takeView();

protected:
    void closeEvent(QCloseEvent* e) override;
    void changeEvent(QEvent* e) override;
    void moveEvent(QMoveEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;

private:
    DocArea* m_area;
    QPointer<QWidget> m_view;
    QTimer* m_watch;
    bool m_moving = false;
};
