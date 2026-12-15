#include "WindowFrame.h"

#include <QApplication>
#include <QEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMainWindow>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolButton>
#include <QWindow>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#endif

namespace WindowFrame {

namespace {

bool customFrame()
{
#ifdef Q_OS_WIN
    return qEnvironmentVariableIsEmpty("PEP_NATIVE_TITLEBAR");
#else
    return qEnvironmentVariableIsSet("PEP_CUSTOM_TITLEBAR"); // for trying the look on other systems
#endif
}

// Windows-style caption button: drawn glyph, grey hover, red hover for close.
class CaptionButton : public QToolButton
{
public:
    enum Kind { Minimize, Maximize, Close };
    CaptionButton(Kind kind, QWidget* parent) : QToolButton(parent), m_kind(kind)
    {
        setFixedSize(46, 30);
        setFocusPolicy(Qt::NoFocus);
        setAutoRaise(true);
        setToolTip(kind == Minimize ? "Minimize" : kind == Maximize ? "Maximize" : "Close");
    }
    void setMaximized(bool m) { m_maximized = m; setToolTip(m ? "Restore Down" : "Maximize"); update(); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        const bool hot = underMouse();
        if (hot || isDown())
            p.fillRect(rect(), m_kind == Close ? QColor(isDown() ? 0xf1707a : 0xe81123) : QColor(255, 255, 255, isDown() ? 40 : 24));
        p.setPen(QPen(hot && m_kind == Close ? Qt::white : QColor(0xd8, 0xd8, 0xd8), 1));
        p.setRenderHint(QPainter::Antialiasing, m_kind == Close);
        const QPointF c(width() / 2.0, height() / 2.0);
        switch (m_kind) {
        case Minimize:
            p.drawLine(QPointF(c.x() - 5, c.y() + 0.5), QPointF(c.x() + 5, c.y() + 0.5));
            break;
        case Maximize:
            if (m_maximized) {
                p.drawRect(QRectF(c.x() - 5.5, c.y() - 3.5, 8, 8));
                QPainterPath back;
                back.moveTo(c.x() - 3.5, c.y() - 3.5);
                back.lineTo(c.x() - 3.5, c.y() - 5.5);
                back.lineTo(c.x() + 4.5, c.y() - 5.5);
                back.lineTo(c.x() + 4.5, c.y() + 2.5);
                back.lineTo(c.x() + 2.5, c.y() + 2.5);
                p.drawPath(back);
            } else {
                p.drawRect(QRectF(c.x() - 5.5, c.y() - 5.5, 10, 10));
            }
            break;
        case Close:
            p.drawLine(c + QPointF(-5, -5), c + QPointF(5, 5));
            p.drawLine(c + QPointF(-5, 5), c + QPointF(5, -5));
            break;
        }
    }
    void enterEvent(QEnterEvent* e) override { QToolButton::enterEvent(e); update(); }
    void leaveEvent(QEvent* e) override { QToolButton::leaveEvent(e); update(); }

private:
    Kind m_kind;
    bool m_maximized = false;
};

// Drags the window from the empty part of the menu bar (used where there is no native caption).
class MenuBarDrag : public QObject
{
public:
    explicit MenuBarDrag(QMainWindow* w) : QObject(w), m_window(w) {}
    bool eventFilter(QObject* o, QEvent* e) override
    {
        auto* bar = qobject_cast<QMenuBar*>(o);
        if (!bar)
            return false;
        if (e->type() == QEvent::MouseButtonPress) {
            auto* me = static_cast<QMouseEvent*>(e);
            if (me->button() == Qt::LeftButton && !bar->actionAt(me->position().toPoint())) {
                if (QWindow* wh = m_window->windowHandle())
                    wh->startSystemMove();
                return true;
            }
        } else if (e->type() == QEvent::MouseButtonDblClick) {
            auto* me = static_cast<QMouseEvent*>(e);
            if (!bar->actionAt(me->position().toPoint())) {
                m_window->isMaximized() ? m_window->showNormal() : m_window->showMaximized();
                return true;
            }
        }
        return false;
    }

private:
    QMainWindow* m_window;
};

} // namespace

void install(QMainWindow* window)
{
    QMenuBar* bar = window->menuBar();
    // App icon left of File.
    auto* icon = new QLabel(bar);
    icon->setPixmap(QApplication::windowIcon().pixmap(18, 18));
    icon->setContentsMargins(8, 0, 6, 0);
    icon->setObjectName("TitleIcon");
    bar->setCornerWidget(icon, Qt::TopLeftCorner);
    if (!customFrame())
        return;

    auto* buttons = new QWidget(bar);
    buttons->setObjectName("CaptionButtons");
    auto* lay = new QHBoxLayout(buttons);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    auto* minimize = new CaptionButton(CaptionButton::Minimize, buttons);
    auto* maximize = new CaptionButton(CaptionButton::Maximize, buttons);
    auto* close = new CaptionButton(CaptionButton::Close, buttons);
    maximize->setObjectName("CaptionMaximize");
    lay->addWidget(minimize);
    lay->addWidget(maximize);
    lay->addWidget(close);
    bar->setCornerWidget(buttons, Qt::TopRightCorner);
    QObject::connect(minimize, &QToolButton::clicked, window, &QWidget::showMinimized);
    QObject::connect(maximize, &QToolButton::clicked, window, [window] {
        window->isMaximized() ? window->showNormal() : window->showMaximized();
    });
    QObject::connect(close, &QToolButton::clicked, window, &QWidget::close);
    bar->setMinimumHeight(30);

#ifdef Q_OS_WIN
    // Keep the native frame (resize, snap, shadow, animations) but make the caption client area.
    const HWND hwnd = reinterpret_cast<HWND>(window->winId());
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
#else
    window->setWindowFlag(Qt::FramelessWindowHint, true);
    bar->installEventFilter(new MenuBarDrag(window));
#endif
}

void stateChanged(QMainWindow* window)
{
    if (auto* m = dynamic_cast<CaptionButton*>(window->menuBar()->findChild<QToolButton*>("CaptionMaximize")))
        m->setMaximized(window->isMaximized());
}

bool nativeEvent(QMainWindow* window, const QByteArray& eventType, void* message, qintptr* result)
{
#ifdef Q_OS_WIN
    if (!customFrame() || eventType != "windows_generic_MSG")
        return false;
    MSG* msg = static_cast<MSG*>(message);
    switch (msg->message) {
    case WM_NCCALCSIZE: {
        if (!msg->wParam)
            return false;
        // Remove the caption: the client area covers it. Keep the side and bottom borders.
        auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(msg->lParam);
        const UINT dpi = GetDpiForWindow(msg->hwnd);
        const int fx = GetSystemMetricsForDpi(SM_CXFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        const int fy = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        RECT& r = params->rgrc[0];
        r.left += fx;
        r.right -= fx;
        r.bottom -= fy;
        if (IsZoomed(msg->hwnd))
            r.top += fy; // maximized windows hang over the screen edge by the frame size
        *result = 0;
        return true;
    }
    case WM_NCHITTEST: {
        const LRESULT def = DefWindowProcW(msg->hwnd, msg->message, msg->wParam, msg->lParam);
        if (def != HTCLIENT) {
            *result = def;
            return true;
        }
        POINT pt{GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
        ScreenToClient(msg->hwnd, &pt);
        const UINT dpi = GetDpiForWindow(msg->hwnd);
        const int fy = GetSystemMetricsForDpi(SM_CYFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
        if (!IsZoomed(msg->hwnd) && pt.y >= 0 && pt.y < fy) {
            *result = HTTOP; // the top resize edge sits inside the client area now
            return true;
        }
        // Empty part of the menu bar: caption (drag, double-click to maximize, snap).
        QMenuBar* bar = window->menuBar();
        if (!bar->isVisible())
            return false;
        const qreal scale = window->devicePixelRatioF();
        const QPoint local = bar->mapFrom(window, QPoint(qRound(pt.x / scale), qRound(pt.y / scale)));
        if (!bar->rect().contains(local) || bar->actionAt(local))
            return false;
        for (QWidget* corner : {bar->cornerWidget(Qt::TopRightCorner)})
            if (corner && corner->geometry().contains(local))
                return false;
        *result = HTCAPTION;
        return true;
    }
    default:
        return false;
    }
#else
    Q_UNUSED(window);
    Q_UNUSED(eventType);
    Q_UNUSED(message);
    Q_UNUSED(result);
    return false;
#endif
}

} // namespace WindowFrame
