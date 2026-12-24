#include "panels/BrushList.h"
#include "looks/Look.h"
#include "looks/Icons.h"

#include "BrushLibrary.h"

#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QScrollBar>
#include <QSettings>
#include <QStyledItemDelegate>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace {
constexpr int kIndex = Qt::UserRole;     // preset index, -1 on folders
constexpr int kGroup = Qt::UserRole + 1; // folder name

bool showsName() { return QSettings().value("brushes/showName", true).toBool(); }
bool showsStroke() { return QSettings().value("brushes/showStroke", true).toBool(); }

QStringList openGroups()
{
    // Folders start closed, apart from the first: a big collection would be endless to scroll through.
    return QSettings().value("brushes/openGroups", QStringList{"General Brushes"}).toStringList();
}
} // namespace

class BrushRowDelegate : public QStyledItemDelegate
{
public:
    explicit BrushRowDelegate(BrushList* list) : QStyledItemDelegate(list), m_list(list) {}

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const override
    {
        return index.data(kIndex).toInt() < 0 ? QSize(40, 24) : QSize(40, showsStroke() && showsName() ? 46 : 32);
    }

    void paint(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& index) const override
    {
        const QRect r = o.rect;
        const bool on = o.state & QStyle::State_Selected, over = o.state & QStyle::State_MouseOver;
        const int preset = index.data(kIndex).toInt();
        p->save();
        if (on || over)
            p->fillRect(r, on ? Look::ui(QColor(0x4a, 0x4a, 0x4a)) : Look::ui(QColor(0x33, 0x33, 0x33)));
        if (preset < 0) {
            p->setRenderHint(QPainter::Antialiasing);
            const bool open = o.state & QStyle::State_Open;
            const QPointF c(r.left() + 9, r.center().y() + 0.5);
            QPolygonF arrow = open ? QPolygonF({c + QPointF(-4, -2), c + QPointF(4, -2), c + QPointF(0, 3)})
                                   : QPolygonF({c + QPointF(-2, -4), c + QPointF(3, 0), c + QPointF(-2, 4)});
            p->setPen(Qt::NoPen);
            p->setBrush(Look::ui(QColor(0xb8, 0xb8, 0xb8)));
            p->drawPolygon(arrow);
            Icons::get(":/icons/folder.svg").paint(p, QRect(r.left() + 18, r.top() + 4, 16, 16));
            p->setPen(Look::ui(QColor(0xd8, 0xd8, 0xd8)));
            p->drawText(r.adjusted(40, 0, -36, 0), Qt::AlignVCenter,
                        o.fontMetrics.elidedText(index.data().toString(), Qt::ElideRight, r.width() - 78));
            p->setPen(Look::ui(QColor(0x80, 0x80, 0x80)));
            p->drawText(r.adjusted(0, 0, -6, 0), Qt::AlignVCenter | Qt::AlignRight, QString::number(index.model()->rowCount(index)));
            p->restore();
            return;
        }
        const auto& presets = BrushLibrary::instance()->presets();
        if (preset >= int(presets.size())) {
            p->restore();
            return;
        }
        const BrushPreset& b = presets[size_t(preset)];
        const qreal dpr = p->device()->devicePixelRatioF();
        QPixmap& tip = m_list->m_tips[preset];
        if (tip.isNull()) {
            tip = QPixmap::fromImage(BrushLibrary::thumbnail(b, int(28 * dpr)));
            tip.setDevicePixelRatio(dpr);
        }
        p->drawPixmap(QPointF(r.left() + 10, r.center().y() - 13.5), tip);
        const int left = r.left() + 44, right = r.right() - 6;
        QFont small = o.font;
        small.setPointSizeF(small.pointSizeF() * 0.88);
        p->setFont(small);
        const QFontMetrics fm(small);
        const QString size = QString::number(b.size);
        const int sizeWidth = fm.horizontalAdvance("0000");
        if (showsStroke()) {
            const QSize s(right - left, showsName() ? 26 : 28);
            p->drawPixmap(left, r.top() + 2, m_list->stroke(preset, s, dpr));
        }
        if (showsName()) {
            const QRect line = showsStroke() ? QRect(left, r.bottom() - 16, right - left, 15) : QRect(left, r.top(), right - left, r.height());
            p->setPen(on ? Look::ui(QColor(0xf0, 0xf0, 0xf0)) : Look::ui(QColor(0xc4, 0xc4, 0xc4)));
            p->drawText(line.adjusted(0, 0, -sizeWidth - 4, 0), Qt::AlignVCenter,
                        fm.elidedText(b.name, Qt::ElideRight, line.width() - sizeWidth - 6));
            p->setPen(Look::ui(QColor(0x88, 0x88, 0x88)));
            p->drawText(line, Qt::AlignVCenter | Qt::AlignRight, size);
        }
        p->restore();
    }

private:
    BrushList* m_list;
};

BrushList::BrushList(QWidget* parent) : QWidget(parent)
{
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText("Search Brushes");
    m_search->setClearButtonEnabled(true);
    m_search->addAction(Icons::get(":/icons/search.svg"), QLineEdit::LeadingPosition);
    m_tree = new QTreeWidget(this);
    m_tree->setHeaderHidden(true);
    m_tree->setRootIsDecorated(false);
    m_tree->setIndentation(0);
    m_tree->setMouseTracking(true);
    m_tree->setItemDelegate(new BrushRowDelegate(this));
    m_tree->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_tree->verticalScrollBar()->setSingleStep(23);
    m_tree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_tree->setStyleSheet("QTreeWidget { background: #262626; border: none; } QTreeWidget::branch { background: transparent; }");
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setExpandsOnDoubleClick(false);
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(4);
    lay->addWidget(m_search);
    lay->addWidget(m_tree, 1);

    connect(m_search, &QLineEdit::textChanged, this, &BrushList::filter);
    connect(m_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item) {
        const int i = item->data(0, kIndex).toInt();
        if (i >= 0)
            emit chosen(i);
        else
            item->setExpanded(!item->isExpanded());
    });
    connect(m_tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* i) { setGroupOpen(i->data(0, kGroup).toString(), true); });
    connect(m_tree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* i) { setGroupOpen(i->data(0, kGroup).toString(), false); });
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        if (QTreeWidgetItem* item = m_tree->itemAt(pos)) {
            m_tree->setCurrentItem(item);
            emit menuRequested(m_tree->viewport()->mapToGlobal(pos));
        }
    });
    connect(BrushLibrary::instance(), &BrushLibrary::changed, this, [this] {
        m_stale = true;
        if (isVisible())
            rebuild();
    });
}

void BrushList::showEvent(QShowEvent* e)
{
    QWidget::showEvent(e);
    if (m_stale)
        rebuild();
}

void BrushList::rebuild()
{
    m_stale = false;
    m_tips.clear();
    m_strokes.clear();
    const int at = m_tree->verticalScrollBar()->value();
    QSignalBlocker block(m_tree);
    m_tree->clear();
    const auto& presets = BrushLibrary::instance()->presets();
    const QStringList open = openGroups();
    QHash<QString, QTreeWidgetItem*> groups;
    for (int i = 0; i < int(presets.size()); ++i) {
        const BrushPreset& p = presets[size_t(i)];
        QTreeWidgetItem*& g = groups[p.group];
        if (!g) {
            g = new QTreeWidgetItem(m_tree, {p.group});
            g->setData(0, kIndex, -1);
            g->setData(0, kGroup, p.group);
            g->setExpanded(open.contains(p.group));
        }
        auto* item = new QTreeWidgetItem(g, {p.name});
        item->setData(0, kIndex, i);
        item->setData(0, kGroup, p.group);
        item->setToolTip(0, QString("%1, %2 px").arg(p.name).arg(p.size));
    }
    if (!m_search->text().isEmpty())
        filter(m_search->text());
    m_tree->doItemsLayout();
    m_tree->verticalScrollBar()->setValue(at);
}

void BrushList::filter(const QString& text)
{
    QSignalBlocker block(m_tree);
    const QStringList open = openGroups(), words = text.split(' ', Qt::SkipEmptyParts);
    for (int g = 0; g < m_tree->topLevelItemCount(); ++g) {
        QTreeWidgetItem* group = m_tree->topLevelItem(g);
        int shown = 0;
        for (int i = 0; i < group->childCount(); ++i) {
            const QString name = group->text(0) + " " + group->child(i)->text(0);
            const bool fits = std::all_of(words.begin(), words.end(), [&](const QString& w) { return name.contains(w, Qt::CaseInsensitive); });
            group->child(i)->setHidden(!fits);
            shown += fits;
        }
        group->setHidden(shown == 0);
        group->setExpanded(words.isEmpty() ? open.contains(group->text(0)) : true);
    }
    m_tree->doItemsLayout();
}

void BrushList::setGroupOpen(const QString& group, bool open)
{
    if (!m_search->text().isEmpty())
        return; // opened by the search, not by hand
    QStringList l = openGroups();
    l.removeAll(group);
    if (open)
        l << group;
    QSettings().setValue("brushes/openGroups", l);
}

void BrushList::showGroup(const QString& group)
{
    if (m_stale)
        rebuild();
    m_search->clear();
    for (int g = 0; g < m_tree->topLevelItemCount(); ++g)
        if (m_tree->topLevelItem(g)->data(0, kGroup).toString() == group) {
            m_tree->topLevelItem(g)->setExpanded(true);
            m_tree->scrollToItem(m_tree->topLevelItem(g), QAbstractItemView::PositionAtTop);
        }
}

int BrushList::current() const
{
    const QTreeWidgetItem* i = m_tree->currentItem();
    return i ? i->data(0, kIndex).toInt() : -1;
}

QString BrushList::currentGroup() const
{
    const QTreeWidgetItem* i = m_tree->currentItem();
    return i ? i->data(0, kGroup).toString() : QString();
}

QPixmap BrushList::stroke(int index, const QSize& size, qreal dpr) const
{
    if (m_strokeSize != size) {
        m_strokes.clear();
        m_strokeSize = size;
    }
    QPixmap& pm = m_strokes[index];
    if (pm.isNull()) {
        pm = QPixmap::fromImage(BrushLibrary::strokePreview(BrushLibrary::instance()->presets()[size_t(index)], size * dpr));
        pm.setDevicePixelRatio(dpr);
    }
    return pm;
}

void BrushList::fillViewMenu(QMenu* menu)
{
    auto toggle = [this, menu](const QString& text, const QString& key, bool on) {
        QAction* a = menu->addAction(text);
        a->setCheckable(true);
        a->setChecked(on);
        connect(a, &QAction::toggled, this, [this, key](bool v) {
            QSettings().setValue(key, v);
            rebuild();
        });
    };
    toggle("Brush Name", "brushes/showName", showsName());
    toggle("Brush Stroke", "brushes/showStroke", showsStroke());
    menu->addSeparator();
    menu->addAction("Open All Folders", this, [this] {
        for (int g = 0; g < m_tree->topLevelItemCount(); ++g)
            m_tree->topLevelItem(g)->setExpanded(true);
    });
    menu->addAction("Close All Folders", this, [this] { m_tree->collapseAll(); });
}
