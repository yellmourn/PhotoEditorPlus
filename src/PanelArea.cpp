// Panel columns, tab groups, icon columns with flyouts, floating groups and tab drag and drop.
#include "PanelArea.h"
#include "UiStyle.h"
#include "looks/Icons.h"
#include "looks/Look.h"

#include "Theme.h"

#include <QApplication>
#include <QBoxLayout>
#include <QLabel>
#include <QJsonArray>
#include <QMainWindow>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QScrollBar>
#include <QWheelEvent>
#include <QSizeGrip>
#include <QSplitter>
#include <QSplitterHandle>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>

#include <algorithm>
#include <functional>

namespace {

int look() { return Look::style(); }
int edgeW() // column resize edge
{
    switch (look()) {
    case UiStyle::Krita: case UiStyle::Gimp: return 6;
    case UiStyle::Affinity: return 2;
    default: return 4;
    }
}
int headerH() { return Theme::touch(14); } // column header strip
int tabRowH() // a group's tab row
{
    switch (look()) {
    case UiStyle::Gimp: return Theme::touch(34);
    case UiStyle::Affinity: return Theme::touch(30);
    default: return Theme::touch(26);
    }
}
int splitterH() { return look() == UiStyle::Affinity ? 3 : look() == UiStyle::Krita ? 9 : look() == UiStyle::Gimp ? 8 : 6; }
// The Standard look folds columns with the « » strip; the others do it from the panel menu.
bool columnStrip(bool iconic) { return look() == UiStyle::Standard || iconic; }
// Room for the wider scroll bars and tabs of "Larger buttons for touch screens" (the saved width stays the same).
int shownWidth(int width) { return width + Theme::touch(50) - 50; }
const char* kBlue = "#2d7de0";

void drawDots(QPainter& p, const QRect& r, bool horizontal)
{
    p.setPen(Qt::NoPen);
    p.setBrush(Look::ui(QColor(110, 110, 110)));
    const QPoint c = r.center();
    for (int i = -3; i <= 3; ++i) {
        const QPoint at = horizontal ? QPoint(c.x() + i * 3, c.y()) : QPoint(c.x(), c.y() + i * 3);
        p.drawRect(QRect(at, QSize(1, 1)));
    }
}

// A press-and-drag helper: calls back with the global position once the pointer moved far enough.
class DragSource
{
public:
    std::function<void(const QPoint& global, const QPoint& local)> onStart;
    std::function<void(const QPoint& global)> onMove;
    std::function<void(const QPoint& global)> onEnd;
    bool press(QMouseEvent* e)
    {
        if (e->button() != Qt::LeftButton)
            return false;
        m_pressed = true;
        m_dragging = false;
        m_pressLocal = e->position().toPoint();
        m_pressGlobal = e->globalPosition().toPoint();
        return false;
    }
    bool move(QMouseEvent* e)
    {
        if (!m_pressed)
            return false;
        const QPoint g = e->globalPosition().toPoint();
        if (!m_dragging && (g - m_pressGlobal).manhattanLength() >= QApplication::startDragDistance() + 2) {
            m_dragging = true;
            if (onStart)
                onStart(g, m_pressLocal);
        }
        if (m_dragging && onMove)
            onMove(g);
        return m_dragging;
    }
    bool release(QMouseEvent* e)
    {
        const bool was = m_dragging;
        m_pressed = false;
        m_dragging = false;
        if (was && onEnd)
            onEnd(e->globalPosition().toPoint());
        return was;
    }
    bool dragging() const { return m_dragging; }

private:
    bool m_pressed = false;
    bool m_dragging = false;
    QPoint m_pressLocal, m_pressGlobal;
};

class PanelTabBar : public QTabBar
{
public:
    PanelTabBar(PanelArea* area, PanelArea::Addr addr, QWidget* parent) : QTabBar(parent), m_area(area), m_addr(addr)
    {
        setObjectName("PanelTabs");
        setDrawBase(false);
        setExpanding(false);
        setElideMode(Qt::ElideRight);
        setUsesScrollButtons(false);
        setFocusPolicy(Qt::NoFocus);
        m_drag.onStart = [this](const QPoint& g, const QPoint& local) {
            const int tab = tabAt(local);
            m_area->startDrag(m_addr, tab < 0 ? currentIndex() : tab, g, local - tabRect(std::max(0, tab)).topLeft());
        };
        m_drag.onMove = [this](const QPoint& g) { m_area->dragMove(g); };
        m_drag.onEnd = [this](const QPoint& g) { m_area->dragEnd(g); };
    }
    QSize minimumSizeHint() const override { return QSize(40, tabRowH()); }

protected:
    QSize tabSizeHint(int i) const override
    {
        if (look() == UiStyle::Gimp)
            return QSize(Theme::touch(38), tabRowH());
        QSize s = QTabBar::tabSizeHint(i);
        if (look() == UiStyle::Affinity)
            s.setHeight(tabRowH());
        return s;
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        m_drag.press(e);
        QTabBar::mousePressEvent(e);
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!m_drag.move(e))
            QTabBar::mouseMoveEvent(e);
    }
    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (!m_drag.release(e))
            QTabBar::mouseReleaseEvent(e);
    }

private:
    PanelArea* m_area;
    PanelArea::Addr m_addr;
    DragSource m_drag;
};

// Empty part of a tab row (or a grip bar): dragging it moves the whole group.
class GroupGrip : public QWidget
{
public:
    GroupGrip(PanelArea* area, PanelArea::Addr addr, bool dots, QWidget* parent) : QWidget(parent), m_area(area), m_addr(addr), m_dots(dots)
    {
        m_drag.onStart = [this](const QPoint& g, const QPoint& local) { m_area->startDrag(m_addr, -1, g, local); };
        m_drag.onMove = [this](const QPoint& g) { m_area->dragMove(g); };
        m_drag.onEnd = [this](const QPoint& g) { m_area->dragEnd(g); };
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        if (look() == UiStyle::Affinity && !m_dots && width() < 24) {
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(QColor(0x4c, 0x4c, 0x4c), 3, Qt::SolidLine, Qt::RoundCap));
            const double x = width() / 2.0 - 1;
            p.drawLine(QPointF(x, height() / 2.0 - 7), QPointF(x, height() / 2.0 + 7));
        }
        if (m_dots)
            drawDots(p, rect(), true);
    }
    void mousePressEvent(QMouseEvent* e) override { m_drag.press(e); }
    void mouseMoveEvent(QMouseEvent* e) override { m_drag.move(e); }
    void mouseReleaseEvent(QMouseEvent* e) override { m_drag.release(e); }

private:
    PanelArea* m_area;
    PanelArea::Addr m_addr;
    bool m_dots;
    DragSource m_drag;
};

// A panel icon in a folded column: click opens the flyout, drag moves the panel.
class IconButton : public QToolButton
{
public:
    IconButton(PanelArea* area, PanelArea::Addr addr, int tab, QWidget* parent) : QToolButton(parent), m_area(area), m_addr(addr), m_tab(tab)
    {
        m_drag.onStart = [this](const QPoint& g, const QPoint& local) { m_area->startDrag(m_addr, m_tab, g, local); };
        m_drag.onMove = [this](const QPoint& g) { m_area->dragMove(g); };
        m_drag.onEnd = [this](const QPoint& g) { m_area->dragEnd(g); };
    }

protected:
    void mousePressEvent(QMouseEvent* e) override
    {
        m_drag.press(e);
        QToolButton::mousePressEvent(e);
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!m_drag.move(e))
            QToolButton::mouseMoveEvent(e);
    }
    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (m_drag.release(e)) {
            setDown(false);
            return;
        }
        QToolButton::mouseReleaseEvent(e);
    }

private:
    PanelArea* m_area;
    PanelArea::Addr m_addr;
    int m_tab;
    DragSource m_drag;
};

// The strip between the picture and a column, with the grip of the Krita and GIMP styles.
void paintEdge(QWidget* w)
{
    if (look() != UiStyle::Krita && look() != UiStyle::Gimp)
        return;
    QPainter p(w);
    p.fillRect(w->rect(), Look::window());
    if (look() == UiStyle::Krita)
        return drawDots(p, w->rect(), false);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0xc8, 0xc8, 0xc8));
    for (int i = -1; i <= 1; ++i)
        p.drawEllipse(QRectF(w->rect()).center() + QPointF(0, i * 5), 1.6, 1.6);
}

// A thin strip that reports drags (column widths, flyout size).
class EdgeGrip : public QWidget
{
public:
    std::function<void(const QPoint& delta)> moved;
    std::function<void()> done;
    EdgeGrip(Qt::CursorShape cursor, QWidget* parent) : QWidget(parent) { setCursor(cursor); }

protected:
    void paintEvent(QPaintEvent* e) override
    {
        QWidget::paintEvent(e);
        if (objectName() == "PanelColumnEdge")
            paintEdge(this);
    }
    void mousePressEvent(QMouseEvent* e) override { m_last = e->globalPosition().toPoint(); }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!(e->buttons() & Qt::LeftButton))
            return;
        const QPoint g = e->globalPosition().toPoint();
        if (moved)
            moved(g - m_last);
        m_last = g;
    }
    void mouseReleaseEvent(QMouseEvent*) override
    {
        if (done)
            done();
    }

private:
    QPoint m_last;
};

class GripHandle : public QSplitterHandle
{
public:
    GripHandle(Qt::Orientation o, QSplitter* parent) : QSplitterHandle(o, parent) {}

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        switch (look()) {
        case UiStyle::Affinity: p.fillRect(rect(), QColor(0x0d, 0x0d, 0x0d)); return;
        case UiStyle::Krita: p.fillRect(rect(), Look::window()); break;
        case UiStyle::Gimp: {
            p.fillRect(rect(), Look::window());
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0xc8, 0xc8, 0xc8));
            for (int i = -1; i <= 1; ++i)
                p.drawEllipse(QRectF(rect()).center() + QPointF(i * 5, 0), 1.6, 1.6);
            return;
        }
        default: p.fillRect(rect(), Look::ui(QColor(30, 30, 30))); break;
        }
        drawDots(p, rect(), orientation() == Qt::Vertical);
    }
};

class GripSplitter : public QSplitter
{
public:
    GripSplitter(Qt::Orientation o, QWidget* parent) : QSplitter(o, parent) {}

protected:
    QSplitterHandle* createHandle() override { return new GripHandle(orientation(), this); }
};

// A floating panel group: a slim title bar (drag to move, drop onto the panels to dock) and a size grip.
class FloatWindow : public QWidget
{
public:
    FloatWindow(PanelArea* area, int index, QWidget* parent)
        : QWidget(parent, Qt::Tool | Qt::FramelessWindowHint), m_area(area), m_index(index)
    {
        setObjectName("PanelFloat");
        setAttribute(Qt::WA_DeleteOnClose, false);
    }
    void ready() { m_ready = true; }
    // Paint.NET style: a little see-through while the pointer is elsewhere, so the picture shows below.
    void setFading(bool on)
    {
        m_fading = on;
        setWindowOpacity(on ? 0.9 : 1.0);
    }

protected:
    void enterEvent(QEnterEvent*) override
    {
        if (m_fading)
            setWindowOpacity(1.0);
    }
    void leaveEvent(QEvent*) override
    {
        if (m_fading && !rect().contains(mapFromGlobal(QCursor::pos())))
            setWindowOpacity(0.9);
    }
    void moveEvent(QMoveEvent* e) override
    {
        QWidget::moveEvent(e);
        if (m_ready)
            m_area->storeFloatGeometry(m_index, geometry());
    }
    void resizeEvent(QResizeEvent* e) override
    {
        QWidget::resizeEvent(e);
        if (m_ready)
            m_area->storeFloatGeometry(m_index, geometry());
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), Look::ui(QColor(43, 43, 43)));
        p.setPen(Look::ui(QColor(20, 20, 20)));
        p.drawRect(rect().adjusted(0, 0, -1, -1));
    }

private:
    PanelArea* m_area;
    int m_index;
    bool m_ready = false;
    bool m_fading = false;
};

// Sizes a floating group by its lower right corner, over the panel's own edge.
class CornerGrip : public QSizeGrip
{
public:
    explicit CornerGrip(QWidget* window) : QSizeGrip(window)
    {
        setFixedSize(12, 12);
        window->installEventFilter(this);
        place(window);
    }

protected:
    void paintEvent(QPaintEvent*) override {}
    bool eventFilter(QObject* o, QEvent* e) override
    {
        if (e->type() == QEvent::Resize || e->type() == QEvent::Show)
            place(static_cast<QWidget*>(o));
        return QSizeGrip::eventFilter(o, e);
    }

private:
    void place(QWidget* w)
    {
        move(w->width() - width(), w->height() - height());
        raise();
    }
};

// Title strip of a floating group: drags the window itself.
class FloatTitle : public QWidget
{
public:
    FloatTitle(PanelArea* area, PanelArea::Addr addr, QWidget* parent) : QWidget(parent), m_area(area), m_addr(addr)
    {
        setFixedHeight(Look::light() ? Theme::touch(29) : 12);
        if (!Look::light())
            setCursor(Qt::SizeAllCursor);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        if (Look::light()) {
            p.fillRect(rect(), QColor(0xf3, 0xf3, 0xf3));
            const PanelArea::Group* g = m_area->groupAt_const(m_addr);
            p.setPen(Look::text());
            // Several panels in one window have tabs with their names below.
            const QString name = g ? g->panels.value(g->current) : QString();
            p.drawText(rect().adjusted(8, 0, -26, 0), Qt::AlignVCenter | Qt::AlignLeft, fontMetrics().elidedText(m_area->panelTitle(name), Qt::ElideRight, width() - 34));
            return;
        }
        p.fillRect(rect(), Look::ui(QColor(37, 37, 37)));
        drawDots(p, rect(), true);
    }
    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::LeftButton) {
            m_down = true;
            m_area->startDrag(m_addr, -1, e->globalPosition().toPoint(), e->position().toPoint());
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (m_down)
            m_area->dragMove(e->globalPosition().toPoint());
    }
    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (m_down) {
            m_down = false;
            m_area->keepFloat(m_addr.col);
            m_area->dragEnd(e->globalPosition().toPoint());
        }
    }

private:
    PanelArea* m_area;
    PanelArea::Addr m_addr;
    bool m_down = false;
};


// Holds a panel's content. When the content needs more room than there is, it is clipped and a
// vertical scroll bar appears. It only ever sets its children's geometry (no layout), so a panel's
// size can never feed back into the column's layout.
class PanelClip : public QWidget
{
public:
    explicit PanelClip(QWidget* parent) : QWidget(parent)
    {
        setObjectName("PanelScroll");
        setAttribute(Qt::WA_StyledBackground);
        m_bar = new QScrollBar(Qt::Vertical, this);
        m_bar->hide();
        QObject::connect(m_bar, &QScrollBar::valueChanged, this, [this] { place(); });
    }
    QSize sizeHint() const override { return QSize(200, 120); }
    QSize minimumSizeHint() const override { return QSize(40, 40); }
    QWidget* content() const { return m_content; }
    QWidget* take()
    {
        QWidget* c = m_content;
        if (c)
            c->removeEventFilter(this);
        m_content = nullptr;
        return c;
    }
    void setContent(QWidget* c)
    {
        m_content = c;
        if (!c)
            return;
        c->setParent(this);
        c->installEventFilter(this);
        m_bar->raise();
        c->show();
        place();
    }
    void place();

protected:
    void resizeEvent(QResizeEvent*) override { place(); }
    void wheelEvent(QWheelEvent* e) override
    {
        if (m_bar->isVisible())
            m_bar->setValue(m_bar->value() - e->angleDelta().y() / 2);
    }
    bool eventFilter(QObject* o, QEvent* e) override
    {
        if (o == m_content && e->type() == QEvent::LayoutRequest && !m_placing)
            QTimer::singleShot(0, this, [this] { place(); });
        return false;
    }

private:
    QPointer<QWidget> m_content;
    QScrollBar* m_bar;
    bool m_placing = false;
};

void PanelClip::place()
{
    if (!m_content || m_placing || m_content->parentWidget() != this) // (it may have moved on to a newer frame)
        return;
    m_placing = true;
    const QSize min = m_content->minimumSizeHint().expandedTo(m_content->minimumSize());
    const bool scroll = min.height() > height();
    const int barW = scroll ? m_bar->sizeHint().width() : 0;
    if (scroll) {
        m_bar->setGeometry(width() - barW, 0, barW, height());
        m_bar->setRange(0, min.height() - height());
        m_bar->setPageStep(height());
        m_bar->show();
    } else {
        m_bar->hide();
        m_bar->setValue(0);
    }
    const int w = std::max(width() - barW, min.width());
    const int h = std::max(height(), min.height());
    m_content->setGeometry(0, -m_bar->value(), w, h);
    m_placing = false;
}

// A header button drawn by code: 1 lock, 2 float, 3 close (Krita), 4 menu (GIMP), 5 menu (Affinity), 6 close (Paint.NET).
class HeaderButton : public QToolButton
{
public:
    HeaderButton(int kind, const QString& tip, QWidget* parent) : QToolButton(parent), m_kind(kind)
    {
        setToolTip(tip);
        setFocusPolicy(Qt::NoFocus);
        const int s = Theme::touch(kind == 6 ? 19 : kind == 4 ? 22 : kind == 5 ? 20 : 18);
        setFixedSize(s, s);
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool hot = underMouse();
        const QColor line = hot ? QColor(Qt::white) : QColor(0xc8, 0xc8, 0xc8);
        const QPointF c(width() / 2.0, height() / 2.0);
        p.setPen(QPen(line, 1.3));
        switch (m_kind) {
        case 1: {
            p.drawEllipse(c, 6.6, 6.6);
            p.setPen(Qt::NoPen);
            p.setBrush(line);
            p.drawRect(QRectF(c.x() - 3, c.y() - 0.5, 6, 4));
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(line, 1.1));
            p.drawArc(QRectF(c.x() - (isChecked() ? 2 : 3), c.y() - 4, 4, 6), 0, 180 * 16);
            break;
        }
        case 2:
            p.setRenderHint(QPainter::Antialiasing, false);
            p.setPen(QPen(line, 1));
            p.drawRect(int(c.x()) - 6, int(c.y()) - 1, 8, 6);
            p.drawLine(int(c.x()) - 6, int(c.y()), int(c.x()) + 2, int(c.y()));
            p.drawPolyline(QPolygon({QPoint(int(c.x()) - 2, int(c.y()) - 3), QPoint(int(c.x()) - 2, int(c.y()) - 6), QPoint(int(c.x()) + 6, int(c.y()) - 6),
                                     QPoint(int(c.x()) + 6, int(c.y()) + 1), QPoint(int(c.x()) + 4, int(c.y()) + 1)}));
            break;
        case 3:
            p.setPen(QPen(line, 1.7, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(c + QPointF(-4.5, -4.5), c + QPointF(4.5, 4.5));
            p.drawLine(c + QPointF(-4.5, 4.5), c + QPointF(4.5, -4.5));
            break;
        case 4:
            p.setPen(QPen(line, 1.2));
            p.drawRoundedRect(QRectF(c.x() - 5, c.y() - 5, 10, 10), 1, 1);
            p.setBrush(line);
            p.drawPolygon(QPolygonF({c + QPointF(-2.5, 0), c + QPointF(2, -3), c + QPointF(2, 3)}));
            break;
        case 5:
            p.setPen(QPen(hot ? line : QColor(0xa8, 0xa8, 0xa8), 1.1));
            p.drawEllipse(c, 7, 7);
            p.setPen(QPen(line, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawPolyline(QPolygonF({c + QPointF(-3, -1.2), c + QPointF(0, 1.9), c + QPointF(3, -1.2)}));
            break;
        case 6:
            p.fillRect(rect(), hot ? QColor(0xe0, 0x43, 0x43) : QColor(0xc8, 0x50, 0x4f));
            p.setPen(QPen(Qt::white, 1.6));
            p.drawLine(c + QPointF(-3, -3), c + QPointF(3, 3));
            p.drawLine(c + QPointF(-3, 3), c + QPointF(3, -3));
            break;
        }
    }
    void enterEvent(QEnterEvent* e) override { QToolButton::enterEvent(e); update(); }
    void leaveEvent(QEvent* e) override { QToolButton::leaveEvent(e); update(); }

private:
    int m_kind;
};

QToolButton* smallButton(const QString& text, const QString& tip, QWidget* parent)
{
    auto* b = new QToolButton(parent);
    b->setObjectName("PanelHeaderButton");
    b->setText(text);
    b->setToolTip(tip);
    b->setAutoRaise(true);
    b->setFocusPolicy(Qt::NoFocus);
    b->setFixedSize(Theme::touch(20), tabRowH() - 4);
    return b;
}

QRect globalRect(const QWidget* w)
{
    return QRect(w->mapToGlobal(QPoint(0, 0)), w->size());
}

} // namespace

// ================================================================ PanelArea

PanelArea::PanelArea(QMainWindow* win) : QWidget(win), m_win(win)
{
    setObjectName("PanelArea");
    m_holder = new QWidget(this);
    m_holder->hide();
    auto* lay = new QHBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    m_leftHost = new QWidget;
    m_leftHost->setObjectName("PanelAreaLeft");
    auto* leftLay = new QHBoxLayout(m_leftHost);
    leftLay->setContentsMargins(0, 0, 0, 0);
    leftLay->setSpacing(0);
    qApp->installEventFilter(this);

    m_highlight = new QWidget(nullptr, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowTransparentForInput);
    m_highlight->setAttribute(Qt::WA_ShowWithoutActivating);
    m_highlight->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_highlight->setStyleSheet(QString("background: %1;").arg(kBlue));
    m_ghost = new QWidget(nullptr, Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowTransparentForInput);
    m_ghost->setAttribute(Qt::WA_ShowWithoutActivating);
    m_ghost->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_ghost->setWindowOpacity(0.75);
    m_ghost->setStyleSheet("background: #3a3a3a; border: 1px solid #5a5a5a;");
}

PanelArea::~PanelArea()
{
    qApp->removeEventFilter(this);
    delete m_highlight;
    delete m_ghost;
    for (auto& w : m_floatWindows)
        delete w.data();
}

void PanelArea::addPanel(const QString& name, const QIcon& icon, QWidget* content, QSize floatSize)
{
    m_panels[name] = Panel{icon, content, floatSize, true, QString()};
    m_order << name;
    content->setParent(m_holder);
}

QStringList PanelArea::panelNames() const { return m_order; }

QIcon PanelArea::panelIcon(const QString& name) const
{
    auto it = m_panels.find(name);
    return it == m_panels.end() ? QIcon() : it->second.icon;
}

QWidget* PanelArea::content(const QString& name) const
{
    auto it = m_panels.find(name);
    return it == m_panels.end() ? nullptr : it->second.widget.data();
}

bool PanelArea::hasLeft() const
{
    return std::any_of(m_cols.begin(), m_cols.end(), [](const Column& c) { return c.left; });
}

void PanelArea::setPanelAvailable(const QString& name, bool on)
{
    auto it = m_panels.find(name);
    if (it == m_panels.end() || it->second.available == on)
        return;
    it->second.available = on;
    if (!on)
        closePanel(name);
}

void PanelArea::setPanelTitle(const QString& name, const QString& shown)
{
    if (auto it = m_panels.find(name); it != m_panels.end())
        it->second.title = shown;
}

QString PanelArea::panelTitle(const QString& name) const
{
    auto it = m_panels.find(name);
    return it == m_panels.end() || it->second.title.isEmpty() ? name : it->second.title;
}

void PanelArea::applyLook()
{
    rebuild();
}

void PanelArea::refit()
{
    for (const GroupView& gv : m_groupViews)
        if (QWidget* clip = gv.w ? gv.w->findChild<QWidget*>("PanelScroll", Qt::FindDirectChildrenOnly) : nullptr)
            static_cast<PanelClip*>(clip)->place();
}

void PanelArea::floatPanel(const QString& name)
{
    Addr a;
    int tab = 0;
    if (!locate(name, &a, &tab) || a.kind == 1)
        return;
    removeFromModel(name);
    cleanup();
    showPanel(name);
}

// ---------------------------------------------------------------- model

PanelArea::Group* PanelArea::groupAt(const Addr& a)
{
    if (a.kind == 0 && a.col >= 0 && a.col < int(m_cols.size()) && a.group >= 0 && a.group < int(m_cols[size_t(a.col)].groups.size()))
        return &m_cols[size_t(a.col)].groups[size_t(a.group)];
    if (a.kind == 1 && a.col >= 0 && a.col < int(m_floats.size()))
        return &m_floats[size_t(a.col)].group;
    return nullptr;
}

bool PanelArea::locate(const QString& name, Addr* a, int* tab) const
{
    for (size_t c = 0; c < m_cols.size(); ++c)
        for (size_t g = 0; g < m_cols[c].groups.size(); ++g) {
            const int i = int(m_cols[c].groups[g].panels.indexOf(name));
            if (i >= 0) {
                *a = Addr{0, int(c), int(g)};
                *tab = i;
                return true;
            }
        }
    for (size_t f = 0; f < m_floats.size(); ++f) {
        const int i = int(m_floats[f].group.panels.indexOf(name));
        if (i >= 0) {
            *a = Addr{1, int(f), 0};
            *tab = i;
            return true;
        }
    }
    return false;
}

void PanelArea::removeFromModel(const QString& name)
{
    auto fix = [&name](Group& g) {
        const int i = int(g.panels.indexOf(name));
        if (i < 0)
            return;
        g.panels.removeAt(i);
        if (g.current >= i && g.current > 0)
            --g.current;
    };
    for (Column& c : m_cols)
        for (Group& g : c.groups)
            fix(g);
    for (Floater& f : m_floats)
        fix(f.group);
}

void PanelArea::cleanup()
{
    for (Column& c : m_cols) {
        c.groups.erase(std::remove_if(c.groups.begin(), c.groups.end(), [](const Group& g) { return g.panels.isEmpty(); }),
                       c.groups.end());
        for (Group& g : c.groups)
            g.current = std::clamp(g.current, 0, int(g.panels.size()) - 1);
    }
    m_cols.erase(std::remove_if(m_cols.begin(), m_cols.end(), [](const Column& c) { return c.groups.empty(); }), m_cols.end());
    m_floats.erase(std::remove_if(m_floats.begin(), m_floats.end(), [](const Floater& f) { return f.group.panels.isEmpty(); }),
                   m_floats.end());
    for (Floater& f : m_floats)
        f.group.current = std::clamp(f.group.current, 0, int(f.group.panels.size()) - 1);
}

void PanelArea::changed() { emit layoutChanged(); }

// ---------------------------------------------------------------- JSON

QJsonObject PanelArea::layoutJson() const
{
    auto groupJson = [](const Group& g) {
        QJsonObject o;
        o["panels"] = QJsonArray::fromStringList(g.panels);
        o["current"] = g.current;
        o["height"] = g.height;
        if (g.bare)
            o["bare"] = true;
        if (g.flySize.isValid()) {
            o["flyW"] = g.flySize.width();
            o["flyH"] = g.flySize.height();
        }
        return o;
    };
    QJsonArray cols;
    for (const Column& c : m_cols) {
        QJsonObject o;
        o["iconic"] = c.iconic;
        if (c.left)
            o["left"] = true;
        o["width"] = c.width;
        o["iconWidth"] = c.iconWidth;
        QJsonArray groups;
        for (const Group& g : c.groups)
            groups.append(groupJson(g));
        o["groups"] = groups;
        cols.append(o);
    }
    QJsonArray floats;
    for (const Floater& f : m_floats) {
        QJsonObject o = groupJson(f.group);
        o["x"] = f.geom.x();
        o["y"] = f.geom.y();
        o["w"] = f.geom.width();
        o["h"] = f.geom.height();
        if (f.corner) {
            o["corner"] = f.corner;
            o["dx"] = f.off.x();
            o["dy"] = f.off.y();
        }
        floats.append(o);
    }
    QJsonObject out;
    out["columns"] = cols;
    out["floaters"] = floats;
    return out;
}

void PanelArea::setLayoutJson(const QJsonObject& o)
{
    closeFlyout();
    QSet<QString> used;
    auto readGroup = [this, &used](const QJsonObject& j) {
        Group g;
        for (const QJsonValue& v : j["panels"].toArray()) {
            const QString n = v.toString();
            if (m_panels.count(n) && m_panels[n].available && !used.contains(n)) {
                g.panels << n;
                used.insert(n);
            }
        }
        g.current = j["current"].toInt(0);
        g.height = j["height"].toInt(0);
        g.bare = j["bare"].toBool();
        if (j.contains("flyW"))
            g.flySize = QSize(j["flyW"].toInt(), j["flyH"].toInt());
        return g;
    };
    m_cols.clear();
    m_floats.clear();
    for (const QJsonValue& cv : o["columns"].toArray()) {
        const QJsonObject c = cv.toObject();
        Column col;
        col.iconic = c["iconic"].toBool();
        col.left = c["left"].toBool();
        col.width = std::clamp(c["width"].toInt(290), 180, 900);
        col.iconWidth = std::clamp(c["iconWidth"].toInt(40), Theme::touch(36), 240);
        for (const QJsonValue& gv : c["groups"].toArray())
            col.groups.push_back(readGroup(gv.toObject()));
        m_cols.push_back(col);
    }
    for (const QJsonValue& fv : o["floaters"].toArray()) {
        const QJsonObject f = fv.toObject();
        Floater fl;
        fl.group = readGroup(f);
        fl.corner = std::clamp(f["corner"].toInt(), 0, 4);
        fl.off = QPoint(f["dx"].toInt(), f["dy"].toInt());
        fl.geom = QRect(f["x"].toInt(), f["y"].toInt(), std::max(fl.corner ? 40 : 160, f["w"].toInt(280)), std::max(120, f["h"].toInt(340)));
        m_floats.push_back(fl);
    }
    cleanup();
    rebuild();
    changed();
}

// ---------------------------------------------------------------- building widgets

void PanelArea::parkContents()
{
    for (auto& [name, p] : m_panels)
        if (p.widget && p.widget->parent() != m_holder)
            p.widget->setParent(m_holder);
}

void PanelArea::scheduleRebuild()
{
    if (m_rebuildPending)
        return;
    m_rebuildPending = true;
    QTimer::singleShot(0, this, [this] {
        m_rebuildPending = false;
        rebuild();
    });
}

void PanelArea::rebuild()
{
    const int flyCol = m_flyCol, flyGroup = m_flyGroup;
    closeFlyout();
    parkContents();
    if (m_body) {
        layout()->removeWidget(m_body);
        m_body->hide();
        m_body->deleteLater();
        m_body = nullptr;
    }
    if (m_leftBody) {
        m_leftHost->layout()->removeWidget(m_leftBody);
        m_leftBody->hide();
        m_leftBody->deleteLater();
        m_leftBody = nullptr;
    }
    for (auto& w : m_floatWindows)
        if (w) {
            w->hide();
            w->deleteLater();
        }
    m_floatWindows.clear();
    m_groupViews.clear();
    m_colViews.clear();

    m_body = new QWidget(this);
    m_leftBody = new QWidget(m_leftHost);
    for (QWidget* body : {m_body, m_leftBody}) {
        auto* row = new QHBoxLayout(body);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(0);
    }
    for (size_t ci = 0; ci < m_cols.size(); ++ci) {
        const int col = int(ci);
        Column& c = m_cols[ci];
        QWidget* body = c.left ? m_leftBody : m_body;
        auto* row = static_cast<QHBoxLayout*>(body->layout());
        auto* edge = new EdgeGrip(Qt::SizeHorCursor, body);
        edge->setObjectName("PanelColumnEdge");
        edge->setFixedWidth(edgeW());
        edge->moved = [this, col](const QPoint& d) { resizeColumn(col, d.x()); };
        edge->done = [this] { changed(); };
        if (!c.left)
            row->addWidget(edge); // (left columns: on the other side)

        auto* cw = new QWidget(body);
        cw->setObjectName(c.iconic ? "PanelIconColumn" : "PanelColumn");
        cw->setFixedWidth(c.iconic ? c.iconWidth : shownWidth(c.width));
        auto* v = new QVBoxLayout(cw);
        v->setContentsMargins(0, 0, 0, 0);
        v->setSpacing(0);
        if (columnStrip(c.iconic)) {
            auto* header = new QWidget(cw);
            header->setObjectName("PanelStripHeader");
            header->setFixedHeight(headerH());
            auto* hl = new QHBoxLayout(header);
            hl->setContentsMargins(0, 0, 0, 0);
            hl->addStretch();
            auto* arrow = new QToolButton(header);
            arrow->setObjectName("PanelStripArrow");
            arrow->setAutoRaise(true);
            arrow->setFocusPolicy(Qt::NoFocus);
            arrow->setFixedSize(18, headerH());
            arrow->setText(c.iconic != c.left ? QString::fromUtf8("«") : QString::fromUtf8("»"));
            arrow->setToolTip(c.iconic ? "Expand Panels" : "Collapse to Icons");
            connect(arrow, &QToolButton::clicked, this, [this, col] { toggleColumn(col); });
            hl->addWidget(arrow);
            v->addWidget(header);
        }
        ColumnView view;
        view.w = cw;
        if (c.iconic) {
            const bool names = c.iconWidth >= 80;
            for (size_t gi = 0; gi < c.groups.size(); ++gi) {
                const Addr a{0, col, int(gi)};
                auto* block = new QWidget(cw);
                block->setObjectName("PanelIconBlock");
                auto* bl = new QVBoxLayout(block);
                bl->setContentsMargins(2, 0, 2, 3);
                bl->setSpacing(1);
                auto* grip = new GroupGrip(this, a, true, block);
                grip->setFixedHeight(7);
                grip->setCursor(Qt::SizeAllCursor);
                bl->addWidget(grip);
                const Group& g = c.groups[gi];
                for (int t = 0; t < g.panels.size(); ++t) {
                    auto* b = new IconButton(this, a, t, block);
                    b->setObjectName("PanelIconButton");
                    b->setIcon(m_panels[g.panels[t]].icon);
                    b->setIconSize(QSize(Theme::touch(18), Theme::touch(18)));
                    b->setText(panelTitle(g.panels[t]));
                    b->setToolTip(panelTitle(g.panels[t]));
                    b->setCheckable(true);
                    b->setFocusPolicy(Qt::NoFocus);
                    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
                    b->setFixedHeight(Theme::touch(28));
                    b->setToolButtonStyle(names ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonIconOnly);
                    b->setProperty("pepFly", QString("%1:%2:%3").arg(col).arg(gi).arg(t));
                    connect(b, &QToolButton::clicked, this, [this, col, gi, t, b] { toggleFlyout(col, int(gi), t, b); });
                    bl->addWidget(b);
                }
                v->addWidget(block);
                view.blocks.push_back(block);
            }
            v->addStretch(1);
        } else {
            auto* split = new GripSplitter(Qt::Vertical, cw);
            split->setObjectName("PanelColumnSplit");
            split->setChildrenCollapsible(false);
            split->setHandleWidth(splitterH());
            QList<int> sizes;
            bool allSized = true;
            size_t first = 0; // groups without a header stand above the others
            for (; first < c.groups.size() && c.groups[first].bare; ++first)
                v->addWidget(buildGroup(Addr{0, col, int(first)}, cw, false));
            for (size_t gi = first; gi < c.groups.size(); ++gi) {
                split->addWidget(buildGroup(Addr{0, col, int(gi)}, split, false));
                sizes << c.groups[gi].height;
                allSized = allSized && c.groups[gi].height > 0;
            }
            if (allSized)
                split->setSizes(sizes);
            connect(split, &QSplitter::splitterMoved, this, [this, col, split, first] {
                storeSplitter(col, QList<int>(qsizetype(first), 0) + split->sizes());
            });
            v->addWidget(split, 1);
        }
        row->addWidget(cw);
        if (c.left)
            row->addWidget(edge);
        m_colViews.push_back(view);
    }
    layout()->addWidget(m_body);
    m_leftHost->layout()->addWidget(m_leftBody);
    m_leftBody->show();
    updateWidth();

    // Floating groups.
    for (size_t fi = 0; fi < m_floats.size(); ++fi) {
        const Addr a{1, int(fi), 0};
        auto* fw = new FloatWindow(this, int(fi), m_win);
        auto* v = new QVBoxLayout(fw);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        auto* title = new FloatTitle(this, a, fw);
        v->addWidget(title);
        const bool bare = m_floats[fi].group.bare;
        if (Look::light()) {
            auto* th = new QHBoxLayout(title);
            th->setContentsMargins(0, 0, 1, 0);
            th->addStretch();
            auto* close = new HeaderButton(6, "Close", title);
            connect(close, &QToolButton::clicked, this, [this, a] {
                if (const Group* g = groupAt_const(a))
                    for (const QString& n : QStringList(g->panels))
                        removeFromModel(n);
                cleanup();
                scheduleRebuild();
                changed();
            });
            th->addWidget(close);
        }
        v->addWidget(buildGroup(a, fw, false), 1);
        if (Look::light() && !bare) {
            // The corner sizes the window without taking a row of its own.
            auto* grip = new CornerGrip(fw);
            grip->show();
        } else if (!Look::light()) {
            auto* bottom = new QHBoxLayout;
            bottom->setContentsMargins(0, 0, 0, 0);
            bottom->addStretch();
            bottom->addWidget(new QSizeGrip(fw));
            v->addLayout(bottom);
        }
        if (bare) {
            fw->adjustSize();
            m_floats[fi].geom.setSize(fw->sizeHint());
        }
        fw->setFading(Look::light());
        fw->setGeometry(m_floats[fi].geom);
        fw->ready();
        if (!m_suspended)
            fw->show();
        m_floatWindows.push_back(fw);
    }
    placeFloats();

    if (flyCol >= 0 && flyCol < int(m_cols.size()) && m_cols[size_t(flyCol)].iconic &&
        flyGroup < int(m_cols[size_t(flyCol)].groups.size()))
        openFlyout(flyCol, flyGroup);
}

void PanelArea::updateWidth()
{
    int total[2] = {0, 0};
    for (const Column& c : m_cols)
        total[c.left ? 1 : 0] += edgeW() + (c.iconic ? c.iconWidth : shownWidth(c.width));
    setFixedWidth(std::max(1, total[0]));
    m_leftHost->setFixedWidth(std::max(1, total[1]));
    updateGeometry();
    // Nothing on this side: no strip along the edge of the window either.
    if (auto* dock = qobject_cast<QWidget*>(parentWidget()); dock && !Look::standard() && !m_suspended)
        dock->setVisible(total[0] > 0);
}

// ---------------------------------------------------------------- floating windows that keep to a corner

QRect PanelArea::workRect() const
{
    const QWidget* c = m_win->centralWidget();
    return c ? QRect(c->mapToGlobal(QPoint(0, 0)), c->size()) : m_win->geometry();
}

void PanelArea::placeFloats()
{
    const QRect w = workRect();
    for (size_t i = 0; i < m_floats.size(); ++i) {
        Floater& f = m_floats[i];
        if (!f.corner)
            continue;
        QRect g = f.geom;
        const bool right = f.corner == 2 || f.corner == 4, bottom = f.corner >= 3;
        g.moveTo(right ? w.right() + 1 - f.off.x() - g.width() : w.left() + f.off.x(),
                 bottom ? w.bottom() + 1 - f.off.y() - g.height() : w.top() + f.off.y());
        f.geom = g;
        if (i < m_floatWindows.size() && m_floatWindows[i] && m_floatWindows[i]->geometry() != g)
            m_floatWindows[i]->setGeometry(g);
    }
}

void PanelArea::keepFloat(int index)
{
    if (index < 0 || index >= int(m_floats.size()) || !m_floats[size_t(index)].corner)
        return;
    Floater& f = m_floats[size_t(index)];
    const QRect w = workRect(), g = f.geom;
    const bool right = g.center().x() > w.center().x(), bottom = g.center().y() > w.center().y();
    f.corner = (bottom ? 3 : 1) + (right ? 1 : 0);
    f.off = QPoint(right ? w.right() - g.right() : g.left() - w.left(), bottom ? w.bottom() - g.bottom() : g.top() - w.top());
}

// Krita style: lock, name, float and close.
void PanelArea::addTitleButtons(QHBoxLayout* row, const Addr& a, QWidget* parent)
{
    auto current = [this, a] {
        const Group* g = groupAt_const(a);
        return g ? g->panels.value(g->current) : QString();
    };
    auto* lock = new HeaderButton(1, "Lock Workspace: panels stay where they are", parent);
    lock->setCheckable(true);
    lock->setChecked(m_locked);
    connect(lock, &QToolButton::toggled, this, [this](bool on) { setLocked(on); });
    row->addWidget(lock);
    auto* name = new QLabel(panelTitle(current()), parent);
    name->setObjectName("PanelTitleName");
    name->setAttribute(Qt::WA_TransparentForMouseEvents);
    row->addWidget(name);
    row->addWidget(new GroupGrip(this, a, false, parent), 1);
    if (a.kind == 0) {
        auto* flt = new HeaderButton(2, "Float", parent);
        connect(flt, &QToolButton::clicked, this, [this, current] { floatPanel(current()); });
        row->addWidget(flt);
    }
    auto* close = new HeaderButton(3, "Close", parent);
    connect(close, &QToolButton::clicked, this, [this, current] { closePanel(current()); });
    row->addWidget(close);
}

// A group: tab row (tabs, empty grip area, optional », ≡) over the current panel, which sits in a
// scroll area so a short column never forces the window taller.
QWidget* PanelArea::buildGroup(const Addr& a, QWidget* parent, bool flyout)
{
    Group* g = groupAt(a);
    auto* w = new QWidget(parent);
    w->setObjectName("PanelGroup");
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    auto* header = new QWidget(w);
    header->setObjectName("PanelGroupHeader");
    header->setFixedHeight(tabRowH());
    auto* h = new QHBoxLayout(header);
    h->setContentsMargins(0, 0, 2, 0);
    h->setSpacing(0);
    auto* tabs = new PanelTabBar(this, a, header);
    for (const QString& n : g->panels) {
        if (look() == UiStyle::Gimp) {
            const int i = tabs->addTab(m_panels[n].icon, QString());
            tabs->setTabToolTip(i, n);
        } else {
            tabs->addTab(panelTitle(n));
        }
    }
    tabs->setIconSize(QSize(Theme::touch(18), Theme::touch(18)));
    if (look() == UiStyle::Affinity || look() == UiStyle::Krita) { // (many names in a narrow column)
        QFont f = tabs->font();
        f.setPixelSize(std::max(11, QFontInfo(f).pixelSize() - 1));
        tabs->setFont(f);
        tabs->setElideMode(Qt::ElideNone);
    }
    tabs->setCurrentIndex(g->current);
    if (look() == UiStyle::Affinity) {
        auto* grip = new GroupGrip(this, a, false, header);
        grip->setFixedWidth(20);
        grip->setCursor(Qt::SizeAllCursor);
        h->addWidget(grip);
        h->setContentsMargins(0, 0, 3, 0);
    }
    h->addWidget(tabs, 0);
    h->addWidget(new GroupGrip(this, a, false, header), 1);
    if (flyout) {
        auto* fold = smallButton(QString::fromUtf8("\u00bb"), "Collapse to Icons", header);
        connect(fold, &QToolButton::clicked, this, [this] { closeFlyout(); });
        h->addWidget(fold);
    }
    QToolButton* menu = look() == UiStyle::Gimp ? new HeaderButton(4, "Panel menu", header)
                        : look() == UiStyle::Affinity ? new HeaderButton(5, "Panel menu", header)
                                                      : smallButton(QString::fromUtf8("\u2261"), "Panel menu", header);
    if (look() == UiStyle::Krita)
        menu->hide(); // (a right-click on the title row has it)
    connect(menu, &QToolButton::clicked, this, [this, a, menu] { groupMenu(a, menu->mapToGlobal(QPoint(0, menu->height()))); });
    h->addWidget(menu);
    v->addWidget(header);
    const bool single = g->panels.size() < 2;
    if (g->bare || (look() == UiStyle::Krita && single) || (Look::light() && a.kind == 1 && single))
        header->hide();
    if (look() == UiStyle::Krita && !g->bare) {
        auto* title = new QWidget(w);
        title->setObjectName("PanelTitleRow");
        title->setFixedHeight(Theme::touch(21));
        auto* th = new QHBoxLayout(title);
        th->setContentsMargins(1, 0, 1, 0);
        th->setSpacing(4);
        addTitleButtons(th, a, title);
        title->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(title, &QWidget::customContextMenuRequested, this, [this, a, title](const QPoint& p) { groupMenu(a, title->mapToGlobal(p)); });
        v->addWidget(title);
    }
    if (g->bare) {
        // Always as tall as its panel.
        if (QWidget* content = m_panels[g->panels.value(0)].widget) {
            v->addWidget(content);
            content->show();
        }
        m_groupViews.push_back({a, w, header});
        return w;
    }
    auto* scroll = new PanelClip(w);
    if (QWidget* content = m_panels[g->panels.value(g->current)].widget)
        scroll->setContent(content);
    v->addWidget(scroll, 1);
    connect(tabs, &QTabBar::currentChanged, this, [this, a](int i) {
        if (i >= 0)
            setCurrent(a, i);
    });
    m_groupViews.push_back({a, w, header});
    return w;
}

// ---------------------------------------------------------------- interaction

void PanelArea::setCurrent(const Addr& a, int tab)
{
    Group* g = groupAt(a);
    if (!g || tab < 0 || tab >= g->panels.size())
        return;
    g->current = tab;
    // Swap the shown panel in every view of this group (column, flyout or floating window).
    for (const GroupView& gv : m_groupViews) {
        if (!(gv.addr == a) || !gv.w)
            continue;
        auto* scroll = static_cast<PanelClip*>(gv.w->findChild<QWidget*>("PanelScroll", Qt::FindDirectChildrenOnly));
        QWidget* want = m_panels[g->panels[tab]].widget;
        if (scroll && scroll->content() != want) {
            if (QWidget* old = scroll->take())
                old->setParent(m_holder);
            scroll->setContent(want);
        }
        if (auto* name = gv.w->findChild<QLabel*>("PanelTitleName"))
            name->setText(panelTitle(g->panels[tab]));
        if (a.kind == 1 && gv.w->parentWidget())
            gv.w->parentWidget()->update(); // the floating window's title
        if (auto* tabs = gv.header ? gv.header->findChild<QTabBar*>() : nullptr) {
            QSignalBlocker b(tabs);
            tabs->setCurrentIndex(tab);
        }
    }
    // Icon checks follow the flyout's tab.
    for (const ColumnView& cv : m_colViews)
        for (const auto& block : cv.blocks)
            if (block)
                for (QToolButton* b : block->findChildren<QToolButton*>()) {
                    const QStringList k = b->property("pepFly").toString().split(':');
                    if (k.size() == 3)
                        b->setChecked(m_flyout && k[0].toInt() == m_flyCol && k[1].toInt() == m_flyGroup &&
                                      k[2].toInt() == groupAt(Addr{0, m_flyCol, m_flyGroup})->current);
                }
    changed();
}

void PanelArea::groupMenu(const Addr& a, const QPoint& globalPos)
{
    Group* g = groupAt(a);
    if (!g)
        return;
    const QString current = g->panels.value(g->current);
    const QStringList all = g->panels;
    QMenu menu;
    // Panels can add their own commands (a public slot fillPanelMenu(QMenu*)).
    if (QWidget* w = content(current)) {
        QObject* target = w;
        if (w->metaObject()->indexOfMethod("fillPanelMenu(QMenu*)") < 0)
            for (QWidget* c : w->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
                if (c->metaObject()->indexOfMethod("fillPanelMenu(QMenu*)") >= 0)
                    target = c;
        if (target->metaObject()->indexOfMethod("fillPanelMenu(QMenu*)") >= 0)
            QMetaObject::invokeMethod(target, "fillPanelMenu", Qt::DirectConnection, Q_ARG(QMenu*, &menu));
    }
    menu.addAction("Close", [this, current] { closePanel(current); });
    menu.addAction("Close Tab Group", [this, all] {
        for (const QString& n : all)
            removeFromModel(n);
        cleanup();
        scheduleRebuild();
        changed();
    });
    if (a.kind == 0 && !m_cols[size_t(a.col)].iconic) {
        menu.addSeparator();
        const int col = a.col;
        menu.addAction("Collapse to Icons", [this, col] { toggleColumn(col); });
    }
    menu.exec(globalPos);
}

void PanelArea::toggleColumn(int col)
{
    if (col < 0 || col >= int(m_cols.size()))
        return;
    closeFlyout();
    m_cols[size_t(col)].iconic = !m_cols[size_t(col)].iconic;
    scheduleRebuild();
    changed();
}

void PanelArea::resizeColumn(int col, int dx)
{
    if (col < 0 || col >= int(m_cols.size()) || col >= int(m_colViews.size()))
        return;
    Column& c = m_cols[size_t(col)];
    // The edge is on the column's left: dragging left makes it wider. (Columns on the window's left: the other way.)
    if (c.left)
        dx = -dx;
    if (c.iconic) {
        c.iconWidth = std::clamp(c.iconWidth - dx, Theme::touch(36), 240);
        const bool names = c.iconWidth >= 80;
        if (QWidget* w = m_colViews[size_t(col)].w) {
            w->setFixedWidth(c.iconWidth);
            for (QToolButton* b : w->findChildren<QToolButton*>())
                if (b->objectName() == "PanelIconButton")
                    b->setToolButtonStyle(names ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonIconOnly);
        }
    } else {
        c.width = std::clamp(c.width - dx, 180, 900);
        if (QWidget* w = m_colViews[size_t(col)].w)
            w->setFixedWidth(shownWidth(c.width));
    }
    updateWidth();
    positionFlyout();
}

void PanelArea::storeSplitter(int col, const QList<int>& sizes)
{
    if (col < 0 || col >= int(m_cols.size()))
        return;
    auto& groups = m_cols[size_t(col)].groups;
    for (int i = 0; i < sizes.size() && i < int(groups.size()); ++i)
        groups[size_t(i)].height = sizes[i];
    changed();
}

void PanelArea::storeFloatGeometry(int index, const QRect& r)
{
    if (index < 0 || index >= int(m_floats.size()))
        return;
    Floater& f = m_floats[size_t(index)];
    const bool sized = f.geom.size() != r.size();
    f.geom = r;
    if (sized)
        keepFloat(index); // (its distance to the corner)
}

void PanelArea::storeFlySize(const QSize& s)
{
    if (Group* g = groupAt(Addr{0, m_flyCol, m_flyGroup}))
        g->flySize = s;
}

// ---------------------------------------------------------------- flyouts

void PanelArea::toggleFlyout(int col, int group, int tab, QWidget* anchor)
{
    Q_UNUSED(anchor);
    Group* g = groupAt(Addr{0, col, group});
    if (!g)
        return;
    if (m_flyout && m_flyCol == col && m_flyGroup == group && g->current == tab) {
        closeFlyout();
        return;
    }
    g->current = tab;
    openFlyout(col, group);
}

void PanelArea::openFlyout(int col, int group)
{
    closeFlyout();
    Group* g = groupAt(Addr{0, col, group});
    if (!g || m_suspended)
        return;
    m_flyCol = col;
    m_flyGroup = group;
    auto* frame = new QWidget(m_win);
    frame->setObjectName("PanelFlyout");
    frame->setAttribute(Qt::WA_NativeWindow); // stays above the canvas window drawn by the graphics card
    frame->setAttribute(Qt::WA_StyledBackground);
    auto* outer = new QHBoxLayout(frame);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto* left = new EdgeGrip(Qt::SizeHorCursor, frame);
    left->setFixedWidth(4);
    outer->addWidget(left);
    auto* v = new QVBoxLayout;
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    outer->addLayout(v, 1);

    QWidget* w = buildGroup(Addr{0, col, group}, frame, true);
    v->addWidget(w, 1);
    auto* bottom = new EdgeGrip(Qt::SizeVerCursor, frame);
    bottom->setFixedHeight(5);
    v->addWidget(bottom);

    QSize size = g->flySize;
    if (!size.isValid()) {
        QSize hint(0, 0); // roomy enough for every tab of the group
        for (const QString& p : g->panels)
            hint = hint.expandedTo(m_panels[p].floatSize);
        size = QSize(std::max(260, hint.width()), std::max(200, hint.height()));
    }
    if (QWidget* c = m_panels[g->panels.value(g->current)].widget)
        size.setWidth(std::max(size.width(), c->minimumSizeHint().width() + 24));
    frame->resize(size);
    left->moved = [this, frame](const QPoint& d) {
        frame->resize(std::clamp(frame->width() - d.x(), 200, 1200), frame->height());
        storeFlySize(frame->size());
        positionFlyout();
    };
    bottom->moved = [this, frame](const QPoint& d) {
        frame->resize(frame->width(), std::clamp(frame->height() + d.y(), 120, 1400));
        storeFlySize(frame->size());
    };
    m_flyout = frame;
    positionFlyout();
    frame->show();
    frame->raise();
    setCurrent(Addr{0, col, group}, g->current); // updates the icon checks
}

void PanelArea::positionFlyout()
{
    if (!m_flyout || m_flyCol < 0 || m_flyCol >= int(m_colViews.size()))
        return;
    const ColumnView& cv = m_colViews[size_t(m_flyCol)];
    if (!cv.w || m_flyGroup >= int(cv.blocks.size()) || !cv.blocks[size_t(m_flyGroup)])
        return;
    const QPoint colTopLeft = cv.w->mapToGlobal(QPoint(0, 0));
    const QPoint blockTop = cv.blocks[size_t(m_flyGroup)]->mapToGlobal(QPoint(0, 0));
    const bool left = m_cols[size_t(m_flyCol)].left;
    QPoint at = m_win->mapFromGlobal(QPoint(left ? colTopLeft.x() + cv.w->width() + edgeW() + 1 : colTopLeft.x() - edgeW() - m_flyout->width() - 1, blockTop.y()));
    const int maxY = m_win->height() - m_flyout->height() - 24;
    at.setY(std::clamp(at.y(), 40, std::max(40, maxY)));
    m_flyout->move(at);
}

void PanelArea::closeFlyout()
{
    if (m_flyout) {
        // Keep the panel content alive: it is shown again elsewhere later.
        for (auto& [name, p] : m_panels)
            if (p.widget && m_flyout->isAncestorOf(p.widget))
                p.widget->setParent(m_holder);
        m_groupViews.erase(std::remove_if(m_groupViews.begin(), m_groupViews.end(),
                                          [this](const GroupView& gv) { return !gv.w || m_flyout->isAncestorOf(gv.w); }),
                           m_groupViews.end());
        m_flyout->hide();
        m_flyout->deleteLater();
        m_flyout = nullptr;
    }
    m_flyCol = -1;
    m_flyGroup = -1;
    for (const ColumnView& cv : m_colViews)
        for (const auto& block : cv.blocks)
            if (block)
                for (QToolButton* b : block->findChildren<QToolButton*>())
                    b->setChecked(false);
}

// ---------------------------------------------------------------- show / close

void PanelArea::showPanel(const QString& name)
{
    if (!m_panels.count(name))
        return;
    Addr a;
    int tab = 0;
    if (locate(name, &a, &tab)) {
        if (a.kind == 0 && m_cols[size_t(a.col)].iconic) {
            groupAt(a)->current = tab;
            openFlyout(a.col, a.group);
            return;
        }
        setCurrent(a, tab);
        if (a.kind == 1 && a.col < int(m_floatWindows.size()) && m_floatWindows[size_t(a.col)]) {
            m_floatWindows[size_t(a.col)]->show();
            m_floatWindows[size_t(a.col)]->raise();
        }
        return;
    }
    if (const auto home = m_homes.find(name); home != m_homes.end())
        for (const QString& other : home->second)
            if (locate(other, &a, &tab) && a.kind == 0 && !m_cols[size_t(a.col)].iconic) {
                if (const auto wide = m_wide.find(name); wide != m_wide.end() && m_win->width() >= 1250) {
                    Column c;
                    c.left = m_cols[size_t(a.col)].left;
                    c.width = wide->second;
                    c.groups.emplace_back();
                    c.groups.back().panels << name;
                    m_cols.insert(m_cols.begin() + a.col, c);
                    rebuild();
                    changed();
                    return;
                }
                Group* g = groupAt(a);
                g->panels << name;
                g->current = int(g->panels.size()) - 1;
                rebuild();
                changed();
                return;
            }
    // Not in the workspace: it opens floating beside the panels.
    Floater f;
    f.group.panels << name;
    const QSize s = m_panels[name].floatSize;
    QPoint at = mapToGlobal(QPoint(-s.width() - 24, 60));
    if (width() <= 1)
        at = m_win->mapToGlobal(QPoint(m_win->width() - s.width() - 40, 100));
    at += QPoint(-24, 24) * int(m_floats.size() % 5);
    if (QScreen* sc = m_win->screen()) {
        const QRect avail = sc->availableGeometry();
        at.setX(std::clamp(at.x(), avail.left(), std::max(avail.left(), avail.right() - s.width())));
        at.setY(std::clamp(at.y(), avail.top(), std::max(avail.top(), avail.bottom() - s.height())));
    }
    f.geom = QRect(at, s);
    m_floats.push_back(f);
    rebuild();
    changed();
}

void PanelArea::closePanel(const QString& name)
{
    Addr a;
    int tab = 0;
    if (!locate(name, &a, &tab))
        return;
    removeFromModel(name);
    cleanup();
    scheduleRebuild();
    changed();
}

bool PanelArea::isPanelOpen(const QString& name) const
{
    Addr a;
    int tab = 0;
    return locate(name, &a, &tab);
}

bool PanelArea::isPanelVisible(const QString& name) const
{
    Addr a;
    int tab = 0;
    if (!locate(name, &a, &tab))
        return false;
    const Group* g = groupAt_const(a);
    if (!g || g->current != tab)
        return false;
    if (a.kind == 0 && m_cols[size_t(a.col)].iconic)
        return m_flyout && m_flyCol == a.col && m_flyGroup == a.group;
    return true;
}

void PanelArea::togglePanel(const QString& name)
{
    Addr a;
    int tab = 0;
    if (!isPanelVisible(name)) {
        showPanel(name);
        return;
    }
    locate(name, &a, &tab);
    if (a.kind == 0 && m_cols[size_t(a.col)].iconic)
        closeFlyout();
    else
        closePanel(name);
}

void PanelArea::setSuspended(bool on)
{
    m_suspended = on;
    if (on)
        closeFlyout();
    for (auto& w : m_floatWindows)
        if (w)
            w->setVisible(!on);
}

// ---------------------------------------------------------------- drag and drop

void PanelArea::startDrag(const Addr& from, int tab, const QPoint& global, const QPoint& hotSpot)
{
    Group* g = groupAt(from);
    if (!g || m_locked)
        return;
    m_drag = DragState();
    m_drag.active = true;
    m_drag.from = from;
    m_drag.tab = tab;
    m_drag.panels = tab < 0 ? g->panels : QStringList{g->panels.value(tab)};
    m_drag.hotSpot = hotSpot;
    m_drag.size = QSize(260, 320);
    if (from.kind == 1 && tab < 0) {
        // Moving a floating window by its title: the window follows the pointer.
        if (from.col < int(m_floatWindows.size()) && m_floatWindows[size_t(from.col)])
            m_drag.hotSpot = global - m_floatWindows[size_t(from.col)]->pos();
        return;
    }
    for (const GroupView& gv : m_groupViews)
        if (gv.addr == from && gv.w)
            m_drag.size = gv.w->size();
    m_ghost->resize(std::min(240, m_drag.size.width()), 26);
    m_ghost->move(global - QPoint(10, 10));
    m_ghost->show();
}

void PanelArea::dragMove(const QPoint& global)
{
    if (!m_drag.active)
        return;
    if (m_drag.from.kind == 1 && m_drag.tab < 0) {
        if (m_drag.from.col < int(m_floatWindows.size()) && m_floatWindows[size_t(m_drag.from.col)])
            m_floatWindows[size_t(m_drag.from.col)]->move(global - m_drag.hotSpot);
    } else {
        m_ghost->move(global - QPoint(10, 10));
    }
    const Drop d = dropAt(global);
    if (d.kind == DropKind::None || d.kind == DropKind::Float)
        m_highlight->hide();
    else
        showHighlight(d.highlight);
}

void PanelArea::dragEnd(const QPoint& global)
{
    if (!m_drag.active)
        return;
    const Drop d = dropAt(global);
    m_highlight->hide();
    m_ghost->hide();
    const DragState drag = m_drag;
    m_drag = DragState();
    const bool movingWindow = drag.from.kind == 1 && drag.tab < 0;
    if (d.kind == DropKind::None || (movingWindow && d.kind == DropKind::Float)) {
        if (movingWindow)
            changed();
        return;
    }
    // Take the panels out (empty groups stay until cleanup so indices hold), then put them in.
    for (const QString& n : drag.panels)
        removeFromModel(n);
    Group moved;
    moved.panels = drag.panels;
    switch (d.kind) {
    case DropKind::Into:
        if (Group* g = groupAt(d.addr)) {
            g->panels << drag.panels;
            g->current = int(g->panels.indexOf(drag.panels.first()));
        }
        break;
    case DropKind::NewGroup: {
        auto& groups = m_cols[size_t(d.addr.col)].groups;
        const int at = std::clamp(d.addr.group, 0, int(groups.size()));
        groups.insert(groups.begin() + at, moved);
        break;
    }
    case DropKind::NewColumn: {
        Column c;
        c.groups.push_back(moved);
        c.width = std::max(220, std::min(400, drag.size.width()));
        if (!m_cols.empty()) // beside the column it was dropped at
            c.left = m_cols[size_t(std::clamp(d.column, 0, int(m_cols.size()) - 1))].left;
        m_cols.insert(m_cols.begin() + std::clamp(d.column, 0, int(m_cols.size())), c);
        break;
    }
    case DropKind::Float: {
        Floater f;
        f.group = moved;
        f.geom = QRect(global - QPoint(20, 10), QSize(std::max(220, drag.size.width()), std::max(160, drag.size.height())));
        m_floats.push_back(f);
        break;
    }
    default:
        break;
    }
    cleanup();
    scheduleRebuild();
    changed();
}

PanelArea::Drop PanelArea::dropAt(const QPoint& p) const
{
    Drop d;
    const bool movingWindow = m_drag.from.kind == 1 && m_drag.tab < 0;
    auto inColumn = [this](const QWidget* w) {
        for (const ColumnView& cv : m_colViews)
            if (cv.w && cv.w->isAncestorOf(w))
                return true;
        return false;
    };
    const bool wholeGroup = m_drag.tab < 0;
    // Flyouts and floating groups sit on top: check them first.
    for (const GroupView& gv : m_groupViews) {
        if (!gv.w || !gv.w->isVisible() || inColumn(gv.w))
            continue;
        if (movingWindow && gv.addr == m_drag.from)
            continue;
        if (const Group* target = groupAt_const(gv.addr); target && target->bare)
            continue;
        const QRect r = globalRect(gv.w);
        if (!r.contains(p))
            continue;
        if (gv.addr == m_drag.from)
            return d;
        d.kind = DropKind::Into;
        d.addr = gv.addr;
        d.highlight = r;
        return d;
    }
    for (size_t ci = 0; ci < m_colViews.size(); ++ci) {
        const ColumnView& cv = m_colViews[ci];
        if (!cv.w || !cv.w->isVisible())
            continue;
        const QRect cr = globalRect(cv.w);
        if (p.y() < cr.top() || p.y() > cr.bottom())
            continue;
        // Left edge (and right edge of the last column): a new column.
        if (p.x() >= cr.left() - edgeW() - 6 && p.x() <= cr.left() + 6) {
            d.kind = DropKind::NewColumn;
            d.column = int(ci);
            d.highlight = QRect(cr.left() - edgeW(), cr.top(), 4, cr.height());
            return d;
        }
        if (ci + 1 == m_colViews.size() && p.x() >= cr.right() - 6 && p.x() <= cr.right() + 6) {
            d.kind = DropKind::NewColumn;
            d.column = int(ci) + 1;
            d.highlight = QRect(cr.right() - 3, cr.top(), 4, cr.height());
            return d;
        }
        if (!cr.contains(p))
            continue;
        const Column& col = m_cols[ci];
        if (col.iconic) {
            for (size_t gi = 0; gi < cv.blocks.size(); ++gi) {
                if (!cv.blocks[gi])
                    continue;
                const QRect br = globalRect(cv.blocks[gi]);
                if (!br.contains(p))
                    continue;
                const Addr a{0, int(ci), int(gi)};
                if (a == m_drag.from && (wholeGroup || col.groups[gi].panels.size() == 1))
                    return d;
                d.kind = DropKind::Into;
                d.addr = a;
                d.highlight = br;
                return d;
            }
            d.kind = DropKind::NewGroup;
            d.addr = Addr{0, int(ci), int(col.groups.size())};
            const QRect last = cv.blocks.empty() || !cv.blocks.back() ? cr : globalRect(cv.blocks.back());
            d.highlight = QRect(cr.left(), last.bottom() + 1, cr.width(), 4);
            return d;
        }
        for (const GroupView& gv : m_groupViews) {
            if (!gv.w || gv.addr.kind != 0 || gv.addr.col != int(ci) || !inColumn(gv.w))
                continue;
            const QRect r = globalRect(gv.w);
            if (!r.contains(p))
                continue;
            if (col.groups[size_t(gv.addr.group)].bare)
                return d; // the tool box keeps its place to itself
            const bool self = gv.addr == m_drag.from;
            const bool selfOnly = self && (wholeGroup || col.groups[size_t(gv.addr.group)].panels.size() == 1);
            const int topZone = std::max(tabRowH() + 16, r.height() / 4);
            if (p.y() < r.top() + tabRowH()) {
                if (selfOnly || self)
                    return d;
                d.kind = DropKind::Into;
                d.addr = gv.addr;
                d.highlight = r;
            } else if (p.y() < r.top() + topZone) {
                if (selfOnly)
                    return d;
                d.kind = DropKind::NewGroup;
                d.addr = Addr{0, int(ci), gv.addr.group};
                d.highlight = QRect(r.left(), r.top() - 3, r.width(), 4);
            } else if (p.y() > r.bottom() - r.height() / 4) {
                if (selfOnly)
                    return d;
                d.kind = DropKind::NewGroup;
                d.addr = Addr{0, int(ci), gv.addr.group + 1};
                d.highlight = QRect(r.left(), r.bottom() - 1, r.width(), 4);
            } else {
                if (self)
                    return d;
                d.kind = DropKind::Into;
                d.addr = gv.addr;
                d.highlight = r;
            }
            return d;
        }
        d.kind = DropKind::NewGroup;
        d.addr = Addr{0, int(ci), int(col.groups.size())};
        d.highlight = QRect(cr.left(), cr.bottom() - 4, cr.width(), 4);
        return d;
    }
    if (globalRect(this).contains(p) || (m_leftHost->isVisible() && globalRect(m_leftHost).contains(p)))
        return d;
    d.kind = DropKind::Float;
    return d;
}

void PanelArea::showHighlight(const QRect& r)
{
    m_highlight->setGeometry(r);
    if (r.width() > 8 && r.height() > 8) {
        // A blue outline: mask out the middle.
        const QRegion outer(0, 0, r.width(), r.height());
        const QRegion inner(3, 3, r.width() - 6, r.height() - 6);
        m_highlight->setMask(outer.subtracted(inner));
    } else {
        m_highlight->clearMask();
    }
    m_highlight->show();
    m_highlight->raise();
}

// ---------------------------------------------------------------- events

bool PanelArea::eventFilter(QObject* o, QEvent* e)
{
    // (The middle of the window also changes when bars and panels around it come and go.)
    if ((e->type() == QEvent::Resize || e->type() == QEvent::Move) && (o == m_win || o == m_win->centralWidget())) {
        QTimer::singleShot(0, this, [this] {
            positionFlyout();
            placeFloats();
        });
        return false;
    }
    if (e->type() == QEvent::MouseButtonPress && m_flyout && !m_drag.active) {
        auto* w = qobject_cast<QWidget*>(o);
        if (!w || w->window() != m_win)
            return false; // popups, dialogs, floating panels
        if (w == m_flyout || m_flyout->isAncestorOf(w) || w == this || isAncestorOf(w) || m_leftHost->isAncestorOf(w))
            return false;
        // A click anywhere else in the window folds the flyout away, like the reference app.
        QTimer::singleShot(0, this, [this] { closeFlyout(); });
    }
    return false;
}
