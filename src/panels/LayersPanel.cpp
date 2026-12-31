#include "LayersPanel.h"
#include "looks/Look.h"
#include "looks/Icons.h"
#include "LiveFilter.h"
#include "SmartObject.h"
#include "VectorPath.h"

#include "ScrubField.h"
#include "Document.h"
#include "Adjustments.h"
#include "LayerStyle.h"
#include "LayerTransform.h"
#include "QuickThumb.h"
#include "Shortcuts.h"
#include "UiStyle.h"
#include <QScreen>

#include <QMouseEvent>
#include <QGuiApplication>
#include <QApplication>
#include <functional>
#include <algorithm>

#include <QComboBox>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
constexpr int kThumb = 34; // the size the thumbnails are drawn for

// How the list looks in each workspace style.
struct RowLook {
    int thumb, height; // height 0 = by itself
};
RowLook rowLook()
{
    switch (Look::style()) {
    case UiStyle::Krita: return {21, 27};
    case UiStyle::Gimp: return {28, 34};
    case UiStyle::PaintNet: return {52, 61};
    case UiStyle::Affinity: return {28, 36};
    default: return {kThumb, 0};
    }
}
int thumbSize() { return rowLook().thumb; }
// The check boxes stand at the right end of the rows there.
bool checksAtRight() { return Look::style() == UiStyle::PaintNet || Look::style() == UiStyle::Affinity; }
// The selected row.
QColor selectedRow()
{
    switch (Look::style()) {
    case UiStyle::Standard: return QColor(0x4a, 0x4a, 0x4a);
    case UiStyle::Krita: return QColor(0x53, 0x72, 0x8e);
    case UiStyle::PaintNet: return QColor(0xd2, 0xd7, 0xe3);
    case UiStyle::Affinity: return QColor(0x3d, 0x5a, 0x80);
    default: return QColor(0x50, 0x50, 0x50);
    }
}
constexpr int kVisibleRole = Qt::UserRole + 40;
constexpr int kLabelRole = Qt::UserRole + 48;
constexpr int kLinkRole = Qt::UserRole + 49;
constexpr int kLockRole = Qt::UserRole + 50; // 0 none, 1 partly locked, 2 fully locked

QColor labelColor(int label)
{
    static const QColor colors[8] = {QColor(), QColor(0x8a, 0x3a, 0x3a), QColor(0x8f, 0x5c, 0x2c), QColor(0x8a, 0x80, 0x34),
                                     QColor(0x3f, 0x76, 0x3f), QColor(0x3c, 0x5f, 0x8a), QColor(0x6c, 0x4c, 0x88), Look::ui(QColor(0x60, 0x60, 0x60))};
    return label > 0 && label < 8 ? colors[label] : QColor();
}

// A small padlock: filled when everything is locked, outlined when only a part is.
void drawPadlock(QPainter* p, const QPointF& c, const QColor& color, bool filled)
{
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setPen(QPen(color, 1.3));
    p->setBrush(Qt::NoBrush);
    p->drawArc(QRectF(c.x() - 3, c.y() - 6, 6, 7), 0, 180 * 16);
    p->drawLine(QPointF(c.x() - 3, c.y() - 2.5), QPointF(c.x() - 3, c.y() - 1));
    p->drawLine(QPointF(c.x() + 3, c.y() - 2.5), QPointF(c.x() + 3, c.y() - 1));
    if (filled)
        p->setBrush(color);
    p->drawRoundedRect(QRectF(c.x() - 4.5, c.y() - 1, 9, 6.5), 1, 1);
    p->restore();
}

// Icons of the lock buttons and the layer-kind filter, drawn here so they match in size.
QIcon smallIcon(const std::function<void(QPainter&)>& draw)
{
    return Icons::drawn(16, [draw](QPainter& p, const QColor&) { draw(p); });
}

// An icon file inside a smallIcon, taken large and scaled down so it stays sharp on high-density screens.
void drawSmall(QPainter& p, const char* file)
{
    const QPixmap pm = Icons::get(file).pixmap(QSize(56, 56));
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawPixmap(QRectF(1, 1, 14, 14), pm, QRectF(pm.rect()));
}

// Paints the visibility column: a small eye (white eyeball, dark pupil) when the
// layer is shown, an empty square when hidden. Small enough for narrow panels.
class VisibilityDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override
    {
        QStyleOptionViewItem o(opt);
        initStyleOption(&o, idx);
        o.icon = QIcon();
        o.text.clear();
        o.state &= ~QStyle::State_HasFocus;
        QStyle* st = o.widget ? o.widget->style() : QApplication::style();
        if (Look::standard())
            st->drawPrimitive(QStyle::PE_PanelItemViewItem, &o, p, o.widget);
        else if ((opt.state & QStyle::State_Selected) && checksAtRight())
            p->fillRect(opt.rect, selectedRow());
        if (const QColor lc = labelColor(idx.data(kLabelRole).toInt()); lc.isValid())
            p->fillRect(opt.rect.adjusted(0, 0, 0, -1), lc);
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QPointF c = QRectF(opt.rect).center();
        const bool shown = idx.data(kVisibleRole).toBool();
        if (Look::style() == UiStyle::PaintNet) {
            if (opt.state & QStyle::State_Selected) { // the frame around the row goes on here
                p->setRenderHint(QPainter::Antialiasing, false);
                p->setPen(QColor(0x40, 0x9a, 0xe1));
                p->drawLine(opt.rect.topLeft(), opt.rect.topRight());
                p->drawLine(opt.rect.bottomLeft(), opt.rect.bottomRight());
                p->drawLine(opt.rect.topRight(), opt.rect.bottomRight());
                p->setRenderHint(QPainter::Antialiasing);
            }
            p->setPen(QPen(QColor(0x33, 0x33, 0x33), 1));
            p->setBrush(Qt::white);
            p->drawRect(QRectF(c.x() - 6, c.y() - 6, 12, 12));
            if (shown) {
                p->setPen(QPen(QColor(0x20, 0x20, 0x20), 1.4));
                p->drawPolyline(QPolygonF({c + QPointF(-3.6, 0), c + QPointF(-1, 2.8), c + QPointF(4, -3)}));
            }
        } else if (Look::style() == UiStyle::Affinity) {
            p->setPen(QPen(QColor(0xc8, 0xc8, 0xc8), 1.2));
            p->setBrush(shown ? QColor(0xc8, 0xc8, 0xc8) : QColor(Qt::transparent));
            p->drawEllipse(c, 6, 6);
            if (shown) {
                p->setPen(QPen(QColor(0x26, 0x26, 0x26), 1.5));
                p->drawPolyline(QPolygonF({c + QPointF(-3, 0), c + QPointF(-0.8, 2.4), c + QPointF(3.2, -2.4)}));
            }
        } else if (!Look::standard()) {
            QPainterPath eye;
            eye.moveTo(c.x() - 7, c.y());
            eye.quadTo(c.x(), c.y() - 8, c.x() + 7, c.y());
            eye.quadTo(c.x(), c.y() + 8, c.x() - 7, c.y());
            p->setPen(QPen(Look::text(), 1.3));
            p->setBrush(Qt::NoBrush);
            if (shown) {
                p->drawPath(eye);
                p->setBrush(Look::text());
                p->drawEllipse(c, 2.4, 2.4);
            } else if (Look::style() == UiStyle::Krita) { // a closed eye
                p->setOpacity(0.5);
                p->drawArc(QRectF(c.x() - 7, c.y() - 7, 14, 10), 200 * 16, 140 * 16);
            }
        } else if (shown) {
            // Almond-shaped eye, 14 x 9 px.
            QPainterPath eye;
            eye.moveTo(c.x() - 7, c.y());
            eye.quadTo(c.x(), c.y() - 7.5, c.x() + 7, c.y());
            eye.quadTo(c.x(), c.y() + 7.5, c.x() - 7, c.y());
            p->setPen(QPen(QColor(0x1c, 0x1c, 0x1c), 1.0));
            p->setBrush(QColor(0xec, 0xec, 0xec));
            p->drawPath(eye);
            p->setPen(Qt::NoPen);
            p->setBrush(QColor(0x2a, 0x2a, 0x2a));
            p->drawEllipse(c, 2.6, 2.6);
        } else {
            p->setPen(QPen(Look::ui(QColor(0x6a, 0x6a, 0x6a)), 1.0));
            p->setBrush(Qt::NoBrush);
            p->drawRect(QRectF(c.x() - 5.5, c.y() - 5.5, 11, 11));
        }
        p->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem& opt, const QModelIndex& idx) const override
    {
        QSize s = QStyledItemDelegate::sizeHint(opt, idx);
        return QSize(22, rowLook().height ? rowLook().height : s.height());
    }
};
constexpr int kLayerRole = Qt::UserRole + 1;
constexpr int kThumbRole = Qt::UserRole + 41;
constexpr int kClippedRole = Qt::UserRole + 141;
constexpr int kAlphaRole = Qt::UserRole + 142;
constexpr int kMaskRole = Qt::UserRole + 42;
constexpr int kTargetRole = Qt::UserRole + 43; // 0 pixels, 1 mask
constexpr int kFxRole = Qt::UserRole + 44;
constexpr int kMaskOffRole = Qt::UserRole + 45;
constexpr int kVMaskRole = Qt::UserRole + 46;
constexpr int kVMaskOffRole = Qt::UserRole + 47;

// Name column: layer thumbnail, mask thumbnail, name, and an "fx" badge for layer effects.
class LayerRowDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    static QRect thumbRect(const QRect& cell) { return QRect(cell.left() + lead(), cell.center().y() - thumbSize() / 2, thumbSize(), thumbSize()); }
    // Room before the thumbnail: Krita has a check box there that shows which layers are selected.
    static int lead() { return Look::style() == UiStyle::Krita ? 26 : Look::standard() ? 2 : 4; }
    // Krita: a padlock, "alpha" (clipped to the layer below) and a checkerboard (transparency locked) at the right end.
    static QRect switchRect(const QRect& cell, int i) { return QRect(cell.right() - 57 + i * 19, cell.center().y() - 9, 18, 19); }
    static bool switches() { return Look::style() == UiStyle::Krita; }
    static QRect maskRect(const QRect& cell) { return thumbRect(cell).translated(thumbSize() + 4, 0); }
    static QRect lockRect(const QRect& cell, bool hasFx, bool linked)
    {
        const int x = cell.right() - (hasFx ? 26 : 2) - (linked ? 18 : 0) - 7;
        return QRect(x - 8, cell.center().y() - 9, 16, 20);
    }
    static QRect fxRect(const QRect& cell) { return QRect(cell.right() - 22, cell.center().y() - 8, 20, 16); }
    // Where the name starts (after the thumbnails), as paint() lays it out.
    static int textLeft(const QRect& cell, bool hasMask, bool hasVMask)
    {
        int x = (hasMask ? maskRect(cell) : thumbRect(cell)).right() + 6;
        if (hasVMask)
            x += thumbSize() + 4;
        return x;
    }
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override
    {
        QStyleOptionViewItem o(opt);
        initStyleOption(&o, idx);
        const QString text = o.text;
        o.text.clear();
        o.icon = QIcon();
        o.state &= ~QStyle::State_HasFocus;
        // Background painted by hand (the default paint would draw the text again).
        if (opt.state & QStyle::State_Selected)
            p->fillRect(opt.rect.adjusted(switches() ? 22 : 0, 0, 0, 0), selectedRow());
        if (Look::style() != UiStyle::Krita && Look::style() != UiStyle::PaintNet)
            p->fillRect(QRect(opt.rect.left(), opt.rect.bottom(), opt.rect.width(), 1), Look::ui(QColor(0x1e, 0x1e, 0x1e)));
        if (Look::style() == UiStyle::PaintNet && (opt.state & QStyle::State_Selected)) {
            p->setPen(QColor(0x40, 0x9a, 0xe1));
            p->drawLine(opt.rect.topLeft(), opt.rect.topRight());
            p->drawLine(opt.rect.bottomLeft(), opt.rect.bottomRight());
            p->drawLine(opt.rect.topLeft(), opt.rect.bottomLeft());
        }
        p->save();
        const QRect cell = opt.rect;
        const QPixmap thumb = idx.data(kThumbRole).value<QPixmap>();
        const QPixmap mask = idx.data(kMaskRole).value<QPixmap>();
        const int target = idx.data(kTargetRole).toInt();
        const bool selected = opt.state & QStyle::State_Selected;
        QRect tr = thumbRect(cell);
        if (switches()) {
            const QRectF b(cell.left() + 4.5, cell.center().y() - 6.5, 13, 13);
            p->setPen(QColor(0x2e, 0x2e, 0x2e));
            p->setBrush(QColor(0x33, 0x33, 0x33));
            p->drawRect(b);
            if (selected) {
                p->setRenderHint(QPainter::Antialiasing);
                p->setPen(QPen(Look::text(), 1.6));
                p->drawPolyline(QPolygonF({b.center() + QPointF(-3.4, 0), b.center() + QPointF(-1, 2.8), b.center() + QPointF(3.8, -3)}));
                p->setRenderHint(QPainter::Antialiasing, false);
            }
        }
        if (!thumb.isNull())
            p->drawPixmap(tr, thumb);
        int textLeft = tr.right() + 6;
        auto frame = [p](const QRect& r) {
            p->setPen(QPen(QColor(0xf0, 0xf0, 0xf0), 1));
            p->setBrush(Qt::NoBrush);
            p->drawRect(r.adjusted(-2, -2, 1, 1));
        };
        if (!mask.isNull()) {
            const QRect mr = maskRect(cell);
            p->drawPixmap(mr, mask);
            if (idx.data(kMaskOffRole).toBool()) {
                p->setPen(QPen(QColor(0xe0, 0x30, 0x30), 2));
                p->drawLine(mr.topLeft(), mr.bottomRight());
                p->drawLine(mr.topRight(), mr.bottomLeft());
            }
            if (selected)
                frame(target == 1 ? mr : tr);
            textLeft = mr.right() + 6;
        }
        const QPixmap vmask = idx.data(kVMaskRole).value<QPixmap>();
        if (!vmask.isNull()) {
            const QRect vr(textLeft - 2, tr.top(), thumbSize(), thumbSize());
            p->drawPixmap(vr, vmask);
            if (idx.data(kVMaskOffRole).toBool()) {
                p->setPen(QPen(QColor(0xe0, 0x30, 0x30), 2));
                p->drawLine(vr.topLeft(), vr.bottomRight());
                p->drawLine(vr.topRight(), vr.bottomLeft());
            }
            textLeft = vr.right() + 6;
        }
        const bool fx = idx.data(kFxRole).toBool();
        const bool linked = idx.data(kLinkRole).toBool();
        const int lock = switches() ? 0 : idx.data(kLockRole).toInt();
        QRect textRect(textLeft, cell.top(), cell.right() - textLeft - (fx ? 26 : 2) - (linked ? 18 : 0) - (lock ? 14 : 0), cell.height());
        if (switches()) {
            textRect.setRight(switchRect(cell, 0).left() - (fx ? 26 : 2));
            const int locked = idx.data(kLockRole).toInt();
            const QPointF at = QRectF(switchRect(cell, 0)).center();
            p->setOpacity(locked ? 1 : 0.35);
            drawPadlock(p, at + QPointF(0, 1), Look::text(), locked == 2);
            const bool clipped = idx.data(kClippedRole).toBool(), keep = idx.data(kAlphaRole).toBool();
            QFont f = o.font;
            f.setItalic(true);
            f.setPixelSize(15);
            p->setFont(f);
            p->setPen(Look::text());
            p->setOpacity(clipped ? 1 : 0.35);
            p->drawText(switchRect(cell, 1), Qt::AlignCenter, QString::fromUtf8("\u03b1"));
            p->setOpacity(keep ? 1 : 0.35);
            const QRect k = switchRect(cell, 2);
            for (int i = 0; i < 9; i += 2)
                p->fillRect(QRect(k.left() + 3 + i % 3 * 4, k.top() + 3 + i / 3 * 4, 4, 4), Look::text());
            p->setOpacity(1);
        }
        if (lock)
            drawPadlock(p, QPointF(cell.right() - (fx ? 26 : 2) - (linked ? 18 : 0) - 7, cell.center().y() + 1), Look::ui(QColor(0xd0, 0xd0, 0xd0)), lock == 2);
        if (linked) {
            // Chain link, left of the fx badge.
            const QPointF c(cell.right() - (fx ? 26 : 2) - 9, cell.center().y());
            p->setRenderHint(QPainter::Antialiasing);
            p->setPen(QPen(Look::ui(QColor(0xd0, 0xd0, 0xd0)), 1.4));
            p->setBrush(Qt::NoBrush);
            p->drawRoundedRect(QRectF(c.x() - 6.5, c.y() - 2.5, 7, 5), 2.5, 2.5);
            p->drawRoundedRect(QRectF(c.x() - 0.5, c.y() - 2.5, 7, 5), 2.5, 2.5);
        }
        p->setPen(Look::standard() ? o.palette.color(selected ? QPalette::HighlightedText : QPalette::Text) : Look::text());
        const QVariant fg = idx.data(Qt::ForegroundRole);
        if (fg.isValid())
            p->setPen(fg.value<QBrush>().color());
        p->setFont(o.font);
        p->drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, p->fontMetrics().elidedText(text, Qt::ElideRight, textRect.width()));
        if (fx) {
            const QRect fr = switches() ? fxRect(cell).translated(-58, 0) : fxRect(cell);
            QFont f = o.font;
            f.setItalic(true);
            f.setBold(true);
            f.setPixelSize(11);
            p->setFont(f);
            p->setPen(Look::ui(QColor(0xd0, 0xd0, 0xd0)));
            p->drawText(fr, Qt::AlignCenter, "fx");
        }
        p->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem& opt, const QModelIndex& idx) const override
    {
        QSize s = QStyledItemDelegate::sizeHint(opt, idx);
        return QSize(s.width() + thumbSize() * 2, rowLook().height ? rowLook().height : std::max(s.height(), kThumb + 6));
    }
};
}

LayerTree::LayerTree(QWidget* parent)
    : QTreeWidget(parent)
{
    setDragDropMode(QAbstractItemView::InternalMove);
    setDefaultDropAction(Qt::MoveAction);
    setDropIndicatorShown(true);
}

void LayerTree::mousePressEvent(QMouseEvent* event)
{
    m_clickedAt = event->position().toPoint();
    const QTreeWidgetItem* item = itemAt(m_clickedAt);
    m_pressed = item ? item->data(1, kLayerRole).value<quintptr>() : 0;
    QTreeWidget::mousePressEvent(event);
}

// The first click often fills the list anew (another layer, the mask or the pixels chosen). Qt then takes the second
// click for one on something else and reports no double-click, so it is reported here.
void LayerTree::mouseDoubleClickEvent(QMouseEvent* event)
{
    const QPoint at = m_clickedAt = event->position().toPoint();
    const quintptr first = m_pressed;
    bool reported = false;
    const auto watch = connect(this, &QTreeWidget::itemDoubleClicked, this, [&reported] { reported = true; });
    QTreeWidget::mouseDoubleClickEvent(event);
    disconnect(watch);
    QTreeWidgetItem* item = itemAt(at);
    if (reported || event->button() != Qt::LeftButton || !item || !first || item->data(1, kLayerRole).value<quintptr>() != first)
        return;
    const int column = columnAt(at.x());
    if (cellRect(item, column).contains(at)) // not on the arrow of a group
        emit itemDoubleClicked(item, column);
}

void LayerTree::mouseReleaseEvent(QMouseEvent* event)
{
    m_clickedAt = event->position().toPoint();
    QTreeWidget::mouseReleaseEvent(event);
    if (event->button() == Qt::LeftButton && !itemAt(event->position().toPoint()) && selectedItems().isEmpty() && onEmptyClick)
        onEmptyClick();
}

void LayerTree::dropEvent(QDropEvent* event)
{
    QTreeWidgetItem* dragged = currentItem();
    QTreeWidgetItem* target = itemAt(event->position().toPoint());
    auto layerOf = [](QTreeWidgetItem* it) {
        return it ? reinterpret_cast<Layer*>(it->data(1, kLayerRole).value<quintptr>()) : nullptr;
    };
    Layer* layer = layerOf(dragged);
    Layer* t = layerOf(target);
    event->setDropAction(Qt::IgnoreAction);
    event->accept();
    if (!layer || !onMove)
        return;

    if (!t) {
        // Dropped on empty space below the list: move to the bottom of the stack.
        Layer* root = layer;
        while (root->parent)
            root = root->parent;
        onMove(layer, root, 0);
        return;
    }
    switch (dropIndicatorPosition()) {
    case QAbstractItemView::OnItem:
        if (t->isGroup) {
            onMove(layer, t, int(t->children.size())); // top of the group
            return;
        }
        onMove(layer, t->parent, t->indexInParent() + 1);
        return;
    case QAbstractItemView::AboveItem:
        onMove(layer, t->parent, t->indexInParent() + 1); // the list shows the top layer first
        return;
    case QAbstractItemView::BelowItem:
        onMove(layer, t->parent, t->indexInParent());
        return;
    default:
        return;
    }
}

LayersPanel::LayersPanel(QWidget* parent)
    : QWidget(parent)
{
    m_blend = new QComboBox(this);
    m_blend->setFocusPolicy(Qt::NoFocus);
    for (const auto& m : blendModes()) {
        m_blend->addItem(m.name, int(m.mode));
        if (m.separatorAfter)
            m_blend->insertSeparator(m_blend->count());
    }
    m_opacity = new ScrubField("Opacity:", 0, 100, "%", true, this);
    m_opacity->setToolTip("Layer opacity: drag the label, type a value, or use the arrow for a slider");
    m_fill = new ScrubField("Fill:", 0, 100, "%", true, this);
    m_fill->setToolTip("Fill opacity: like Opacity, but layer effects stay fully visible");

    auto row = [this](int spacing) {
        auto* w = new QWidget(this);
        auto* l = new QHBoxLayout(w);
        l->setContentsMargins(0, 0, 0, 0);
        l->setSpacing(spacing);
        return w;
    };
    m_filterRow = row(2);
    buildFilterRow(static_cast<QHBoxLayout*>(m_filterRow->layout()));
    m_lockRow = row(1);
    buildLockRow(static_cast<QHBoxLayout*>(m_lockRow->layout()));

    m_tree = new LayerTree(this);
    m_tree->setColumnCount(2);
    m_tree->setHeaderHidden(true);
    m_tree->setRootIsDecorated(true);
    m_tree->setIndentation(14);
    m_tree->setIconSize(QSize(kThumb, kThumb));
    m_tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection); // Ctrl/Shift-click selects several
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Fixed);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_tree->header()->resizeSection(0, 22);
    m_tree->setItemDelegateForColumn(0, new VisibilityDelegate(m_tree));
    m_tree->setItemDelegateForColumn(1, new LayerRowDelegate(m_tree));
    m_tree->header()->setStretchLastSection(true);
    // The eye column comes first; the tree's expand arrows live in column 1.
    m_tree->setTreePosition(1);
    m_tree->setStyleSheet("QTreeWidget { background: #262626; border: none; }"
                          "QTreeWidget::item { padding: 3px 2px; border-bottom: 1px solid #1e1e1e; }"
                          "QTreeWidget::item:selected { background: #4a4a4a; color: white; }");

    auto makeButton = [this](const QString& icon, const QString& tip) {
        auto* b = new QToolButton(this);
        b->setIcon(Icons::get(icon));
        b->setIconSize(QSize(18, 18));
        b->setToolTip(tip);
        b->setAutoRaise(true);
        return b;
    };
    m_fx = makeButton(QString(), "Add a layer style");
    m_fx->setText("fx");
    m_fx->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_fx->setPopupMode(QToolButton::InstantPopup);
    m_fx->setStyleSheet("QToolButton { font-style: italic; font-weight: bold; } QToolButton::menu-indicator { image: none; }");
    m_maskButton = makeButton(QString(), "Add a layer mask (from the selection if there is one)");
    m_maskButton->setIcon(Icons::drawn(18, [](QPainter& p, const QColor& line) {
        p.drawRect(QRectF(2.5, 3.5, 13, 11));
        p.setBrush(line);
        p.drawEllipse(QPointF(9, 9), 3.2, 3.2);
    }));
    m_adjButton = makeButton(QString(), "Create a new fill or adjustment layer");
    m_adjButton->setIcon(Icons::drawn(18, [](QPainter& p, const QColor& line) {
        p.setBrush(line);
        p.drawEllipse(QRectF(3, 3, 12, 12));
        p.setBrush(Look::window());
        p.drawPie(QRectF(3, 3, 12, 12), 90 * 16, 180 * 16);
    }));
    m_adjButton->setPopupMode(QToolButton::InstantPopup);
    m_adjButton->setStyleSheet("QToolButton::menu-indicator { image: none; }");
    m_adjMenu = new QMenu(this);
    m_adjButton->setMenu(m_adjMenu);
    m_newGroup = makeButton(":/icons/folder.svg", "Create a new group");
    m_newLayer = makeButton(":/icons/layer-new.svg", "Create a new layer");
    m_duplicate = makeButton(":/icons/duplicate.svg", "Duplicate layer");
    m_delete = makeButton(":/icons/trash.svg", "Delete layer");
    connect(Look::notifier(), &Look::Notifier::changed, this, &LayersPanel::applyLook);
    applyLook();

    connect(m_newLayer, &QToolButton::clicked, this, [this] { if (m_doc) m_doc->addLayer(); });
    connect(m_maskButton, &QToolButton::clicked, this, &LayersPanel::addMaskRequested);
    connect(m_newGroup, &QToolButton::clicked, this, [this] { if (m_doc) m_doc->addGroup(); });
    connect(m_duplicate, &QToolButton::clicked, this, [this] { if (m_doc) m_doc->duplicateSelectedLayers(); });
    for (QToolButton* b : {m_delete, m_newLayer, m_newGroup, m_maskButton, m_duplicate, m_fx}) {
        b->setAcceptDrops(true);
        b->installEventFilter(this);
    }
    connect(m_delete, &QToolButton::clicked, this, [this] { if (m_doc) m_doc->deleteSelectedLayers(); });

    connect(m_blend, &QComboBox::currentIndexChanged, this, [this] {
        if (m_updating || !m_doc || !m_doc->activeLayer())
            return;
        m_doc->setSelectedBlendMode(BlendMode(m_blend->currentData().toInt()));
        syncControls();
    });
    // While dragging, show the change live; record one history step when the user lets go.
    auto bindOpacity = [this](ScrubField* f, bool fill, const QString& historyName) {
        connect(f, &ScrubField::valueChanged, this, [this, fill](int v) {
            if (m_updating || !m_doc || !m_doc->activeLayer())
                return;
            m_pendingOpacity = true;
            m_doc->previewSelectedOpacity(qRound(v * 2.55), fill);
        });
        connect(f, &ScrubField::editingFinished, this, [this, historyName] {
            if (!m_pendingOpacity || !m_doc)
                return;
            m_pendingOpacity = false;
            m_doc->commit(historyName);
        });
    };
    bindOpacity(m_opacity, false, "Layer Opacity");
    bindOpacity(m_fill, true, "Fill Opacity");

    connect(m_tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item) {
        if (m_updating || !m_doc)
            return;
        m_doc->setActiveLayer(layerFor(item));
    });
    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, [this] {
        if (m_updating || !m_doc)
            return;
        std::vector<Layer*> sel;
        for (QTreeWidgetItem* it : m_tree->selectedItems())
            if (Layer* l = layerFor(it))
                sel.push_back(l);
        // Clicking away from the active layer (Ctrl-click to unselect it) makes another selected one active.
        if (!sel.empty() && std::find(sel.begin(), sel.end(), m_doc->activeLayer()) == sel.end()) {
            m_updating = true;
            m_doc->setActiveLayer(sel.back());
            m_updating = false;
        }
        m_updating = true;
        m_doc->setSelectedLayers(sel);
        m_updating = false;
        syncControls();
    });
    connect(m_tree, &QTreeWidget::itemClicked, this, [this](QTreeWidgetItem* item, int column) {
        if (!m_doc)
            return;
        Layer* l = layerFor(item);
        if (!l)
            return;
        if (column == 0) {
            if (QGuiApplication::keyboardModifiers() & Qt::AltModifier) {
                // Alt-click the eye: show only this layer (again: show all).
                bool othersHidden = true;
                std::function<void(Layer*)> scan = [&](Layer* g) {
                    for (const auto& c : g->children) {
                        if (c.get() != l && !c->isAncestorOf(l) && !l->isAncestorOf(c.get()) && c->visible)
                            othersHidden = false;
                        scan(c.get());
                    }
                };
                scan(m_doc->root());
                std::function<void(Layer*)> setAll = [&](Layer* g) {
                    for (const auto& c : g->children) {
                        if (c.get() != l && !c->isAncestorOf(l) && !l->isAncestorOf(c.get()))
                            c->visible = othersHidden;
                        setAll(c.get());
                    }
                };
                setAll(m_doc->root());
                l->visible = true;
                m_doc->commit(othersHidden ? "Show All Layers" : "Show Only This Layer");
                return;
            }
            m_doc->setLayerVisible(l, !l->visible);
            return;
        }
        const Qt::KeyboardModifiers mods = QGuiApplication::keyboardModifiers();
        const int part = hitPart(item, m_tree->clickedAt());
        if (part == 5 || part == 6) {
            // (the second half of a double-click must not unlock the Background one step further)
            const bool again = m_padlockClick.isValid() && m_padlockClick.elapsed() < QApplication::doubleClickInterval();
            m_padlockClick.start();
            if (l->isBackground && !(l->locks & Layer::LockAll)) {
                if (!again)
                    m_doc->layerFromBackground(l);
                return;
            }
        } else {
            m_padlockClick.invalidate();
        }
        if (part == 1) {
            if (mods & Qt::ControlModifier) {
                selectionFromMask(l, true);
            } else if (mods & Qt::AltModifier) {
                m_doc->setMaskEditing(true);
                m_doc->setMaskView(!m_doc->maskView());
            } else if (mods & Qt::ShiftModifier) {
                if (m_doc->refusesEdit(l))
                    return;
                l->mask.enabled = !l->mask.enabled;
                m_doc->commit(l->mask.enabled ? "Enable Layer Mask" : "Disable Layer Mask");
            } else {
                m_doc->setMaskEditing(true);
                m_doc->setMaskView(false);
                rebuild();
            }
        } else if (part == 0) {
            if (mods & Qt::ControlModifier) {
                selectionFromMask(l, false);
            } else if (!l->isSpecial()) {
                m_doc->setMaskEditing(false);
                m_doc->setMaskView(false);
                rebuild();
            }
        } else if (part == 2) {
            emit layerStyleRequested();
        } else if (part >= 6) { // Krita's switches at the end of the row
            if (part == 6) {
                m_doc->setSelectedLocks(Layer::LockAll, !(l->locks & Layer::LockAll));
            } else if (part == 8) {
                m_doc->setSelectedLocks(Layer::LockTransparency, !(l->locks & Layer::LockTransparency));
            } else if (QAction* a = Shortcuts::findCommand("Layer/Create/Release Clipping Mask"); a && a->isEnabled()) {
                a->trigger();
            }
        } else if (part == 5 && l->locks) {
            m_doc->setSelectedLocks(Layer::LockTransparency | Layer::LockPixels | Layer::LockPosition | Layer::LockAll, false);
        }
    });
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int column) {
        if (column != 1 || !m_doc)
            return;
        Layer* l = layerFor(item);
        if (!l)
            return;
        const int part = hitPart(item, m_tree->clickedAt());
        if (m_padlockClick.isValid() && m_padlockClick.elapsed() < 2 * QApplication::doubleClickInterval())
            return; // on a padlock that the first click has just opened
        if (part == 3) {
            // Double-click the name: rename the layer.
            item->setFlags(item->flags() | Qt::ItemIsEditable);
            m_tree->editItem(item, 1);
            return;
        }
        if (l->text && part == 0) {
            emit editTextRequested(l); // type layer thumbnail: edit the text
            return;
        }
        if (l->recipe && part == 0) {
            emit editRecipeRequested(l); // made with a window of its own: open it again
            return;
        }
        if (l->isSpecial() && (part == 0 || part == 1)) {
            emit propertiesRequested();
            return;
        }
        if (part == 5 || m_doc->refusesEdit(l))
            return;
        if (l->isBackground) {
            // Double-click the Background: make it a normal layer.
            m_doc->layerFromBackground(l);
            return;
        }
        // Thumbnail, fx badge or the empty part of the row: Layer Style.
        emit layerStyleRequested();
    });
    connect(m_tree, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
        if (m_updating || column != 1 || !m_doc)
            return;
        if (Layer* l = layerFor(item)) {
            const QString name = item->text(1);
            // Defer: renaming rebuilds the tree, which can't happen inside this signal.
            QMetaObject::invokeMethod(this, [this, l, name] { if (m_doc) m_doc->setLayerName(l, name); },
                                      Qt::QueuedConnection);
        }
    });
    connect(m_tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) {
        if (!m_updating) if (Layer* l = layerFor(item)) l->expanded = true;
    });
    connect(m_tree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* item) {
        if (!m_updating) if (Layer* l = layerFor(item)) l->expanded = false;
    });
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        if (!m_doc)
            return;
        if (QTreeWidgetItem* item = m_tree->itemAt(pos)) {
            Layer* l = layerFor(item);
            if (!m_doc->isLayerSelected(l))
                m_doc->setActiveLayer(l);
            // Right-click on the eye column: colour labels only, like the familiar editor.
            emit contextMenuRequested(m_tree->viewport()->mapToGlobal(pos), m_tree->columnAt(pos.x()) == 0);
            return;
        }
        emit contextMenuRequested(m_tree->viewport()->mapToGlobal(pos), false);
    });
    m_tree->onEmptyClick = [this] { emit emptyAreaClicked(); };
    m_tree->onMove = [this](Layer* layer, Layer* parent, int index) {
        if (m_doc)
            QMetaObject::invokeMethod(this, [this, layer, parent, index] {
                if (!m_doc)
                    return;
                // Dragging one of several selected layers moves them all.
                if (m_doc->isLayerSelected(layer) && m_doc->selectedLayers().size() > 1)
                    m_doc->moveLayers(m_doc->selectedLayers(), parent, index);
                else
                    m_doc->moveLayer(layer, parent, index);
            }, Qt::QueuedConnection);
    };

    setDocument(nullptr);
}

void LayersPanel::buildLockRow(QHBoxLayout* row)
{
    auto* label = new QLabel("Lock:", this);
    row->addWidget(label);
    row->addSpacing(2);
    const QIcon icons[4] = {
        smallIcon([](QPainter& p) {
            const QColor c = p.pen().color();
            // Checkerboard: transparent pixels.
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRectF(2.5, 2.5, 11, 11));
            for (int y = 0; y < 3; ++y)
                for (int x = 0; x < 3; ++x)
                    if ((x + y) % 2 == 0)
                        p.fillRect(QRectF(3.2 + x * 3.2, 3.2 + y * 3.2, 3.2, 3.2), c);
        }),
        smallIcon([](QPainter& p) { drawSmall(p, ":/icons/brush.svg"); }),
        smallIcon([](QPainter& p) {
            // Four arrows: position.
            p.drawLine(QPointF(8, 2), QPointF(8, 14));
            p.drawLine(QPointF(2, 8), QPointF(14, 8));
            for (const auto& [x, y, dx, dy] : {std::array<double, 4>{8, 1.8, 0, 1}, {8, 14.2, 0, -1}, {1.8, 8, 1, 0}, {14.2, 8, -1, 0}}) {
                p.drawLine(QPointF(x, y), QPointF(x + dx * 2 + dy * 2, y + dy * 2 + dx * 2));
                p.drawLine(QPointF(x, y), QPointF(x + dx * 2 - dy * 2, y + dy * 2 - dx * 2));
            }
        }),
        smallIcon([](QPainter& p) { drawPadlock(&p, QPointF(8, 9), p.pen().color(), true); }),
    };
    const char* tips[4] = {"Lock transparent pixels: painting only recolors what is already there",
                           "Lock image pixels: painting, filters and adjustments leave the layer alone",
                           "Lock position: the layer can't be moved or transformed", "Lock all: the layer can't be changed or deleted"};
    static const int flags[4] = {Layer::LockTransparency, Layer::LockPixels, Layer::LockPosition, Layer::LockAll};
    for (int i = 0; i < 4; ++i) {
        auto* b = new QToolButton(this);
        b->setIcon(icons[i]);
        b->setIconSize(QSize(16, 16));
        b->setCheckable(true);
        b->setAutoRaise(true);
        b->setToolTip(tips[i]);
        b->setAccessibleName(QString(tips[i]).section(':', 0, 0));
        b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QToolButton::clicked, this, [this, i](bool on) {
            if (m_doc)
                m_doc->setSelectedLocks(flags[i], on);
            syncControls();
        });
        row->addWidget(b);
        m_locks << b;
    }
}

void LayersPanel::buildFilterRow(QHBoxLayout* row)
{
    m_filterKind = new QComboBox(this);
    m_filterKind->addItems({"Kind", "Name", "Effect", "Mode", "Attribute", "Color", "Selected"});
    m_filterKind->setToolTip("Show only some layers in the list");
    m_filterKind->setFocusPolicy(Qt::NoFocus);
    m_filterName = new QLineEdit(this);
    m_filterName->setPlaceholderText("Layer name");
    m_filterName->setClearButtonEnabled(true);
    m_filterValue = new QComboBox(this);
    m_filterValue->setFocusPolicy(Qt::NoFocus);
    m_filterValue->setMinimumContentsLength(4);
    m_filterValue->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_filterNote = new QLabel(this);
    m_filterNote->setStyleSheet("color: #9a9a9a;");
    row->addWidget(m_filterKind);
    row->addWidget(m_filterName, 1);
    row->addWidget(m_filterValue, 1);
    row->addWidget(m_filterNote, 1);
    const QIcon icons[5] = {
        smallIcon([](QPainter& p) { drawSmall(p, ":/icons/landscape.svg"); }),
        smallIcon([](QPainter& p) {
            const QColor c = p.pen().color();
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(QRectF(2.5, 2.5, 11, 11));
            p.setBrush(c);
            p.drawPie(QRectF(2.5, 2.5, 11, 11), 270 * 16, 180 * 16);
        }),
        smallIcon([](QPainter& p) { drawSmall(p, ":/icons/type.svg"); }),
        smallIcon([](QPainter& p) { drawSmall(p, ":/icons/shape-rect.svg"); }),
        smallIcon([](QPainter& p) {
            const QColor c = p.pen().color();
            p.drawRect(QRectF(2.5, 2.5, 11, 11));
            p.fillRect(QRectF(7.5, 7.5, 6, 6), c);
        }),
    };
    const char* tips[5] = {"Show pixel layers", "Show adjustment and fill layers", "Show type layers", "Show shape layers", "Show smart objects"};
    for (int i = 0; i < 5; ++i) {
        auto* b = new QToolButton(this);
        b->setIcon(icons[i]);
        b->setIconSize(QSize(16, 16));
        b->setCheckable(true);
        b->setAutoRaise(true);
        b->setToolTip(tips[i]);
        b->setAccessibleName(tips[i]);
        b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QToolButton::clicked, this, [this] {
            m_filterOn = std::any_of(m_filterTypes.begin(), m_filterTypes.end(), [](QToolButton* t) { return t->isChecked(); });
            applyFilter();
        });
        row->addWidget(b);
        m_filterTypes << b;
    }
    row->addStretch();
    m_filterSwitch = new QToolButton(this);
    m_filterSwitch->setCheckable(true);
    m_filterSwitch->setAutoRaise(true);
    m_filterSwitch->setFocusPolicy(Qt::NoFocus);
    m_filterSwitch->setIcon(smallIcon([](QPainter& p) { drawSmall(p, ":/icons/search.svg"); }));
    m_filterSwitch->setToolTip("Turn layer filtering on or off");
    row->addWidget(m_filterSwitch);
    connect(m_filterSwitch, &QToolButton::clicked, this, [this](bool on) {
        m_filterOn = on;
        applyFilter();
    });
    connect(m_filterKind, &QComboBox::currentIndexChanged, this, [this] { filterKindChanged(); });
    connect(m_filterValue, &QComboBox::activated, this, [this] {
        m_filterOn = true;
        applyFilter();
    });
    connect(m_filterName, &QLineEdit::textChanged, this, [this](const QString& t) {
        m_filterOn = !t.trimmed().isEmpty();
        applyFilter();
    });
    filterKindChanged();
}

// Puts the panel's parts where the workspace style has them.
void LayersPanel::applyLook()
{
    const int style = Look::style();
    delete layout();
    for (QWidget* w : {static_cast<QWidget*>(m_blend), static_cast<QWidget*>(m_opacity), static_cast<QWidget*>(m_fill), m_filterRow, m_lockRow,
                       static_cast<QWidget*>(m_fx), static_cast<QWidget*>(m_maskButton), static_cast<QWidget*>(m_adjButton),
                       static_cast<QWidget*>(m_newGroup), static_cast<QWidget*>(m_newLayer), static_cast<QWidget*>(m_duplicate),
                       static_cast<QWidget*>(m_delete)}) {
        w->setParent(this);
        w->hide();
    }
    qDeleteAll(m_lookParts);
    m_lookParts.clear();
    m_blend->setMaximumWidth(QWIDGETSIZE_MAX);
    m_blend->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_opacity->setBarWidth(style == UiStyle::Krita || style == UiStyle::Gimp || style == UiStyle::PaintNet ? -1 : 0);
    m_opacity->setBarLabel(style == UiStyle::Gimp ? "Opacity" : "Opacity:");
    m_fill->setBarWidth(style == UiStyle::PaintNet || style == UiStyle::Krita || style == UiStyle::Gimp ? -1 : 0);

    auto button = [this](const QString& icon, const QString& tip, const std::function<void()>& act) {
        auto* b = new QToolButton(this);
        b->setIcon(Icons::get(QString(":/looks/common/%1.svg").arg(icon)));
        b->setIconSize(QSize(17, 17));
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::NoFocus);
        b->setToolTip(tip);
        if (act)
            connect(b, &QToolButton::clicked, this, act);
        m_lookParts << b;
        return b;
    };
    auto command = [button](const QString& icon, const QString& tip, const QString& id) {
        return button(icon, tip, [id] {
            if (QAction* a = Shortcuts::findCommand(id); a && a->isEnabled())
                a->trigger();
        });
    };
    // Everything the panel has no room for, in a little window under the button.
    auto more = [this, button](const QString& icon, const QString& tip, const QList<QWidget*>& what) {
        auto* box = new QFrame(this, Qt::Popup);
        box->setObjectName("LayerMore");
        box->setFrameShape(QFrame::StyledPanel);
        auto* v = new QVBoxLayout(box);
        v->setContentsMargins(8, 8, 8, 8);
        for (QWidget* w : what) {
            v->addWidget(w);
            w->show();
        }
        QToolButton* b = button(icon, tip, {});
        connect(b, &QToolButton::clicked, box, [b, box] {
            box->adjustSize();
            QPoint at = b->mapToGlobal(QPoint(b->width() - box->width(), b->height()));
            if (const QScreen* s = b->screen(); s && at.y() + box->height() > s->availableGeometry().bottom())
                at.setY(b->mapToGlobal(QPoint(0, 0)).y() - box->height());
            box->move(at);
            box->show();
        });
        // (what stands in the window goes back to the panel before it is deleted)
        m_lookParts.prepend(box);
        return b;
    };
    auto line = [this](std::initializer_list<QWidget*> list, int stretchAt, int spacing) {
        auto* h = new QHBoxLayout;
        h->setSpacing(spacing);
        int i = 0;
        for (QWidget* w : list) {
            if (w) {
                h->addWidget(w, i == stretchAt ? 1 : 0);
                w->show();
            } else {
                h->addStretch();
            }
            ++i;
        }
        return h;
    };
    auto* lay = new QVBoxLayout(this);
    // The check boxes: first column, shown at the right end where the style has them there.
    QHeaderView* head = m_tree->header();
    head->moveSection(head->visualIndex(0), checksAtRight() ? 1 : 0);
    m_tree->header()->resizeSection(0, checksAtRight() ? 26 : 22);
    head->setStretchLastSection(!checksAtRight());
    m_tree->setIconSize(QSize(thumbSize(), thumbSize()));
    QPalette pal = m_tree->palette(); // (the strip before the row's first cell)
    pal.setColor(QPalette::Highlight, Look::ui(selectedRow()));
    m_tree->setPalette(pal);

    switch (style) {
    case UiStyle::Krita: {
        lay->setContentsMargins(1, 1, 1, 2);
        lay->setSpacing(3);
        auto* filter = button("funnel", "Show only some layers", [this] { m_filterRow->setVisible(m_filterRow->isHidden()); });
        lay->addLayout(line({m_blend, filter}, 0, 6));
        auto* options = more("lines", "Fill opacity and locks", {m_fill, m_lockRow});
        lay->addLayout(line({m_opacity, options}, 0, 6));
        lay->addWidget(m_filterRow);
        lay->addWidget(m_tree, 1);
        auto* add = command("plus", "New layer. Hold for groups, masks and adjustments", "Layer/New/Layer");
        add->setPopupMode(QToolButton::MenuButtonPopup);
        auto* menu = new QMenu(add);
        menu->addAction("Paint Layer", m_newLayer, &QToolButton::click);
        menu->addAction("Group Layer", m_newGroup, &QToolButton::click);
        menu->addMenu(m_adjMenu)->setText("Fill or Filter Layer");
        menu->addAction("Transparency Mask", m_maskButton, &QToolButton::click);
        add->setMenu(menu);
        auto* down = command("down", "Move the layer down", "Layer/Arrange/Send Backward");
        auto* up = command("up", "Move the layer up", "Layer/Arrange/Bring Forward");
        auto* properties = button("sliders", "Layer properties and style", [this] { emit layerStyleRequested(); });
        auto* copy = button("copy", "Duplicate the layer", [this] { m_duplicate->click(); });
        auto* bin = button("bin", "Delete the layer", [this] { m_delete->click(); });
        for (QToolButton* b : {add, copy, down, up, properties, bin})
            b->setIconSize(QSize(20, 20));
        lay->addLayout(line({add, copy, down, up, properties, nullptr, bin}, -1, 4));
        break;
    }
    case UiStyle::Gimp: {
        lay->setContentsMargins(2, 2, 2, 3);
        lay->setSpacing(3);
        auto* mode = new QLabel("Mode", this);
        m_lookParts << mode;
        auto* reset = button("reset", "Back to Normal", [this] { m_blend->setCurrentIndex(m_blend->findData(int(BlendMode::Normal))); });
        lay->addLayout(line({mode, m_blend, reset}, 1, 5));
        lay->addLayout(line({m_opacity}, 0, 0));
        auto* eye = button("sel-shown", "Show or hide the layer", [this] {
            if (Layer* l = m_doc ? m_doc->activeLayer() : nullptr)
                m_doc->setLayerVisible(l, !l->visible);
        });
        eye->setIcon(Icons::get(":/icons/eye.svg"));
        auto* lock = more("reset", "Locks and fill opacity", {m_lockRow, m_fill});
        lock->setIcon(Icons::get(":/icons/lock.svg"));
        auto* search = button("funnel", "Find layers", [this] { m_filterRow->setVisible(m_filterRow->isHidden()); });
        search->setIcon(Icons::get(":/icons/search.svg"));
        lay->addLayout(line({eye, lock, m_fx, nullptr, search}, -1, 7));
        lay->addWidget(m_filterRow);
        lay->addWidget(m_tree, 1);
        lay->addLayout(line({button("new-layer", "New layer", [this] { m_newLayer->click(); }), nullptr,
                             button("new-group", "New layer group", [this] { m_newGroup->click(); }), nullptr,
                             command("up", "Raise the layer", "Layer/Arrange/Bring Forward"), nullptr,
                             command("down", "Lower the layer", "Layer/Arrange/Send Backward"), nullptr,
                             button("copy", "Duplicate the layer", [this] { m_duplicate->click(); }), nullptr,
                             m_adjButton, nullptr,
                             command("merge", "Merge with the layer below", "Layer/Merge Down"), nullptr,
                             button("mask", "Add a layer mask", [this] { m_maskButton->click(); }), nullptr,
                             button("delete", "Delete the layer", [this] { m_delete->click(); })}, -1, 0));
        break;
    }
    case UiStyle::PaintNet: {
        lay->setContentsMargins(0, 0, 0, 0);
        lay->setSpacing(0);
        lay->addWidget(m_filterRow);
        lay->addWidget(m_tree, 1);
        auto* properties = more("sliders", "Layer properties: blending, opacity, effects, masks and locks",
                                {m_blend, m_opacity, m_fill, m_lockRow, m_fx, m_maskButton, m_adjButton, m_newGroup});
        auto* add = button("plus", "Add a new layer", [this] { m_newLayer->click(); });
        add->setIcon(Icons::get(":/icons/layer-new.svg"));
        auto* bin = button("bin", "Delete the layer", [this] { m_delete->click(); });
        bin->setIcon(Icons::get(":/icons/trash.svg"));
        auto* bottom = line({add, bin, button("copy", "Duplicate the layer", [this] { m_duplicate->click(); }),
                             command("merge", "Merge with the layer below", "Layer/Merge Down"),
                             command("up", "Move the layer up", "Layer/Arrange/Bring Forward"),
                             command("down", "Move the layer down", "Layer/Arrange/Send Backward"), properties, nullptr}, -1, 0);
        bottom->setContentsMargins(1, 1, 1, 1);
        lay->addLayout(bottom);
        break;
    }
    case UiStyle::Affinity: {
        lay->setContentsMargins(0, 3, 0, 3);
        lay->setSpacing(3);
        m_blend->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        auto* options = more("gear", "Fill opacity, locks, and which layers to show", {m_fill, m_lockRow, m_filterRow});
        auto* lock = button("anchor", "Lock the layer", [this] {
            if (Layer* l = m_doc ? m_doc->activeLayer() : nullptr)
                m_doc->setSelectedLocks(Layer::LockAll, !(l->locks & Layer::LockAll));
        });
        lock->setIcon(Icons::get(":/icons/lock.svg"));
        for (QToolButton* b : {options, lock})
            b->setIconSize(QSize(15, 15));
        auto* first = line({m_opacity, m_blend, options, lock}, 1, 3);
        first->setContentsMargins(8, 0, 4, 0);
        lay->addLayout(first);
        lay->addWidget(m_tree, 1);
        auto* bottom = line({button("edit", "Layer style", [this] { emit layerStyleRequested(); }), nullptr, m_fx, m_maskButton,
                             button("hourglass", "New live filter layer", [this] {
                                 // The menu of the same name, under the button.
                                 if (QAction* a = Shortcuts::findCommand("Layer/New Live Filter Layer/Gaussian Blur"))
                                     for (QObject* o : a->associatedObjects())
                                         if (auto* m = qobject_cast<QMenu*>(o); m && m->title().contains("Live")) {
                                             m->popup(QCursor::pos());
                                             return;
                                         }
                             }),
                             m_adjButton, nullptr, button("insert-inside", "New layer", [this] { m_newLayer->click(); }), m_newGroup,
                             command("pattern", "New pattern fill layer", "Layer/New Fill Layer/Pattern"),
                             button("bin", "Delete the layer", [this] { m_delete->click(); })}, -1, 1);
        bottom->setContentsMargins(5, 0, 5, 0);
        lay->addLayout(bottom);
        break;
    }
    default: {
        lay->setContentsMargins(6, 6, 6, 4);
        lay->setSpacing(4);
        lay->addWidget(m_filterRow);
        m_filterRow->show();
        lay->addLayout(line({m_blend, m_opacity}, 0, 4));
        m_lockRow->show();
        auto* second = line({m_lockRow, nullptr, m_fill}, -1, 1);
        lay->addLayout(second);
        lay->addWidget(m_tree, 1);
        lay->addLayout(line({nullptr, m_fx, m_maskButton, m_adjButton, m_newGroup, m_newLayer, m_duplicate, m_delete}, -1, 4));
        break;
    }
    }
    const bool standard = style == UiStyle::Standard;
    m_tree->setStyleSheet(standard ? QString("QTreeWidget { background: #262626; border: none; }"
                                             "QTreeWidget::item { padding: 3px 2px; border-bottom: 1px solid #1e1e1e; }"
                                             "QTreeWidget::item:selected { background: #4a4a4a; color: white; }")
                                   : QString("QTreeWidget { background: #262626; border: none; } QTreeWidget::item { padding: 0; }"));
    if (!standard && m_filterOn)
        m_filterRow->show();
    if (m_doc)
        rebuild();
}

void LayersPanel::filterKindChanged()
{
    const int kind = m_filterKind->currentIndex();
    m_filterName->setVisible(kind == Name);
    m_filterValue->setVisible(kind == Effect || kind == Mode || kind == Attribute || kind == Label);
    m_filterNote->setVisible(kind == Selected);
    for (QToolButton* b : m_filterTypes)
        b->setVisible(kind == Kind);
    m_filterValue->clear();
    switch (kind) {
    case Effect:
        m_filterValue->addItems({"Any Effect", "Bevel & Emboss", "Stroke", "Inner Shadow", "Inner Glow", "Satin", "Color Overlay",
                                 "Gradient Overlay", "Pattern Overlay", "Outer Glow", "Drop Shadow"});
        break;
    case Mode:
        for (const auto& m : blendModes())
            m_filterValue->addItem(m.name, int(m.mode));
        m_filterValue->setCurrentIndex(m_filterValue->findData(int(BlendMode::Normal)));
        break;
    case Attribute:
        m_filterValue->addItems({"Visible", "Hidden", "Locked", "Empty", "Linked", "Clipped", "Layer Mask", "Vector Mask", "Layer Effects",
                                 "Blend If", "Clone"});
        break;
    case Label:
        m_filterValue->addItems({"No Color", "Red", "Orange", "Yellow", "Green", "Blue", "Violet", "Gray"});
        break;
    default:
        break;
    }
    // Picking what to filter by starts the filter; Kind and Name wait for a choice.
    m_filterOn = kind >= Effect;
    if (kind == Kind)
        m_filterOn = std::any_of(m_filterTypes.begin(), m_filterTypes.end(), [](QToolButton* t) { return t->isChecked(); });
    if (kind == Name)
        m_filterOn = !m_filterName->text().trimmed().isEmpty();
    if (kind == Selected) {
        m_isolated.clear();
        if (m_doc)
            for (const Layer* l : m_doc->selectedLayers())
                m_isolated.push_back(l->id());
        m_filterNote->setText(m_isolated.size() == 1 ? QString("1 layer") : QString("%1 layers").arg(m_isolated.size()));
    }
    applyFilter();
}

bool LayersPanel::matchesFilter(const Layer& l) const
{
    const int value = m_filterValue->currentIndex();
    const QString text = m_filterValue->currentText();
    switch (m_filterKind->currentIndex()) {
    case Kind: {
        if (l.isGroup)
            return false; // groups show when something inside them does
        const int type = l.isSpecial() ? 1 : l.text ? 2 : l.shape ? 3 : l.smart ? 4 : 0;
        return m_filterTypes[type]->isChecked();
    }
    case Name:
        return l.name.contains(m_filterName->text().trimmed(), Qt::CaseInsensitive);
    case Effect: {
        const QStringList on = l.style ? l.style->activeNames() : QStringList();
        return value <= 0 ? !on.isEmpty() : on.contains(text);
    }
    case Mode:
        return int(l.blend) == m_filterValue->currentData().toInt();
    case Attribute:
        switch (value) {
        case 0: return l.visible;
        case 1: return !l.visible;
        case 2: return l.isLocked(Layer::LockAll) || l.locks != 0 || l.isBackground;
        case 3: return l.isGroup ? l.children.empty() : !l.isSpecial() && LayerTransform::contentRect(&l).isEmpty();
        case 4: return l.linkId != 0;
        case 5: return l.clipped;
        case 6: return !l.mask.isNull();
        case 7: return bool(l.vmask);
        case 8: return l.style && !l.style->activeNames().isEmpty();
        case 9: return l.blendIfActive();
        default: return l.cloneOf != 0;
        }
    case Label:
        return l.colorLabel == value;
    default:
        return std::find(m_isolated.begin(), m_isolated.end(), l.id()) != m_isolated.end();
    }
}

void LayersPanel::applyFilter()
{
    m_filterSwitch->setChecked(m_filterOn);
    if (!m_tree)
        return;
    // A group shows when it matches or when something inside does. Layers inside an isolated group show too.
    std::function<bool(QTreeWidgetItem*, bool)> walk = [&](QTreeWidgetItem* item, bool insideMatch) {
        const Layer* l = layerFor(item);
        const bool self = !m_filterOn || insideMatch || (l && matchesFilter(*l));
        bool any = self;
        const bool pass = m_filterOn && self && m_filterKind->currentIndex() == Selected;
        for (int i = 0; i < item->childCount(); ++i)
            any = walk(item->child(i), pass) || any;
        item->setHidden(!any);
        return any;
    };
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i)
        walk(m_tree->topLevelItem(i), false);
}

bool LayersPanel::isolating() const { return m_filterOn && m_filterKind->currentIndex() == Selected; }

void LayersPanel::toggleIsolate()
{
    if (isolating()) {
        m_filterKind->setCurrentIndex(Kind);
        for (QToolButton* b : m_filterTypes)
            b->setChecked(false);
        m_filterOn = false;
        applyFilter();
    } else if (m_filterKind->currentIndex() == Selected) {
        filterKindChanged();
    } else {
        m_filterKind->setCurrentIndex(Selected);
    }
}

void LayersPanel::findLayers()
{
    m_filterRow->show();
    m_filterKind->setCurrentIndex(Name);
    m_filterName->setFocus();
    m_filterName->selectAll();
}

void LayersPanel::setDocument(Document* doc)
{
    for (const auto& c : m_conns)
        disconnect(c);
    m_conns.clear();
    m_doc = doc;
    if (doc) {
        m_conns << connect(doc, &Document::layersChanged, this, &LayersPanel::rebuild);
        m_conns << connect(doc, &Document::activeLayerChanged, this, [this] {
            if (m_updating)
                return;
            m_updating = true;
            for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
                if (layerFor(*it) == m_doc->activeLayer() && m_tree->currentItem() != *it)
                    m_tree->setCurrentItem(*it);
            m_updating = false;
            m_lastActive = m_doc->activeLayer();
            syncControls();
        });
        m_conns << connect(doc, &Document::layerSelectionChanged, this, [this] {
            if (m_updating)
                return;
            m_updating = true;
            for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
                (*it)->setSelected(m_doc->isLayerSelected(layerFor(*it)));
            m_updating = false;
            syncControls();
        });
    }
    rebuild();
}

Layer* LayersPanel::layerFor(QTreeWidgetItem* item) const
{
    return item ? reinterpret_cast<Layer*>(item->data(1, kLayerRole).value<quintptr>()) : nullptr;
}

QPixmap LayersPanel::thumbnail(const Layer& layer) const
{
    const qreal dpr = devicePixelRatioF();
    QPixmap pm(QSize(thumbSize(), thumbSize()) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.scale(double(thumbSize()) / kThumb, double(thumbSize()) / kThumb);
    if (layer.isGroup) {
        if (layer.isArtboard()) {
            // Artboard: a small frame with corner ticks.
            p.setRenderHint(QPainter::Antialiasing);
            p.setPen(QPen(Look::ui(QColor(0xd0, 0xd0, 0xd0)), 1.2));
            p.setBrush(Qt::NoBrush);
            const QRectF f(10.5, 10.5, kThumb - 21, kThumb - 21);
            p.drawRect(f);
            p.drawLine(QPointF(f.left(), 5), QPointF(f.left(), 8.5));
            p.drawLine(QPointF(5, f.top()), QPointF(8.5, f.top()));
            p.drawLine(QPointF(f.right(), f.bottom() + 2), QPointF(f.right(), f.bottom() + 5.5));
            p.drawLine(QPointF(f.right() + 2, f.bottom()), QPointF(f.right() + 5.5, f.bottom()));
        } else
        Icons::get(":/icons/folder.svg").paint(&p, QRect(5, 5, kThumb - 10, kThumb - 10));
        return pm;
    }
    if (layer.adjustment) {
        p.drawImage(QRect(2, 2, kThumb - 4, kThumb - 4), Adjustments::layerIcon(layer.adjustment->kind, int((kThumb - 4) * dpr)));
        return pm;
    }
    if (layer.fill) {
        const QRect r(3, 3, kThumb - 6, kThumb - 6);
        QImage sw(r.size() * dpr, QImage::Format_ARGB32_Premultiplied);
        const FillData& f = *layer.fill;
        for (int y = 0; y < sw.height(); ++y)
            for (int x = 0; x < sw.width(); ++x)
                sw.setPixel(x, y, qPremultiply(f.colorAt(x * 4.0, y * 4.0, sw.size() * 4)));
        p.drawImage(r, sw);
        p.setPen(Look::ui(QColor(0x14, 0x14, 0x14)));
        p.drawRect(QRectF(r).adjusted(-0.5, -0.5, 0.5, 0.5));
        return pm;
    }
    if (layer.text) {
        // Type layers show a "T" badge instead of their pixels.
        const QRect r(3, 3, kThumb - 6, kThumb - 6);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Look::ui(QColor(0x14, 0x14, 0x14)));
        p.setBrush(QColor(0xe8, 0xe8, 0xe8));
        p.drawRoundedRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5), 2, 2);
        QFont f = p.font();
        f.setPixelSize(r.height() * 3 / 4);
        f.setBold(true);
        p.setFont(f);
        p.setPen(QColor(0x30, 0x30, 0x30));
        p.drawText(r, Qt::AlignCenter, "T");
        return pm;
    }
    // Box with the document's proportions.
    const QSize docSize = m_doc->size();
    const QSize box = docSize.scaled(kThumb - 4, kThumb - 4, Qt::KeepAspectRatio);
    const QRect r((kThumb - box.width()) / 2, (kThumb - box.height()) / 2, box.width(), box.height());
    for (int y = 0; y < r.height(); y += 4)
        for (int x = 0; x < r.width(); x += 4)
            p.fillRect(QRect(r.x() + x, r.y() + y, 4, 4).intersected(r),
                       ((x + y) / 4) % 2 ? QColor(0xcc, 0xcc, 0xcc) : Qt::white);
    const double s = double(box.width()) / docSize.width();
    const QRectF target(r.x() + layer.offset.x() * s, r.y() + layer.offset.y() * s,
                        layer.image.width() * s, layer.image.height() * s);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.setClipRect(r);
    if (!layer.image.isNull())
        p.drawImage(target, quickThumb(layer.image, (target.size() * dpr * std::max(1.0, double(thumbSize()) / kThumb)).toSize().expandedTo(QSize(1, 1))));
    p.setClipping(false);
    p.setPen(Look::ui(QColor(0x14, 0x14, 0x14)));
    p.drawRect(QRectF(r).adjusted(-0.5, -0.5, 0.5, 0.5));
    if (layer.smart) {
        // Smart object badge: a small page with a folded corner, bottom right.
        const QRectF b(kThumb - 12, kThumb - 12, 10, 10);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(QColor(0x20, 0x20, 0x20), 1));
        p.setBrush(QColor(0xf0, 0xf0, 0xf0));
        p.drawRect(b);
        QPainterPath page;
        page.moveTo(b.left() + 2.5, b.top() + 2);
        page.lineTo(b.left() + 6, b.top() + 2);
        page.lineTo(b.left() + 7.5, b.top() + 3.5);
        page.lineTo(b.left() + 7.5, b.bottom() - 2);
        page.lineTo(b.left() + 2.5, b.bottom() - 2);
        page.closeSubpath();
        p.setBrush(Qt::NoBrush);
        p.drawPath(page);
        if (!layer.smart->linkedPath.isEmpty()) {
            // Linked smart object: a chain link beside the page (red when the file is missing).
            const bool missing = SmartObjects::linkStatus(*layer.smart) == 2;
            const QRectF lb(kThumb - 24, kThumb - 12, 11, 10);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0xf0, 0xf0, 0xf0));
            p.drawRoundedRect(lb, 2, 2);
            p.setPen(QPen(missing ? QColor(0xd0, 0x20, 0x20) : QColor(0x20, 0x20, 0x20), 1.2));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(QRectF(lb.left() + 1.5, lb.top() + 3, 5, 4), 2, 2);
            p.drawRoundedRect(QRectF(lb.left() + 4.5, lb.top() + 3, 5, 4), 2, 2);
        }
    }
    return pm;
}

QPixmap LayersPanel::vectorMaskThumbnail(const Layer& layer) const
{
    if (!layer.vmask)
        return QPixmap();
    const qreal dpr = devicePixelRatioF();
    QPixmap pm(QSize(thumbSize(), thumbSize()) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.scale(double(thumbSize()) / kThumb, double(thumbSize()) / kThumb);
    const QSize docSize = m_doc->size();
    const QSize box = docSize.scaled(kThumb - 4, kThumb - 4, Qt::KeepAspectRatio);
    const QRect r((kThumb - box.width()) / 2, (kThumb - box.height()) / 2, box.width(), box.height());
    QImage img(box * dpr, QImage::Format_Grayscale8);
    for (int y = 0; y < img.height(); ++y) {
        uchar* o = img.scanLine(y);
        for (int x = 0; x < img.width(); ++x) {
            // Shown parts white, hidden parts grey (like the familiar editor).
            const float v = layer.vmask->at(int(x * double(docSize.width()) / img.width()), int(y * double(docSize.height()) / img.height()));
            o[x] = uchar(128 + 127 * v);
        }
    }
    p.drawImage(r, img);
    p.setPen(Look::ui(QColor(0x14, 0x14, 0x14)));
    p.drawRect(QRectF(r).adjusted(-0.5, -0.5, 0.5, 0.5));
    return pm;
}

QPixmap LayersPanel::maskThumbnail(const Layer& layer) const
{
    const bool live = layer.liveMask && layer.liveMask->enabled && layer.liveMaskImage.size() == m_doc->size();
    if (layer.mask.isNull() && !layer.isSpecial() && !live)
        return QPixmap();
    const qreal dpr = devicePixelRatioF();
    QPixmap pm(QSize(thumbSize(), thumbSize()) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.scale(double(thumbSize()) / kThumb, double(thumbSize()) / kThumb);
    const QSize docSize = m_doc->size();
    const QSize box = docSize.scaled(kThumb - 4, kThumb - 4, Qt::KeepAspectRatio);
    const QRect r((kThumb - box.width()) / 2, (kThumb - box.height()) / 2, box.width(), box.height());
    QImage img(box * dpr, QImage::Format_Grayscale8);
    for (int y = 0; y < img.height(); ++y) {
        uchar* o = img.scanLine(y);
        for (int x = 0; x < img.width(); ++x)
        {
            const int dx = int(x * double(docSize.width()) / img.width()), dy = int(y * double(docSize.height()) / img.height());
            o[x] = layer.mask.valueAt(dx, dy);
            if (live)
                o[x] = uchar(o[x] * (reinterpret_cast<const quint16*>(layer.liveMaskImage.constScanLine(dy))[dx] >> 8) / 255);
        }
    }
    p.drawImage(r, img);
    p.setPen(Look::ui(QColor(0x14, 0x14, 0x14)));
    p.drawRect(QRectF(r).adjusted(-0.5, -0.5, 0.5, 0.5));
    return pm;
}

int LayersPanel::hitPart(QTreeWidgetItem* item, const QPoint& pos) const
{
    const QRect cell = m_tree->cellRect(item, 1);
    if (LayerRowDelegate::switches())
        for (int i = 0; i < 3; ++i)
            if (LayerRowDelegate::switchRect(cell, i).contains(pos))
                return 6 + i;
    if (LayerRowDelegate::thumbRect(cell).adjusted(-2, -2, 2, 2).contains(pos))
        return 0;
    if (!item->data(1, kMaskRole).value<QPixmap>().isNull() && LayerRowDelegate::maskRect(cell).adjusted(-2, -2, 2, 2).contains(pos))
        return 1;
    if (item->data(1, kFxRole).toBool() && LayerRowDelegate::fxRect(cell).contains(pos))
        return 2;
    if (!LayerRowDelegate::switches() && item->data(1, kLockRole).toInt() &&
        LayerRowDelegate::lockRect(cell, item->data(1, kFxRole).toBool(), item->data(1, kLinkRole).toBool()).contains(pos))
        return 5; // the padlock
    if (cell.contains(pos)) {
        const int left = LayerRowDelegate::textLeft(cell, !item->data(1, kMaskRole).value<QPixmap>().isNull(),
                                                    !item->data(1, kVMaskRole).value<QPixmap>().isNull());
        QFont f = item->font(1);
        const int w = QFontMetrics(f).horizontalAdvance(item->text(1));
        if (pos.x() >= left - 2 && pos.x() <= left + w + 4)
            return 3; // on the name
        if (pos.x() > left + w + 4)
            return 4; // empty space right of the name
    }
    return -1;
}

void LayersPanel::selectionFromMask(Layer* l, bool fromMask)
{
    QImage sel(m_doc->size(), QImage::Format_Grayscale8);
    for (int y = 0; y < sel.height(); ++y) {
        uchar* o = sel.scanLine(y);
        for (int x = 0; x < sel.width(); ++x) {
            if (fromMask) {
                o[x] = l->mask.valueAt(x, y);
            } else {
                const int lx = x - l->offset.x(), ly = y - l->offset.y();
                o[x] = (lx >= 0 && ly >= 0 && lx < l->image.width() && ly < l->image.height())
                           ? uchar(qAlpha(l->image.pixel(lx, ly))) : 0;
            }
        }
    }
    m_doc->setSelection(sel, "Load Selection");
}

void LayersPanel::setAdjustmentMenus(QMenu* fill, QMenu* adjustment)
{
    m_adjMenu->clear();
    for (QAction* a : fill->actions())
        m_adjMenu->addAction(a);
    m_adjMenu->addSeparator();
    for (QAction* a : adjustment->actions())
        a->isSeparator() ? (void)m_adjMenu->addSeparator() : (void)m_adjMenu->addAction(a);
}

void LayersPanel::setStyleMenu(QMenu* style)
{
    m_fx->setMenu(style);
}

void LayersPanel::addItems(Layer* group, QTreeWidgetItem* parentItem)
{
    // Top of the stack is shown first.
    for (auto it = group->children.rbegin(); it != group->children.rend(); ++it) {
        Layer* l = it->get();
        auto* item = parentItem ? new QTreeWidgetItem(parentItem) : new QTreeWidgetItem(m_tree);
        item->setData(1, kLayerRole, QVariant::fromValue(quintptr(l)));
        item->setData(0, kVisibleRole, l->visible);
        item->setToolTip(0, l->visible ? "Hide layer" : "Show layer");
        item->setText(1, l->name);
        item->setData(1, kThumbRole, thumbnail(*l));
        item->setData(1, kMaskRole, maskThumbnail(*l));
        item->setData(1, kMaskOffRole, !l->mask.enabled);
        item->setData(1, kVMaskRole, vectorMaskThumbnail(*l));
        item->setData(1, kVMaskOffRole, l->vmask && !l->vmask->enabled);
        item->setData(1, kTargetRole, (l == m_doc->activeLayer() && m_doc->maskEditing()) ? 1 : 0);
        item->setData(1, kFxRole, l->style && (l->style->any() || !l->style->activeNames().isEmpty()));
        item->setData(0, kLabelRole, l->colorLabel);
        item->setData(1, kLinkRole, l->linkId != 0);
        const int locks = l->isBackground ? l->locks & Layer::LockAll : l->locks;
        // (the Background, and layers inside a locked group: an outlined padlock)
        item->setData(1, kLockRole, (locks & Layer::LockAll) ? 2 : (locks || l->isBackground || l->isLocked(Layer::LockAll)) ? 1 : 0);
        item->setData(1, kClippedRole, l->clipped);
        item->setData(1, kAlphaRole, (l->locks & Layer::LockTransparency) != 0);
        Qt::ItemFlags flags = Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled;
        if (l->isGroup)
            flags |= Qt::ItemIsDropEnabled;
        item->setFlags(flags);

        QStringList tip;
        if (l->isBackground)
            tip << "Background layer";
        if (locks & Layer::LockAll) {
            tip << "Locked: click the padlock to unlock it";
        } else if (l->isLocked(Layer::LockAll)) {
            tip << "Locked with its group";
        } else if (l->isBackground) {
            tip << "Locked in place: click the padlock to make it a normal layer";
        } else if (locks) {
            QStringList what;
            if (l->locks & Layer::LockTransparency) what << "transparent pixels";
            if (l->locks & Layer::LockPixels) what << "image pixels";
            if (l->locks & Layer::LockPosition) what << "position";
            tip << "Locked: " + what.join(", ");
        }
        if (l->clipped)
            tip << "Clipped to the layer below";
        if (!l->mask.isNull())
            tip << "Has a layer mask: click its thumbnail to paint on it, Shift-click to turn it off, "
                   "Alt-click to view it, Ctrl-click to load it as a selection";
        if (l->liveMask)
            tip << "Live mask: follows the picture (Layer \u203A Live Mask, or Properties)";
        if (l->vmask)
            tip << "Has a vector mask: edit its path with the Pen and Path Selection tools; Layer › Vector Mask turns it off, deletes or rasterizes it";
        if (l->adjustment)
            tip << QString("Adjustment layer (%1): double-click to edit").arg(Adjustments::name(l->adjustment->kind));
        if (l->fill)
            tip << "Fill layer: double-click to edit";
        if (l->style && !l->style->activeNames().isEmpty())
            tip << "Effects: " + l->style->activeNames().join(", ");
        if (l->blend != BlendMode::Normal && l->blend != BlendMode::PassThrough)
            tip << QString("Blend mode: %1").arg(blendModeInfo(l->blend).name);
        if (!l->unsupportedNote.isEmpty()) {
            tip << QString("Not fully supported yet: %1").arg(l->unsupportedNote);
            item->setForeground(1, QColor(0xe0, 0xb0, 0x50));
        }
        if (l->clipped)
            item->setText(1, QString::fromUtf8("↳ ") + l->name);
        if (l->isBackground) {
            QFont f = item->font(1);
            f.setItalic(true);
            item->setFont(1, f);
        }
        item->setToolTip(1, tip.join("\n"));
        item->setToolTip(0, "Show/hide layer");

        if (l->isGroup) {
            addItems(l, item);
            item->setExpanded(l->expanded);
        }
        if (l == m_doc->activeLayer())
            m_tree->setCurrentItem(item);
    }
}

void LayersPanel::rebuild()
{
    // Keep the list where the user left it: the tree is rebuilt after every
    // layer change, which would otherwise jump back to the top.
    QScrollBar* bar = m_tree->verticalScrollBar();
    const int scroll = bar->value();
    const bool sameDoc = m_lastDoc == m_doc.data();
    m_tree->setUpdatesEnabled(false);
    m_updating = true;
    m_tree->clear();
    if (m_doc)
        addItems(m_doc->root(), nullptr);
    bool groups = Look::standard(); // the other styles keep no room for arrows until there is a group
    for (int i = 0; i < m_tree->topLevelItemCount() && !groups; ++i)
        groups = m_tree->topLevelItem(i)->childCount() > 0;
    m_tree->setRootIsDecorated(groups);
    if (m_doc)
        for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
            if (m_doc->isLayerSelected(layerFor(*it)))
                (*it)->setSelected(true);
    applyFilter();
    m_updating = false;
    Layer* active = m_doc ? m_doc->activeLayer() : nullptr;
    m_tree->doItemsLayout(); // make sure the scroll range is up to date
    if (sameDoc)
        bar->setValue(scroll);
    // Only scroll when the selected layer changed (e.g. a new layer was added).
    if (QTreeWidgetItem* cur = m_tree->currentItem(); cur && (!sameDoc || active != m_lastActive))
        m_tree->scrollToItem(cur, QAbstractItemView::EnsureVisible);
    m_lastDoc = m_doc.data();
    m_lastActive = active;
    m_tree->setUpdatesEnabled(true);
    syncControls();
}

void LayersPanel::syncControls()
{
    Layer* l = m_doc ? m_doc->activeLayer() : nullptr;
    const bool has = l != nullptr;
    m_blend->setEnabled(has && !l->isBackground);
    m_opacity->setEnabled(has && !l->isBackground);
    m_fill->setEnabled(has && !l->isBackground && !l->isGroup);
    m_newLayer->setEnabled(m_doc != nullptr);
    m_newGroup->setEnabled(m_doc != nullptr);
    m_duplicate->setEnabled(has);
    m_delete->setEnabled(has && m_doc->layerCount() > 1);
    const bool background = has && l->isBackground; // locked completely or not at all
    static const int flags[4] = {Layer::LockTransparency, Layer::LockPixels, Layer::LockPosition, Layer::LockAll};
    for (int i = 0; i < m_locks.size(); ++i) {
        m_locks[i]->setEnabled(has && (i == 3 || (!background && !(l->locks & Layer::LockAll))));
        m_locks[i]->setChecked(has && (i == 3 || !background) && (l->locks & (flags[i] | Layer::LockAll)));
    }
    if (has && l->isLocked(Layer::LockAll)) {
        m_blend->setEnabled(false);
        m_opacity->setEnabled(false);
        m_fill->setEnabled(false);
    }
    if (!has)
        return;
    m_updating = true;
    // Pass Through only applies to groups.
    auto* model = qobject_cast<QStandardItemModel*>(m_blend->model());
    if (model)
        if (QStandardItem* item = model->item(0))
            item->setEnabled(l->isGroup);
    m_blend->setCurrentIndex(m_blend->findData(int(l->blend)));
    m_opacity->setValue(qRound(l->opacity / 2.55));
    m_fill->setValue(qRound(l->fillOpacity / 2.55));
    m_updating = false;
}

// Layers dragged from the list onto the buttons at the bottom: trash deletes, new layer or
// duplicate copies, folder puts it in a new group, mask adds a layer mask, fx opens Layer Style.
bool LayersPanel::eventFilter(QObject* obj, QEvent* event)
{
    auto* button = qobject_cast<QToolButton*>(obj);
    if (!button || !m_doc)
        return QWidget::eventFilter(obj, event);
    switch (event->type()) {
    case QEvent::DragEnter:
    case QEvent::DragMove: {
        auto* e = static_cast<QDropEvent*>(event);
        if (e->source() == m_tree && layerFor(m_tree->currentItem())) {
            e->setDropAction(Qt::CopyAction);
            e->accept();
            button->setDown(true);
            return true;
        }
        return false;
    }
    case QEvent::DragLeave:
        button->setDown(false);
        return false;
    case QEvent::Drop: {
        auto* e = static_cast<QDropEvent*>(event);
        button->setDown(false);
        Layer* l = layerFor(m_tree->currentItem());
        if (e->source() != m_tree || !l)
            return false;
        // Copy, not move: the list must not remove the row itself.
        e->setDropAction(Qt::CopyAction);
        e->accept();
        QPointer<Document> doc = m_doc;
        QMetaObject::invokeMethod(this, [this, doc, l, button] {
            if (!doc || doc != m_doc)
                return;
            // The layer may be gone if the document changed meanwhile.
            bool found = false;
            std::function<void(Layer*)> scan = [&](Layer* g) {
                for (const auto& c : g->children) {
                    if (c.get() == l)
                        found = true;
                    scan(c.get());
                }
            };
            scan(doc->root());
            if (!found)
                return;
            if (!doc->isLayerSelected(l)) // otherwise all the selected layers were dragged
                doc->setActiveLayer(l);
            if (button == m_delete) {
                doc->deleteSelectedLayers();
            } else if (button == m_newLayer || button == m_duplicate) {
                doc->duplicateSelectedLayers();
            } else if (button == m_newGroup) {
                doc->groupSelectedLayers();
            } else if (button == m_maskButton) {
                emit addMaskRequested();
            } else if (button == m_fx) {
                emit layerStyleRequested();
            }
        }, Qt::QueuedConnection);
        return true;
    }
    default:
        return QWidget::eventFilter(obj, event);
    }
}
