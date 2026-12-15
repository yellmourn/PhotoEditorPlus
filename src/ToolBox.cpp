#include "ToolBox.h"

#include "Shortcuts.h"
#include "ColorSwatches.h"

#include <QAction>
#include <QIcon>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QSettings>
#include <QShortcut>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

// ------------------------------------------------------------------ slot button

ToolSlotButton::ToolSlotButton(int group, QWidget* parent)
    : QToolButton(parent)
    , m_group(group)
{
    setCheckable(true);
    setAutoRaise(true);
    setFocusPolicy(Qt::NoFocus);
    setIconSize(QSize(22, 22));
    setFixedSize(36, 32);
    setContextMenuPolicy(Qt::PreventContextMenu);
    m_hold = new QTimer(this);
    m_hold->setSingleShot(true);
    m_hold->setInterval(350);
    connect(m_hold, &QTimer::timeout, this, [this] {
        m_flyoutShown = true;
        setDown(false);
        emit flyoutRequested(m_group);
    });
}

void ToolSlotButton::mousePressEvent(QMouseEvent* e)
{
    m_flyoutShown = false;
    if (e->button() == Qt::RightButton) {
        if (toolGroups()[m_group].items.size() > 1)
            emit flyoutRequested(m_group);
        return;
    }
    if (e->button() == Qt::LeftButton && toolGroups()[m_group].items.size() > 1)
        m_hold->start();
    QToolButton::mousePressEvent(e);
}

void ToolSlotButton::mouseReleaseEvent(QMouseEvent* e)
{
    m_hold->stop();
    if (m_flyoutShown) {
        // The flyout took over; don't also count this as a click.
        m_flyoutShown = false;
        setDown(false);
        return;
    }
    QToolButton::mouseReleaseEvent(e);
}

void ToolSlotButton::paintEvent(QPaintEvent* e)
{
    QToolButton::paintEvent(e);
    if (toolGroups()[m_group].items.size() < 2)
        return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(200, 200, 200));
    const QPointF br(width() - 4, height() - 4);
    QPolygonF tri;
    tri << br << br + QPointF(-4, 0) << br + QPointF(0, -4);
    p.drawPolygon(tri);
}

// ------------------------------------------------------------------ tool box

ToolBox::ToolBox(QWidget* parent)
    : QToolBar("Tools", parent)
{
    setObjectName("ToolBox");
    setOrientation(Qt::Vertical);
    setMovable(false);
    setIconSize(QSize(22, 22));

    const auto& groups = toolGroups();
    QSettings s;
    for (int g = 0; g < int(groups.size()); ++g) {
        if (groups[g].separatorBefore)
            addSeparator();
        auto* b = new ToolSlotButton(g, this);
        connect(b, &QToolButton::clicked, this, [this, g] { selectEntry(g, m_chosen[g]); });
        connect(b, &ToolSlotButton::flyoutRequested, this, &ToolBox::showFlyout);
        addWidget(b);
        m_slots.push_back(b);
        // Remember the last tool picked in each group between sessions.
        int idx = s.value(QString("tools/group%1").arg(g), 0).toInt();
        if (idx < 0 || idx >= int(groups[g].items.size()) || !groups[g].items[idx].implemented)
            idx = 0;
        m_chosen.push_back(idx);
        updateSlot(g);
    }

    rebuildShortcuts();

    addSeparator();
    auto* holder = new QWidget(this);
    auto* lay = new QVBoxLayout(holder);
    lay->setContentsMargins(0, 4, 0, 4);
    m_swatches = new ColorSwatches(holder);
    lay->addWidget(m_swatches, 0, Qt::AlignHCenter);
    // Below the colours: Quick Mask and Screen Mode, and ⋯ for every tool in one list.
    auto small = [holder](const QString& icon, const QString& tip) {
        auto* b = new QToolButton(holder);
        b->setIcon(QIcon(icon));
        b->setIconSize(QSize(20, 20));
        b->setToolTip(tip);
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        return b;
    };
    m_quickMask = small(":/icons/quickmask.svg", "Edit in Quick Mask Mode (Q)");
    m_quickMask->setCheckable(true);
    connect(m_quickMask, &QToolButton::clicked, this, [this] { emit quickMaskRequested(); });
    QToolButton* screen = small(":/icons/screen-mode.svg", "Change Screen Mode (F)");
    connect(screen, &QToolButton::clicked, this, [this] { emit screenModeRequested(); });
    QToolButton* more = small(":/icons/more.svg", "All tools");
    connect(more, &QToolButton::clicked, this, [this, more] {
        QMenu menu(this);
        const auto& groups = toolGroups();
        for (int g = 0; g < int(groups.size()); ++g) {
            if (g)
                menu.addSeparator();
            for (int i = 0; i < int(groups[g].items.size()); ++i) {
                const ToolVariant& v = groups[g].items[i];
                if (!v.implemented)
                    continue;
                QString text = v.name;
                if (!Shortcuts::toolKey(v).isEmpty())
                    text += "\t" + Shortcuts::toolKey(v);
                menu.addAction(QIcon(v.iconPath), text, this, [this, g, i] { selectEntry(g, i); });
            }
        }
        menu.exec(more->mapToGlobal(QPoint(more->width(), 0)));
    });
    lay->addSpacing(4);
    lay->addWidget(m_quickMask, 0, Qt::AlignHCenter);
    lay->addWidget(screen, 0, Qt::AlignHCenter);
    lay->addWidget(more, 0, Qt::AlignHCenter);
    addWidget(holder);

    // Start on the Hand tool.
    for (int g = 0; g < int(groups.size()); ++g)
        if (groups[g].items[0].id == ToolId::Hand) {
            m_currentGroup = g;
            m_chosen[g] = 0;
            updateSlot(g);
            m_slots[g]->setChecked(true);
        }
}

const ToolVariant& ToolBox::currentEntry() const
{
    return toolGroups()[m_currentGroup].items[m_chosen[m_currentGroup]];
}

void ToolBox::updateSlot(int g)
{
    const ToolVariant& v = toolGroups()[g].items[m_chosen[g]];
    ToolSlotButton* b = m_slots[g];
    b->setIcon(QIcon(v.iconPath));
    const QString key = Shortcuts::toolKey(v);
    QString tip = key.isEmpty() ? v.name : QString("%1 (%2)").arg(v.name, key);
    if (!v.implemented)
        tip += "\nComing in a later step";
    if (toolGroups()[g].items.size() > 1)
        tip += "\nHold or right-click for more tools";
    b->setToolTip(tip);
}

void ToolBox::selectEntry(int g, int index)
{
    const ToolVariant& v = toolGroups()[g].items[index];
    m_chosen[g] = index;
    m_currentGroup = g;
    QSettings().setValue(QString("tools/group%1").arg(g), index);
    updateSlot(g);
    for (ToolSlotButton* b : m_slots)
        b->setChecked(b->group() == g);
    emit variantChosen(v.id, v.variant);
    const bool changed = m_current != v.id;
    m_current = v.id;
    // Re-emit even for the same tool so the options bar shows the new variant.
    if (changed || toolGroups()[g].items.size() > 1)
        emit toolChanged(v.id);
}

void ToolBox::selectTool(ToolId id)
{
    const auto& groups = toolGroups();
    for (int g = 0; g < int(groups.size()); ++g)
        for (int i = 0; i < int(groups[g].items.size()); ++i)
            if (groups[g].items[i].id == id) {
                // Keep the group's chosen variant if it is this tool.
                selectEntry(g, groups[g].items[m_chosen[g]].id == id ? m_chosen[g] : i);
                return;
            }
}

void ToolBox::cycle(const QString& key)
{
    const auto& groups = toolGroups();
    // Cycle within the group that owns this letter (the current one if it does).
    int g = -1;
    if (Shortcuts::toolKey(groups[m_currentGroup].items[m_chosen[m_currentGroup]]) == key)
        g = m_currentGroup;
    for (int i = 0; g < 0 && i < int(groups.size()); ++i)
        for (const auto& v : groups[i].items)
            if (Shortcuts::toolKey(v) == key)
                g = i;
    if (g < 0)
        return;
    const auto& items = groups[g].items;
    const int n = int(items.size());
    int i = m_chosen[g];
    if (g == m_currentGroup) {
        for (int step = 1; step <= n; ++step) {
            const int j = (m_chosen[g] + step) % n;
            if (Shortcuts::toolKey(items[j]) == key && items[j].implemented) {
                i = j;
                break;
            }
        }
    }
    selectEntry(g, i);
}

void ToolBox::showFlyout(int g)
{
    const auto& items = toolGroups()[g].items;
    QMenu menu(this);
    menu.setStyleSheet("QMenu { padding: 3px; } QMenu::item { padding: 4px 28px 4px 8px; }");
    for (int i = 0; i < int(items.size()); ++i) {
        const ToolVariant& v = items[i];
        QString text = v.name;
        if (!v.implemented)
            text += "  (coming soon)";
        if (!Shortcuts::toolKey(v).isEmpty())
            text += "\t" + Shortcuts::toolKey(v);
        QAction* a = menu.addAction(QIcon(v.iconPath), text);
        a->setEnabled(v.implemented);
        a->setCheckable(true);
        a->setChecked(i == m_chosen[g]);
        connect(a, &QAction::triggered, this, [this, g, i] { selectEntry(g, i); });
    }
    ToolSlotButton* b = m_slots[g];
    menu.exec(b->mapToGlobal(QPoint(b->width(), 0)));
}

void ToolBox::rebuildShortcuts()
{
    // Keyboard: letter = the group's current tool, Shift+letter = next tool of the group.
    qDeleteAll(m_shortcuts);
    m_shortcuts.clear();
    const auto& groups = toolGroups();
    QStringList keys;
    for (const auto& g : groups)
        for (const auto& v : g.items)
            if (!Shortcuts::toolKey(v).isEmpty() && v.implemented && !keys.contains(Shortcuts::toolKey(v)))
                keys << Shortcuts::toolKey(v);
    for (const QString& k : keys) {
        auto* plain = new QShortcut(QKeySequence(k), this);
        m_shortcuts.push_back(plain);
        plain->setContext(Qt::WindowShortcut);
        connect(plain, &QShortcut::activated, this, [this, k] {
            for (int g = 0; g < int(toolGroups().size()); ++g) {
                const auto& items = toolGroups()[g].items;
                if (Shortcuts::toolKey(items[m_chosen[g]]) == k) {
                    selectEntry(g, m_chosen[g]);
                    return;
                }
            }
            for (int g = 0; g < int(toolGroups().size()); ++g)
                for (int i = 0; i < int(toolGroups()[g].items.size()); ++i)
                    if (Shortcuts::toolKey(toolGroups()[g].items[i]) == k && toolGroups()[g].items[i].implemented) {
                        selectEntry(g, i);
                        return;
                    }
        });
        auto* shifted = new QShortcut(QKeySequence("Shift+" + k), this);
        m_shortcuts.push_back(shifted);
        shifted->setContext(Qt::WindowShortcut);
        connect(shifted, &QShortcut::activated, this, [this, k] { cycle(k); });
    }

    for (int g = 0; g < int(m_slots.size()); ++g)
        updateSlot(g);
}
