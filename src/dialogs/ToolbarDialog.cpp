#include "dialogs/ToolbarDialog.h"
#include "looks/Icons.h"

#include "Shortcuts.h"
#include "ToolLayout.h"

#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QGridLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QVBoxLayout>

namespace {
constexpr int kName = Qt::UserRole;     // tool name; empty = divider
constexpr int kLine = Qt::UserRole + 1; // divider that also draws a line in the tool bar

class Delegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p, const QStyleOptionViewItem& o, const QModelIndex& i) const override
    {
        if (!i.data(kName).toString().isEmpty()) {
            QStyledItemDelegate::paint(p, o, i);
            return;
        }
        const bool line = i.data(kLine).toBool();
        if (o.state & QStyle::State_Selected)
            p->fillRect(o.rect, o.palette.highlight());
        p->setPen(QPen(line ? QColor(190, 190, 190) : QColor(110, 110, 110), line ? 2 : 1, line ? Qt::SolidLine : Qt::DashLine));
        p->drawLine(o.rect.left() + 6, o.rect.center().y(), o.rect.right() - 6, o.rect.center().y());
    }
    QSize sizeHint(const QStyleOptionViewItem& o, const QModelIndex& i) const override
    {
        return i.data(kName).toString().isEmpty() ? QSize(60, 11) : QStyledItemDelegate::sizeHint(o, i).expandedTo(QSize(0, 24));
    }
};

QListWidgetItem* divider(bool line)
{
    auto* it = new QListWidgetItem;
    it->setData(kLine, line);
    it->setToolTip("Tools between two dividers share one slot. Double-click to show a line there in the tool bar.");
    it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
    return it;
}

QListWidgetItem* toolItem(const ToolVariant& v)
{
    const QString key = Shortcuts::toolKey(v);
    auto* it = new QListWidgetItem(Icons::get(v.iconPath), key.isEmpty() ? v.name : v.name + "   (" + key + ")");
    it->setData(kName, v.name);
    it->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
    return it;
}
} // namespace

ToolbarDialog::ToolbarDialog(QWidget* parent)
    : QDialog(parent)
{
    setWindowTitle("Customize Toolbar");
    auto list = [this] {
        auto* l = new QListWidget(this);
        l->setItemDelegate(new Delegate(l));
        l->setDragDropMode(QAbstractItemView::DragDrop);
        l->setDefaultDropAction(Qt::MoveAction);
        l->setSelectionMode(QAbstractItemView::ExtendedSelection);
        l->setIconSize(QSize(18, 18));
        l->setMinimumSize(260, 440);
        return l;
    };
    m_bar = list();
    m_extra = list();
    connect(m_bar, &QListWidget::itemDoubleClicked, this, [](QListWidgetItem* it) {
        if (it->data(kName).toString().isEmpty())
            it->setData(kLine, !it->data(kLine).toBool());
    });
    connect(m_extra->model(), &QAbstractItemModel::rowsInserted, this, [this] { QTimer::singleShot(0, this, &ToolbarDialog::tidy); });

    auto button = [this](const QString& text, const QString& tip, auto fn) {
        auto* b = new QPushButton(text, this);
        b->setToolTip(tip);
        b->setAutoDefault(false);
        connect(b, &QPushButton::clicked, this, fn);
        return b;
    };
    auto* middle = new QVBoxLayout;
    middle->addStretch();
    middle->addWidget(button("Put Away >", "Move the selected tools under the ⋯ button", [this] { move(m_bar, m_extra); }));
    middle->addWidget(button("< Bring Back", "Move the selected tools into the tool bar", [this] { move(m_extra, m_bar); }));
    middle->addSpacing(16);
    middle->addWidget(button("Add Divider", "Start a new slot above the selected tool", [this] {
        m_bar->insertItem(std::max(0, m_bar->currentRow()), divider(false));
    }));
    middle->addWidget(button("Remove Divider", "Join the slots above and below the selected divider", [this] {
        for (QListWidgetItem* it : m_bar->selectedItems())
            if (it->data(kName).toString().isEmpty())
                delete it;
    }));
    middle->addStretch();
    middle->addWidget(button("Restore Defaults", "The standard tool bar", [this] { fill(ToolLayout::standard()); }));
    middle->addWidget(button("Load…", "Use a saved tool bar", [this] {
        const QString path = QFileDialog::getOpenFileName(this, "Load Toolbar", {}, "Tool bar (*.json)");
        if (path.isEmpty())
            return;
        QFile f(path);
        const QJsonObject o = f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
        if (!o["groups"].isArray())
            QMessageBox::warning(this, "Load Toolbar", "This isn't a saved tool bar.");
        else
            fill(ToolLayout::fromJson(o));
    }));
    middle->addWidget(button("Save…", "Keep this tool bar in a file", [this] {
        QString path = QFileDialog::getSaveFileName(this, "Save Toolbar", "My toolbar.json", "Tool bar (*.json)");
        if (path.isEmpty())
            return;
        if (!path.endsWith(".json", Qt::CaseInsensitive))
            path += ".json";
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly) || f.write(QJsonDocument(ToolLayout::toJson(groups())).toJson()) < 0)
            QMessageBox::warning(this, "Save Toolbar", "Couldn't save the file: " + f.errorString());
    }));

    auto* tip = new QLabel("Drag tools up, down or across. Tools between two dividers share one slot in the tool bar. "
                           "Tools that are put away still work with their keys.", this);
    tip->setWordWrap(true);
    tip->setMinimumHeight(tip->fontMetrics().lineSpacing() * 2 + 4);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(box, &QDialogButtonBox::accepted, this, [this] {
        for (int i = 0; i < m_bar->count(); ++i)
            if (!m_bar->item(i)->data(kName).toString().isEmpty()) {
                accept();
                return;
            }
        QMessageBox::information(this, windowTitle(), "Keep at least one tool in the tool bar.");
    });
    auto* g = new QGridLayout(this);
    g->addWidget(tip, 0, 0, 1, 3);
    g->addWidget(new QLabel("Toolbar", this), 1, 0);
    g->addWidget(new QLabel("Put away (under the ⋯ button)", this), 1, 2);
    g->addWidget(m_bar, 2, 0);
    g->addLayout(middle, 2, 1);
    g->addWidget(m_extra, 2, 2);
    g->addWidget(box, 3, 0, 1, 3);
    g->setRowStretch(2, 1);
    g->setRowMinimumHeight(3, box->sizeHint().height() + 6);
    fill(toolGroups());
}

void ToolbarDialog::fill(const std::vector<ToolGroup>& groups)
{
    m_bar->clear();
    m_extra->clear();
    for (size_t g = 0; g < groups.size(); ++g) {
        QListWidget* l = groups[g].extra ? m_extra : m_bar;
        if (g > 0 && !groups[g].extra)
            l->addItem(divider(groups[g].separatorBefore));
        for (const ToolVariant& v : groups[g].items)
            l->addItem(toolItem(v));
    }
}

void ToolbarDialog::move(QListWidget* from, QListWidget* to)
{
    int at = to->currentRow() < 0 ? to->count() : to->currentRow() + 1;
    for (QListWidgetItem* it : from->selectedItems())
        if (!it->data(kName).toString().isEmpty())
            to->insertItem(at++, from->takeItem(from->row(it)));
}

void ToolbarDialog::tidy()
{
    for (int i = m_extra->count() - 1; i >= 0; --i)
        if (m_extra->item(i)->data(kName).toString().isEmpty())
            delete m_extra->takeItem(i);
}

std::vector<ToolGroup> ToolbarDialog::groups() const
{
    QJsonArray list, tools, extra;
    bool line = false;
    auto close = [&] {
        if (!tools.isEmpty())
            list << QJsonObject{{"line", line}, {"tools", tools}};
        tools = QJsonArray();
    };
    for (int i = 0; i < m_bar->count(); ++i) {
        const QListWidgetItem* it = m_bar->item(i);
        if (it->data(kName).toString().isEmpty()) {
            const bool had = !tools.isEmpty();
            close();
            line = it->data(kLine).toBool() || (!had && line);
        } else {
            tools << it->data(kName).toString();
        }
    }
    close();
    for (int i = 0; i < m_extra->count(); ++i)
        extra << m_extra->item(i)->data(kName).toString();
    return ToolLayout::fromJson({{"groups", list}, {"extra", extra}});
}
