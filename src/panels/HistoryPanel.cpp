#include "HistoryPanel.h"

#include "Document.h"

#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QVBoxLayout>

HistoryPanel::HistoryPanel(QWidget* parent)
    : QWidget(parent)
{
    m_list = new QListWidget(this);
    m_list->setStyleSheet("QListWidget { background: #262626; border: none; }"
                          "QListWidget::item { padding: 4px; }"
                          "QListWidget::item:selected { background: #4a4a4a; color: white; }");
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->setIconSize(QSize(16, 16));
    connect(m_list, &QListWidget::customContextMenuRequested, this, [this](const QPoint& pos) {
        QListWidgetItem* item = m_list->itemAt(pos);
        if (!item || !m_doc)
            return;
        const int row = m_list->row(item);
        QMenu menu(this);
        menu.addAction(QIcon(":/icons/history-brush.svg"), "Set Source for History Brush",
                       [this, row] { m_doc->setHistorySource(row); });
        menu.exec(m_list->viewport()->mapToGlobal(pos));
    });
    auto* note = new QLabel(QString("Click a step to go back to it. Right-click a step to paint from it with the "
                                    "History Brush.").arg(Document::historyLimit()), this);
    note->setWordWrap(true);
    note->setStyleSheet("color: #7c7c7c; padding: 2px;");
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(6, 6, 6, 6);
    lay->addWidget(m_list, 1);
    lay->addWidget(note);

    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
        if (!m_updating && m_doc && row >= 0)
            m_doc->jumpToHistory(row);
    });
}

void HistoryPanel::setDocument(Document* doc)
{
    disconnect(m_conn);
    m_doc = doc;
    if (doc)
        m_conn = connect(doc, &Document::historyChanged, this, &HistoryPanel::rebuild);
    rebuild();
}

void HistoryPanel::rebuild()
{
    m_updating = true;
    m_list->clear();
    if (m_doc) {
        const auto& h = m_doc->history();
        for (size_t i = 0; i < h.size(); ++i) {
            auto* item = new QListWidgetItem(h[i].name, m_list);
            if (i == 0) {
                QFont f = item->font();
                f.setBold(true);
                item->setFont(f);
            }
            item->setIcon(int(i) == m_doc->historySource() ? QIcon(":/icons/history-brush.svg") : QIcon());
            if (int(i) == m_doc->historySource())
                item->setToolTip("History Brush source");
            if (int(i) > m_doc->historyIndex())
                item->setForeground(QColor(0x70, 0x70, 0x70)); // steps you can redo
        }
        m_list->setCurrentRow(m_doc->historyIndex());
        m_list->scrollToItem(m_list->currentItem());
    }
    m_updating = false;
}
