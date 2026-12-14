#include "HistoryPanel.h"

#include <QLabel>
#include <QListWidget>
#include <QVBoxLayout>

HistoryPanel::HistoryPanel(QWidget* parent)
    : QWidget(parent)
{
    m_list = new QListWidget(this);
    m_list->setStyleSheet("QListWidget { background: #262626; border: none; }"
                          "QListWidget::item { padding: 4px; }"
                          "QListWidget::item:selected { background: #4a4a4a; color: white; }");
    auto* note = new QLabel("Undo and history steps arrive in Step 3.", this);
    note->setStyleSheet("color: #7c7c7c; padding: 2px;");
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(6, 6, 6, 6);
    lay->addWidget(m_list, 1);
    lay->addWidget(note);
}

void HistoryPanel::setDocumentName(const QString& name, bool isNew)
{
    m_list->clear();
    auto* snap = new QListWidgetItem(name, m_list);
    QFont f = snap->font();
    f.setBold(true);
    snap->setFont(f);
    auto* first = new QListWidgetItem(isNew ? "New" : "Open", m_list);
    m_list->setCurrentItem(first);
}

void HistoryPanel::clear()
{
    m_list->clear();
}
