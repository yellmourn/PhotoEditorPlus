#include "ToolBox.h"
#include "ColorSwatches.h"

#include <QAction>
#include <QActionGroup>
#include <QIcon>
#include <QVBoxLayout>
#include <QWidget>

ToolBox::ToolBox(QWidget* parent)
    : QToolBar("Tools", parent)
{
    setObjectName("ToolBox");
    setOrientation(Qt::Vertical);
    setMovable(false);
    setIconSize(QSize(22, 22));
    setToolButtonStyle(Qt::ToolButtonIconOnly);

    m_group = new QActionGroup(this);
    m_group->setExclusive(true);

    for (const ToolInfo& info : allTools()) {
        if (info.separatorBefore)
            addSeparator();
        QAction* a = addAction(QIcon(info.iconPath), info.name);
        a->setCheckable(true);
        a->setShortcut(info.shortcut);
        a->setShortcutContext(Qt::WindowShortcut);
        QString tip = QString("%1 (%2)").arg(info.name, info.shortcut.toString());
        if (!info.implemented)
            tip += "\nComing in a later step";
        a->setToolTip(tip);
        m_group->addAction(a);
        m_actions.insert(int(info.id), a);
        const ToolId id = info.id;
        connect(a, &QAction::triggered, this, [this, id] { selectTool(id); });
    }

    addSeparator();
    auto* holder = new QWidget(this);
    auto* lay = new QVBoxLayout(holder);
    lay->setContentsMargins(0, 4, 0, 4);
    m_swatches = new ColorSwatches(holder);
    lay->addWidget(m_swatches, 0, Qt::AlignHCenter);
    addWidget(holder);

    m_actions.value(int(m_current))->setChecked(true);
}

void ToolBox::selectTool(ToolId id)
{
    if (QAction* a = m_actions.value(int(id)))
        a->setChecked(true);
    if (m_current == id)
        return;
    m_current = id;
    emit toolChanged(id);
}
