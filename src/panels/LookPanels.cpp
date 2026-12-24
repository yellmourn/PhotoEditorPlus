#include "panels/LookPanels.h"

#include "OptionsBar.h"
#include "UiStyle.h"
#include "looks/Icons.h"
#include "looks/Look.h"
#include "looks/LookWidgets.h"

#include <QFileIconProvider>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QToolButton>
#include <QVBoxLayout>

ToolOptionsPanel::ToolOptionsPanel(OptionsBar* bar, QWidget* parent) : QWidget(parent), m_bar(bar)
{
    m_name = new QLabel(this);
    m_name->setStyleSheet("font-weight: bold;");
    m_scroll = new QScrollArea(this);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setStyleSheet("QScrollArea, QScrollArea > QWidget > QWidget#ToolOptionsBody { background: transparent; }");
    m_body = new QWidget;
    m_body->setObjectName("ToolOptionsBody");
    m_scroll->setWidget(m_body);

    // The row of buttons at the bottom: the tool's presets.
    m_buttons = new QWidget(this);
    auto* row = new QHBoxLayout(m_buttons);
    row->setContentsMargins(8, 2, 8, 4);
    auto button = [this, row](const QString& icon, const QString& tip, const QString& command) {
        auto* b = new QToolButton(m_buttons);
        b->setIcon(Icons::get(":/looks/common/" + icon + ".svg"));
        b->setIconSize(QSize(17, 17));
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(tip);
        connect(b, &QToolButton::clicked, this, [this, command, b] { m_bar->presetCommand(command, b); });
        if (row->count())
            row->addStretch();
        row->addWidget(b);
    };
    button("save", "Save these options as a tool preset", "save");
    button("undo-curve", "Use a saved tool preset", "restore");
    button("delete", "Delete a tool preset", "delete");
    button("reset", "Put the tool's options back", "reset");

    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(3, 5, 1, 0);
    lay->setSpacing(5);
    lay->addWidget(m_name);
    lay->addWidget(m_scroll, 1);
    lay->addWidget(m_buttons);
    connect(bar, &OptionsBar::pageChanged, this, [this] {
        fit();
        if (m_page != m_bar->pages()->currentWidget()) // another tool
            m_scroll->verticalScrollBar()->setValue(0);
        m_page = m_bar->pages()->currentWidget();
    });
}

void ToolOptionsPanel::setTool(const QString& name)
{
    m_name->setText(QString(name).remove(" Tool"));
}

void ToolOptionsPanel::takePages()
{
    m_bar->pages()->setParent(m_body);
    m_bar->pages()->show();
    fit();
}

void ToolOptionsPanel::applyLook()
{
    m_buttons->setVisible(Look::style() == UiStyle::Gimp);
}

void ToolOptionsPanel::fit()
{
    if (m_bar->pages()->parentWidget() != m_body)
        return;
    const int w = std::max(80, m_scroll->width() - m_scroll->verticalScrollBar()->sizeHint().width() - 1);
    const int h = m_bar->pageHeight(w) + 4;
    m_body->resize(w, h);
    m_bar->pages()->setFixedSize(w, h);
    m_bar->pages()->move(0, 0);
}

void ToolOptionsPanel::resizeEvent(QResizeEvent* e)
{
    QWidget::resizeEvent(e);
    layout()->activate();
    fit();
}

ImagesPanel::ImagesPanel(QWidget* parent) : QWidget(parent)
{
    auto* scroll = new QScrollArea(this);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    m_strip = new PictureStrip(true);
    scroll->setWidget(m_strip);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(3, 3, 3, 3);
    lay->addWidget(scroll);
}

RecentFilesPanel::RecentFilesPanel(QWidget* parent) : QWidget(parent)
{
    m_list = new QListWidget(this);
    m_list->setStyleSheet("QListWidget { background: #262626; border: none; } QListWidget::item { padding: 5px 4px; }"
                          "QListWidget::item:selected { background: #4a4a4a; color: white; }");
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(3, 3, 3, 3);
    lay->addWidget(m_list);
    connect(m_list, &QListWidget::itemActivated, this, [this](QListWidgetItem* i) { emit openRequested(i->data(Qt::UserRole).toString()); });
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* i) { emit openRequested(i->data(Qt::UserRole).toString()); });
}

void RecentFilesPanel::setFiles(const QStringList& paths)
{
    m_list->clear();
    for (const QString& p : paths) {
        auto* i = new QListWidgetItem(QFileInfo(p).fileName(), m_list);
        i->setData(Qt::UserRole, p);
        i->setToolTip(p + "\nDouble-click to open it");
    }
}
