#include "Theme.h"
#include "looks/Icons.h"
#include "looks/Look.h"

#include "Preferences.h"

#include <QApplication>
#include <QFont>
#include <QToolTip>
#include <QPalette>
#include <QProxyStyle>
#include <QRegularExpression>
#include <QStyleFactory>
#include <QEvent>
#include <QWidget>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#endif

#include <algorithm>

namespace Theme {

namespace {
// Brightness offset for the chosen color theme (Preferences > Interface).
int themeOffset()
{
    static const int offsets[] = {-14, 0, 20, 40};
    return offsets[std::clamp(Preferences::get().theme, 0, 3)];
}

// Shift the dark grays (backgrounds, borders) of the UI; light grays (text) stay as they are.
// The other workspace styles bring their own colors (Look), which know the theme already.
QColor shade(const QColor& c)
{
    if (!Look::standard())
        return Look::ui(c);
    if (c.red() != c.green() || c.green() != c.blue() || c.red() >= 0x70)
        return c;
    const int v = std::clamp(c.red() + themeOffset(), 0, 255);
    return QColor(v, v, v);
}

QString shadeSheet(QString sheet)
{
    static const QRegularExpression hex("#([0-9a-fA-F]{6}|[0-9a-fA-F]{3})\\b");
    QString out;
    qsizetype last = 0;
    auto it = hex.globalMatch(sheet);
    while (it.hasNext()) {
        const auto m = it.next();
        out += sheet.mid(last, m.capturedStart() - last);
        out += shade(QColor(m.captured(0))).name();
        last = m.capturedEnd();
    }
    out += sheet.mid(last);
    return out;
}
// Windows: dark title bars on every window (Windows 10 1809 and later; ignored elsewhere).
class DarkTitleBars : public QObject
{
public:
    using QObject::QObject;
    bool eventFilter(QObject* o, QEvent* e) override
    {
        if (e->type() == QEvent::WinIdChange || e->type() == QEvent::Show) {
            auto* w = qobject_cast<QWidget*>(o);
            if (w && w->isWindow())
                darkTitleBar(w);
        }
        // Widgets with a style sheet of their own: in the colors of the workspace style.
        if (e->type() == QEvent::Polish || e->type() == QEvent::StyleChange) {
            if (auto* w = qobject_cast<QWidget*>(o))
                Look::adoptSheet(w);
        }
        return false;
    }
};
// Fusion with flat message pictures and no little pictures on dialog buttons.
class FlatStyle : public QProxyStyle
{
public:
    FlatStyle() : QProxyStyle(QStyleFactory::create("Fusion")) {}
    QIcon standardIcon(StandardPixmap which, const QStyleOption* option, const QWidget* widget) const override
    {
        switch (which) {
        case SP_MessageBoxInformation: return Icons::get(":/icons/msg-info.svg");
        case SP_MessageBoxQuestion: return Icons::get(":/icons/msg-question.svg");
        case SP_MessageBoxWarning: return Icons::get(":/icons/msg-warning.svg");
        case SP_MessageBoxCritical: return Icons::get(":/icons/msg-critical.svg");
        default: return QProxyStyle::standardIcon(which, option, widget);
        }
    }
    int styleHint(StyleHint hint, const QStyleOption* option, const QWidget* widget, QStyleHintReturn* data) const override
    {
        if (hint == SH_DialogButtonBox_ButtonsHaveIcons)
            return 0;
        return QProxyStyle::styleHint(hint, option, widget, data);
    }
};
} // namespace

void darkTitleBar(QWidget* w)
{
#ifdef Q_OS_WIN
    // The light theme and the light workspace style keep a light title bar.
    const BOOL on = !Look::light() && Preferences::get().theme < 3 ? TRUE : FALSE;
    const int state = on ? 1 : 2;
    if (!w || !w->testAttribute(Qt::WA_WState_Created) || w->property("pepDarkTitle").toInt() == state)
        return;
    const HWND hwnd = reinterpret_cast<HWND>(w->effectiveWinId()); // (winId() would tie a window of its own to it for good)
    // 20 = DWMWA_USE_IMMERSIVE_DARK_MODE (19 on Windows 10 before 20H1).
    if (FAILED(DwmSetWindowAttribute(hwnd, 20, &on, sizeof(on))))
        DwmSetWindowAttribute(hwnd, 19, &on, sizeof(on));
    w->setProperty("pepDarkTitle", state);
#else
    Q_UNUSED(w);
#endif
}

int touch(int px)
{
    return Preferences::get().touchUi ? int(px * 1.45 + 0.5) : px;
}

void apply(QApplication& app)
{
    static DarkTitleBars* filter = nullptr;
    if (!filter) {
        filter = new DarkTitleBars(&app);
        app.installEventFilter(filter);
    }
    app.setStyle(new FlatStyle);
    QFont font = app.font();
    static const double sizes[] = {8.0, 9.0, 10.5};
    font.setPointSizeF(sizes[std::clamp(Preferences::get().uiScale, 0, 2)]);
    app.setFont(font);

    const QColor window(0x32, 0x32, 0x32);
    const QColor base(0x26, 0x26, 0x26);
    const QColor alternate(0x2c, 0x2c, 0x2c);
    const QColor text = Look::text();
    const QColor disabledText = Look::light() ? QColor(0x90, 0x90, 0x90) : QColor(0x78, 0x78, 0x78);
    const QColor button(0x3a, 0x3a, 0x3a);
    const QColor highlight = Look::accent();

    QPalette p;
    p.setColor(QPalette::Window, shade(window));
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, shade(base));
    p.setColor(QPalette::AlternateBase, shade(alternate));
    p.setColor(QPalette::ToolTipBase, Look::light() ? QColor(Qt::white) : QColor(0x1e, 0x1e, 0x1e));
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::PlaceholderText, disabledText);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, shade(button));
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::BrightText, Look::light() ? Qt::black : Qt::white);
    p.setColor(QPalette::Highlight, highlight);
    p.setColor(QPalette::HighlightedText, Look::accentText());
    p.setColor(QPalette::Link, Look::light() ? highlight : Look::standard() ? highlight.lighter(130) : QColor(0x57, 0x97, 0xe6));
    p.setColor(QPalette::Light, shade(QColor(0x48, 0x48, 0x48)));
    p.setColor(QPalette::Midlight, shade(QColor(0x40, 0x40, 0x40)));
    p.setColor(QPalette::Mid, shade(QColor(0x2a, 0x2a, 0x2a)));
    p.setColor(QPalette::Dark, shade(QColor(0x20, 0x20, 0x20)));
    p.setColor(QPalette::Shadow, shade(QColor(0x14, 0x14, 0x14)));
    p.setColor(QPalette::Disabled, QPalette::Text, disabledText);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, disabledText);
    p.setColor(QPalette::Disabled, QPalette::WindowText, disabledText);
    app.setPalette(p);
    QToolTip::setPalette(p);

    QString sheet = QStringLiteral(R"(
        QMainWindow::separator { background: #1e1e1e; width: 3px; height: 3px; }
        QMenuBar { background: #2b2b2b; border-bottom: 1px solid #1e1e1e; }
        QMenuBar::item { padding: 7px 9px; background: transparent; }
        QMenuBar::item:selected { background: #454545; }
        QMenu { background: #2b2b2b; border: 1px solid #1a1a1a; padding: 4px 0; }
        QMenu::item { padding: 4px 28px 4px 22px; }
        QMenu::item:selected { background: #2d7de0; color: white; }
        QMenu::item:disabled { color: #6c6c6c; }
        QMenu::separator { height: 1px; background: #3e3e3e; margin: 4px 8px; }

        QToolBar { background: #323232; border: none; spacing: 2px; padding: 2px; }
        QToolBar#OptionsBar { border-bottom: 1px solid #1e1e1e; padding: 3px 6px; spacing: 6px; }
        QWidget#PanelStripHeader { background: #252525; }
        QToolButton#PanelStripArrow { font-size: 11px; color: #b8b8b8; border: none; padding: 0; }
        QToolButton#PanelStripArrow:hover { color: white; }
        QWidget#PanelColumnEdge { background: #1e1e1e; }
        QWidget#PanelColumn, QWidget#PanelIconColumn { background: #262626; }
        QWidget#PanelGroup { background: #323232; }
        QWidget#PanelGroupHeader { background: #282828; }
        QWidget#PanelScroll { background: #323232; }
        QTabBar#PanelTabs::tab { padding: 4px 7px; border: none; margin-right: 0; background: transparent; color: #a0a0a0; }
        QTabBar#PanelTabs::tab:selected { background: #323232; color: #f0f0f0; }
        QTabBar#PanelTabs::tab:hover:!selected { color: #dcdcdc; }
        QToolButton#PanelHeaderButton { border: none; color: #b0b0b0; font-size: 13px; padding: 0; }
        QToolButton#PanelHeaderButton:hover { color: white; background: #3a3a3a; }
        QToolButton#PanelIconButton { border: none; border-radius: 2px; padding: 3px; color: #c8c8c8; text-align: left; }
        QToolButton#PanelIconButton:hover { background: #3a3a3a; }
        QToolButton#PanelIconButton:checked { background: #474747; color: white; }
        QWidget#PanelFlyout { background: #323232; border: 1px solid #141414; }
        QToolBar#ToolBox { border-right: 1px solid #1e1e1e; padding: 0px 1px; }
        QToolBar#ToolBox QToolButton#ToolBoxHeader { font-size: 11px; color: #b8b8b8; padding: 0px 4px; border: none; border-radius: 0; background: #252525; text-align: left; }
        QToolBar#ToolBox QToolButton#ToolBoxHeader:hover { color: white; background: #303030; }
        QToolBar#ToolBox QToolButton { border-radius: 3px; padding: 2px; margin: 0; }
        QToolBar#ToolBox QToolButton:hover { background: #454545; }
        QToolBar#ToolBox QToolButton:checked { background: #1d1d1d; border: 1px solid #555; }

        QDockWidget { color: #d8d8d8; titlebar-close-icon: none; }
        QDockWidget::title { background: #2b2b2b; padding: 4px 6px; border-bottom: 1px solid #1e1e1e; }

        QTabBar::tab { background: #2b2b2b; color: #a8a8a8; padding: 5px 12px; border: 1px solid #1e1e1e;
                       border-bottom: none; margin-right: 1px; }
        QTabBar::tab:selected { background: #3a3a3a; color: #f0f0f0; }
        QTabBar::tab:hover:!selected { background: #333333; }
        QTabWidget::pane { border: none; }
        QTabBar::close-button { image: url(:/icons/tab-close.svg); subcontrol-position: right; margin: 1px; }
        QTabBar::close-button:hover { image: url(:/icons/tab-close-hover.svg); background: #555555; border-radius: 2px; }
        QTabWidget#DocumentTabs > QTabBar::tab { background: #262626; color: #9a9a9a; padding: 6px 10px 6px 12px;
                       border: none; border-right: 1px solid #1a1a1a; margin-right: 0; }
        QTabWidget#DocumentTabs > QTabBar::tab:selected { background: #424242; color: #f2f2f2; }
        QTabWidget#DocumentTabs > QTabBar::tab:hover:!selected { background: #2f2f2f; }
        QTabWidget#DocumentTabs > QTabBar { background: #1e1e1e; }
        QToolButton#BarIconButton { border: none; border-radius: 3px; padding: 3px; }
        QToolButton#BarIconButton:hover { background: #454545; }
        QToolButton#BarIconButton::menu-indicator { image: none; }

        QStatusBar { background: #2b2b2b; border-top: 1px solid #1e1e1e; color: #b8b8b8; }
        QStatusBar QLabel { padding: 0 8px; }

        QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox { background: #262626; border: 1px solid #1c1c1c;
                       border-radius: 2px; padding: 2px 4px; min-height: 18px; }
        QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus { border: 1px solid #2d7de0; }
        QComboBox::drop-down { subcontrol-origin: border; subcontrol-position: center right; width: 18px; border: none; background: transparent; }
        QComboBox::down-arrow { image: url(:/icons/ui-down.svg); width: 10px; height: 10px; }
        QComboBox::down-arrow:disabled { image: url(:/icons/ui-down-off.svg); }
        QSpinBox::up-button, QDoubleSpinBox::up-button { subcontrol-origin: border; subcontrol-position: top right; width: 16px; border: none; background: transparent; }
        QSpinBox::down-button, QDoubleSpinBox::down-button { subcontrol-origin: border; subcontrol-position: bottom right; width: 16px; border: none; background: transparent; }
        QSpinBox::up-button:hover, QDoubleSpinBox::up-button:hover, QSpinBox::down-button:hover, QDoubleSpinBox::down-button:hover { background: #404040; }
        QSpinBox::up-arrow, QDoubleSpinBox::up-arrow { image: url(:/icons/ui-up.svg); width: 9px; height: 9px; }
        QSpinBox::down-arrow, QDoubleSpinBox::down-arrow { image: url(:/icons/ui-down.svg); width: 9px; height: 9px; }
        QSpinBox::up-arrow:disabled, QDoubleSpinBox::up-arrow:disabled { image: url(:/icons/ui-up-off.svg); }
        QSpinBox::down-arrow:disabled, QDoubleSpinBox::down-arrow:disabled { image: url(:/icons/ui-down-off.svg); }
        QCheckBox::indicator, QRadioButton::indicator, QGroupBox::indicator, QAbstractItemView::indicator { width: 11px; height: 11px;
                       border: 1px solid #8a8a8a; border-radius: 2px; background: #262626; }
        QRadioButton::indicator { border-radius: 6px; }
        QCheckBox::indicator:hover, QRadioButton::indicator:hover { border-color: #c4c4c4; }
        QCheckBox::indicator:checked, QGroupBox::indicator:checked, QAbstractItemView::indicator:checked { image: url(:/icons/ui-check.svg); background: #4a4a4a; }
        QCheckBox::indicator:indeterminate, QAbstractItemView::indicator:indeterminate { image: url(:/icons/ui-check-part.svg); background: #4a4a4a; }
        QRadioButton::indicator:checked { image: url(:/icons/ui-dot.svg); background: #4a4a4a; }
        QCheckBox::indicator:disabled, QRadioButton::indicator:disabled { border-color: #5a5a5a; }
        QCheckBox::indicator:checked:disabled { image: url(:/icons/ui-check-off.svg); background: #333333; }
        QRadioButton::indicator:checked:disabled { image: url(:/icons/ui-dot-off.svg); background: #333333; }
        QPushButton:disabled { color: #787878; background: #3a3a3a; }
        QHeaderView::section { background: #2e2e2e; color: #c4c4c4; border: none; border-right: 1px solid #1e1e1e; border-bottom: 1px solid #1e1e1e; padding: 4px 6px; }
        QPushButton { background: #444; border: 1px solid #1c1c1c; border-radius: 3px; padding: 4px 14px; }
        QPushButton:hover { background: #4e4e4e; }
        QPushButton:pressed { background: #383838; }
        QPushButton:default { border: 1px solid #2d7de0; }
        QToolTip { color: #ececec; background-color: #1e1e1e; border: 1px solid #5a5a5a; padding: 3px; }
        QScrollBar:vertical { background: #2a2a2a; width: 12px; }
        QScrollBar:horizontal { background: #2a2a2a; height: 12px; }
        QScrollBar::handle { background: #505050; border-radius: 4px; margin: 2px; min-height: 24px; min-width: 24px; }
        QScrollBar::handle:hover { background: #5e5e5e; }
        QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
        QScrollBar::add-page, QScrollBar::sub-page { background: none; }
        QSlider::groove:horizontal { height: 4px; background: #1e1e1e; border-radius: 2px; }
        QSlider::handle:horizontal { background: #c8c8c8; width: 10px; margin: -5px 0; border-radius: 5px; }
    )");
    if (Preferences::get().touchUi)
        sheet += R"(
        QMenuBar::item { padding: 11px 14px; }
        QMenu::item { padding: 10px 34px 10px 28px; }
        QTabBar#PanelTabs::tab { padding: 9px 11px; }
        QTabBar::tab { padding: 9px 16px; }
        QTabWidget#DocumentTabs > QTabBar::tab { padding: 10px 14px 10px 16px; }
        QToolButton#PanelIconButton { padding: 5px; }
        QToolButton#BarIconButton { padding: 8px; }
        QToolBar#OptionsBar QToolButton { padding: 6px; }
        QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox { min-height: 28px; }
        QPushButton { padding: 9px 18px; }
        QCheckBox::indicator, QRadioButton::indicator { width: 20px; height: 20px; }
        QRadioButton::indicator { border-radius: 11px; }
        QComboBox::drop-down { width: 26px; }
        QSpinBox::up-button, QDoubleSpinBox::up-button, QSpinBox::down-button, QDoubleSpinBox::down-button { width: 26px; }
        QScrollBar:vertical { width: 20px; }
        QScrollBar:horizontal { height: 20px; }
        QScrollBar::handle { min-height: 44px; min-width: 44px; }
        QSlider::groove:horizontal { height: 6px; }
        QSlider::handle:horizontal { width: 20px; margin: -8px 0; border-radius: 10px; }
        QAbstractItemView::item { min-height: 28px; }
        )";
    if (Look::standard()) {
        app.setStyleSheet(shadeSheet(sheet));
    } else {
        app.setStyleSheet(Look::sheet(sheet) + Look::extraSheet());
    }
    Look::adoptAll();
}

} // namespace Theme
