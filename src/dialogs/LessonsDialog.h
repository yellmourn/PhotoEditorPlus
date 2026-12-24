#pragma once

#include "../Lessons.h"

#include <QDialog>

class QCheckBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;

// Help > Lessons: the short lessons first, then a walkthrough for every tool.
class LessonsDialog : public QDialog
{
    Q_OBJECT
public:
    // canUseOwn: a picture is open, so a lesson can run on it instead of a practice picture.
    LessonsDialog(bool canUseOwn, const QString& select = {}, QWidget* parent = nullptr);

    const Lesson* chosen() const;
    bool practice() const;

private:
    void filter(const QString& words);
    void showCurrent();

    QLineEdit* m_search;
    QListWidget* m_list;
    QLabel *m_title, *m_about, *m_info, *m_picture;
    QCheckBox* m_practice;
    QPushButton* m_start;
};
