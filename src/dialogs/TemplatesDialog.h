#pragma once

#include "Templates.h"

#include <QDialog>

class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

// File > New from Template: the ready-made designs by kind, and the person's own.
class TemplatesDialog : public QDialog
{
    Q_OBJECT
public:
    explicit TemplatesDialog(QWidget* parent = nullptr);
    Templates::Info chosen() const { return m_chosen; }

private:
    void reload();   // templates were added or removed
    void refill();   // the list, for the kind and the search words
    void show(int row);
    void menu(const QPoint& at);
    void resizeEvent(QResizeEvent* e) override;
    void drawPreview();

    std::vector<Templates::Info> m_all, m_shown;
    Templates::Info m_chosen;
    QImage m_picture;
    QListWidget *m_kinds, *m_list;
    QLineEdit* m_search;
    QLabel *m_preview, *m_name, *m_about, *m_size, *m_none;
    QPushButton *m_create, *m_delete;
};
