#include "Theme.h"

#include "Preferences.h"

#include <QApplication>
#include <QFont>
#include <QToolTip>
#include <QPalette>
#include <QRegularExpression>
#include <QStyleFactory>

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
QColor shade(const QColor& c)
{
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
} // namespace

void apply(QApplication& app)
{
    app.setStyle(QStyleFactory::create("Fusion"));
    QFont font = app.font();
    static const double sizes[] = {8.0, 9.0, 10.5};
    font.setPointSizeF(sizes[std::clamp(Preferences::get().uiScale, 0, 2)]);
    app.setFont(font);

    const QColor window(0x32, 0x32, 0x32);
    const QColor base(0x26, 0x26, 0x26);
    const QColor alternate(0x2c, 0x2c, 0x2c);
    const QColor text(0xd8, 0xd8, 0xd8);
    const QColor disabledText(0x78, 0x78, 0x78);
    const QColor button(0x3a, 0x3a, 0x3a);
    const QColor highlight(0x2d, 0x7d, 0xe0);

    QPalette p;
    p.setColor(QPalette::Window, shade(window));
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, shade(base));
    p.setColor(QPalette::AlternateBase, shade(alternate));
    p.setColor(QPalette::ToolTipBase, QColor(0x1e, 0x1e, 0x1e));
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::PlaceholderText, disabledText);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, shade(button));
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::BrightText, Qt::white);
    p.setColor(QPalette::Highlight, highlight);
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::Link, highlight.lighter(130));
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

    app.setStyleSheet(shadeSheet(R"(
        QMainWindow::separator { background: #1e1e1e; width: 3px; height: 3px; }
        QMenuBar { background: #2b2b2b; border-bottom: 1px solid #1e1e1e; }
        QMenuBar::item { padding: 4px 9px; background: transparent; }
        QMenuBar::item:selected { background: #454545; }
        QMenu { background: #2b2b2b; border: 1px solid #1a1a1a; padding: 4px 0; }
        QMenu::item { padding: 4px 28px 4px 22px; }
        QMenu::item:selected { background: #2d7de0; color: white; }
        QMenu::item:disabled { color: #6c6c6c; }
        QMenu::separator { height: 1px; background: #3e3e3e; margin: 4px 8px; }

        QToolBar { background: #323232; border: none; spacing: 2px; padding: 2px; }
        QToolBar#OptionsBar { border-bottom: 1px solid #1e1e1e; padding: 3px 6px; spacing: 6px; }
        QToolBar#ToolBox { border-right: 1px solid #1e1e1e; padding: 4px 3px; }
        QToolBar#ToolBox QToolButton { border-radius: 3px; padding: 3px; margin: 0; }
        QToolBar#ToolBox QToolButton:hover { background: #454545; }
        QToolBar#ToolBox QToolButton:checked { background: #1d1d1d; border: 1px solid #555; }

        QDockWidget { color: #d8d8d8; titlebar-close-icon: none; }
        QDockWidget::title { background: #2b2b2b; padding: 4px 6px; border-bottom: 1px solid #1e1e1e; }

        QTabBar::tab { background: #2b2b2b; color: #a8a8a8; padding: 5px 12px; border: 1px solid #1e1e1e;
                       border-bottom: none; margin-right: 1px; }
        QTabBar::tab:selected { background: #3a3a3a; color: #f0f0f0; }
        QTabBar::tab:hover:!selected { background: #333333; }
        QTabWidget::pane { border: none; }

        QStatusBar { background: #2b2b2b; border-top: 1px solid #1e1e1e; color: #b8b8b8; }
        QStatusBar QLabel { padding: 0 8px; }

        QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox { background: #262626; border: 1px solid #1c1c1c;
                       border-radius: 2px; padding: 2px 4px; min-height: 18px; }
        QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus { border: 1px solid #2d7de0; }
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
    )"));
}

} // namespace Theme
