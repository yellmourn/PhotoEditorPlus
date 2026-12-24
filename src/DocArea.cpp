#include "DocArea.h"
#include "looks/Look.h"
#include "UiStyle.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDateTime>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QScreen>
#include <QShortcut>
#include <QSplitter>
#include <QStyleOptionTab>
#include <QStylePainter>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QtMath>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
// Tabs as wide as the window have their names at the left in the Affinity style.
class DocTabs : public QTabBar
{
protected:
    void paintEvent(QPaintEvent* e) override
    {
        if (Look::style() != UiStyle::Affinity)
            return QTabBar::paintEvent(e);
        QStylePainter p(this);
        for (int i = 0; i < count(); ++i) {
            QStyleOptionTab o;
            initStyleOption(&o, i);
            const QString text = o.text;
            o.text.clear();
            p.drawControl(QStyle::CE_TabBarTabShape, o);
            const QRect r = tabRect(i).adjusted(9, 0, -26, 0);
            p.setPen(i == currentIndex() ? QColor(0xf0, 0xf0, 0xf0) : QColor(0xa8, 0xa8, 0xa8));
            p.drawText(r, Qt::AlignVCenter | Qt::AlignLeft, fontMetrics().elidedText(text, Qt::ElideMiddle, r.width()));
        }
    }
};
class DocPane : public QTabWidget
{
public:
    DocPane() { setTabBar(new DocTabs); }
};

bool leftButtonDown()
{
#ifdef Q_OS_WIN
    const int vk = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
#else
    return QGuiApplication::mouseButtons() & Qt::LeftButton;
#endif
}

int fixedPanes(DocArea::Layout l)
{
    switch (l) {
    case DocArea::Tabs: return 1;
    case DocArea::TwoUpVertical:
    case DocArea::TwoUpHorizontal: return 2;
    case DocArea::ThreeUpVertical:
    case DocArea::ThreeUpHorizontal:
    case DocArea::ThreeUpStacked: return 3;
    case DocArea::FourUp: return 4;
    case DocArea::SixUp: return 6;
    default: return 0; // one pane per document
    }
}

QSplitter* splitter(Qt::Orientation o, QWidget* parent)
{
    auto* s = new QSplitter(o, parent);
    s->setChildrenCollapsible(false);
    s->setHandleWidth(4);
    s->setStyleSheet("QSplitter::handle { background: #161616; }");
    return s;
}

void equalize(QSplitter* s)
{
    QList<int> sizes;
    for (int i = 0; i < s->count(); ++i)
        sizes << 1000;
    s->setSizes(sizes);
}
} // namespace

// ================================================================ DocArea

DocArea::DocArea(QWidget* parent)
    : QWidget(parent)
{
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    rebuildPanes(1);
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) {
        for (QWidget* w = now; w; w = w->parentWidget())
            if (indexOf(w) >= 0) {
                setCurrentFromView(w);
                return;
            }
    });
}

QWidget* DocArea::widget(int index) const
{
    return index >= 0 && index < count() ? m_items[size_t(index)].view.data() : nullptr;
}

int DocArea::indexOf(QWidget* w) const
{
    if (!w)
        return -1;
    for (size_t i = 0; i < m_items.size(); ++i)
        if (m_items[i].view == w)
            return int(i);
    return -1;
}

QTabWidget* DocArea::newPane()
{
    auto* pane = new DocPane;
    pane->setObjectName("DocumentTabs");
    pane->setDocumentMode(true);
    pane->setTabsClosable(true);
    pane->setMovable(true);
    pane->setElideMode(Qt::ElideMiddle);
    pane->tabBar()->setExpanding(Look::style() == UiStyle::Krita || Look::style() == UiStyle::Affinity);
    pane->tabBar()->setVisible(Look::style() != UiStyle::PaintNet);
    pane->tabBar()->installEventFilter(this);
    pane->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(pane, &QTabWidget::tabCloseRequested, this, [this, pane](int i) {
        const int idx = indexOf(pane->widget(i));
        if (idx >= 0)
            emit tabCloseRequested(idx);
    });
    connect(pane, &QTabWidget::currentChanged, this, [this, pane](int i) {
        if (m_rebuilding || i < 0)
            return;
        // Follow the tab the user picked in the pane holding the current document (or the only pane).
        if (m_panes.size() == 1 || paneOf(currentWidget()) == pane || !currentWidget())
            setCurrentFromView(pane->widget(i));
    });
    connect(pane, &QTabWidget::tabBarClicked, this, [this, pane](int i) {
        if (i >= 0)
            setCurrentFromView(pane->widget(i));
    });
    connect(pane->tabBar(), &QWidget::customContextMenuRequested, this, [this, pane](const QPoint& pos) {
        const int t = pane->tabBar()->tabAt(pos);
        QWidget* v = pane->widget(t);
        QMenu menu;
        if (v) {
            menu.addAction("Close", [this, v] {
                const int idx = indexOf(v);
                if (idx >= 0)
                    emit tabCloseRequested(idx);
            });
            menu.addSeparator();
            menu.addAction("Float in Window", [this, v] { floatView(v); });
        }
        menu.addAction("Float All in Windows", [this] { floatAll(); });
        menu.addAction("Consolidate All to Tabs", [this] { arrange(Tabs); });
        menu.exec(pane->tabBar()->mapToGlobal(pos));
    });
    return pane;
}

QTabWidget* DocArea::paneOf(QWidget* view) const
{
    for (QTabWidget* p : m_panes)
        if (view && p->indexOf(view) >= 0)
            return p;
    return nullptr;
}

QTabWidget* DocArea::activePane() const
{
    if (QTabWidget* p = paneOf(currentWidget()))
        return p;
    return m_panes.empty() ? nullptr : m_panes.front();
}

void DocArea::rebuildPanes(int paneCount)
{
    m_rebuilding = true;
    // Docked documents, the current one first so it lands in the first pane.
    std::vector<QWidget*> docked;
    for (const Item& it : m_items)
        if (it.view && !it.window)
            docked.push_back(it.view);
    QWidget* cur = currentWidget();
    auto ci = std::find(docked.begin(), docked.end(), cur);
    if (ci != docked.end() && fixedPanes(m_layout) > 0) {
        docked.erase(ci);
        docked.insert(docked.begin(), cur);
    }
    for (QWidget* v : docked) {
        if (QTabWidget* p = paneOf(v))
            p->removeTab(p->indexOf(v));
        v->setParent(this);
        v->hide();
    }
    delete m_root;
    m_root = nullptr;
    m_panes.clear();

    const int n = std::max(1, paneCount);
    for (int i = 0; i < n; ++i)
        m_panes.push_back(newPane());

    Layout shape = m_layout;
    if (n == 1)
        shape = Tabs;
    else if (fixedPanes(m_layout) > n) // fewer documents than slots
        shape = (m_layout == TwoUpHorizontal || m_layout == ThreeUpHorizontal) ? TileHorizontally
                : (n <= 3 ? TileVertically : TileGrid);
    auto row = [this](Qt::Orientation o, int from, int to) {
        QSplitter* s = splitter(o, nullptr);
        for (int i = from; i < to; ++i)
            s->addWidget(m_panes[size_t(i)]);
        equalize(s);
        return s;
    };
    switch (shape) {
    case Tabs:
        m_root = m_panes.front();
        break;
    case TwoUpVertical:
    case ThreeUpVertical:
    case TileVertically:
        m_root = row(Qt::Horizontal, 0, n);
        break;
    case TwoUpHorizontal:
    case ThreeUpHorizontal:
    case TileHorizontally:
        m_root = row(Qt::Vertical, 0, n);
        break;
    case ThreeUpStacked: {
        QSplitter* s = splitter(Qt::Horizontal, nullptr);
        s->addWidget(m_panes[0]);
        s->addWidget(row(Qt::Vertical, 1, n));
        equalize(s);
        m_root = s;
        break;
    }
    case FourUp:
    case SixUp:
    case TileGrid: {
        const int cols = shape == FourUp ? 2 : shape == SixUp ? 3 : int(std::ceil(std::sqrt(double(n))));
        QSplitter* s = splitter(Qt::Vertical, nullptr);
        for (int r = 0; r * cols < n; ++r)
            s->addWidget(row(Qt::Horizontal, r * cols, std::min(n, (r + 1) * cols)));
        equalize(s);
        m_root = s;
        break;
    }
    }
    QWidget::layout()->addWidget(m_root);

    for (size_t i = 0; i < docked.size(); ++i) {
        QTabWidget* p = m_panes[std::min(i, m_panes.size() - 1)];
        p->addTab(docked[i], m_items[size_t(indexOf(docked[i]))].text);
        p->setTabToolTip(p->indexOf(docked[i]), m_items[size_t(indexOf(docked[i]))].tip);
    }
    if (QTabWidget* p = paneOf(cur))
        p->setCurrentWidget(cur);
    m_rebuilding = false;
}

int DocArea::addTab(QWidget* w, const QString& text)
{
    Item it;
    it.view = w;
    it.text = text;
    m_items.push_back(it);
    const int idx = count() - 1;
    if (fixedPanes(m_layout) == 0) { // Tile All: every document gets a pane
        m_current = idx;
        int docked = 0;
        for (const Item& i : m_items)
            docked += i.window ? 0 : 1;
        rebuildPanes(docked);
    } else {
        m_rebuilding = true;
        activePane()->addTab(w, text);
        m_rebuilding = false;
    }
    setCurrentIndex(idx);
    return idx;
}

void DocArea::removeTab(int index)
{
    if (index < 0 || index >= count())
        return;
    QWidget* old = currentWidget();
    Item it = m_items[size_t(index)];
    m_rebuilding = true;
    if (it.window) {
        it.window->takeView();
        it.window->hide();
        it.window->deleteLater();
    } else if (QTabWidget* p = paneOf(it.view)) {
        p->removeTab(p->indexOf(it.view));
    }
    if (it.view) {
        it.view->setParent(this);
        it.view->hide();
    }
    m_rebuilding = false;
    m_items.erase(m_items.begin() + index);
    m_current = indexOf(old);
    cleanupEmptyPanes();
    if (old == it.view.data()) {
        QWidget* next = nullptr;
        if (QTabWidget* p = activePane())
            next = p->currentWidget();
        for (QTabWidget* p : m_panes)
            if (!next)
                next = p->currentWidget();
        if (!next && !m_items.empty())
            next = m_items.back().view;
        m_current = indexOf(next);
        if (m_current >= 0 && m_items[size_t(m_current)].window)
            m_items[size_t(m_current)].window->raise();
        emit currentChanged(m_current);
    } else {
        m_current = indexOf(old);
        emit currentChanged(m_current);
    }
}

void DocArea::cleanupEmptyPanes()
{
    int docked = 0;
    for (const Item& i : m_items)
        docked += i.window ? 0 : 1;
    bool empty = false;
    for (QTabWidget* p : m_panes)
        empty = empty || p->count() == 0;
    const int want = fixedPanes(m_layout) == 0 ? docked : std::min(fixedPanes(m_layout), docked);
    if ((empty && m_panes.size() > 1) || (fixedPanes(m_layout) == 0 && int(m_panes.size()) != std::max(1, want)))
        rebuildPanes(std::max(1, want));
}

void DocArea::setCurrentIndex(int index)
{
    if (index < 0 || index >= count())
        return;
    Item& it = m_items[size_t(index)];
    if (it.window) {
        if (it.window->isMinimized())
            it.window->showNormal();
        it.window->raise();
        it.window->activateWindow();
    } else if (QTabWidget* p = paneOf(it.view)) {
        m_rebuilding = true;
        p->setCurrentWidget(it.view);
        m_rebuilding = false;
    }
    if (m_current != index) {
        m_current = index;
        emit currentChanged(index);
    }
}

void DocArea::setCurrentFromView(QWidget* view)
{
    const int idx = indexOf(view);
    if (idx >= 0 && idx != m_current) {
        m_current = idx;
        emit currentChanged(idx);
    }
}

void DocArea::setTabText(int index, const QString& text)
{
    if (index < 0 || index >= count())
        return;
    Item& it = m_items[size_t(index)];
    it.text = text;
    if (it.window)
        it.window->setWindowTitle(text);
    else if (QTabWidget* p = paneOf(it.view)) {
        p->setTabText(p->indexOf(it.view), text);
        p->setTabIcon(p->indexOf(it.view), Look::style() == UiStyle::Krita ? QApplication::windowIcon() : QIcon());
    }
}

void DocArea::applyLook()
{
    for (QTabWidget* pane : m_panes) {
        pane->tabBar()->setExpanding(Look::style() == UiStyle::Krita || Look::style() == UiStyle::Affinity);
        pane->tabBar()->setVisible(Look::style() != UiStyle::PaintNet); // (the strip of pictures is at the top there)
        pane->setElideMode(Look::style() == UiStyle::Krita ? Qt::ElideRight : Qt::ElideMiddle);
    }
}

QString DocArea::tabText(int index) const
{
    return index >= 0 && index < count() ? m_items[size_t(index)].text : QString();
}

void DocArea::setTabToolTip(int index, const QString& tip)
{
    if (index < 0 || index >= count())
        return;
    Item& it = m_items[size_t(index)];
    it.tip = tip;
    if (!it.window)
        if (QTabWidget* p = paneOf(it.view))
            p->setTabToolTip(p->indexOf(it.view), tip);
}

// ---------------------------------------------------------------- arranging

void DocArea::arrange(Layout l)
{
    // Every layout of the document area brings floating windows back in.
    for (Item& it : m_items)
        if (it.window) {
            it.window->takeView();
            it.window->hide();
            it.window->deleteLater();
            it.window = nullptr;
        }
    m_layout = l;
    const int n = count();
    const int panes = fixedPanes(l) == 0 ? n : std::min(fixedPanes(l), n);
    rebuildPanes(std::max(1, panes));
    if (QWidget* c = currentWidget())
        c->setFocus();
}

bool DocArea::isFloating(QWidget* w) const
{
    const int i = indexOf(w);
    return i >= 0 && m_items[size_t(i)].window;
}

void DocArea::floatView(QWidget* w, const QPoint& globalPos)
{
    const int idx = indexOf(w);
    if (idx < 0 || m_items[size_t(idx)].window)
        return;
    const QSize size = (w->isVisible() && w->width() > 200) ? w->size() * 0.8 : this->size() * 0.6;
    m_rebuilding = true;
    if (QTabWidget* p = paneOf(w))
        p->removeTab(p->indexOf(w));
    m_rebuilding = false;
    auto* win = new DocWindow(this, w);
    win->setWindowTitle(m_items[size_t(idx)].text);
    m_items[size_t(idx)].window = win;
    int floating = 0;
    for (const Item& it : m_items)
        floating += it.window ? 1 : 0;
    const QPoint pos = globalPos.isNull() ? mapToGlobal(QPoint(40, 40)) + QPoint(30, 30) * ((floating - 1) % 8) : globalPos;
    win->resize(size.expandedTo(QSize(320, 240)));
    win->move(pos);
    win->show();
    w->show();
    cleanupEmptyPanes();
    m_current = -2; // force the signal
    setCurrentIndex(idx);
}

void DocArea::floatAll()
{
    std::vector<QWidget*> views;
    for (const Item& it : m_items)
        if (it.view && !it.window)
            views.push_back(it.view);
    QWidget* cur = currentWidget();
    for (QWidget* v : views)
        floatView(v);
    setCurrentWidget(cur);
}

void DocArea::dockView(QWidget* w, QTabWidget* pane)
{
    const int idx = indexOf(w);
    if (idx < 0 || !m_items[size_t(idx)].window)
        return;
    DocWindow* win = m_items[size_t(idx)].window;
    m_items[size_t(idx)].window = nullptr;
    win->takeView();
    win->hide();
    win->deleteLater();
    if (fixedPanes(m_layout) == 0) {
        m_current = idx;
        int docked = 0;
        for (const Item& i : m_items)
            docked += i.window ? 0 : 1;
        rebuildPanes(docked);
    } else {
        if (!pane || std::find(m_panes.begin(), m_panes.end(), pane) == m_panes.end())
            pane = activePane();
        m_rebuilding = true;
        pane->addTab(w, m_items[size_t(idx)].text);
        pane->setTabToolTip(pane->indexOf(w), m_items[size_t(idx)].tip);
        m_rebuilding = false;
    }
    m_current = -2;
    setCurrentIndex(idx);
    w->setFocus();
}

void DocArea::cascade()
{
    floatAll();
    const QRect area(mapToGlobal(QPoint(0, 0)), size());
    const QSize sz(area.width() * 2 / 3, area.height() * 2 / 3);
    int i = 0;
    for (Item& it : m_items)
        if (it.window) {
            it.window->showNormal();
            it.window->resize(sz);
            it.window->move(area.topLeft() + QPoint(28, 28) * (i % 10) + QPoint(8, 8));
            it.window->raise();
            ++i;
        }
    if (m_current >= 0 && m_items[size_t(m_current)].window)
        m_items[size_t(m_current)].window->raise();
}

void DocArea::tileWindows()
{
    floatAll();
    const QRect area(mapToGlobal(QPoint(0, 0)), size());
    std::vector<DocWindow*> wins;
    for (Item& it : m_items)
        if (it.window)
            wins.push_back(it.window);
    const int n = int(wins.size());
    if (!n)
        return;
    const int cols = int(std::ceil(std::sqrt(double(n))));
    const int rows = (n + cols - 1) / cols;
    const int w = area.width() / cols, h = area.height() / rows;
    for (int i = 0; i < n; ++i) {
        wins[size_t(i)]->showNormal();
        // The frame adds a title bar: keep the whole window inside its cell.
        const QRect frame = wins[size_t(i)]->frameGeometry(), inner = wins[size_t(i)]->geometry();
        const int extraW = frame.width() - inner.width(), extraH = frame.height() - inner.height();
        wins[size_t(i)]->resize(std::max(200, w - extraW), std::max(150, h - extraH));
        wins[size_t(i)]->move(area.left() + (i % cols) * w, area.top() + (i / cols) * h);
    }
}

void DocArea::bringAllToFront()
{
    for (Item& it : m_items)
        if (it.window) {
            if (it.window->isMinimized())
                it.window->showNormal();
            it.window->raise();
        }
}

void DocArea::minimizeCurrent()
{
    if (m_current >= 0 && m_items[size_t(m_current)].window)
        m_items[size_t(m_current)].window->showMinimized();
    else
        window()->showMinimized();
}

std::vector<QWidget*> DocArea::visibleViews() const
{
    std::vector<QWidget*> out;
    for (QTabWidget* p : m_panes)
        if (p->currentWidget())
            out.push_back(p->currentWidget());
    for (const Item& it : m_items)
        if (it.window && !it.window->isMinimized())
            out.push_back(it.view);
    return out;
}

// ---------------------------------------------------------------- dragging documents

QTabWidget* DocArea::paneUnderCursor(const QPoint& global) const
{
    for (QTabWidget* p : m_panes) {
        if (!p->isVisible())
            continue;
        // The tab row (made a little taller so it is easy to hit).
        QRect r(p->mapToGlobal(QPoint(0, 0)), QSize(p->width(), p->tabBar()->height() + 24));
        if (r.contains(global))
            return p;
    }
    return nullptr;
}

void DocArea::showDropHint(QTabWidget* pane)
{
    if (!pane) {
        if (m_dropHint)
            m_dropHint->hide();
        return;
    }
    if (!m_dropHint) {
        m_dropHint = new QWidget(this);
        m_dropHint->setAttribute(Qt::WA_TransparentForMouseEvents);
        m_dropHint->setAttribute(Qt::WA_NativeWindow); // stays above the canvas window drawn by the graphics card
        m_dropHint->setStyleSheet("background: rgba(46, 134, 255, 90); border: 2px solid #2e86ff;");
    }
    const QPoint tl = mapFromGlobal(pane->mapToGlobal(QPoint(0, 0)));
    m_dropHint->setGeometry(QRect(tl, QSize(pane->width(), std::max(28, pane->tabBar()->height()))));
    m_dropHint->show();
    m_dropHint->raise();
}

void DocArea::floatingMoved(DocWindow* win)
{
    Q_UNUSED(win);
    showDropHint(paneUnderCursor(QCursor::pos()));
}

void DocArea::floatingReleased(DocWindow* win)
{
    showDropHint(nullptr);
    if (QTabWidget* p = paneUnderCursor(QCursor::pos()))
        dockView(win->view(), p);
}

bool DocArea::eventFilter(QObject* obj, QEvent* event)
{
    auto* bar = qobject_cast<QTabBar*>(obj);
    if (!bar)
        return QWidget::eventFilter(obj, event);
    auto* pane = qobject_cast<QTabWidget*>(bar->parentWidget());
    if (event->type() == QEvent::MouseButtonPress) {
        auto* me = static_cast<QMouseEvent*>(event);
        if (me->button() == Qt::LeftButton && pane) {
            m_pressPos = me->position().toPoint();
            m_pressPane = pane;
            m_pressView = pane->widget(bar->tabAt(m_pressPos));
        }
    } else if (event->type() == QEvent::MouseMove) {
        auto* me = static_cast<QMouseEvent*>(event);
        const QPoint global = me->globalPosition().toPoint();
        if (m_tearWindow) {
            m_tearWindow->move(global - m_tearOffset);
            showDropHint(paneUnderCursor(global));
            return true;
        }
        if ((me->buttons() & Qt::LeftButton) && m_pressView && m_pressPane == pane) {
            const int dy = me->position().toPoint().y();
            if (dy < -30 || dy > bar->height() + 30) {
                // Dragged off the tab row: the document comes out in its own window and follows the mouse.
                QMouseEvent release(QEvent::MouseButtonRelease, me->position(), me->globalPosition(), Qt::LeftButton,
                                    Qt::NoButton, me->modifiers());
                QWidget* v = m_pressView;
                m_pressView = nullptr;
                QApplication::sendEvent(bar, &release);
                m_tearOffset = QPoint(80, 12);
                floatView(v, global - m_tearOffset);
                const int idx = indexOf(v);
                m_tearWindow = idx >= 0 ? m_items[size_t(idx)].window : nullptr;
                return true;
            }
        }
    } else if (event->type() == QEvent::MouseButtonRelease) {
        m_pressView = nullptr;
        if (m_tearWindow) {
            DocWindow* w = m_tearWindow;
            m_tearWindow = nullptr;
            showDropHint(nullptr);
            if (QTabWidget* p = paneUnderCursor(QCursor::pos()))
                dockView(w->view(), p);
            return true;
        }
    }
    return QWidget::eventFilter(obj, event);
}

bool DocArea::forwardShortcut(QKeyEvent* event)
{
    if (!m_shortcutSource)
        return false;
    const int key = event->key();
    if (key == Qt::Key_Control || key == Qt::Key_Shift || key == Qt::Key_Alt || key == Qt::Key_Meta || key == 0)
        return false;
    const QKeySequence seq(event->keyCombination());
    for (QAction* a : m_shortcutSource->findChildren<QAction*>()) {
        if (!a->isEnabled() || a->menu())
            continue;
        for (const QKeySequence& s : a->shortcuts())
            if (s == seq) {
                a->trigger();
                return true;
            }
    }
    for (QShortcut* sc : m_shortcutSource->findChildren<QShortcut*>())
        if (sc->isEnabled() && sc->key() == seq) {
            QMetaObject::invokeMethod(sc, "activated");
            return true;
        }
    return false;
}

// ================================================================ DocWindow

DocWindow::DocWindow(DocArea* area, QWidget* view)
    : QWidget(area->window(), Qt::Window)
    , m_area(area)
    , m_view(view)
{
    setAttribute(Qt::WA_DeleteOnClose, false);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    view->setParent(this);
    lay->addWidget(view);
    m_watch = new QTimer(this);
    m_watch->setInterval(60);
    connect(m_watch, &QTimer::timeout, this, [this] {
        if (leftButtonDown())
            return;
        m_watch->stop();
        if (m_moving) {
            m_moving = false;
            m_area->floatingReleased(this);
        }
    });
}

QWidget* DocWindow::takeView()
{
    QWidget* v = m_view;
    if (v) {
        layout()->removeWidget(v);
        v->setParent(m_area);
        v->hide();
    }
    m_view = nullptr;
    return v;
}

void DocWindow::closeEvent(QCloseEvent* e)
{
    e->ignore();
    QPointer<QWidget> v = m_view;
    DocArea* area = m_area;
    QTimer::singleShot(0, area, [area, v] {
        const int idx = area->indexOf(v);
        if (idx >= 0)
            emit area->tabCloseRequested(idx);
    });
}

void DocWindow::changeEvent(QEvent* e)
{
    if (e->type() == QEvent::ActivationChange && isActiveWindow() && m_view)
        m_area->setCurrentFromView(m_view);
    QWidget::changeEvent(e);
}

void DocWindow::moveEvent(QMoveEvent* e)
{
    QWidget::moveEvent(e);
    if (!isVisible() || !e->spontaneous() || !leftButtonDown())
        return;
    m_moving = true;
    m_area->floatingMoved(this);
    if (!m_watch->isActive())
        m_watch->start();
}

void DocWindow::keyPressEvent(QKeyEvent* e)
{
    if (!m_area->forwardShortcut(e))
        QWidget::keyPressEvent(e);
}
