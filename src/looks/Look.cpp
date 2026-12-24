#include "looks/Look.h"

#include "Preferences.h"
#include "UiStyle.h"

#include <QApplication>
#include <QHash>
#include <QRegularExpression>
#include <QVariant>
#include <QWidget>

#include <algorithm>
#include <vector>

namespace Look {

namespace {

struct Stop {
    int from, to;
};

// Standard gray -> the style's gray, straight lines in between (measured on screenshots of each program).
const std::vector<Stop>& ramp(int style)
{
    static const std::vector<Stop> gimp = {{0x00, 0x00}, {0x14, 0x1c}, {0x1e, 0x26}, {0x26, 0x24}, {0x2b, 0x3c}, {0x32, 0x3c}, {0x3a, 0x47},
                                           {0x4a, 0x55}, {0x5a, 0x66}, {0x8a, 0x92}, {0xd8, 0xdc}, {0xff, 0xff}};
    static const std::vector<Stop> krita = {{0x00, 0x00}, {0x14, 0x2f}, {0x1e, 0x36}, {0x26, 0x38}, {0x2b, 0x47}, {0x32, 0x47}, {0x3a, 0x4d},
                                            {0x4a, 0x5c}, {0x5a, 0x69}, {0x8a, 0x98}, {0xd8, 0xd2}, {0xff, 0xff}};
    static const std::vector<Stop> affinity = {{0x00, 0x00}, {0x14, 0x0d}, {0x1e, 0x1b}, {0x26, 0x1f}, {0x2b, 0x28}, {0x32, 0x36}, {0x3a, 0x42},
                                               {0x4a, 0x50}, {0x5a, 0x60}, {0x8a, 0x90}, {0xd8, 0xe0}, {0xff, 0xff}};
    // Light: fields are the brightest, lines darker than what they part, text dark.
    static const std::vector<Stop> paintNet = {{0x00, 0x9a}, {0x14, 0xa4}, {0x1e, 0xc4}, {0x22, 0xe6}, {0x26, 0xff}, {0x2b, 0xf0}, {0x32, 0xf0},
                                               {0x3a, 0xe4}, {0x4a, 0xd0}, {0x5a, 0xa8}, {0x6e, 0x98}, {0x8a, 0x70}, {0xa0, 0x58}, {0xd8, 0x1c}, {0xff, 0x00}};
    switch (style) {
    case UiStyle::Gimp: return gimp;
    case UiStyle::Krita: return krita;
    case UiStyle::Affinity: return affinity;
    default: return paintNet;
    }
}

const QColor kStandardAccent(0x2d, 0x7d, 0xe0);

// Preferences > Interface > Color Theme moves the dark styles a little too.
int offset()
{
    static const int offsets[] = {-14, 0, 14, 28};
    return light() ? 0 : offsets[std::clamp(Preferences::get().theme, 0, 3)];
}

QString swapColors(const QString& text)
{
    static const QRegularExpression hex("#([0-9a-fA-F]{6}|[0-9a-fA-F]{3})\\b");
    QString out;
    qsizetype last = 0;
    for (auto it = hex.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        out += text.mid(last, m.capturedStart() - last) + ui(QColor(m.captured())).name();
        last = m.capturedEnd();
    }
    return out + text.mid(last);
}

} // namespace

int style() { return std::clamp(Preferences::get().uiStyle, 0, UiStyle::kCount - 1); }
bool standard() { return style() == UiStyle::Standard; }
bool light() { return style() == UiStyle::PaintNet; }

QColor accent()
{
    switch (style()) {
    case UiStyle::Gimp: return QColor(0x64, 0x64, 0x64);
    case UiStyle::Krita: return QColor(0x53, 0x72, 0x8e);
    case UiStyle::Affinity: return QColor(0x1d, 0x84, 0xe8);
    case UiStyle::PaintNet: return QColor(0x00, 0x78, 0xd7);
    default: return kStandardAccent;
    }
}

QColor accentText() { return Qt::white; }

QColor ui(const QColor& c)
{
    if (standard())
        return c;
    if (c == kStandardAccent)
        return accent();
    if (!c.isValid() || c.red() != c.green() || c.green() != c.blue())
        return c;
    const auto& r = ramp(style());
    const int v = c.red();
    int to = r.back().to;
    for (size_t i = 1; i < r.size(); ++i)
        if (v <= r[i].from) {
            const Stop &a = r[i - 1], &b = r[i];
            to = a.to + (b.to - a.to) * (v - a.from) / (b.from - a.from);
            break;
        }
    if (v < 0x70)
        to = std::clamp(to + offset(), 0, 255);
    return QColor(to, to, to, c.alpha());
}

QColor window() { return ui(QColor(0x32, 0x32, 0x32)); }
QColor text() { return ui(QColor(0xd8, 0xd8, 0xd8)); }

QColor canvas()
{
    switch (style()) {
    case UiStyle::Gimp: return QColor(0x3c, 0x3c, 0x3c);
    case UiStyle::Krita: return QColor(0x80, 0x80, 0x80);
    case UiStyle::Affinity: return QColor(0x22, 0x22, 0x22);
    case UiStyle::PaintNet: return QColor(0xcf, 0xcf, 0xcf);
    default: return QColor(0x28, 0x28, 0x28);
    }
}

QString sheet(const QString& in)
{
    if (standard() || in.contains(kKeep))
        return in;
    if (!light())
        return swapColors(in);
    // White text only stays white on a strong color.
    QString out;
    static const QRegularExpression ground("background(?:-color)?:\\s*(#[0-9a-fA-F]{6})");
    auto strong = [](const QString& rule) {
        for (auto it = ground.globalMatch(rule); it.hasNext();)
            if (const QColor c(it.next().captured(1)); c.saturation() > 90 && c.lightness() < 170)
                return true;
        return false;
    };
    static const QRegularExpression whiteText("\\bcolor:\\s*white\\b");
    for (const QString& rule : in.split('}')) {
        QString r = rule;
        if (strong(r)) {
            r.replace(QRegularExpression("\\bcolor:\\s*#(fff|ffffff)\\b"), "color: white");
        } else if (!r.contains(kStandardAccent.name()))
            r.replace(whiteText, "color: #ffffff");
        r.replace(":/icons/ui-", ":/looks/paintnet/ui-").replace(":/icons/tab-close", ":/looks/paintnet/tab-close");
        out += swapColors(r) + '}';
    }
    return out.chopped(1);
}

// ---------------------------------------------------------------- widgets with a sheet of their own

void adoptSheet(QWidget* w)
{
    static const char* kIn = "pepSheetIn";
    static const char* kOut = "pepSheetOut";
    const QString now = w->styleSheet();
    if (now.isEmpty())
        return;
    const QVariant out = w->property(kOut);
    const bool ours = out.isValid() && out.toString() == now;
    if (!ours && standard())
        return; // as written
    const QString in = ours ? w->property(kIn).toString() : now;
    const QString want = sheet(in);
    if (want == now) {
        if (!ours) {
            w->setProperty(kIn, in);
            w->setProperty(kOut, want);
        }
        return;
    }
    w->setProperty(kIn, in);
    w->setProperty(kOut, want); // before the change: it comes back here
    w->setStyleSheet(want);
}

void adoptAll()
{
    for (QWidget* w : QApplication::allWidgets())
        adoptSheet(w);
}

Notifier* notifier()
{
    static Notifier n;
    return &n;
}

// ---------------------------------------------------------------- the styles' own rules

QString extraSheet()
{
    switch (style()) {
    case UiStyle::Krita:
        return R"(
        QLabel#TitleText { color: #000000; }
        QMainWindow::separator { background: #474747; width: 6px; height: 6px; }
        QMenuBar { background: #474747; border: none; }
        QMenuBar::item { padding: 3px 7px 3px 6px; }
        QMenuBar::item:selected { background: #53728e; }
        QMenu { background: #474747; border: 1px solid #343434; }
        QToolBar { background: #494949; }
        QToolBar#StyleBar { border-top: 1px solid #535353; border-bottom: 1px solid #3a3a3a; padding: 0; spacing: 0; }
        QToolBar#ToolBox { background: #474747; border: none; }
        QToolBar#ToolBox QToolButton { border-radius: 3px; border: 1px solid transparent; }
        QToolBar#ToolBox QToolButton:hover { background: #525252; border-color: #5e5e5e; }
        QToolBar#ToolBox QToolButton:checked { background: #5b7589; border-color: #6e8ba3; }
        QToolBar#ToolBox QToolButton#ToolBoxHeader { background: #434343; border: 1px solid #535353; border-top-color: #3a3a3a; }
        QComboBox { background: qlineargradient(x1:0,y1:0,x2:0,y2:1, stop:0 #4c4c4c, stop:1 #434343); border: 1px solid #333333; border-radius: 3px; }
        QPushButton { background: qlineargradient(x1:0,y1:0,x2:0,y2:1, stop:0 #505050, stop:1 #454545); border: 1px solid #333333; }
        QLineEdit, QSpinBox, QDoubleSpinBox { background: #383838; border: 1px solid #333333; }
        QStatusBar { background: #474747; border-top: 1px solid #3a3a3a; color: #d2d2d2; }
        QTabWidget#DocumentTabs > QTabBar { background: #484848; }
        QTabWidget#DocumentTabs > QTabBar::tab { background: #434343; color: #a8a8a8; padding: 5px 8px; border: 1px solid #3a3a3a; }
        QTabWidget#DocumentTabs > QTabBar::tab:selected { background: #494949; color: #d8d8d8; border-top-color: #585858; }
        QTabWidget#DocumentTabs > QTabBar::close-button { image: url(:/icons/tab-close-hover.svg); }
        QWidget#PanelColumnEdge { background: #474747; }
        QWidget#PanelGroup, QWidget#PanelScroll, QWidget#PanelColumn, QWidget#PanelGroupHeader { background: #474747; }
        QTabBar#PanelTabs::tab { background: #424242; color: #d2d2d2; border: 1px solid #333333; border-bottom: none; padding: 4px 8px 3px 8px;
                        margin-top: 2px; border-top-left-radius: 3px; border-top-right-radius: 3px; }
        QTabBar#PanelTabs::tab:selected { background: #494949; margin-top: 0; }
        QScrollBar:vertical { background: #3c3c3c; width: 13px; margin: 13px 0; }
        QScrollBar:horizontal { background: #3c3c3c; height: 13px; margin: 0 13px; }
        QScrollBar::handle { background: #494949; border: 1px solid #343434; border-radius: 0; margin: 0; }
        QScrollBar::handle:hover { background: #525252; }
        QScrollBar::add-line, QScrollBar::sub-line { background: #454545; border: 1px solid #343434; subcontrol-origin: margin; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 11px; width: 11px; }
        QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 11px; height: 11px; }
        QScrollBar::add-line:vertical { subcontrol-position: bottom; }
        QScrollBar::sub-line:vertical { subcontrol-position: top; }
        QScrollBar::add-line:horizontal { subcontrol-position: right; }
        QScrollBar::sub-line:horizontal { subcontrol-position: left; }
        QScrollBar::up-arrow { image: url(:/looks/common/arrow-up.svg); width: 7px; height: 7px; }
        QScrollBar::down-arrow { image: url(:/looks/common/arrow-down.svg); width: 7px; height: 7px; }
        QScrollBar::left-arrow { image: url(:/looks/common/arrow-left.svg); width: 7px; height: 7px; }
        QScrollBar::right-arrow { image: url(:/looks/common/arrow-right.svg); width: 7px; height: 7px; }
        QCheckBox::indicator:checked, QGroupBox::indicator:checked, QAbstractItemView::indicator:checked { background: #383838; }
        )";
    case UiStyle::Gimp:
        return R"(
        QLabel#TitleText { color: #ffffff; }
        QMainWindow::separator { background: #3c3c3c; width: 5px; height: 5px; }
        QMenuBar { background: #3c3c3c; border-bottom: 1px solid #2a2a2a; }
        QMenuBar::item { padding: 4px 8px; }
        QMenuBar::item:selected { background: #555555; }
        QMenu { background: #3c3c3c; border: 1px solid #1c1c1c; }
        QMenu::item:selected { background: #646464; }
        QToolBar#ToolBox { background: #3c3c3c; border: none; }
        QToolBar#ToolBox QToolButton { border-radius: 4px; border: none; }
        QToolBar#ToolBox QToolButton:hover { background: #4b4b4b; }
        QToolBar#ToolBox QToolButton:checked { background: #1e1e1e; border: none; }
        QComboBox { background: #2a2a2a; border: 1px solid #242424; border-radius: 4px; padding: 3px 6px; }
        QLineEdit, QSpinBox, QDoubleSpinBox { background: #2a2a2a; border: 1px solid #242424; border-radius: 4px; padding: 3px 6px; }
        QPushButton { background: #2a2a2a; border: 1px solid #242424; border-radius: 4px; }
        QPushButton:hover { background: #4b4b4b; }
        QStatusBar { background: #3c3c3c; border-top: 1px solid #2a2a2a; color: #dcdcdc; }
        QTabWidget#DocumentTabs > QTabBar { background: #2a2a2a; }
        QTabWidget#DocumentTabs > QTabBar::tab { background: #333333; color: #b4b4b4; border-right: 1px solid #242424; }
        QTabWidget#DocumentTabs > QTabBar::tab:selected { background: #1e1e1e; color: #ececec; }
        QWidget#PanelColumnEdge { background: #3c3c3c; }
        QWidget#PanelGroup, QWidget#PanelScroll, QWidget#PanelColumn, QWidget#PanelGroupHeader { background: #3c3c3c; }
        QTabBar#PanelTabs::tab { background: transparent; border: none; border-right: 1px solid #2a2a2a; border-bottom: 1px solid #2a2a2a; padding: 7px 9px; }
        QTabBar#PanelTabs::tab:selected { background: #1e1e1e; border-bottom-color: #1e1e1e; }
        QTabBar#PanelTabs::tab:hover:!selected { background: #474747; }
        QScrollBar:vertical { background: #2e2e2e; width: 12px; }
        QScrollBar:horizontal { background: #2e2e2e; height: 12px; }
        QScrollBar::handle { background: #5c5c5c; border-radius: 5px; margin: 1px; }
        QCheckBox::indicator, QRadioButton::indicator, QGroupBox::indicator, QAbstractItemView::indicator { width: 13px; height: 13px; background: #242424;
                        border: 1px solid #2a2a2a; border-radius: 3px; }
        QRadioButton::indicator { border-radius: 7px; }
        QCheckBox::indicator:checked, QGroupBox::indicator:checked, QAbstractItemView::indicator:checked { background: #242424; }
        )";
    case UiStyle::Affinity:
        return R"(
        QMainWindow::separator { background: #0d0d0d; width: 2px; height: 2px; }
        QMenuBar { background: #282828; border: none; }
        QMenuBar::item { padding: 8px 10px; }
        QMenuBar::item:selected { background: #404040; border-radius: 4px; }
        QToolBar#StyleBar { background: #404040; border: none; border-bottom: 1px solid #1b1b1b; padding: 0; }
        QToolBar#OptionsBar { background: #3b3b3b; border: none; border-bottom: 1px solid #0d0d0d; padding: 0; }
        QToolBar#ToolBox { background: #404040; border: none; border-right: 1px solid #1b1b1b; }
        QToolBar#ToolBox QToolButton { border-radius: 7px; border: 1px solid transparent; }
        QToolBar#ToolBox QToolButton:hover { background: #4e4e4e; }
        QToolBar#ToolBox QToolButton:checked { background: #212121; border-color: #5a5a5a; }
        QComboBox, QLineEdit, QSpinBox, QDoubleSpinBox { background: #2b2b2b; border: 1px solid #2b2b2b; border-radius: 3px; }
        QPushButton { background: #4f4f4f; border: none; border-radius: 4px; padding: 5px 9px; color: #f0f0f0; }
        QPushButton:hover { background: #5a5a5a; }
        QToolBar#OptionsBar QPushButton { padding: 2px 9px; min-height: 16px; }
        QToolBar#OptionsBar QComboBox, QToolBar#OptionsBar QLineEdit { padding: 0 4px; min-height: 19px; }
        QStatusBar { background: #404040; border-top: 1px solid #0d0d0d; color: #c8c8c8; }
        QTabWidget#DocumentTabs > QTabBar { background: #363636; }
        QTabWidget#DocumentTabs > QTabBar::tab { background: #2c2c2c; color: #a8a8a8; border: none; border-right: 1px solid #1b1b1b; padding: 5px 9px; }
        QTabWidget#DocumentTabs > QTabBar::tab:selected { background: #363636; color: #f0f0f0; }
        QTabWidget#DocumentTabs > QTabBar::close-button { image: url(:/icons/tab-close-hover.svg); }
        QWidget#PanelColumnEdge { background: #0d0d0d; }
        QWidget#PanelGroup, QWidget#PanelScroll, QWidget#PanelColumn { background: #363636; }
        QWidget#PanelGroupHeader { background: #1f1f1f; }
        QTabBar#PanelTabs::tab { background: transparent; color: #cccccc; border-radius: 5px; padding: 2px 4px 3px 4px; margin: 4px 1px 4px 0; }
        QTabBar#PanelTabs::tab:selected { background: #363636; color: white; }
        QScrollBar:vertical { background: #3d3d3d; width: 16px; margin: 15px 0; }
        QScrollBar:horizontal { background: #3d3d3d; height: 16px; margin: 0 15px; }
        QScrollBar::handle { background: #808080; border-radius: 3px; margin: 5px; }
        QScrollBar::handle:vertical { margin: 0 4px 0 5px; }
        QScrollBar::handle:horizontal { margin: 5px 0 4px 0; }
        QScrollBar::handle:hover { background: #969696; }
        QScrollBar::add-line, QScrollBar::sub-line { background: #3d3d3d; border: none; subcontrol-origin: margin; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 15px; width: 16px; }
        QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 15px; height: 16px; }
        QScrollBar::add-line:vertical { subcontrol-position: bottom; }
        QScrollBar::sub-line:vertical { subcontrol-position: top; }
        QScrollBar::add-line:horizontal { subcontrol-position: right; }
        QScrollBar::sub-line:horizontal { subcontrol-position: left; }
        QScrollBar::up-arrow { image: url(:/looks/common/arrow-up.svg); width: 9px; height: 9px; }
        QScrollBar::down-arrow { image: url(:/looks/common/arrow-down.svg); width: 9px; height: 9px; }
        QScrollBar::left-arrow { image: url(:/looks/common/arrow-left.svg); width: 9px; height: 9px; }
        QScrollBar::right-arrow { image: url(:/looks/common/arrow-right.svg); width: 9px; height: 9px; }
        QCheckBox::indicator:checked, QGroupBox::indicator:checked, QAbstractItemView::indicator:checked { background: #1d84e8; border-color: #1d84e8; }
        QSlider::groove:horizontal { background: #1b1b1b; height: 5px; }
        )";
    case UiStyle::PaintNet:
        return R"(
        QLabel#TitleText { color: #000000; }
        QMainWindow::separator { background: #cfcfcf; width: 3px; height: 3px; }
        QMenuBar { background: #ffffff; border: none; }
        QMenuBar::item { padding: 5px 8px 6px 9px; background: transparent; }
        QMenuBar::item:selected { background: #d5e8f8; }
        QMenu { background: #f9f9f9; border: 1px solid #b0b0b0; }
        QMenu::item:selected { background: #c5dff4; color: #000000; }
        QToolBar { background: #ffffff; }
        QToolBar#StyleBar { border: none; padding: 0 3px; spacing: 0; }
        QToolBar#OptionsBar { background: #ffffff; border-bottom: 1px solid #b4b4b4; padding: 0; }
        QToolBar#OptionsBar QComboBox, QToolBar#OptionsBar QLineEdit { padding: 0 4px; min-height: 19px; }
        QToolBar#OptionsBar QPushButton { padding: 1px 9px; min-height: 17px; }
        QToolBar#ToolBox { background: transparent; border: none; padding: 0; }
        QToolBar#ToolBox QToolButton { border-radius: 0; border: 1px solid transparent; }
        QToolBar#ToolBox QToolButton:hover { background: #dcebf8; border-color: #a9cdec; }
        QToolBar#ToolBox QToolButton:checked { background: #b4d2ea; border: 1px solid #0078d7; }
        QToolButton { color: #1c1c1c; }
        QToolButton:hover { background: #dcebf8; }
        QToolButton:checked { background: #c1ddf4; border: 1px solid #0078d7; }
        QComboBox, QLineEdit, QSpinBox, QDoubleSpinBox { background: #ffffff; border: 1px solid #828790; border-radius: 0; }
        QPushButton { background: #e9e9e9; border: 1px solid #adadad; border-radius: 0; }
        QPushButton:hover { background: #e2f0fb; border-color: #0078d7; }
        QPushButton:pressed { background: #cce4f7; }
        QStatusBar { background: #f0f0f0; border-top: 1px solid #c8c8c8; color: #1c1c1c; }
        QWidget#PanelColumnEdge { background: #cfcfcf; }
        QWidget#PanelGroup, QWidget#PanelScroll, QWidget#PanelColumn { background: #e8e8e8; }
        QWidget#PanelGroupHeader { background: #f3f3f3; }
        QTabBar#PanelTabs::tab:selected { background: #e8e8e8; color: #000000; }
        QScrollBar:vertical { background: #f0f0f0; width: 15px; }
        QScrollBar:horizontal { background: #f0f0f0; height: 15px; }
        QScrollBar::handle { background: #cdcdcd; border-radius: 0; margin: 0 1px; }
        QScrollBar::handle:hover { background: #a6a6a6; }
        QCheckBox::indicator, QRadioButton::indicator, QGroupBox::indicator, QAbstractItemView::indicator { background: #ffffff; border: 1px solid #333333; border-radius: 0; }
        QRadioButton::indicator { border-radius: 6px; }
        QCheckBox::indicator:checked, QGroupBox::indicator:checked, QAbstractItemView::indicator:checked { background: #ffffff; }
        QRadioButton::indicator:checked { background: #ffffff; }
        QToolTip { color: #1c1c1c; background-color: #ffffff; border: 1px solid #767676; }
        QSlider::groove:horizontal { background: #b4b4b4; height: 2px; }
        QSlider::handle:horizontal { background: #f0f0f0; border: 1px solid #6a6a6a; width: 8px; margin: -7px 0; border-radius: 2px; }
        )";
    default:
        return {};
    }
}

} // namespace Look
