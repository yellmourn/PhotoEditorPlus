#include "looks/TopBar.h"

#include "UiStyle.h"
#include "looks/Look.h"

#include <QAction>
#include <QApplication>
#include <QGridLayout>
#include <QLabel>
#include <QMenuBar>
#include <QPainter>

namespace {
constexpr int kTitleRow = 23;
}

TopBar::TopBar(QWidget* parent) : QWidget(parent)
{
    setObjectName("TopBar");
    m_menus = new QMenuBar(this);
    m_icon = new QLabel(this);
    m_icon->setObjectName("TitleIcon");
    m_icon->setProperty("pepDrag", true);
    m_title = new QLabel(this);
    m_title->setObjectName("TitleText");
    m_title->setProperty("pepDrag", true);
    m_title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_title->hide();
}

void TopBar::setWindowButtons(QWidget* buttons)
{
    m_buttons = buttons;
}

void TopBar::setParts(QWidget* commands, QWidget* pictures, QWidget* switches)
{
    m_commands = commands;
    m_pictures = pictures;
    m_switches = switches;
}

void TopBar::setTitle(const QString& text) { m_title->setText(text); }

void TopBar::setLook(int style)
{
    m_style = style;
    // Take everything apart. (The widgets stay children of this bar.)
    m_menus->setCornerWidget(nullptr, Qt::TopLeftCorner);
    m_menus->setCornerWidget(nullptr, Qt::TopRightCorner);
    delete layout();
    const bool oneRow = style == UiStyle::Standard || style == UiStyle::Affinity;
    const bool wide = style == UiStyle::PaintNet;
    const int iconSize = oneRow ? 18 : 16;
    m_icon->setPixmap(QApplication::windowIcon().pixmap(iconSize, iconSize));
    m_icon->setContentsMargins(oneRow ? 8 : 3, 0, oneRow ? 6 : 4, 0);
    m_title->setVisible(!oneRow && m_buttons);
    if (m_buttons)
        for (QWidget* b : m_buttons->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
            b->setFixedHeight(oneRow ? 30 : kTitleRow);
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSpacing(0);
    m_menus->setSizePolicy(wide ? QSizePolicy::Fixed : QSizePolicy::Expanding, QSizePolicy::Preferred);
    if (oneRow) {
        // Laid out by the menu bar itself.
        m_menus->setCornerWidget(m_icon, Qt::TopLeftCorner);
        m_icon->show();
        if (m_buttons) {
            m_menus->setCornerWidget(m_buttons, Qt::TopRightCorner);
            m_menus->setMinimumHeight(style == UiStyle::Affinity ? 33 : 30);
            m_buttons->show();
        }
        grid->addWidget(m_menus, 0, 0);
        return;
    }
    m_menus->setMinimumHeight(0);
    m_icon->setParent(this);
    m_icon->setVisible(m_buttons);
    if (m_buttons) {
        m_buttons->setParent(this);
        m_buttons->show();
    }
    if (!wide) {
        if (m_buttons) {
            auto* row = new QHBoxLayout;
            row->setSpacing(0);
            row->addWidget(m_icon);
            row->addWidget(m_title, 1);
            row->addWidget(m_buttons);
            grid->addLayout(row, 0, 0);
            grid->setRowMinimumHeight(0, kTitleRow);
        }
        grid->addWidget(m_menus, 1, 0);
        return;
    }
    // Rows: title, menus, commands. The open pictures stand beside all three.
    auto* title = new QHBoxLayout;
    title->setSpacing(0);
    title->addWidget(m_icon);
    title->addWidget(m_title, 1);
    grid->addLayout(title, 0, 0);
    auto* menuBox = new QHBoxLayout;
    menuBox->setContentsMargins(3, 2, 2, 0);
    menuBox->addWidget(m_menus);
    grid->addLayout(menuBox, 1, 0);
    if (m_commands) {
        m_commands->setParent(this);
        grid->addWidget(m_commands, 2, 0, Qt::AlignLeft | Qt::AlignVCenter);
        m_commands->show();
    }
    if (m_pictures) {
        m_pictures->setParent(this);
        grid->addWidget(m_pictures, 0, 1, 3, 1);
        m_pictures->show();
    }
    if (m_buttons)
        grid->addWidget(m_buttons, 0, 2, Qt::AlignRight | Qt::AlignTop);
    if (m_switches) {
        m_switches->setParent(this);
        grid->addWidget(m_switches, 1, 2, Qt::AlignRight | Qt::AlignVCenter);
        m_switches->show();
    }
    grid->setColumnStretch(1, 1);
    grid->setRowMinimumHeight(0, m_buttons ? kTitleRow : 0);
    grid->setRowMinimumHeight(1, 27);
    grid->setRowMinimumHeight(2, 28);
}

bool TopBar::isCaption(const QPoint& local) const
{
    if (!rect().contains(local))
        return false;
    QWidget* w = childAt(local);
    if (!w)
        return m_style != UiStyle::PaintNet || local.y() < 50;
    if (w == m_menus)
        return !m_menus->actionAt(m_menus->mapFrom(this, local));
    return w->property("pepDrag").toBool();
}

void TopBar::paintEvent(QPaintEvent*)
{
    if (m_style == UiStyle::Standard || m_style == UiStyle::Affinity || m_style < 0)
        return;
    QPainter p(this);
    if (m_style == UiStyle::PaintNet) {
        p.fillRect(rect(), Qt::white);
        // The menus stand on a card; its lower edge is the line across the window.
        const QRect menus = m_menus->geometry().adjusted(-2, -1, 1, 1);
        p.setPen(QColor(0xb4, 0xb4, 0xb4));
        p.drawLine(menus.bottomRight(), QPoint(width(), menus.bottom()));
        p.drawLine(menus.topLeft(), menus.bottomLeft());
        p.drawLine(menus.topLeft(), menus.topRight());
        p.drawLine(menus.topRight(), menus.bottomRight());
        return;
    }
    if (m_title->isVisible())
        p.fillRect(QRect(0, 0, width(), kTitleRow), m_style == UiStyle::Gimp ? Qt::black : Qt::white);
}
