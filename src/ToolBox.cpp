#include "ToolBox.h"
#include "looks/Look.h"
#include "looks/Icons.h"

#include "Shortcuts.h"
#include "ColorSwatches.h"
#include "ToolLayout.h"
#include "UiStyle.h"

#include <QAction>
#include <QIcon>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QGuiApplication>
#include <QScreen>
#include <QSettings>
#include <QShortcut>
#include <QTimer>
#include <QVBoxLayout>
#include "Preferences.h"
#include "Theme.h"

#include <QGridLayout>
#include <QFrame>
#include <QWidget>

// ------------------------------------------------------------------ slot button

ToolSlotButton::ToolSlotButton(int group, QWidget* parent)
    : QToolButton(parent)
    , m_group(group)
{
    setCheckable(true);
    setAutoRaise(true);
    setFocusPolicy(Qt::NoFocus);
    setIconSize(QSize(Theme::touch(18), Theme::touch(18)));
    setFixedSize(Theme::touch(30), Theme::touch(28));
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
    p.setBrush(Look::ui(QColor(200, 200, 200)));
    const QPointF br(width() - 2.5, height() - 2.5);
    QPolygonF tri;
    tri << br << br + QPointF(-3.5, 0) << br + QPointF(0, -3.5);
    p.drawPolygon(tri);
}

// ------------------------------------------------------------------ tool box

ToolBox::ToolBox(QWidget* parent)
    : QToolBar("Tools", parent)
{
    setObjectName("ToolBox");
    setOrientation(Qt::Vertical);
    setMovable(false);
    setIconSize(QSize(18, 18));

    // Everything sits in one widget: a header (grip and the >> button that switches between one
    // and two columns), the tool grid, then the colours and the extra buttons.
    auto* body = new QWidget(this);
    body->setObjectName("ToolBoxBody");
    auto* outer = new QVBoxLayout(body);
    outer->setContentsMargins(2, 0, 2, 4);
    outer->setSpacing(0);
    auto* header = new QToolButton(body);
    header->setObjectName("ToolBoxHeader");
    header->setAutoRaise(true);
    header->setFocusPolicy(Qt::NoFocus);
    header->setFixedHeight(14);
    header->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    header->setToolTip("Show the tools in one or two columns");
    m_header = header;
    outer->addWidget(header);
    m_gridHolder = new QWidget(body);
    m_grid = new QGridLayout(m_gridHolder);
    m_grid->setContentsMargins(0, 2, 0, 2);
    m_grid->setSpacing(1);
    outer->addWidget(m_gridHolder, 0, Qt::AlignHCenter);

    buildSlots();
    QSettings s;

    rebuildShortcuts();

    auto* holder = new QWidget(body);
    m_extras = holder;
    auto* lay = new QGridLayout(holder);
    m_extrasGrid = lay;
    lay->setContentsMargins(0, 6, 0, 4);
    lay->setSpacing(2);
    m_swatches = new ColorSwatches(holder);
    // Below the colours: Quick Mask and Screen Mode, and ⋯ for every tool in one list.
    auto small = [holder](const QString& icon, const QString& tip) {
        auto* b = new QToolButton(holder);
        b->setIcon(Icons::get(icon));
        b->setIconSize(QSize(Theme::touch(18), Theme::touch(18)));
        b->setFixedSize(Theme::touch(28), Theme::touch(24));
        b->setToolTip(tip);
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        return b;
    };
    m_quickMask = small(":/icons/quickmask.svg", "Edit in Quick Mask Mode (Q)");
    m_quickMask->setCheckable(true);
    connect(m_quickMask, &QToolButton::clicked, this, [this] { emit quickMaskRequested(); });
    QToolButton* screen = small(":/icons/screen-mode.svg", "Change Screen Mode (F)");
    m_screenButton = screen;
    connect(screen, &QToolButton::clicked, this, [this] { emit screenModeRequested(); });
    QToolButton* more = small(":/icons/more.svg", "More tools, and Customize Toolbar");
    m_moreButton = more;
    connect(more, &QToolButton::clicked, this, [this, more] {
        QMenu menu(this);
        const auto& groups = toolGroups();
        menu.addAction("Customize Toolbar…", this, &ToolBox::customizeRequested);
        const int n = int(groups.size());
        for (int k = 0; k < n; ++k) {
            const int g = groups.back().extra ? (k + n - 1) % n : k; // put-away tools first
            menu.addSeparator();
            for (int i = 0; i < int(groups[g].items.size()); ++i) {
                const ToolVariant& v = groups[g].items[i];
                if (!v.implemented)
                    continue;
                QString text = v.name;
                if (!Shortcuts::toolKey(v).isEmpty())
                    text += "\t" + Shortcuts::toolKey(v);
                menu.addAction(Icons::get(v.iconPath), text, this, [this, g, i] { selectEntry(g, i); });
            }
        }
        menu.exec(more->mapToGlobal(QPoint(more->width(), 0)));
    });
    outer->addWidget(holder, 0, Qt::AlignHCenter);
    outer->addStretch(1);
    addWidget(body);
    connect(header, &QToolButton::clicked, this, [this] {
        if (Look::standard())
            setTwoColumns(!m_twoColumns);
    });
    // Larger buttons don't fit in one column on a tablet's screen.
    const QScreen* display = QGuiApplication::primaryScreen();
    const bool tight = Preferences::get().touchUi && display && display->availableGeometry().height() < 1200;
    setTwoColumns(tight || s.value("tools/twoColumns", false).toBool(), false);

    // Start on the Move tool.
    const auto& groups = toolGroups();
    for (int g = 0; g < int(groups.size()); ++g)
        if (groups[g].items[0].id == ToolId::Move) {
            m_currentGroup = g;
            m_chosen[g] = 0;
            updateSlot(g);
            m_slots[g]->setChecked(true);
            m_slots[g]->show();
        }
}

void ToolBox::buildSlots()
{
    const auto& groups = toolGroups();
    QSettings s;
    for (int g = 0; g < int(groups.size()); ++g) {
        auto* b = new ToolSlotButton(g, m_gridHolder);
        connect(b, &QToolButton::clicked, this, [this, g] { selectEntry(g, m_chosen[g]); });
        connect(b, &ToolSlotButton::flyoutRequested, this, &ToolBox::showFlyout);
        m_slots.push_back(b);
        // Remember the last tool picked in each group between sessions.
        int idx = s.value(ToolLayout::settingsPrefix() + QString("group%1").arg(g), 0).toInt();
        if (idx < 0 || idx >= int(groups[g].items.size()) || !groups[g].items[idx].implemented)
            idx = 0;
        m_chosen.push_back(idx);
        updateSlot(g);
        b->setVisible(!groups[g].extra);
    }
}

void ToolBox::reloadGroups()
{
    const ToolId id = m_current;
    qDeleteAll(m_slots);
    m_slots.clear();
    m_chosen.clear();
    m_currentGroup = 0;
    buildSlots();
    rebuildShortcuts();
    setTwoColumns(m_twoColumns);
    selectTool(id);
}

bool ToolBox::selectTool(const QString& name)
{
    for (int g = 0; g < int(toolGroups().size()); ++g)
        for (int i = 0; i < int(toolGroups()[g].items.size()); ++i)
            if (toolGroups()[g].items[i].name == name) {
                selectEntry(g, i);
                return true;
            }
    return false;
}

QWidget* ToolBox::slotOf(const QString& name) const
{
    for (int g = 0; g < int(toolGroups().size()) && g < int(m_slots.size()); ++g)
        for (const ToolVariant& v : toolGroups()[g].items)
            if (v.name == name)
                return m_slots[size_t(g)]->isHidden() ? static_cast<QWidget*>(m_moreButton) : m_slots[size_t(g)];
    return nullptr;
}

const ToolVariant& ToolBox::currentEntry() const
{
    return toolGroups()[m_currentGroup].items[m_chosen[m_currentGroup]];
}

void ToolBox::updateSlot(int g)
{
    const ToolVariant& v = toolGroups()[g].items[m_chosen[g]];
    ToolSlotButton* b = m_slots[g];
    b->setIcon(Icons::get(v.iconPath));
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
    QSettings().setValue(ToolLayout::settingsPrefix() + QString("group%1").arg(g), index);
    updateSlot(g);
    for (ToolSlotButton* b : m_slots) {
        b->setChecked(b->group() == g);
        if (toolGroups()[b->group()].extra && b->isHidden() == (b->group() == g)) { // shows only while it's in use
            b->setVisible(b->group() == g);
            if (!Look::standard())
                m_moreButton->setVisible(b->isHidden());
            m_gridHolder->adjustSize();
        }
    }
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
        QAction* a = menu.addAction(Icons::get(v.iconPath), text);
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
    if (Shortcuts::directToolKeys()) {
        // Other workspace styles: each key picks its own tool; pressing it again moves on to the
        // next tool with the same key.
        for (const QString& k : keys) {
            auto* sc = new QShortcut(QKeySequence(k), this);
            m_shortcuts.push_back(sc);
            sc->setContext(Qt::WindowShortcut);
            connect(sc, &QShortcut::activated, this, [this, k] {
                std::vector<std::pair<int, int>> hits;
                for (int g = 0; g < int(toolGroups().size()); ++g)
                    for (int i = 0; i < int(toolGroups()[g].items.size()); ++i)
                        if (toolGroups()[g].items[i].implemented && Shortcuts::toolKey(toolGroups()[g].items[i]) == k)
                            hits.push_back({g, i});
                if (hits.empty())
                    return;
                size_t next = 0;
                for (size_t h = 0; h < hits.size(); ++h)
                    if (hits[h].first == m_currentGroup && hits[h].second == m_chosen[m_currentGroup])
                        next = (h + 1) % hits.size();
                selectEntry(hits[next].first, hits[next].second);
            });
        }
        for (int g = 0; g < int(m_slots.size()); ++g)
            updateSlot(g);
        return;
    }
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

// The other workspace styles: every tool has its place (UiStyle::toolCells), menu commands stand between them.
void ToolBox::layoutCells()
{
    const int style = Look::style();
    const UiStyle::ToolCells& c = UiStyle::toolCells(style, m_persona);
    while (QLayoutItem* it = m_grid->takeAt(0)) {
        if (it->widget() && it->widget()->objectName() == "ToolGroupLine")
            delete it->widget();
        delete it;
    }
    qDeleteAll(m_cellExtras);
    m_cellExtras.clear();
    const QSize cell(Theme::touch(c.cell.width()), Theme::touch(c.cell.height()));
    const QSize icon(Theme::touch(c.icon), Theme::touch(c.icon));
    for (ToolSlotButton* b : m_slots) {
        b->setFixedSize(cell);
        b->setIconSize(icon);
    }
    const auto& groups = toolGroups();
    int row = 0, col = 0, group = 0;
    auto place = [&](QWidget* w) {
        if (w)
            m_grid->addWidget(w, row, col, Qt::AlignCenter);
        if (++col == c.columns) {
            col = 0;
            ++row;
        }
    };
    auto line = [&] {
        if (col > 0) {
            col = 0;
            ++row;
        }
        auto* f = new QFrame(m_gridHolder);
        f->setObjectName("ToolGroupLine");
        f->setFixedHeight(style == UiStyle::Affinity ? 13 : 6);
        m_grid->addWidget(f, row++, 0, 1, c.columns);
        f->setStyleSheet(QString("QFrame { background: %1; margin: %2; }").arg(Look::window().lighter(120).name(),
                                                                                style == UiStyle::Affinity ? "6px 6px" : "2px 3px 3px 3px"));
        if (style == UiStyle::Affinity)
            f->setStyleSheet("QFrame { background: #6a6a6a; margin: 6px 6px; }");
    };
    QStringList cells = c.cells;
    if (ToolLayout::isOwn()) {
        cells.clear(); // the person's own tool bar: just the tools, in their order
        for (const ToolGroup& g : groups)
            if (!g.extra)
                cells << (g.separatorBefore && !cells.isEmpty() ? QStringList{"-", "tool"} : QStringList{"tool"});
    }
    for (const QString& text : cells) {
        if (text == "-") {
            line();
        } else if (text.isEmpty()) {
            place(nullptr);
        } else if (text.startsWith("cmd:")) {
            const QStringList parts = text.mid(4).split('|');
            auto* b = new QToolButton(m_gridHolder);
            b->setIcon(Icons::get(QString(":/looks/common/%1.svg").arg(parts.value(1))));
            b->setIconSize(icon);
            b->setFixedSize(cell);
            b->setAutoRaise(true);
            b->setFocusPolicy(Qt::NoFocus);
            const QString id = parts.value(0);
            const QAction* a = Shortcuts::findCommand(id);
            const QString key = a ? a->shortcut().toString(QKeySequence::NativeText) : QString();
            b->setToolTip(key.isEmpty() ? parts.value(2) : QString("%1 (%2)").arg(parts.value(2), key));
            connect(b, &QToolButton::clicked, this, [id] {
                if (QAction* cmd = Shortcuts::findCommand(id); cmd && cmd->isEnabled())
                    cmd->trigger();
            });
            b->show();
            m_cellExtras << b;
            place(b);
        } else if (group < int(groups.size()) && !groups[size_t(group)].extra) {
            place(m_slots[size_t(group++)]);
        }
    }
    // Tools without a place of their own show up in the last cell while they are in use, else the "more" button.
    m_moreButton->setFixedSize(cell);
    if (!groups.empty() && groups.back().extra) {
        m_grid->addWidget(m_slots.back(), row, col, Qt::AlignCenter);
        m_moreButton->setVisible(m_slots.back()->isHidden());
    } else {
        m_moreButton->show();
    }
    place(m_moreButton);
    m_grid->setSpacing(0);
    m_gridHolder->parentWidget()->layout()->setAlignment(m_gridHolder, style == UiStyle::Krita ? Qt::AlignLeft : Qt::AlignHCenter);

    while (QLayoutItem* it = m_extrasGrid->takeAt(0))
        delete it;
    const bool colors = style == UiStyle::Gimp || style == UiStyle::Affinity;
    m_extras->setVisible(colors);
    m_quickMask->hide();
    m_screenButton->hide();
    if (colors) {
        m_swatches->setLook(style == UiStyle::Gimp ? ColorSwatches::Large : ColorSwatches::Circles);
        m_extrasGrid->addWidget(m_swatches, 0, 0, Qt::AlignHCenter);
        m_extrasGrid->setContentsMargins(0, style == UiStyle::Gimp ? 6 : 14, 0, 4);
    }
    // Krita style: a strip to drag; the others have none.
    m_header->setVisible(style == UiStyle::Krita);
    m_header->setText(QString());
    m_header->setToolTip(QString());
    m_grid->setContentsMargins(0, style == UiStyle::Affinity ? 3 : style == UiStyle::Krita ? 6 : 0, 0, 2);
    if (style == UiStyle::Krita)
        setFixedWidth(Theme::touch(66));
    else if (style == UiStyle::Affinity)
        setFixedWidth(Theme::touch(41));
    else {
        setMinimumWidth(0);
        setMaximumWidth(QWIDGETSIZE_MAX);
    }
    m_gridHolder->adjustSize();
}

void ToolBox::setPersona(int persona)
{
    m_persona = persona;
    ToolLayout::use(Look::style(), persona);
    reloadGroups();
}

// One column (the tools in their groups with thin lines between groups) or two (paired up).
void ToolBox::setTwoColumns(bool two, bool remember)
{
    if (!Look::standard()) {
        layoutCells();
        return;
    }
    qDeleteAll(m_cellExtras);
    m_cellExtras.clear();
    for (ToolSlotButton* b : m_slots) {
        b->setIconSize(QSize(Theme::touch(18), Theme::touch(18)));
        b->setFixedSize(Theme::touch(30), Theme::touch(28));
    }
    m_header->show();
    m_header->setFixedHeight(14);
    m_header->setToolTip("Show the tools in one or two columns");
    m_extras->show();
    m_quickMask->show();
    m_screenButton->show();
    m_moreButton->setFixedSize(Theme::touch(28), Theme::touch(24));
    m_moreButton->show();
    m_grid->setContentsMargins(0, 2, 0, 2);
    m_grid->setSpacing(1);
    m_gridHolder->parentWidget()->layout()->setAlignment(m_gridHolder, Qt::AlignHCenter);
    m_extrasGrid->setContentsMargins(0, 6, 0, 4);
    m_swatches->setLook(ColorSwatches::ToolBar);
    setMinimumWidth(0);
    setMaximumWidth(QWIDGETSIZE_MAX);
    m_twoColumns = two;
    if (remember)
        QSettings().setValue("tools/twoColumns", two);
    while (QLayoutItem* it = m_grid->takeAt(0)) {
        if (it->widget() && it->widget()->objectName() == "ToolGroupLine")
            delete it->widget();
        delete it;
    }
    const auto& groups = toolGroups();
    int row = 0, col = 0;
    for (int g = 0; g < int(groups.size()); ++g) {
        if (!two && groups[g].separatorBefore && g > 0) {
            auto* line = new QFrame(m_gridHolder);
            line->setObjectName("ToolGroupLine");
            line->setFixedHeight(1);
            line->setStyleSheet("background: #454545;");
            m_grid->addWidget(line, row++, 0, 1, 1);
        }
        m_grid->addWidget(m_slots[size_t(g)], row, col);
        if (two && col == 0) {
            col = 1;
        } else {
            col = 0;
            ++row;
        }
    }
    // The ⋯ button joins the tools in two columns, like the familiar editor.
    while (QLayoutItem* it = m_extrasGrid->takeAt(0))
        delete it;
    if (two) {
        m_extrasGrid->addWidget(m_swatches, 0, 0, 1, 2, Qt::AlignHCenter);
        m_extrasGrid->addWidget(m_quickMask, 1, 0, Qt::AlignHCenter);
        m_extrasGrid->addWidget(m_screenButton, 1, 1, Qt::AlignHCenter);
        m_grid->addWidget(m_moreButton, row, col, Qt::AlignCenter);
    } else {
        m_extrasGrid->addWidget(m_swatches, 0, 0, Qt::AlignHCenter);
        m_extrasGrid->addWidget(m_quickMask, 1, 0, Qt::AlignHCenter);
        m_extrasGrid->addWidget(m_screenButton, 2, 0, Qt::AlignHCenter);
        m_grid->addWidget(m_moreButton, row, 0, Qt::AlignCenter);
    }
    m_header->setText(two ? QString::fromUtf8("\u00ab") : QString::fromUtf8("\u00bb"));
    m_header->update();
    m_gridHolder->adjustSize();
}
